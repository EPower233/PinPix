#include "backend/wayland/ScreenShot2.h"

#include "i18n/I18n.h"
#include "util/Log.h"

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusUnixFileDescriptor>
#include <QElapsedTimer>
#include <QFile>
#include <QSocketNotifier>
#include <QTimer>

#include <fcntl.h>
#include <unistd.h>
#include <cerrno>
#include <cstring>

namespace pinpix {

namespace {
constexpr const char* kService        = "org.kde.KWin";
constexpr const char* kPath           = "/org/kde/KWin/ScreenShot2";
constexpr const char* kIface          = "org.kde.KWin.ScreenShot2";
constexpr int         kReplyTimeoutMs = 20000;

int preferredPipeSize() {
  static const int size = []() {
    int   cap = 1024 * 1024;
    QFile f(QStringLiteral("/proc/sys/fs/pipe-max-size"));
    if (f.open(QIODevice::ReadOnly)) {
      bool      ok     = false;
      const int sysMax = QString::fromLatin1(f.readAll()).trimmed().toInt(&ok);
      if (ok && sysMax >= 65536) { cap = qMin(cap, sysMax); }
    }
    return cap;
  }();
  return size;
}

QImage::Format mapFormat(uint f) {
  // ScreenShot2 reports QImage::Format directly. Plasma 6.8 reads back
  // areas/screens as RGBX8888 and windows as RGBA8888_Premultiplied via
  // GL_RGBA; these are byte-ordered, so interpreting them as ARGB32 on
  // little-endian hosts would swap red and blue.
  switch (f) {
    case QImage::Format_RGB32:
    case QImage::Format_ARGB32:
    case QImage::Format_ARGB32_Premultiplied:
    case QImage::Format_RGB16:
    case QImage::Format_RGB666:
    case QImage::Format_ARGB8565_Premultiplied:
    case QImage::Format_RGBX8888:
    case QImage::Format_RGBA8888:
    case QImage::Format_RGBA8888_Premultiplied:
      return static_cast<QImage::Format>(f);
    default:
      return QImage::Format_Invalid;
  }
}

QVariantMap toMap(const QDBusMessage& reply) {
  QVariantMap result;
  if (reply.arguments().isEmpty()) { return result; }
  const QVariant arg = reply.arguments().at(0);
  result             = arg.value<QVariantMap>();
  if (result.isEmpty()) { result = qdbus_cast<QVariantMap>(arg); }
  return result;
}
}  // namespace

struct ScreenShot2::Request {
  ~Request() {
    if (fd >= 0) { ::close(fd); }
  }
  int                      fd       = -1;
  QSocketNotifier*         notifier = nullptr;
  QDBusPendingCallWatcher* watcher  = nullptr;
  QTimer*                  timeout  = nullptr;
  QByteArray               data;
  qint64                   expected = -1;
  qint64                   maxBytes = 0;
  QVariantMap              result;
  Callback                 callback;
  QElapsedTimer            timer;
  bool                     replySeen = false;
  bool                     finished  = false;
  QString                  method;
};

ScreenShot2::ScreenShot2(QObject* parent) : QObject(parent) {}

ScreenShot2::~ScreenShot2() = default;

bool ScreenShot2::serviceAvailable() const {
  if (!QDBusConnection::sessionBus().isConnected()) { return false; }
  QDBusConnectionInterface* iface = QDBusConnection::sessionBus().interface();
  return iface && iface->isServiceRegistered(QString::fromLatin1(kService));
}

int ScreenShot2::version() const {
  QDBusMessage msg = QDBusMessage::createMethodCall(
      QString::fromLatin1(kService),
      QString::fromLatin1(kPath),
      QStringLiteral("org.freedesktop.DBus.Properties"),
      QStringLiteral("Get"));
  msg << QString::fromLatin1(kIface) << QStringLiteral("Version");
  const QDBusMessage reply
      = QDBusConnection::sessionBus().call(msg, QDBus::Block, 3000);
  if (reply.type() == QDBusMessage::ErrorMessage
      || reply.arguments().isEmpty()) {
    return -1;
  }
  return reply.arguments().first().value<QDBusVariant>().variant().toInt();
}

void ScreenShot2::captureWindow(const QString&     handle,
                                const QVariantMap& options,
                                Callback           callback,
                                qint64             maxBytes) {
  QVariantList args;
  args << handle;
  start(QStringLiteral("CaptureWindow"),
        args,
        options,
        std::move(callback),
        maxBytes);
}

void ScreenShot2::captureRect(const QRect&       logicalRect,
                              const QVariantMap& options,
                              Callback           callback) {
  const qint64 w   = qMax(1, logicalRect.width());
  const qint64 h   = qMax(1, logicalRect.height());
  const qint64 est = qRound64(double(w) * m_lastScale)
                     * qRound64(double(h) * m_lastScale) * 4;
  QVariantList args;
  args << logicalRect.x() << logicalRect.y() << static_cast<uint>(w)
       << static_cast<uint>(h);
  start(QStringLiteral("CaptureArea"),
        args,
        options,
        std::move(callback),
        256ll * 1024 * 1024,
        est);
}

void ScreenShot2::captureScreen(const QString&     outputName,
                                const QVariantMap& options,
                                Callback           callback) {
  QVariantList args;
  args << outputName;
  start(QStringLiteral("CaptureScreen"), args, options, std::move(callback));
}

void ScreenShot2::start(const QString&      method,
                        const QVariantList& args,
                        const QVariantMap&  options,
                        Callback            callback,
                        qint64              maxBytes,
                        qint64              estimatedBytes) {
  int fds[2];
  if (::pipe2(fds, O_CLOEXEC) != 0) {
    CaptureImage image;
    image.error = i18n::tr("pipe() failed: %1")
                      .arg(QString::fromLocal8Bit(::strerror(errno)));
    if (callback) { callback(image); }
    return;
  }
#ifdef F_SETPIPE_SZ
  // Enlarge the pipe buffer from the 64 KiB default up to 1 MiB to cut IPC
  // wakeups ~16x on 1080p frames.
  const int pipeSz = preferredPipeSize();
  if (pipeSz > 65536) { (void)::fcntl(fds[1], F_SETPIPE_SZ, pipeSz); }
#endif

  auto request      = std::make_shared<Request>();
  request->fd       = fds[0];
  request->maxBytes = qMin(maxBytes, qint64(256) * 1024 * 1024);
  if (estimatedBytes > 0 && estimatedBytes <= request->maxBytes) {
    request->data.reserve(qsizetype(estimatedBytes));
  }
  if (::fcntl(request->fd, F_SETFL, O_NONBLOCK) == -1) {
    ::close(fds[1]);
    if (callback) {
      callback(
          {{}, 1., i18n::tr("Failed to configure non-blocking pixel pipe")});
    }
    return;
  }
  request->callback = std::move(callback);
  request->method   = method;
  request->timer.start();

  QDBusMessage msg
      = QDBusMessage::createMethodCall(QString::fromLatin1(kService),
                                       QString::fromLatin1(kPath),
                                       QString::fromLatin1(kIface),
                                       method);
  QVariantList callArgs = args;
  callArgs << options;
  callArgs << QVariant::fromValue(QDBusUnixFileDescriptor(fds[1]));
  msg.setArguments(callArgs);

  const QDBusPendingCall pending
      = QDBusConnection::sessionBus().asyncCall(msg, kReplyTimeoutMs);
  ::close(fds[1]);  // Write end has been duplicated to KWin over D-Bus.

  request->watcher = new QDBusPendingCallWatcher(pending, this);
  connect(request->watcher,
          &QDBusPendingCallWatcher::finished,
          this,
          [this, request](QDBusPendingCallWatcher* watcher) {
            if (request->finished) { return; }
            request->replySeen       = true;
            const QDBusMessage reply = watcher->reply();
            if (reply.type() == QDBusMessage::ErrorMessage) {
              m_lastNoAuthorized
                  = reply.errorName().contains(QLatin1String("NoAuthorized"));
              finish(request,
                     QStringLiteral("%1: %2").arg(reply.errorName(),
                                                  reply.errorMessage()));
              return;
            }
            request->result = toMap(reply);
            const int width
                = request->result.value(QStringLiteral("width")).toInt();
            const int height
                = request->result.value(QStringLiteral("height")).toInt();
            const int stride
                = request->result.value(QStringLiteral("stride")).toInt();
            const auto format = mapFormat(
                request->result.value(QStringLiteral("format")).toUInt());
            const int bpp = format == QImage::Format_Invalid
                                ? 0
                                : QImage::toPixelFormat(format).bitsPerPixel();
            const qint64 expected = qint64(stride) * height;
            if (width <= 0 || height <= 0 || stride <= 0 || bpp == 0
                || qint64(stride) * 8 < qint64(width) * bpp
                || expected > request->maxBytes) {
              finish(
                  request,
                  i18n::tr(
                      "Screenshot size, format, or pipe length exceeds limit"));
              return;
            }
            request->expected = expected;
            if (request->data.capacity() < expected) {
              request->data.reserve(expected);
            }
            maybeFinish(request);
          });

  request->notifier = new QSocketNotifier(fds[0], QSocketNotifier::Read, this);
  connect(request->notifier,
          &QSocketNotifier::activated,
          this,
          [this, request]() {
            if (request->finished) { return; }
            // Read directly into the reserved QByteArray tail to avoid an
            // intermediate copy, draining up to 4 MiB per notifier activation.
            constexpr qint64 kReadChunk = 256 * 1024;
            for (qint64 budget = 4 * 1024 * 1024; budget > 0;) {
              const qint64 currentSize = request->data.size();
              qint64 toRead = qMin(kReadChunk, request->maxBytes - currentSize);
              if (request->expected > 0) {
                toRead = qMin(toRead, request->expected - currentSize);
              }
              if (toRead <= 0) {
                if (request->expected > 0 && currentSize >= request->expected) {
                  break;
                }
                // Probe for overflow if the writer pushes past maxBytes.
                char          probe = 0;
                const ssize_t extra = ::read(request->fd, &probe, 1);
                if (extra > 0) {
                  finish(request,
                         i18n::tr("Received pixel data exceeds limit"));
                  return;
                }
                if (extra == 0 || (errno != EINTR && errno != EAGAIN)) {
                  request->notifier->setEnabled(false);
                }
                break;
              }
              if (request->data.capacity() < currentSize + toRead) {
                const qint64 grow
                    = request->expected > 0
                          ? request->expected
                          : qMin(request->maxBytes,
                                 qMax(currentSize * 2, currentSize + toRead));
                request->data.reserve(qsizetype(grow));
              }
              request->data.resize(qsizetype(currentSize + toRead));
              const ssize_t n = ::read(request->fd,
                                       request->data.data() + currentSize,
                                       size_t(toRead));
              if (n > 0) {
                request->data.resize(qsizetype(currentSize + n));
                budget -= qint64(n);
                if (request->expected > 0
                    && request->data.size() >= request->expected) {
                  break;
                }
                continue;
              }
              request->data.resize(qsizetype(currentSize));
              if (n == 0 || (errno != EINTR && errno != EAGAIN)) {
                request->notifier->setEnabled(false);
              }
              break;
            }
            maybeFinish(request);
          });

  // Fallback timeout covering missing replies and truncated pipe reads.
  request->timeout = new QTimer(this);
  request->timeout->setSingleShot(true);
  connect(request->timeout, &QTimer::timeout, this, [this, request]() {
    maybeFinish(request, true);
  });
  request->timeout->start(kReplyTimeoutMs);
}

void ScreenShot2::maybeFinish(const std::shared_ptr<Request>& request,
                              bool                            force) {
  if (request->finished) { return; }

  if (!request->replySeen) {
    if (force) {
      request->replySeen = true;
      finish(request,
             i18n::tr("Capture request timed out (no response within %1ms)")
                 .arg(kReplyTimeoutMs));
    }
    return;
  }

  if (request->expected > 0 && request->data.size() >= request->expected) {
    finish(request, QString());
    return;
  }

  if (force) {
    if (request->data.isEmpty()) {
      finish(request,
             i18n::tr("No pixel data received (timeout %1ms)")
                 .arg(kReplyTimeoutMs));
    } else {
      finish(request,
             i18n::tr("Incomplete pixel data: received %1 / expected %2 bytes")
                 .arg(request->data.size())
                 .arg(request->expected));
    }
  }
}

void ScreenShot2::finish(const std::shared_ptr<Request>& request,
                         const QString&                  error) {
  if (request->finished) { return; }
  request->finished = true;

  if (request->timeout) {
    request->timeout->stop();
    request->timeout->deleteLater();
    request->timeout = nullptr;
  }

  if (request->notifier) {
    request->notifier->setEnabled(false);
    request->notifier->deleteLater();
    request->notifier = nullptr;
  }
  if (request->watcher) {
    request->watcher->deleteLater();
    request->watcher = nullptr;
  }
  if (request->fd >= 0) {
    ::close(request->fd);
    request->fd = -1;
  }

  CaptureImage out;
  out.error = error;
  if (error.isEmpty()) {
    const int  width  = request->result.value(QStringLiteral("width")).toInt();
    const int  height = request->result.value(QStringLiteral("height")).toInt();
    const int  stride = request->result.value(QStringLiteral("stride")).toInt();
    const uint formatRaw
        = request->result.value(QStringLiteral("format")).toUInt();
    out.scale = request->result.value(QStringLiteral("scale")).toDouble();
    if (!qIsFinite(out.scale) || out.scale <= 0.0) { out.scale = 1.0; }
    m_lastScale                 = out.scale;
    const QImage::Format format = mapFormat(formatRaw);
    if (width > 0 && height > 0 && stride > 0
        && format != QImage::Format_Invalid) {
      // The QImage holds a read-only, shared buffer. A detached edit
      // still gets independent storage. Never retain request/callback.
      auto pixels = std::make_unique<QByteArray>(std::move(request->data));
      out.image   = QImage(
          reinterpret_cast<const uchar*>(pixels->constData()),
          width,
          height,
          stride,
          format,
          [](void* data) { delete static_cast<QByteArray*>(data); },
          pixels.get());
      if (!out.image.isNull()) { pixels.release(); }
    }
    if (out.image.isNull()) {
      out.error = i18n::tr(
                      "Failed to construct image from returned data "
                      "(format=%1, %2 bytes)")
                      .arg(formatRaw)
                      .arg(request->data.size());
    }
  }

  if (!out.ok() || request->maxBytes > 64ll * 1024 * 1024) {
    SS_INFO() << "[shot2]" << request->method << (out.ok() ? "ok" : "failed")
              << request->timer.elapsed() << "ms" << out.image.width() << "x"
              << out.image.height()
              << (out.error.isEmpty() ? QString() : out.error);
  }

  // Release raw pixel storage and callback immediately instead of waiting for
  // the timeout.
  request->data = QByteArray();
  auto callback = std::move(request->callback);
  if (callback) { callback(out); }
}

}  // namespace pinpix
