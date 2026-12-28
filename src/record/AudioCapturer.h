// Dual-track audio capture and mixing via PulseAudio / PipeWire-Pulse (`pactl`
// + `ffmpeg -f pulse`).
#pragma once

#include <QObject>
#include <QProcess>
#include <QString>
#include <QStringList>
#include <QVector>

#include <memory>

namespace pinpix {

struct AudioSourceInfo {
  QString name;               ///< PulseAudio / PipeWire source name
  QString description;        ///< Human-readable label
  bool    isMonitor = false;  ///< true for system output loopback (*.monitor),
                              ///< false for microphone input
};

struct AudioCaptureConfig {
  bool    captureSystem = false;
  bool    captureMic    = false;
  QString systemSource;  ///< Empty to auto-select the default output monitor
  QString micSource;     ///< Empty to auto-select the default microphone
  double  systemVolume = 1.0;  ///< 0.0 .. 2.0
  double  micVolume    = 1.0;  ///< 0.0 .. 2.0
};

class AudioCapturer : public QObject {
  Q_OBJECT

public:
  explicit AudioCapturer(QObject* parent = nullptr);
  ~AudioCapturer() override;

  static bool                     pactlAvailable();
  static QVector<AudioSourceInfo> listSources();
  static QString                  defaultSystemMonitor();
  static QString                  defaultMicrophone();

  /// Builds ffmpeg pulse recording arguments (single-track or dual-track amix).
  static QStringList buildCaptureArgs(const AudioCaptureConfig& config,
                                      const QString&            outputPath);

  bool start(const AudioCaptureConfig& config,
             const QString&            outputPath,
             QString*                  error = nullptr);
  /// Segmented pause/resume: finalizes the current audio segment on pause,
  /// starts a new segment on resume, and losslessly concatenates them on
  /// stop().
  bool pause();
  bool resume();
  bool isPaused() const { return m_paused; }
  void stop();
  void abort();

  bool isActive() const {
    return m_process && m_process->state() != QProcess::NotRunning;
  }
  QString outputPath() const { return m_outputPath; }

private:
  bool startSegment(const QString& segmentPath, QString* error);
  void stopCurrentProcess();

  std::unique_ptr<QProcess> m_process;
  AudioCaptureConfig        m_resolvedConfig;
  QString                   m_outputPath;
  QString                   m_currentSegmentPath;
  QStringList               m_segments;
  bool                      m_activeSession = false;
  bool                      m_paused        = false;
};

}  // namespace pinpix
