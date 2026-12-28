#include "backend/wayland/PortalWaylandBackend.h"

#include "backend/AccessibleRegions.h"
#include "i18n/I18n.h"
#include "util/Log.h"

#include <QCoreApplication>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QFile>
#include <QGuiApplication>
#include <QPointer>
#include <QScreen>
#include <QUrl>
#include <QUuid>

#include <cmath>

namespace pinpix {

namespace {

constexpr const char* kPortalService   = "org.freedesktop.portal.Desktop";
constexpr const char* kPortalPath      = "/org/freedesktop/portal/desktop";
constexpr const char* kScreenshotIface = "org.freedesktop.portal.Screenshot";
constexpr const char* kRequestIface    = "org.freedesktop.portal.Request";

QString makeHandleToken() {
  return QStringLiteral("pinpix_shot_%1")
      .arg(QUuid::createUuid().toString(QUuid::Id128).left(12));
}

QString expectedRequestPath(const QDBusConnection& bus, const QString& token) {
  QString sender = bus.baseService();
  if (sender.startsWith(QLatin1Char(':'))) { sender.remove(0, 1); }
  sender.replace(QLatin1Char('.'), QLatin1Char('_'));
  return QStringLiteral("/org/freedesktop/portal/desktop/request/%1/%2")
      .arg(sender, token);
}

QImage cropLogical(const QImage& full,
                   const QRect&  virtualBounds,
                   const QRectF& logicalRect,
                   double*       scaleOut) {
  if (full.isNull() || virtualBounds.isEmpty() || logicalRect.isEmpty()) {
    return full;
  }
  const double sx = double(full.width()) / double(virtualBounds.width());
  const double sy = double(full.height()) / double(virtualBounds.height());
  if (scaleOut) { *scaleOut = sx; }
  const QRectF rel = logicalRect.translated(-virtualBounds.topLeft());
  const int    x   = qBound(0, int(std::floor(rel.left() * sx)), full.width());
  const int    y   = qBound(0, int(std::floor(rel.top() * sy)), full.height());
  const int    r   = qBound(x, int(std::ceil(rel.right() * sx)), full.width());
  const int    b = qBound(y, int(std::ceil(rel.bottom() * sy)), full.height());
  if (r <= x || b <= y) { return {}; }
  return full.copy(x, y, r - x, b - y);
}

class PortalShotRequest : public QObject {
  Q_OBJECT

public:
  PortalShotRequest(QDBusConnection               bus,
                    QString                       path,
                    QRect                         virtualBounds,
                    QRectF                        cropRect,
                    CaptureBackend::ImageCallback callback,
                    QObject*                      parent)
      : QObject(parent),
        m_bus(std::move(bus)),
        m_path(std::move(path)),
        m_virtualBounds(virtualBounds),
        m_cropRect(cropRect),
        m_callback(std::move(callback)) {
    m_bus.connect(QString::fromLatin1(kPortalService),
                  m_path,
                  QString::fromLatin1(kRequestIface),
                  QStringLiteral("Response"),
                  this,
                  SLOT(onResponse(uint, QVariantMap)));
  }

  ~PortalShotRequest() override {
    m_bus.disconnect(QString::fromLatin1(kPortalService),
                     m_path,
                     QString::fromLatin1(kRequestIface),
                     QStringLiteral("Response"),
                     this,
                     SLOT(onResponse(uint, QVariantMap)));
  }

  void rebindPath(const QString& actualPath) {
    if (actualPath.isEmpty() || actualPath == m_path) { return; }
    m_bus.disconnect(QString::fromLatin1(kPortalService),
                     m_path,
                     QString::fromLatin1(kRequestIface),
                     QStringLiteral("Response"),
                     this,
                     SLOT(onResponse(uint, QVariantMap)));
    m_path = actualPath;
    m_bus.connect(QString::fromLatin1(kPortalService),
                  m_path,
                  QString::fromLatin1(kRequestIface),
                  QStringLiteral("Response"),
                  this,
                  SLOT(onResponse(uint, QVariantMap)));
  }

  void fail(const QString& error) {
    if (m_done) { return; }
    m_done = true;
    if (m_callback) { m_callback({{}, 1.0, error}); }
    deleteLater();
  }

public slots:
  void onResponse(uint response, const QVariantMap& results) {
    if (m_done) { return; }
    m_done = true;
    if (response == 1) {
      if (m_callback) {
        m_callback({{},
                    1.0,
                    i18n::tr("User canceled portal screenshot authorization")});
      }
      deleteLater();
      return;
    }
    if (response != 0) {
      if (m_callback) {
        m_callback({{},
                    1.0,
                    i18n::tr("XDG Screenshot portal returned error code %1")
                        .arg(response)});
      }
      deleteLater();
      return;
    }
    const QString uri = results.value(QStringLiteral("uri")).toString();
    const QString localPath
        = QUrl(uri).isLocalFile() ? QUrl(uri).toLocalFile() : uri;
    const QImage full(localPath);
    if (full.isNull()) {
      if (m_callback) {
        m_callback(
            {{},
             1.0,
             i18n::tr("Failed to read screenshot file returned by portal: %1")
                 .arg(uri)});
      }
      deleteLater();
      return;
    }
    // Portal screenshot usually creates a temporary file in
    // Pictures/Screenshots or tmp; do not delete user's Pictures file unless
    // it's clearly in /tmp or XDG_RUNTIME_DIR.
    if (localPath.startsWith(QStringLiteral("/tmp/"))) {
      QFile::remove(localPath);
    }

    double scale = 1.0;
    QImage out   = m_cropRect.isEmpty()
                       ? QImage()
                       : cropLogical(full, m_virtualBounds, m_cropRect, &scale);
    if (out.isNull()) {
      if (m_callback) {
        m_callback(
            {{}, 1.0, i18n::tr("Portal screenshot crop region is empty")});
      }
    } else if (m_callback) {
      m_callback({out, scale, {}});
    }
    deleteLater();
  }

private:
  QDBusConnection               m_bus;
  QString                       m_path;
  QRect                         m_virtualBounds;
  QRectF                        m_cropRect;
  CaptureBackend::ImageCallback m_callback;
  bool                          m_done = false;
};

}  // namespace

PortalWaylandBackend::PortalWaylandBackend(QObject* parent)
    : PortalWaylandBackend(QDBusConnection::sessionBus(), parent) {}

PortalWaylandBackend::PortalWaylandBackend(const QDBusConnection& bus,
                                           QObject*               parent)
    : CaptureBackend(parent), m_bus(bus) {}

bool PortalWaylandBackend::serviceAvailable(const QDBusConnection& bus) {
  if (!bus.isConnected()) { return false; }
  auto* iface = bus.interface();
  return iface
         && iface->isServiceRegistered(QString::fromLatin1(kPortalService));
}

void PortalWaylandBackend::collectOutputs() {
  m_outputs.clear();
  for (const QScreen* screen : QGuiApplication::screens()) {
    OutputInfo info;
    info.name            = screen->name();
    info.logicalGeometry = screen->geometry();
    info.scale           = screen->devicePixelRatio();
    m_outputs.append(info);
  }
}

bool PortalWaylandBackend::initialize(QString* error) {
  collectOutputs();
  m_serviceReady = serviceAvailable(m_bus);
  if (!m_serviceReady) {
    if (error) {
      *error = i18n::tr(
          "org.freedesktop.portal.Desktop not found on session bus; please "
          "install and enable xdg-desktop-portal");
    }
    return false;
  }
  SS_INFO() << "[portal-backend] XDG Desktop Portal Screenshot backend ready";
  return true;
}

void PortalWaylandBackend::refresh() {
  collectOutputs();
  // Fall back to AT-SPI top-level window enumeration on compositors without
  // window IPC (e.g., GNOME, COSMIC).
  m_windows = accessibleTopLevelWindows(150);
}

void PortalWaylandBackend::captureWindow(const WindowInfo& window,
                                         ImageCallback     callback) {
  if (window.frameGeometry.isEmpty()) {
    if (callback) {
      callback(
          {{}, 1.0, i18n::tr("Target window geometry is invalid or missing")});
    }
    return;
  }
  captureRect(window.frameGeometry, std::move(callback));
}

void PortalWaylandBackend::captureRect(const QRectF& logicalRect,
                                       ImageCallback callback) {
  const QRect rect = logicalRect.toAlignedRect();
  if (rect.width() <= 0 || rect.height() <= 0) {
    if (callback) {
      callback({{}, 1.0, i18n::tr("Invalid capture rectangle")});
    }
    return;
  }
  requestPortalScreenshot(logicalRect, std::move(callback));
}

void PortalWaylandBackend::requestPortalScreenshot(
    const QRectF& cropLogicalRect,
    ImageCallback callback) {
  if (!m_serviceReady) {
    if (callback) {
      callback({{}, 1.0, i18n::tr("XDG Screenshot portal is not initialized")});
    }
    return;
  }
  QRect virtualBounds;
  for (const auto& out : m_outputs) {
    virtualBounds = virtualBounds.isNull()
                        ? out.logicalGeometry
                        : virtualBounds.united(out.logicalGeometry);
  }
  if (virtualBounds.isNull() && QGuiApplication::primaryScreen()) {
    virtualBounds = QGuiApplication::primaryScreen()->geometry();
  }

  const QString token     = makeHandleToken();
  const QString predicted = expectedRequestPath(m_bus, token);
  auto*         req       = new PortalShotRequest(m_bus,
                                                  predicted,
                                                  virtualBounds,
                                                  cropLogicalRect,
                                                  std::move(callback),
                                                  this);

  QVariantMap options;
  options.insert(QStringLiteral("handle_token"), token);
  options.insert(QStringLiteral("modal"), false);
  options.insert(QStringLiteral("interactive"), false);

  QDBusMessage call
      = QDBusMessage::createMethodCall(QString::fromLatin1(kPortalService),
                                       QString::fromLatin1(kPortalPath),
                                       QString::fromLatin1(kScreenshotIface),
                                       QStringLiteral("Screenshot"));
  call << QString() << options;

  auto* watcher = new QDBusPendingCallWatcher(m_bus.asyncCall(call), req);
  connect(watcher, &QDBusPendingCallWatcher::finished, req, [req, watcher]() {
    watcher->deleteLater();
    QDBusPendingReply<QDBusObjectPath> reply(*watcher);
    if (reply.isError()) {
      req->fail(i18n::tr("Failed to call Screenshot portal: %1")
                    .arg(reply.error().message()));
      return;
    }
    req->rebindPath(reply.value().path());
  });
}

QRect PortalWaylandBackend::currentOutputGeometry() const {
  if (const QScreen* primary = QGuiApplication::primaryScreen()) {
    return primary->geometry();
  }
  return m_outputs.isEmpty() ? QRect() : m_outputs.front().logicalGeometry;
}

QString PortalWaylandBackend::limitations() const {
  return i18n::tr(
      "Generic XDG Desktop Portal backend (for GNOME / COSMIC / other Wayland "
      "compositors): captures full screen via "
      "org.freedesktop.portal.Screenshot and crops; enumerates top-level "
      "windows automatically when accessibility (AT-SPI) is enabled, otherwise "
      "supports visual widget selection; falls back to an always-on-top window "
      "on desktops without wlr-layer-shell.");
}

QString PortalWaylandBackend::diagnostics() const {
  return i18n::tr(
             "Backend: wayland-portal\nPortal service: %1\nOutputs: %2\nAT-SPI "
             "windows: %3")
      .arg(m_serviceReady ? i18n::tr("Ready") : i18n::tr("Unavailable"))
      .arg(m_outputs.size())
      .arg(m_windows.size());
}

}  // namespace pinpix

#include "PortalWaylandBackend.moc"
