// V4L2 webcam picture-in-picture overlay (M33)
#pragma once

#include <QImage>
#include <QMutex>
#include <QObject>
#include <QProcess>
#include <QString>
#include <QVector>

#include <memory>

namespace pinpix {

struct WebcamDeviceInfo {
  QString path;  ///< e.g., /dev/video0
  QString name;  ///< sysfs device name
};

class WebcamOverlay : public QObject {
  Q_OBJECT

public:
  enum class Corner {
    TopLeft     = 0,
    TopRight    = 1,
    BottomLeft  = 2,
    BottomRight = 3
  };

  explicit WebcamOverlay(QObject* parent = nullptr);
  ~WebcamOverlay() override;

  static QVector<WebcamDeviceInfo> listDevices();

  void    setEnabled(bool enabled) { m_enabled = enabled; }
  bool    isEnabled() const { return m_enabled; }
  void    setDevicePath(const QString& path) { m_devicePath = path; }
  QString devicePath() const { return m_devicePath; }
  void    setCorner(Corner corner) { m_corner = corner; }
  Corner  corner() const { return m_corner; }
  void setScaleRatio(double ratio) { m_scaleRatio = qBound(0.12, ratio, 0.45); }
  double scaleRatio() const { return m_scaleRatio; }
  void   setCircularMask(bool circular) { m_circular = circular; }
  bool   circularMask() const { return m_circular; }

  /// Start V4L2 capture stream (ffmpeg reads /dev/video* and outputs raw BGRA
  /// frames)
  bool start(QString* error = nullptr);
  void stop();
  bool isRunning() const {
    return m_process && m_process->state() != QProcess::NotRunning;
  }

  /// Inject a frame for headless tests or static-avatar fallback
  void   setOverrideFrame(const QImage& frame);
  QImage latestFrame() const;

  /// Composite the current webcam frame onto the recording frame as a
  /// rounded/circular PiP overlay
  void compositeOnto(QImage& frame) const;

private:
  void onReadyRead();

  bool    m_enabled = false;
  QString m_devicePath;
  Corner  m_corner     = Corner::BottomRight;
  double  m_scaleRatio = 0.22;
  bool    m_circular   = false;
  QSize   m_captureSize{320, 240};

  std::unique_ptr<QProcess> m_process;
  QByteArray                m_buffer;
  mutable QMutex            m_mutex;
  QImage                    m_latestFrame;
};

}  // namespace pinpix
