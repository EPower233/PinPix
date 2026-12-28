// Two-pass FFmpeg recording encoder:
//   Pass 1: Raw captured frames are piped via stdin into a lossless
//   intermediate (FFV1/MKV). Pass 2: Transcodes to palette-optimized GIF,
//   lossless animated WebP, or MP4 (H.264 / AV1).
//
// Two passes are required because GIF is limited to 256 colors and palettegen
// needs to inspect the full recording to avoid washed-out output. The
// intermediate file is removed after export.
#pragma once

#include <QImage>
#include <QProcess>
#include <QRect>
#include <QSize>
#include <QString>
#include <QStringList>
#include <QVector>

#include <memory>

namespace pinpix {

/// Post-recording trim and export options.
struct RecordingExportOptions {
  int    startMs = 0;   ///< Trim start in ms
  int    endMs   = -1;  ///< Trim end in ms (<= 0 means end of recording)
  QRect  cropRect;      ///< Empty to keep full frame
  double speed = 1.0;   ///< Playback speed multiplier (0.25 .. 4.0)
  int quality = 2;  ///< 0=small, 1=balanced, 2=high (default), 3=ultra/lossless
  int targetFps = 0;  ///< <= 0 keeps original recording FPS
  QString audioPath;  ///< Optional audio track muxed into MP4 exports

  bool isDefault() const {
    return startMs <= 0 && endMs <= 0 && cropRect.isEmpty()
           && qFuzzyCompare(speed, 1.0) && quality == 2 && targetFps <= 0
           && audioPath.isEmpty();
  }
};

/// Recording discovered during crash recovery.
struct RecoverableRecording {
  QString path;
  int     fps = 15;
  QSize   size;
  qint64  modifiedMs = 0;
  qint64  bytes      = 0;
  QString audioPath;
  bool    readable = true;
  QString damageReason;
};

class GifEncoder {
public:
  GifEncoder();
  ~GifEncoder();

  bool start(const QSize& size, int fps, QString* error);
  /// Intermediate format: true for lossless FFV1 (default; single lossy pass on
  /// export, larger temp files), false for direct MP4 (smaller temp files,
  /// extra generation loss for GIF). Must be called before start().
  void setLossless(bool lossless) { m_lossless = lossless; }
  bool lossless() const { return m_lossless; }
  bool writeFrame(const QImage& image, QString* error);
  bool finish(const QString& outputPath, QString* error);
  /// Finalizes pass 1 and leaves the intermediate file intact without
  /// transcoding, allowing deferred format selection after recording finishes.
  bool closeIntermediate(QString* error);
  /// Transcodes an intermediate file to outputPath (format inferred from
  /// extension).
  static bool transcode(const QString& intermediatePath,
                        const QString& outputPath,
                        int            fps,
                        QString*       error);
  /// Transcodes with trim, crop, speed, quality preset, and optional audio
  /// muxing.
  static bool transcode(const QString&                intermediatePath,
                        const QString&                outputPath,
                        int                           fps,
                        const RecordingExportOptions& options,
                        QString*                      error);
  /// Extracts a preview frame from the intermediate file at the given
  /// timestamp.
  static QImage extractPreviewFrame(const QString& intermediatePath,
                                    int            atMs,
                                    const QSize&   maxSize = QSize(480, 270));
  static qint64 probeDurationMs(const QString& videoPath);
  static QSize  probeVideoSize(const QString& videoPath);
  static bool   probeRecoverableMedia(const QString& path,
                                      QSize*         sizeOut   = nullptr,
                                      QString*       reasonOut = nullptr);
  static QStringList buildAudioTempoFilter(double speed);
  /// Crash-recovery metadata sidecar management and discovery.
  static QString recoverySidecarPath(const QString& intermediatePath);
  static bool    writeRecoverySidecar(const QString& intermediatePath,
                                      int            fps,
                                      const QSize&   size,
                                      const QString& audioPath = {});
  static void    removeRecoverySidecar(const QString& intermediatePath);
  /// Returns true only if path is a PinPix-managed regular WAV file directly
  /// inside intermediateDirectory() owned by the current user (not a symlink or
  /// hardlink).
  static bool                          isManagedAudioFile(const QString& path);
  static QVector<RecoverableRecording> findRecoverableRecordings();
  void                                 abort();

  bool isActive() const {
    return m_encoder && m_encoder->state() != QProcess::NotRunning;
  }
  int    frameCount() const { return m_frames; }
  qint64 pendingBytes() const {
    return m_encoder ? m_encoder->bytesToWrite() : 0;
  }
  QString intermediatePath() const { return m_intermediatePath; }
  /// Transfers ownership of the closed intermediate file path for deferred
  /// export so the destructor does not remove it.
  QString takeIntermediatePath() {
    QString out = m_intermediatePath;
    m_intermediatePath.clear();
    return out;
  }

  // FFmpeg command builders
  static QStringList rawInputArgs(const QSize&   size,
                                  int            fps,
                                  const QString& intermediatePath);
  static QStringList rawInputArgs(const QSize&   size,
                                  int            fps,
                                  const QString& intermediatePath,
                                  bool           lossless);
  static QStringList gifEncodeArgs(const QString& intermediatePath,
                                   const QString& gifPath,
                                   int            fps);
  static QStringList webpEncodeArgs(const QString& intermediatePath,
                                    const QString& path,
                                    int            fps);
  /// Selects libx264 or libaom-av1 from the system ffmpeg; returns empty if
  /// neither is available.
  static QString     mp4Encoder();
  static QStringList mp4EncodeArgs(const QString& intermediatePath,
                                   const QString& mp4Path,
                                   int            fps);
  /// Returns true for .mp4 and .m4v paths.
  static bool wantsMp4(const QString& path);
  /// Disk-backed intermediate directory: ~/.cache/pinpix/recording.
  /// WARNING: Do not use QDir::tempPath(); /tmp is often a RAM-backed tmpfs,
  /// and lossless intermediates (~554 MB/min) can exhaust memory and trigger
  /// OOM.
  static QString intermediateDirectory();
  /// Removes stale intermediates whose owning PID no longer exists; returns
  /// count removed.
  static int cleanStaleIntermediates();

  static bool    ffmpegAvailable();
  static QString ffmpegPath();

private:
  std::unique_ptr<QProcess> m_encoder;
  QString                   m_intermediatePath;
  QSize                     m_size;
  int                       m_fps      = 15;
  int                       m_frames   = 0;
  bool                      m_lossless = true;
};

}  // namespace pinpix
