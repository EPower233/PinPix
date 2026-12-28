#include "backend/wayland/WaylandBackend.h"

#include "i18n/I18n.h"
#include "util/Log.h"

#include <QEventLoop>
#include <QGuiApplication>
#include <QPointer>
#include <QScreen>
#include <QTimer>

#ifdef PINPIX_HAVE_KGLOBALACCEL
#include <KGlobalAccel>
#endif

namespace pinpix {

namespace {
constexpr int kPermissionProbeTimeoutMs = 6000;
}

WaylandBackend::WaylandBackend(QObject* parent) : CaptureBackend() {
  setParent(parent);
}

WaylandBackend::~WaylandBackend() {
  shutdown();
}

CaptureBackend::Capabilities WaylandBackend::capabilities() const {
  Capabilities caps = CapWindowList | CapSelfExclusion | CapCursorOption
                      | CapCurrentOutput | CapPerOutputOverlay;
  if (supportsIsolatedWindowCapture()) { caps |= CapIsolatedWindow; }
#ifdef PINPIX_HAVE_KGLOBALACCEL
  caps |= CapNativeHotkey;
#endif
  return caps;
}

void WaylandBackend::collectOutputs() {
  m_outputs.clear();
  const auto screens = QGuiApplication::screens();
  for (const QScreen* screen : screens) {
    OutputInfo info;
    // On KWin, QScreen::name() matches the output connector name expected by
    // CaptureScreen (e.g., DP-3).
    info.name            = screen->name();
    info.logicalGeometry = screen->geometry();
    info.scale           = screen->devicePixelRatio();
    m_outputs.append(info);
  }
  m_mapper.setOutputs(m_outputs);
}

bool WaylandBackend::probePermission(QString* detail) {
  struct State {
    bool    ok = false;
    QString message;
  };
  const auto                 state = std::make_shared<State>();
  QEventLoop                 loop;
  const QPointer<QEventLoop> waitingLoop(&loop);
  QTimer                     timeout;
  timeout.setSingleShot(true);
  QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);

  const QPoint origin = m_outputs.isEmpty()
                            ? QPoint()
                            : m_outputs.front().logicalGeometry.topLeft();
  m_shot2.captureRect(QRect(origin, QSize(8, 8)),
                      {},
                      [state, waitingLoop](const CaptureImage& result) {
                        if (!waitingLoop) { return; }
                        state->ok      = result.ok();
                        state->message = result.error;
                        waitingLoop->quit();
                      });
  timeout.start(kPermissionProbeTimeoutMs);
  loop.exec();

  const bool ok      = state->ok;
  QString    message = state->message;
  if (!ok && message.isEmpty()) {
    message = i18n::tr("Capture probe timed out (%1ms)")
                  .arg(kPermissionProbeTimeoutMs);
  }

  if (detail) {
    if (ok) {
      *detail
          = i18n::tr("ScreenShot2 authorized (8x8 probe capture succeeded)");
    } else if (m_shot2.lastNoAuthorized()) {
      *detail
          = i18n::tr(
                "ScreenShot2 authorization denied (NoAuthorized). KWin checks "
                "Caller PID → /proc/<pid>/exe → desktop file → "
                "X-KDE-DBUS-Restricted-Interfaces. Verify your installation, "
                "ensure Exec in /usr/share/applications/pinpix.desktop points "
                "to the running binary, then run kbuildsycoca6. Raw error: %1")
                .arg(message);
    } else {
      *detail = i18n::tr("Capture probe failed: %1").arg(message);
    }
  }
  return ok;
}

QRect WaylandBackend::currentOutputGeometry() const {
  // A layer-shell surface is confined to one output. Global coordinates from
  // KWin are available even before the overlay has received a pointer event.
  if (const auto cursor = m_bridge.cursorPosition()) {
    for (const auto& output : m_outputs) {
      if (output.logicalGeometry.contains(*cursor)) {
        return output.logicalGeometry;
      }
    }
  }
  const QString active = m_bridge.activeWindowId();
  for (const auto& w : m_bridge.windows()) {
    if (w.id != active) { continue; }
    for (const auto& output : m_outputs) {
      if (output.logicalGeometry.contains(w.frameGeometry.center().toPoint())) {
        return output.logicalGeometry;
      }
    }
  }
  return m_outputs.isEmpty() ? QRect() : m_outputs.front().logicalGeometry;
}

bool WaylandBackend::initialize(QString* error) {
  collectOutputs();

  if (!m_shot2.serviceAvailable()) {
    if (error) {
      *error = i18n::tr(
          "org.kde.KWin not found on session bus: not a KWin session");
    }
    return false;
  }
  m_shot2Version = m_shot2.version();
  SS_INFO() << "[wayland] ScreenShot2 Version =" << m_shot2Version;

  m_permissionOk = probePermission(&m_permissionDetail);
  if (!m_permissionOk) {
    if (error) { *error = m_permissionDetail; }
    return false;
  }

  QString bridgeError;
  if (!m_bridge.start(&bridgeError)) {
    SS_WARN() << "[wayland] Window detection and overlay exclusion "
                 "unavailable; region capture remains usable:"
              << bridgeError;
    return true;
  }

  // Enable self-exclusion so PinPix overlays do not appear in captured images.
  if (qEnvironmentVariableIsSet("PINPIX_DISABLE_SELF_EXCLUSION")) {
    SS_WARN() << "[wayland] PINPIX_DISABLE_SELF_EXCLUSION set; skipping "
                 "self-exclusion";
  } else {
    QString excludeError;
    if (!m_bridge.requestExcludeOwnWindows(true, &excludeError)) {
      SS_WARN() << "[wayland] Self-exclusion request failed:" << excludeError;
    }
  }

  return true;
}

void WaylandBackend::shutdown() {
  m_bridge.stop();
}

void WaylandBackend::refresh() {
  collectOutputs();
  m_bridge.refreshSnapshot();
}

bool WaylandBackend::excludeOwnWindows(bool value, QString* error) {
  if (!m_bridge.isRunning()) {
    if (error) { *error = i18n::tr("KWin helper script is not running"); }
    return false;
  }
  return m_bridge.requestExcludeOwnWindows(value, error);
}

QImage WaylandBackend::cropToOpaqueBounds(const QImage& image) {
  // Drop shadows are translucent while window chrome/content is opaque; crop to
  // the alpha >= 240 bounding box to strip shadow margins.
  if (image.isNull()) { return image; }
  const QImage argb = image.convertToFormat(QImage::Format_ARGB32);
  int          minX = argb.width();
  int          minY = argb.height();
  int          maxX = -1;
  int          maxY = -1;
  for (int y = 0; y < argb.height(); ++y) {
    const QRgb* line = reinterpret_cast<const QRgb*>(argb.constScanLine(y));
    for (int x = 0; x < argb.width(); ++x) {
      if (qAlpha(line[x]) >= 240) {
        minX = qMin(minX, x);
        maxX = qMax(maxX, x);
        minY = qMin(minY, y);
        maxY = qMax(maxY, y);
      }
    }
  }
  if (maxX < minX || maxY < minY) {
    return image;  // Fully transparent image; return as-is.
  }
  return image.copy(QRect(QPoint(minX, minY), QPoint(maxX, maxY)));
}

void WaylandBackend::captureWindow(const WindowInfo& window,
                                   ImageCallback     callback) {
  QVariantMap options;
  // Without include-decoration, ScreenShot2 returns only the client area (no
  // title bar/corners/shadow).
  options.insert(QStringLiteral("include-decoration"), true);
  options.insert(QStringLiteral("native-resolution"), true);
  if (includeCursor()) {
    options.insert(QStringLiteral("include-cursor"), true);
  }

  const bool keepShadow = m_keepShadowMargin;
  m_shot2.captureWindow(window.id,
                        options,
                        [callback, keepShadow](const CaptureImage& result) {
                          if (!callback) { return; }
                          if (!result.ok() || keepShadow) {
                            callback(result);
                            return;
                          }
                          CaptureImage cropped = result;
                          cropped.image = cropToOpaqueBounds(result.image);
                          callback(cropped);
                        });
}

bool WaylandBackend::supportsIsolatedWindowCapture() const {
  return m_permissionOk && m_bridge.hasFreshSnapshot();
}

void WaylandBackend::captureWindowClient(const WindowInfo& window,
                                         ImageCallback     callback) {
  if (!callback) { return; }
  if (!supportsIsolatedWindowCapture() || !window.isValid()
      || window.clientGeometry.isEmpty()) {
    callback(
        {{},
         1.,
         i18n::tr(
             "Window is no longer available, or KWin window list is stale")});
    return;
  }
  // Client-only pixels align with clientGeometry. Never use the area path
  // for a live pin, even when another window obscures the selected one.
  m_shot2.captureWindow(window.id,
                        {{QStringLiteral("include-decoration"), false},
                         {QStringLiteral("include-shadow"), false},
                         {QStringLiteral("native-resolution"), true}},
                        std::move(callback),
                        64ll * 1024 * 1024);
}

void WaylandBackend::captureRect(const QRectF& logicalRect,
                                 ImageCallback callback) {
  // KWin accepts global logical coordinates and applies output scaling itself.
  const QRect request = logicalRect.toAlignedRect();
  QVariantMap options{{QStringLiteral("native-resolution"), true},
                      {QStringLiteral("hide-caller-windows"), false}};
  if (includeCursor()) {
    options.insert(QStringLiteral("include-cursor"), true);
  }
  SS_INFO() << "[wayland] CaptureArea logical rect:" << request;
  m_shot2.captureRect(request, options, std::move(callback));
}

void WaylandBackend::ensureHotkeyAction() {
  if (m_hotkeyAction) { return; }
  m_hotkeyAction = new QAction(this);
  m_hotkeyAction->setObjectName(QStringLiteral("capture"));
  m_hotkeyAction->setText(i18n::tr("PinPix Screenshot"));
  connect(m_hotkeyAction, &QAction::triggered, this, [this]() {
    if (m_hotkeyCallback) { m_hotkeyCallback(); }
  });
  // Do not touch shortcut bindings here: pure status queries also call
  // ensureHotkeyAction(), and passing an empty shortcut would unbind the user's
  // hotkey.
}

bool WaylandBackend::setHotkey(const QKeySequence& sequence, QString* error) {
#ifdef PINPIX_HAVE_KGLOBALACCEL
  ensureHotkeyAction();

  // Empty sequence explicitly unbinds the shortcut.
  const QList<QKeySequence> keys = sequence.isEmpty()
                                       ? QList<QKeySequence>()
                                       : QList<QKeySequence>{sequence};
  KGlobalAccel::self()->setDefaultShortcut(m_hotkeyAction, keys);
  KGlobalAccel::self()->setShortcut(m_hotkeyAction,
                                    keys,
                                    KGlobalAccel::NoAutoloading);

  const QList<QKeySequence> current
      = KGlobalAccel::self()->shortcut(m_hotkeyAction);
  QStringList readable;
  for (const QKeySequence& key : current) {
    readable << key.toString(QKeySequence::NativeText);
  }
  SS_INFO() << "[hotkey] Current binding:"
            << (readable.isEmpty() ? QStringLiteral("(unbound)")
                                   : readable.join(", "));

  if (error) { error->clear(); }
  return true;
#else
  Q_UNUSED(sequence)
  if (error) {
    *error = i18n::tr(
        "KF6GlobalAccel is not enabled in this build; please bind shortcuts "
        "via Desktop Portal or System Settings");
  }
  return false;
#endif
}

QString WaylandBackend::hotkeyStatus() const {
#ifdef PINPIX_HAVE_KGLOBALACCEL
  const_cast<WaylandBackend*>(this)->ensureHotkeyAction();
  if (!m_hotkeyAction) { return i18n::tr("(Unregistered)"); }
  const QList<QKeySequence> keys
      = KGlobalAccel::self()->shortcut(m_hotkeyAction);
  if (keys.isEmpty()) { return i18n::tr("(Unbound)"); }
  QStringList readable;
  for (const QKeySequence& key : keys) {
    readable << key.toString(QKeySequence::NativeText);
  }
  return readable.join(QStringLiteral(", "));
#else
  return i18n::tr("(Managed by desktop portal)");
#endif
}

QString WaylandBackend::limitations() const {
  return i18n::tr(
      "On Wayland, window geometry and stacking order come from the KWin "
      "helper script; window capture uses ScreenShot2 with include-decoration "
      "(title bar, rounded corners, shadows), and region capture uses "
      "CaptureArea.");
}

QString WaylandBackend::diagnostics() const {
  QStringList outputs;
  for (const OutputInfo& o : m_outputs) {
    outputs << QStringLiteral("%1 %2x%3+%4+%5 scale=%6")
                   .arg(o.name)
                   .arg(o.logicalGeometry.width())
                   .arg(o.logicalGeometry.height())
                   .arg(o.logicalGeometry.x())
                   .arg(o.logicalGeometry.y())
                   .arg(o.scale);
  }
  return i18n::tr(
             "Backend: wayland\nScreenShot2 Version: %1\nAuthorization: "
             "%2\nOutputs: %3\n%4")
      .arg(m_shot2Version)
      .arg(m_permissionDetail)
      .arg(outputs.join(QStringLiteral(" | ")))
      .arg(m_bridge.diagnostics());
}

}  // namespace pinpix
