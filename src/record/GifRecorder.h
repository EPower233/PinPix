// Screen recorder pulling frames from PipeWire or capture backend polling,
// duplicating frames by elapsed wall-clock time to preserve real-time duration.
#pragma once

#include "core/Types.h"
#include "record/GifEncoder.h"

#include <QElapsedTimer>
#include <QMetaType>
#include <QObject>
#include <QRectF>
#include <QSize>
#include <QString>
#include <QTimer>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>

namespace pinpix {

class CaptureBackend;
class GifEncoder;

class GifRecorder : public QObject {
  Q_OBJECT

public:
  struct Stats {
    int requested = 0;  ///< Timer ticks requested
    int captured  = 0;  ///< Frames enqueued for encoding
    int dropped   = 0;  ///< Skipped ticks (previous capture still in flight or
                        ///< frame size changed)
    int    failed    = 0;  ///< Failed capture or write attempts
    qint64 elapsedMs = 0;

    double dropRate() const {
      return requested > 0 ? double(dropped) / double(requested) : 0.0;
    }
  };

  explicit GifRecorder(QObject* parent = nullptr);
  ~GifRecorder() override;

  bool start(CaptureBackend* backend,
             const QRectF&   logicalRect,
             int             fps,
             QString*        error);

  /// Synchronous frame source used by the PipeWire path in place of backend
  /// polling. Returning a null QImage signals that no frame is ready yet
  /// (counted as dropped).
  using FrameProvider = std::function<QImage()>;
  /// Starts recording from a push-backed frame source (e.g. PipeWire) with
  /// known frame size.
  bool startFromProvider(FrameProvider provider,
                         const QSize&  frameSize,
                         const QRectF& logicalRect,
                         int           fps,
                         QString*      error);
  bool pause();
  bool resume();
  bool togglePause();
  bool isPaused() const { return m_paused; }
  void
  stop();  ///< Stops capture, encodes asynchronously, and emits finished().
  void abort();  ///< Discards the active recording.

  /// Optional per-frame post-processor (e.g. input HUD and webcam PiP
  /// overlays).
  using FramePostProcessor = std::function<void(QImage&, qint64 elapsedMs)>;
  void setFramePostProcessor(FramePostProcessor processor) {
    m_postProcessor = std::move(processor);
  }

  /// Optional external audio track path (muxed or cleaned up alongside deferred
  /// export).
  void    setAudioPath(const QString& path) { m_audioPath = path; }
  QString audioPath() const { return m_audioPath; }

  bool    isRecording() const { return m_recording; }
  bool    isFinishing() const { return m_finishing; }
  Stats   stats() const { return m_stats; }
  QRectF  region() const { return m_region; }
  QSize   frameSize() const { return m_frameSize; }
  int     fps() const { return m_fps; }
  QString outputPath() const { return m_outputPath; }
  QString intermediatePath() const;
  void    setOutputPath(const QString& path) { m_outputPath = path; }
  /// When enabled, stop() finalizes only the intermediate file without
  /// transcoding; exportTo() / exportAsync() later transcodes by extension and
  /// removes the intermediate.
  void setDeferExport(bool defer) { m_deferExport = defer; }
  /// Selects lossless FFV1 vs direct MP4 intermediate; must be set before
  /// start*().
  void setLossless(bool lossless) { m_lossless = lossless; }
  bool deferExport() const { return m_deferExport; }
  /// Exports the retained intermediate file to path (deferred-export mode
  /// only).
  bool exportTo(const QString& path, QString* error);
  bool exportTo(const QString&                path,
                const RecordingExportOptions& options,
                QString*                      error);
  /// UI export runs FFmpeg off the event loop. Only a successful export
  /// consumes the source.
  bool exportAsync(const QString&                            path,
                   std::function<void(const QString& error)> done);
  bool exportAsync(const QString&                            path,
                   const RecordingExportOptions&             options,
                   std::function<void(const QString& error)> done);
  /// Adopts a crash-recovered intermediate file into the deferred export flow.
  bool adoptRecoverableRecording(const RecoverableRecording& rec);
  /// Detaches a finalized pending intermediate, its recovery sidecar, and audio
  /// track without deleting them so the next launch can recover the clip (e.g.
  /// when quick auto-export fails before process exit).
  void   releasePendingForRecovery();
  bool   hasPendingExport() const;
  QImage lastFrame() const { return m_lastFrame; }

  friend class TestGifRecorder;

signals:
  /// Emitted when recording stops early due to low temporary disk space.
  void stoppedForSpace(qint64 availableBytes);
  void started(const QRectF& region, int fps);
  void pausedChanged(bool paused);
  void progress();
  void finished(const QString&                    gifPath,
                const pinpix::GifRecorder::Stats& stats,
                const QString&                    error);

private:
  struct QueuedFrame {
    QImage image;
    qint64 elapsedMs = 0;
  };

  qint64 activeElapsedMs() const;
  void   clearPendingFiles();
  void   scheduleNextTick();
  void   requestNextCapture();
  void   tick();
  bool   beginRecording(const QImage& firstFrame, QString* error);
  void   onFrame(const CaptureImage& image);
  void   stopWriterThread(bool abortNow);
  void   onWriterFinished(quint64        session,
                          bool           ok,
                          const QString& pathOrKept,
                          const QString& error,
                          int            writerFailed);

  CaptureBackend* m_backend = nullptr;
  FrameProvider
      m_frameProvider;  ///< Non-empty when using a push-backed frame source
  FramePostProcessor m_postProcessor;
  QTimer             m_timer;
  QString m_intermediatePath;  ///< Active intermediate file owned by the writer
                               ///< thread
  QString m_adoptedIntermediate;  ///< Finalized intermediate awaiting deferred
                                  ///< or recovered export
  QString       m_audioPath;
  QRectF        m_region;
  QString       m_outputPath;
  Stats         m_stats;
  int           m_captureFailed = 0;
  QElapsedTimer m_elapsed;
  QElapsedTimer m_pauseClock;
  qint64        m_pausedAccumMs = 0;
  qint64        m_pausedBaseMs  = 0;
  qint64        m_tickCount     = 0;
  QSize         m_frameSize;
  QImage        m_lastFrame;
  bool          m_recording        = false;
  bool          m_paused           = false;
  bool          m_inFlight         = false;
  bool          m_catchUpPending   = false;
  bool          m_finishing        = false;
  bool          m_deferExport      = false;
  bool          m_lossless         = true;
  qint64        m_lastSpaceCheckMs = 0;
  quint64       m_sessionId        = 0;
  int           m_fps              = 15;

  // Async writer thread keeps FFmpeg pipe I/O and transcoding off the UI
  // thread.
  std::thread             m_writerThread;
  std::mutex              m_writerMutex;
  std::condition_variable m_writerCv;
  std::deque<QueuedFrame> m_frameQueue;
  int                     m_maxQueuedFrames      = 6;
  bool                    m_writerStop           = false;
  bool                    m_writerAbort          = false;
  qint64                  m_writerFinalElapsedMs = 0;
  std::atomic<int>        m_writerFailed{0};
};

}  // namespace pinpix

Q_DECLARE_METATYPE(pinpix::GifRecorder::Stats)
