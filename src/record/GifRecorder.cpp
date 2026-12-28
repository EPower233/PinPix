#include "record/GifRecorder.h"

#include "backend/CaptureBackend.h"
#include "i18n/I18n.h"
#include "record/GifEncoder.h"
#include "util/Log.h"

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QMetaObject>
#include <QPointer>
#include <QStorageInfo>
#include <QThread>
#include <QTimer>
#include <QtConcurrent/QtConcurrentRun>

#include <future>

namespace pinpix {

namespace {
/// Minimum free space required to keep recording (~3.6 min headroom at ~554
/// MB/min lossless).
constexpr qint64 kMinFreeBytes = 2LL * 1024 * 1024 * 1024;
/// Memory cap for the async frame queue (~48 MiB) to absorb I/O jitter without
/// risking OOM.
constexpr qint64 kMaxQueueBytes = 48LL * 1024 * 1024;

bool writeFrameAtTimeOn(GifEncoder*   encoder,
                        const QImage& lastFrame,
                        const QImage& frame,
                        qint64        elapsedMs,
                        int           fps,
                        QString*      error) {
  const qint64 frameIndex = elapsedMs * fps / 1000;
  // Raw video carries no per-frame timestamps; pad missed slots with the
  // previous frame.
  while (encoder->frameCount() < frameIndex) {
    if (!encoder->writeFrame(lastFrame, error)) { return false; }
  }
  return encoder->frameCount() > frameIndex
         || encoder->writeFrame(frame, error);
}
}  // namespace

GifRecorder::GifRecorder(QObject* parent) : QObject(parent) {
  m_timer.setSingleShot(true);
  m_timer.setTimerType(Qt::PreciseTimer);
  connect(&m_timer, &QTimer::timeout, this, &GifRecorder::tick);
}

GifRecorder::~GifRecorder() {
  abort();
}

bool GifRecorder::startFromProvider(FrameProvider provider,
                                    const QSize&  frameSize,
                                    const QRectF& logicalRect,
                                    int           fps,
                                    QString*      error) {
  if (m_recording || m_finishing) {
    if (error) { *error = i18n::tr("Already recording"); }
    return false;
  }
  if (!provider) {
    if (error) { *error = i18n::tr("No available frame source"); }
    return false;
  }
  if (frameSize.width() < 2 || frameSize.height() < 2) {
    if (error) { *error = i18n::tr("Invalid frame size"); }
    return false;
  }

  m_backend       = nullptr;
  m_frameProvider = std::move(provider);
  m_region        = logicalRect;
  m_fps           = qBound(1, fps, 60);
  m_stats         = Stats();
  m_frameSize     = frameSize;
  m_lastFrame     = QImage();
  m_inFlight      = false;
  m_finishing     = false;
  ++m_sessionId;

  // Wait for the first frame; freshly opened portal streams may take tens of
  // ms.
  QImage        first;
  QElapsedTimer wait;
  wait.start();
  while (wait.elapsed() < 8000) {
    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    first = m_frameProvider();
    if (!first.isNull()) { break; }
    QThread::msleep(10);
  }
  if (first.isNull()) {
    m_frameProvider = nullptr;
    if (error) {
      *error = i18n::tr("Timed out waiting for first PipeWire frame");
    }
    return false;
  }
  if (!beginRecording(first, error)) {
    m_frameProvider = nullptr;
    return false;
  }
  SS_INFO() << "[record] Recording started (PipeWire)" << m_region << m_fps
            << "fps frameSize=" << m_frameSize;
  return true;
}

bool GifRecorder::beginRecording(const QImage& firstFrame, QString* error) {
  stopWriterThread(true);
  m_adoptedIntermediate.clear();
  m_intermediatePath.clear();
  m_paused         = false;
  m_pausedAccumMs  = 0;
  m_pausedBaseMs   = 0;
  m_tickCount      = 0;
  m_captureFailed  = 0;
  m_catchUpPending = false;
  m_writerFailed.store(0);

  QImage frame = firstFrame;
  if (m_postProcessor) { m_postProcessor(frame, 0); }

  const qint64 frameBytes
      = qMax<qint64>(1, qint64(m_frameSize.width()) * m_frameSize.height() * 4);
  m_maxQueuedFrames = qBound(3, int(kMaxQueueBytes / frameBytes), 12);
  {
    std::lock_guard<std::mutex> lock(m_writerMutex);
    m_frameQueue.clear();
    m_writerStop           = false;
    m_writerAbort          = false;
    m_writerFinalElapsedMs = 0;
  }

  struct StartResult {
    bool    ok = false;
    QString intermediatePath;
    QString error;
  };
  std::promise<StartResult> startPromise;
  auto                      startFuture = startPromise.get_future();

  const QSize                 frameSize   = m_frameSize;
  const int                   fps         = m_fps;
  const bool                  lossless    = m_lossless;
  const bool                  deferExport = m_deferExport;
  const QString               outputPath  = m_outputPath;
  const QString               audioPath   = m_audioPath;
  const quint64               session     = m_sessionId;
  const QPointer<GifRecorder> self(this);

  m_writerThread
      = std::thread([this,
                     self,
                     session,
                     frame,
                     frameSize,
                     fps,
                     lossless,
                     deferExport,
                     outputPath,
                     audioPath,
                     startPromise = std::move(startPromise)]() mutable {
          auto encoder = std::make_unique<GifEncoder>();
          encoder->setLossless(lossless);
          QString err;
          if (!encoder->start(frameSize, fps, &err)) {
            encoder->abort();
            startPromise.set_value({false, {}, err});
            return;
          }
          GifEncoder::writeRecoverySidecar(encoder->intermediatePath(),
                                           fps,
                                           frameSize,
                                           audioPath);
          if (!encoder->writeFrame(frame, &err)) {
            encoder->abort();
            startPromise.set_value({false, {}, err});
            return;
          }
          startPromise.set_value({true, encoder->intermediatePath(), {}});

          QImage lastWritten = frame;
          while (true) {
            QueuedFrame item;
            bool        stopping     = false;
            qint64      finalElapsed = 0;
            {
              std::unique_lock<std::mutex> lock(m_writerMutex);
              m_writerCv.wait(lock, [&] {
                return m_writerAbort || !m_frameQueue.empty() || m_writerStop;
              });
              if (m_writerAbort) {
                encoder->abort();
                return;
              }
              if (!m_frameQueue.empty()) {
                item = std::move(m_frameQueue.front());
                m_frameQueue.pop_front();
              } else if (m_writerStop) {
                stopping     = true;
                finalElapsed = m_writerFinalElapsedMs;
              }
            }

            if (!stopping) {
              QString writeErr;
              if (!writeFrameAtTimeOn(encoder.get(),
                                      lastWritten,
                                      item.image,
                                      item.elapsedMs,
                                      fps,
                                      &writeErr)) {
                m_writerFailed.fetch_add(1);
                SS_WARN() << "[record] Failed to write frame:" << writeErr;
              } else {
                lastWritten = std::move(item.image);
              }
              continue;
            }

            const qint64 targetFrames
                = qMax<qint64>(1, (finalElapsed * fps + 999) / 1000);
            QString padErr;
            while (encoder->frameCount() < targetFrames) {
              {
                std::lock_guard<std::mutex> lock(m_writerMutex);
                if (m_writerAbort) {
                  encoder->abort();
                  return;
                }
              }
              if (!encoder->writeFrame(lastWritten, &padErr)) {
                SS_WARN() << "[record] Failed to pad trailing duration:"
                          << padErr;
                break;
              }
            }

            QString finishErr;
            QString pathOrKept;
            bool    ok = false;
            if (deferExport) {
              ok = encoder->closeIntermediate(&finishErr);
              if (ok) { pathOrKept = encoder->takeIntermediatePath(); }
            } else {
              if (audioPath.isEmpty()) {
                ok = encoder->finish(outputPath, &finishErr);
              } else if (encoder->closeIntermediate(&finishErr)) {
                RecordingExportOptions opts;
                opts.audioPath = audioPath;
                ok = GifEncoder::transcode(encoder->intermediatePath(),
                                           outputPath,
                                           fps,
                                           opts,
                                           &finishErr);
                encoder->abort();
              }
              if (ok) { pathOrKept = outputPath; }
            }
            const int failedWrites = m_writerFailed.load();
            if (self) {
              QMetaObject::invokeMethod(
                  self.data(),
                  [self, session, ok, pathOrKept, finishErr, failedWrites]() {
                    if (self) {
                      self->onWriterFinished(session,
                                             ok,
                                             pathOrKept,
                                             finishErr,
                                             failedWrites);
                    }
                  },
                  Qt::QueuedConnection);
            }
            return;
          }
        });

  const StartResult startedRes = startFuture.get();
  if (!startedRes.ok) {
    if (m_writerThread.joinable()) { m_writerThread.join(); }
    if (error) { *error = startedRes.error; }
    return false;
  }

  m_intermediatePath = startedRes.intermediatePath;
  m_stats.requested  = 1;
  m_stats.captured   = 1;
  m_lastFrame        = frame;
  m_lastSpaceCheckMs = 0;
  m_elapsed.start();
  m_recording = true;
  scheduleNextTick();
  emit started(m_region, m_fps);
  return true;
}

void GifRecorder::stopWriterThread(bool abortNow) {
  if (!m_writerThread.joinable()) { return; }
  {
    std::lock_guard<std::mutex> lock(m_writerMutex);
    if (abortNow) {
      m_writerAbort = true;
      m_frameQueue.clear();
    } else {
      m_writerStop = true;
    }
  }
  m_writerCv.notify_all();
  m_writerThread.join();
}

void GifRecorder::scheduleNextTick() {
  if (!m_recording || m_paused) { return; }
  // Use cumulative fractional deadlines instead of truncated 1000/fps intervals
  // to avoid drift at 30/60 fps.
  const qint64 nextTargetMs
      = ((m_tickCount + 1) * 1000LL + (m_fps / 2)) / m_fps;
  const qint64 delayMs = qMax<qint64>(1, nextTargetMs - activeElapsedMs());
  m_timer.start(int(delayMs));
}

void GifRecorder::requestNextCapture() {
  if (!m_recording || m_paused || m_inFlight) { return; }
  m_inFlight = true;
  if (m_frameProvider) {
    CaptureImage frame;
    frame.image = m_frameProvider();
    frame.scale = 1.0;
    if (frame.image.isNull()) {
      frame.error = i18n::tr("PipeWire has not produced frames yet");
    }
    onFrame(frame);
    return;
  }
  const QPointer<GifRecorder> recorder(this);
  const quint64               session = m_sessionId;
  m_backend->captureRect(m_region,
                         [recorder, session](const CaptureImage& image) {
                           if (recorder && recorder->m_sessionId == session) {
                             recorder->onFrame(image);
                           }
                         });
}

qint64 GifRecorder::activeElapsedMs() const {
  if (m_paused) { return m_pausedBaseMs; }
  return qMax<qint64>(0, m_elapsed.elapsed() - m_pausedAccumMs);
}

bool GifRecorder::pause() {
  if (!m_recording || m_paused) { return false; }
  m_timer.stop();
  m_pausedBaseMs = qMax<qint64>(0, m_elapsed.elapsed() - m_pausedAccumMs);
  m_paused       = true;
  m_pauseClock.start();
  m_stats.elapsedMs = m_pausedBaseMs;
  emit pausedChanged(true);
  emit progress();
  return true;
}

bool GifRecorder::resume() {
  if (!m_recording || !m_paused) { return false; }
  m_pausedAccumMs += m_pauseClock.elapsed();
  m_paused    = false;
  m_tickCount = activeElapsedMs() * m_fps / 1000;
  scheduleNextTick();
  emit pausedChanged(false);
  emit progress();
  return true;
}

bool GifRecorder::togglePause() {
  return m_paused ? resume() : pause();
}

QString GifRecorder::intermediatePath() const {
  if (!m_intermediatePath.isEmpty()) { return m_intermediatePath; }
  return m_adoptedIntermediate;
}

void GifRecorder::clearPendingFiles() {
  m_intermediatePath.clear();
  if (!m_adoptedIntermediate.isEmpty()) {
    GifEncoder::removeRecoverySidecar(m_adoptedIntermediate);
    QFile::remove(m_adoptedIntermediate);
    m_adoptedIntermediate.clear();
  }
  if (!m_audioPath.isEmpty()) {
    if (GifEncoder::isManagedAudioFile(m_audioPath)) {
      QFile::remove(m_audioPath);
    }
    m_audioPath.clear();
  }
}

void GifRecorder::releasePendingForRecovery() {
  if (m_adoptedIntermediate.isEmpty()
      || !QFileInfo::exists(m_adoptedIntermediate)) {
    return;
  }
  const QString audio
      = GifEncoder::isManagedAudioFile(m_audioPath) ? m_audioPath : QString();
  GifEncoder::writeRecoverySidecar(m_adoptedIntermediate,
                                   m_fps,
                                   m_frameSize,
                                   audio);
  SS_INFO() << "[record] Preserving unexported recording for recovery:"
            << m_adoptedIntermediate;
  m_adoptedIntermediate.clear();
  m_audioPath.clear();
}

bool GifRecorder::adoptRecoverableRecording(const RecoverableRecording& rec) {
  if (m_recording || m_finishing || rec.path.isEmpty()
      || !QFile::exists(rec.path) || !rec.readable) {
    return false;
  }
  QSize probedSize;
  if (!GifEncoder::probeRecoverableMedia(rec.path, &probedSize)) {
    return false;
  }
  clearPendingFiles();
  m_deferExport         = true;
  m_adoptedIntermediate = rec.path;
  m_fps                 = qBound(1, rec.fps, 60);
  m_frameSize
      = probedSize.isValid()
            ? probedSize
            : (rec.size.isValid() ? rec.size
                                  : GifEncoder::probeVideoSize(rec.path));
  m_audioPath       = rec.audioPath;
  m_stats           = Stats();
  m_stats.elapsedMs = GifEncoder::probeDurationMs(rec.path);
  m_stats.captured  = qMax(1, int(m_stats.elapsedMs * m_fps / 1000));
  m_lastFrame       = GifEncoder::extractPreviewFrame(rec.path, 0);
  return true;
}

bool GifRecorder::start(CaptureBackend* backend,
                        const QRectF&   logicalRect,
                        int             fps,
                        QString*        error) {
  if (m_recording || m_finishing) {
    if (error) { *error = i18n::tr("Already recording"); }
    return false;
  }
  if (!backend) {
    if (error) { *error = i18n::tr("No available capture backend"); }
    return false;
  }
  if (logicalRect.width() < 2 || logicalRect.height() < 2) {
    if (error) { *error = i18n::tr("Recording region is too small"); }
    return false;
  }

  m_backend       = backend;
  m_frameProvider = nullptr;
  ++m_sessionId;
  m_region    = logicalRect;
  m_fps       = qBound(1, fps, 60);
  m_stats     = Stats();
  m_frameSize = QSize();
  m_lastFrame = QImage();
  m_inFlight  = false;
  m_finishing = false;

  // Capture the first frame synchronously to determine dimensions and verify
  // the region is capturable.
  struct FirstFrame {
    CaptureImage image;
    bool         received = false;
  };
  const auto                 first = std::make_shared<FirstFrame>();
  QEventLoop                 loop;
  const QPointer<QEventLoop> waitingLoop(&loop);
  QTimer                     timeout;
  timeout.setSingleShot(true);
  QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
  backend->captureRect(m_region,
                       [first, waitingLoop](const CaptureImage& image) {
                         if (!waitingLoop) { return; }
                         first->image    = image;
                         first->received = true;
                         waitingLoop->quit();
                       });
  // Synchronous backends (e.g. test fakes) invoke the callback inline; skip the
  // event loop if done.
  if (!first->received) {
    timeout.start(15000);
    loop.exec();
  }
  if (!first->received || !first->image.ok()) {
    if (error) {
      *error = first->image.error.isEmpty()
                   ? i18n::tr("First frame capture timed out")
                   : first->image.error;
    }
    return false;
  }

  m_frameSize = first->image.image.size();
  if (!beginRecording(first->image.image, error)) { return false; }

  SS_INFO() << "[record] Recording started" << m_region << m_fps
            << "fps frameSize=" << m_frameSize << "output="
            << (m_outputPath.isEmpty() ? QStringLiteral("(unspecified)")
                                       : m_outputPath);
  return true;
}

void GifRecorder::tick() {
  if (!m_recording || m_paused) { return; }
  m_tickCount = qMax<qint64>(m_tickCount + 1, activeElapsedMs() * m_fps / 1000);
  scheduleNextTick();
  ++m_stats.requested;
  if (m_inFlight) {
    if (m_catchUpPending) {
      ++m_stats.dropped;  // Still busy after a full frame interval; count as
                          // dropped.
    } else {
      m_catchUpPending = true;  // Slight overrun; trigger the next capture as
                                // soon as this one completes.
    }
    emit progress();
    return;
  }
  requestNextCapture();
}

void GifRecorder::onFrame(const CaptureImage& image) {
  m_inFlight = false;
  if (!m_recording || m_paused) { return; }

  m_stats.failed = m_captureFailed + m_writerFailed.load();
  if (!image.ok()) {
    ++m_captureFailed;
    m_stats.failed = m_captureFailed + m_writerFailed.load();
    SS_WARN() << "[record] Capture failed:" << image.error;
    emit progress();
    return;
  }
  if (m_frameSize.isEmpty()) { m_frameSize = image.image.size(); }
  if (image.image.size() != m_frameSize) {
    ++m_stats.dropped;  // Drop frames with mismatched dimensions (e.g.
                        // scale/output change).
    emit progress();
    return;
  }

  const qint64 elapsed   = activeElapsedMs();
  QImage       processed = image.image;
  if (m_postProcessor) { m_postProcessor(processed, elapsed); }

  bool enqueued = false;
  {
    std::lock_guard<std::mutex> lock(m_writerMutex);
    if (int(m_frameQueue.size()) < m_maxQueuedFrames) {
      m_frameQueue.push_back({processed, elapsed});
      enqueued = true;
    }
  }
  if (enqueued) {
    m_writerCv.notify_one();
    ++m_stats.captured;
    m_lastFrame = processed;
  } else {
    ++m_stats.dropped;
  }

  // Check available disk space once per second to avoid exhausting storage with
  // lossless intermediates.
  if (elapsed - m_lastSpaceCheckMs > 1000) {
    m_lastSpaceCheckMs = elapsed;
    const QStorageInfo storage(GifEncoder::intermediateDirectory());
    const qint64 available = storage.isValid() ? storage.bytesAvailable() : -1;
    if (available >= 0 && available < kMinFreeBytes) {
      SS_WARN() << "[record] Low temporary disk space (" << available / 1048576
                << "MB remaining); stopping capture early";
      m_stats.elapsedMs = elapsed;
      emit progress();
      emit stoppedForSpace(available);
      stop();
      return;
    }
  }

  m_stats.elapsedMs = elapsed;
  emit progress();

  if (m_catchUpPending && m_recording && !m_paused && !m_frameProvider) {
    m_catchUpPending = false;
    const QPointer<GifRecorder> recorder(this);
    const quint64               session = m_sessionId;
    QTimer::singleShot(0, this, [recorder, session]() {
      if (recorder && recorder->m_sessionId == session && recorder->m_recording
          && !recorder->m_paused && !recorder->m_inFlight) {
        recorder->requestNextCapture();
      }
    });
  }
}

bool GifRecorder::exportTo(const QString& path, QString* error) {
  RecordingExportOptions opts;
  opts.audioPath = m_audioPath;
  return exportTo(path, opts, error);
}

bool GifRecorder::exportTo(const QString&                path,
                           const RecordingExportOptions& options,
                           QString*                      error) {
  if (m_recording || m_finishing || !m_deferExport
      || m_adoptedIntermediate.isEmpty()) {
    if (error) { *error = i18n::tr("No completed recordings pending export"); }
    return false;
  }
  const QString intermediate = intermediatePath();
  if (intermediate.isEmpty() || !QFile::exists(intermediate)) {
    if (error) {
      *error = i18n::tr("Intermediate file not found: %1").arg(intermediate);
    }
    return false;
  }
  RecordingExportOptions resolved = options;
  if (resolved.audioPath.isEmpty() && !m_audioPath.isEmpty()) {
    resolved.audioPath = m_audioPath;
  }
  if (!GifEncoder::transcode(intermediate, path, m_fps, resolved, error)) {
    return false;
  }
  // Remove the intermediate after a successful export to avoid lingering large
  // temp files.
  clearPendingFiles();
  SS_INFO() << "[record] Exported" << path;
  return true;
}

bool GifRecorder::exportAsync(const QString&                      path,
                              std::function<void(const QString&)> done) {
  RecordingExportOptions opts;
  opts.audioPath = m_audioPath;
  return exportAsync(path, opts, std::move(done));
}

bool GifRecorder::exportAsync(const QString&                      path,
                              const RecordingExportOptions&       options,
                              std::function<void(const QString&)> done) {
  if (!hasPendingExport() || !done) { return false; }
  const auto             source   = intermediatePath();
  const auto             session  = m_sessionId;
  RecordingExportOptions resolved = options;
  if (resolved.audioPath.isEmpty() && !m_audioPath.isEmpty()) {
    resolved.audioPath = m_audioPath;
  }
  m_finishing = true;
  auto* task  = new QFutureWatcher<QString>(this);
  connect(task,
          &QFutureWatcher<QString>::finished,
          this,
          [this, task, session, done = std::move(done)] {
            task->deleteLater();
            if (session != m_sessionId) { return; }
            const auto error = task->result();
            if (error.isEmpty()) { clearPendingFiles(); }
            m_finishing = false;
            done(error);
          });
  // Only immutable values cross the thread boundary. The encoder and its
  // QProcess stay here.
  task->setFuture(QtConcurrent::run([source, path, fps = m_fps, resolved] {
    QString error;
    if (!GifEncoder::transcode(source, path, fps, resolved, &error)
        && error.isEmpty()) {
      error = i18n::tr(
          "Export failed; please check the output directory and encoder");
    }
    return error;
  }));
  return true;
}

bool GifRecorder::hasPendingExport() const {
  const QString path = intermediatePath();
  return m_deferExport && !m_recording && !m_finishing && !path.isEmpty()
         && QFile::exists(path);
}

void GifRecorder::stop() {
  if (!m_recording) { return; }
  m_timer.stop();
  if (m_paused) {
    m_pausedAccumMs += m_pauseClock.elapsed();
    m_paused = false;
  }
  m_recording       = false;
  m_catchUpPending  = false;
  m_finishing       = true;
  m_stats.elapsedMs = activeElapsedMs();
  m_stats.failed    = m_captureFailed + m_writerFailed.load();
  SS_INFO() << "[record] Capture stopped: requested=" << m_stats.requested
            << "captured=" << m_stats.captured << "dropped=" << m_stats.dropped
            << "failed=" << m_stats.failed << "elapsed=" << m_stats.elapsedMs
            << "ms";
  {
    std::lock_guard<std::mutex> lock(m_writerMutex);
    m_writerFinalElapsedMs = m_stats.elapsedMs;
    m_writerStop           = true;
  }
  m_writerCv.notify_all();
}

void GifRecorder::onWriterFinished(quint64        session,
                                   bool           ok,
                                   const QString& pathOrKept,
                                   const QString& error,
                                   int            writerFailed) {
  if (m_writerThread.joinable()) { m_writerThread.join(); }
  if (session != m_sessionId) { return; }

  m_stats.failed = m_captureFailed + writerFailed;
  m_intermediatePath.clear();
  m_finishing = false;

  if (m_deferExport) {
    if (!ok) {
      SS_WARN() << "[record] Failed to finalize intermediate file:" << error;
      emit finished(QString(), m_stats, error);
      return;
    }
    m_adoptedIntermediate = pathOrKept;
    const QString audio
        = GifEncoder::isManagedAudioFile(m_audioPath) ? m_audioPath : QString();
    GifEncoder::writeRecoverySidecar(m_adoptedIntermediate,
                                     m_fps,
                                     m_frameSize,
                                     audio);
    SS_INFO()
        << "[record] Intermediate file retained; awaiting user export format";
    emit finished(QString(), m_stats, QString());
    return;
  }

  clearPendingFiles();
  const Stats stats = m_stats;
  if (!ok) {
    SS_WARN() << "[record] Encoding failed:" << error;
    emit finished(QString(), stats, error);
    return;
  }
  emit finished(pathOrKept, stats, QString());
}

void GifRecorder::abort() {
  ++m_sessionId;
  m_timer.stop();
  m_recording      = false;
  m_paused         = false;
  m_inFlight       = false;
  m_catchUpPending = false;
  m_finishing      = false;
  m_frameProvider  = nullptr;
  stopWriterThread(true);
  clearPendingFiles();
}

}  // namespace pinpix
