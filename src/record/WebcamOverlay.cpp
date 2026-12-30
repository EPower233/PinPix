#ifdef _WIN32
#include "record/WebcamOverlay.h"

namespace pinpix {

WebcamOverlay::WebcamOverlay(QObject* parent) : QObject(parent) {}
WebcamOverlay::~WebcamOverlay() = default;
QVector<WebcamDeviceInfo> WebcamOverlay::listDevices() { return {}; }
bool WebcamOverlay::start(QString* error) {
  m_enabled = false;
  if (error) {
    *error = QStringLiteral("Webcam capture is unavailable in this Windows build.");
  }
  return false;
}
void WebcamOverlay::stop() { m_enabled = false; }
void WebcamOverlay::setOverrideFrame(const QImage&) {}
QImage WebcamOverlay::latestFrame() const { return {}; }
void WebcamOverlay::compositeOnto(QImage&) const {}

}  // namespace pinpix

#else
#include "record/WebcamOverlay.h"

#include "i18n/I18n.h"
#include "record/GifEncoder.h"
#include "util/Log.h"

#include <QDir>
#include <QFile>
#include <QPainter>
#include <QPainterPath>

#include <fcntl.h>
#include <linux/videodev2.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <algorithm>

namespace pinpix {

WebcamOverlay::WebcamOverlay(QObject* parent) : QObject(parent) {}

WebcamOverlay::~WebcamOverlay() {
  stop();
}

QVector<WebcamDeviceInfo> WebcamOverlay::listDevices() {
  QVector<WebcamDeviceInfo> out;
  const QDir                devDir(QStringLiteral("/dev"));
  const QStringList entries = devDir.entryList({QStringLiteral("video*")},
                                               QDir::System | QDir::Files);
  for (const QString& entry : entries) {
    const QString devPath = QStringLiteral("/dev/") + entry;
    const int     fd
        = ::open(QFile::encodeName(devPath).constData(), O_RDONLY | O_NONBLOCK);
    if (fd < 0) { continue; }
    struct v4l2_capability cap{};
    const bool             ok = (::ioctl(fd, VIDIOC_QUERYCAP, &cap) == 0);
    ::close(fd);
    if (!ok) { continue; }
    const quint32 caps = (cap.capabilities & V4L2_CAP_DEVICE_CAPS)
                             ? cap.device_caps
                             : cap.capabilities;
    if (!(caps & V4L2_CAP_VIDEO_CAPTURE)) { continue; }
    QString label
        = QString::fromUtf8(reinterpret_cast<const char*>(cap.card)).trimmed();
    if (label.isEmpty()) { label = entry; }
    out.append({devPath, label});
  }
  return out;
}

bool WebcamOverlay::start(QString* error) {
  stop();
  if (!m_enabled) { return false; }
  if (!GifEncoder::ffmpegAvailable()) {
    if (error) { *error = i18n::tr("Camera capture requires system ffmpeg"); }
    return false;
  }
  QString dev = m_devicePath;
  if (dev.isEmpty()) {
    const auto devices = listDevices();
    if (!devices.isEmpty()) { dev = devices.first().path; }
  }
  if (dev.isEmpty() || !QFile::exists(dev)) {
    if (error) {
      *error = i18n::tr("No available V4L2 camera devices detected");
    }
    return false;
  }

  m_buffer.clear();
  m_process = std::make_unique<QProcess>();
  m_process->setProgram(GifEncoder::ffmpegPath());
  m_process->setArguments({QStringLiteral("-hide_banner"),
                           QStringLiteral("-loglevel"),
                           QStringLiteral("error"),
                           QStringLiteral("-f"),
                           QStringLiteral("v4l2"),
                           QStringLiteral("-video_size"),
                           QStringLiteral("%1x%2")
                               .arg(m_captureSize.width())
                               .arg(m_captureSize.height()),
                           QStringLiteral("-framerate"),
                           QStringLiteral("15"),
                           QStringLiteral("-i"),
                           dev,
                           QStringLiteral("-f"),
                           QStringLiteral("rawvideo"),
                           QStringLiteral("-pix_fmt"),
                           QStringLiteral("bgra"),
                           QStringLiteral("-")});
  connect(m_process.get(),
          &QProcess::readyReadStandardOutput,
          this,
          &WebcamOverlay::onReadyRead);
  connect(m_process.get(),
          &QProcess::finished,
          this,
          [this](int, QProcess::ExitStatus) {
            m_buffer.clear();
            QMutexLocker lock(&m_mutex);
            m_latestFrame = QImage();
          });
  connect(m_process.get(),
          &QProcess::errorOccurred,
          this,
          [this](QProcess::ProcessError) {
            m_buffer.clear();
            QMutexLocker lock(&m_mutex);
            m_latestFrame = QImage();
          });
  m_process->start();
  if (!m_process->waitForStarted(3000)) {
    if (error) {
      *error = i18n::tr("Failed to start camera capture: %1")
                   .arg(m_process->errorString());
    }
    m_process.reset();
    QMutexLocker lock(&m_mutex);
    m_latestFrame = QImage();
    return false;
  }
  SS_INFO() << "[webcam] V4L2 PiP started" << dev;
  return true;
}

void WebcamOverlay::stop() {
  if (m_process) {
    disconnect(m_process.get(), nullptr, this, nullptr);
    if (m_process->state() != QProcess::NotRunning) {
      m_process->kill();
      m_process->waitForFinished(1500);
    }
    m_process.reset();
  }
  m_buffer.clear();
  QMutexLocker lock(&m_mutex);
  m_latestFrame = QImage();
}

void WebcamOverlay::onReadyRead() {
  if (!m_process) { return; }
  m_buffer.append(m_process->readAllStandardOutput());
  const int frameBytes = m_captureSize.width() * m_captureSize.height() * 4;
  if (frameBytes <= 0) { return; }
  while (m_buffer.size() >= frameBytes) {
    QImage img(reinterpret_cast<const uchar*>(m_buffer.constData()),
               m_captureSize.width(),
               m_captureSize.height(),
               m_captureSize.width() * 4,
               QImage::Format_ARGB32);
    QImage copy = img.copy();
    m_buffer.remove(0, frameBytes);
    QMutexLocker lock(&m_mutex);
    m_latestFrame = std::move(copy);
  }
}

void WebcamOverlay::setOverrideFrame(const QImage& frame) {
  QMutexLocker lock(&m_mutex);
  m_latestFrame = frame;
}

QImage WebcamOverlay::latestFrame() const {
  QMutexLocker lock(&m_mutex);
  return m_latestFrame;
}

void WebcamOverlay::compositeOnto(QImage& frame) const {
  if (!m_enabled || frame.isNull()) { return; }
  const QImage cam = latestFrame();
  if (cam.isNull()) { return; }

  const int margin  = qMax(10, qMin(frame.width(), frame.height()) / 40);
  int       targetW = qMax(48, qRound(frame.width() * m_scaleRatio));
  int       targetH = m_circular ? targetW
                                 : qMax(36,
                                        qRound(double(targetW) * cam.height()
                                               / qMax(1, cam.width())));
  if (targetW > frame.width() - margin * 2) {
    targetW = qMax(32, frame.width() - margin * 2);
  }
  if (targetH > frame.height() - margin * 2) {
    targetH = qMax(32, frame.height() - margin * 2);
  }

  int x = margin;
  int y = margin;
  switch (m_corner) {
    case Corner::TopLeft:
      x = margin;
      y = margin;
      break;
    case Corner::TopRight:
      x = frame.width() - targetW - margin;
      y = margin;
      break;
    case Corner::BottomLeft:
      x = margin;
      y = frame.height() - targetH - margin;
      break;
    case Corner::BottomRight:
      x = frame.width() - targetW - margin;
      y = frame.height() - targetH - margin;
      break;
  }

  const QRectF box(x, y, targetW, targetH);
  const QImage scaled = cam.scaled(
      targetW,
      targetH,
      m_circular ? Qt::KeepAspectRatioByExpanding : Qt::IgnoreAspectRatio,
      Qt::SmoothTransformation);
  const QRect srcRect((scaled.width() - targetW) / 2,
                      (scaled.height() - targetH) / 2,
                      targetW,
                      targetH);

  QPainter painter(&frame);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
  QPainterPath clip;
  if (m_circular) {
    clip.addEllipse(box);
  } else {
    clip.addRoundedRect(box, 10.0, 10.0);
  }

  painter.save();
  painter.setClipPath(clip);
  painter.drawImage(box, scaled, srcRect);
  painter.restore();

  painter.setPen(QPen(QColor(255, 255, 255, 210), 2.0));
  painter.setBrush(Qt::NoBrush);
  painter.drawPath(clip);
}

}  // namespace pinpix
#endif  // _WIN32
