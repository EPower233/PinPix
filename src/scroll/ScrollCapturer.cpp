#include "scroll/ScrollCapturer.h"

#include "backend/CaptureBackend.h"
#include "i18n/I18n.h"
#include "util/Clipboard.h"
#include "util/Log.h"

#include <QHash>
#include <QProcess>
#include <QStandardPaths>
#include <cmath>

namespace pinpix {

namespace {
constexpr int kActiveIntervalMs    = 67;
constexpr int kIdleIntervalMs      = 200;
constexpr int kIdleAfterMs         = 1000;
constexpr int kPreviewIntervalMs   = 130;
constexpr int kStaleRequestGraceMs = 750;
constexpr int kFrameTimeoutMs      = 2000;
constexpr int kMaxReusedRejections = 7;

// Hash every pixel of packed 32-bit captures. Sampling a few rows could miss
// motion in a small scrolling pane. Don't retain another full-size screenshot.
std::optional<size_t> frameFingerprint(const QImage& frame) {
  if (sizeof(size_t) < 8 || frame.depth() != 32
      || frame.bytesPerLine() != qint64(frame.width()) * 4) {
    return std::nullopt;
  }
  return qHashMulti(qHashBits(frame.constBits(), size_t(frame.sizeInBytes())),
                    frame.width(),
                    frame.height(),
                    int(frame.format()));
}
}  // namespace

ScrollCapturer::ScrollCapturer(CaptureBackend* backend, QObject* parent)
    : QObject(parent), m_backend(backend) {
  m_timer.setSingleShot(true);
  m_timer.setTimerType(Qt::PreciseTimer);
  // Keep the CLI deadline alive even while awaiting capture or a decision.
  m_deadline.setSingleShot(true);
  m_deadline.setTimerType(Qt::PreciseTimer);
  connect(&m_deadline, &QTimer::timeout, this, [this]() {
    finish(true, i18n::tr("Max duration reached"));
  });
  connect(&m_timer, &QTimer::timeout, this, [this]() {
    // Once a frame is in flight, the sampling timer guards that request
    // instead of scheduling another sample.
    if (m_requestGeneration == m_generation && m_stitcher.started()) {
      onFrameTimeout();
      return;
    }
    // captureRect has no cancellation handle. Retire an abandoned request
    // after a bounded grace period; its late callback cannot own a new frame.
    if (m_requestGeneration != m_generation) { m_requestGeneration = 0; }
    tick();
  });
  connect(&m_autoScrollTimer,
          &QTimer::timeout,
          this,
          &ScrollCapturer::injectAutoScroll);
}

QString ScrollCapturer::availableAutoScrollBackend() {
  // Prefer xdotool on X11 (no root/uinput needed); on Wayland prefer
  // ydotool/dotool, falling back to xdotool for XWayland windows.
  if (!Clipboard::isWaylandSession()) {
    if (!QStandardPaths::findExecutable(QStringLiteral("xdotool")).isEmpty()) {
      return QStringLiteral("xdotool");
    }
  }
  if (!QStandardPaths::findExecutable(QStringLiteral("ydotool")).isEmpty()) {
    return QStringLiteral("ydotool");
  }
  if (!QStandardPaths::findExecutable(QStringLiteral("dotool")).isEmpty()) {
    return QStringLiteral("dotool");
  }
  if (!QStandardPaths::findExecutable(QStringLiteral("xdotool")).isEmpty()) {
    return QStringLiteral("xdotool");
  }
  return {};
}

bool ScrollCapturer::setAutoScrollEnabled(bool enabled, QString* error) {
  if (!enabled) {
    m_autoScrollActive = false;
    m_autoScrollTimer.stop();
    return true;
  }
  const QString backend = availableAutoScrollBackend();
  if (backend.isEmpty()) {
    if (error) {
      *error = i18n::tr(
          "Auto-scroll requires ydotool, dotool, or xdotool; please scroll "
          "manually");
    }
    m_autoScrollActive = false;
    m_autoScrollTimer.stop();
    return false;
  }
  m_autoScrollActive = true;
  if (m_running) {
    m_autoScrollTimer.start(qMax(120, m_config.autoScrollIntervalMs));
  }
  return true;
}

void ScrollCapturer::setDirection(ScrollStitcher::Direction dir) {
  m_config.stitcher.direction = dir;
  if (m_running) { reset(); }
}

void ScrollCapturer::resetFrames() {
  m_timer.stop();
  ++m_generation;
  // Keep the previous request's generation until its callback or timeout.
  m_lastMotionMs = m_elapsed.elapsed();
  m_preview      = {};
  m_previewMs    = -1;
  m_previewDirty = false;
  m_idle         = 0;
  m_rejected     = 0;
  m_rejectedFingerprint.reset();
  m_reusedRejections = 0;
  m_samples          = 0;
  m_outputLength     = 0;
  m_partial          = false;
  m_timedOut         = false;
  m_stitcher         = ScrollStitcher(m_config.stitcher);
}

void ScrollCapturer::reset() {
  if (!m_running || m_confirming) { return; }
  resetFrames();
  const QPointer<ScrollCapturer> guard(this);
  const quint64                  generation = m_generation;
  emit                           progress(0, 0);
  if (!guard || guard->m_generation != generation) { return; }
  SS_INFO() << "[scroll] reset scrolling capture in place";
  tick();
}

void ScrollCapturer::injectAutoScroll() {
  if (!m_running || !m_autoScrollActive || hasMissingView()) { return; }
  const QString backend = availableAutoScrollBackend();
  const int     step    = qBound(1, m_config.autoScrollStep, 12);
  const bool    horiz
      = m_config.stitcher.direction == ScrollStitcher::Direction::Horizontal;
  if (backend == QLatin1String("ydotool")) {
    QProcess::startDetached(
        QStringLiteral("ydotool"),
        {QStringLiteral("mousemove"),
         QStringLiteral("--wheel"),
         QStringLiteral("-x"),
         horiz ? QString::number(step) : QStringLiteral("0"),
         QStringLiteral("-y"),
         horiz ? QStringLiteral("0") : QString::number(-step)});
  } else if (backend == QLatin1String("xdotool")) {
    const QString btn = horiz ? QStringLiteral("7") : QStringLiteral("5");
    QProcess::startDetached(QStringLiteral("xdotool"),
                            {QStringLiteral("click"),
                             QStringLiteral("--repeat"),
                             QString::number(step),
                             btn});
  } else if (backend == QLatin1String("dotool")) {
    auto* proc = new QProcess(this);
    connect(proc, &QProcess::finished, proc, &QObject::deleteLater);
    proc->start(QStringLiteral("dotool"));
    if (proc->waitForStarted(500)) {
      const QByteArray cmd
          = horiz ? QStringLiteral("hwheel %1\n").arg(step).toUtf8()
                  : QStringLiteral("wheel %1\n").arg(-step).toUtf8();
      proc->write(cmd);
      proc->closeWriteChannel();
    } else {
      proc->deleteLater();
    }
  }
}

void ScrollCapturer::start(const Config& config) {
  if (m_running) { return; }
  if (!m_backend) {
    emit failed(i18n::tr("No available capture backend"));
    return;
  }
  if (config.region.width() < 30 || config.region.height() < 30) {
    emit failed(i18n::tr("Region is too small (minimum 30x30): %1x%2")
                    .arg(config.region.width())
                    .arg(config.region.height()));
    return;
  }
  m_config  = config;
  m_running = true;
  m_report.clear();
  m_elapsed.start();
  resetFrames();

  const QPointer<ScrollCapturer> guard(this);
  const quint64                  generation = m_generation;
  emit started(m_config.region, i18n::tr("Focus bar · R Reset · Esc Finish"));
  if (!guard || guard->m_generation != generation) { return; }
  // Native window creation and first font lookup may block for over a
  // second. Start the capture budget when we can request the first frame.
  m_elapsed.restart();
  m_deadline.start(qMax(0, m_config.maxDurationMs));
  m_lastMotionMs = 0;
  if (m_config.autoScroll) { setAutoScrollEnabled(true); }
  SS_INFO() << "[scroll] started scrolling capture: region=" << m_config.region
            << " initialIntervalMs=" << targetIntervalMs(0);
  tick();  // Capture the first frame immediately instead of waiting an
           // interval.
}

void ScrollCapturer::stopWithoutControls() {
  if (!m_stitcher.started()) {
    finish(false,
           i18n::tr("No space for scroll controls. Select a smaller "
                    "area or specify --scroll-ms."));
    return;
  }
  stop();
}

void ScrollCapturer::stop() {
  if (!m_running || m_confirming) { return; }
  if (hasMissingView() && m_config.confirmPartialStop) {
    m_confirming = true;
    m_timer.stop();
    ++m_generation;  // Discard any request that could capture the dialog.
    emit partialStopRequested();
    return;
  }
  finish(true, i18n::tr("Ended by user"));
}

void ScrollCapturer::resolvePartialStop(bool keepPartial) {
  if (!m_running || !m_confirming) { return; }
  if (keepPartial) {
    finish(true, i18n::tr("Ended by user"));
    return;
  }
  // Allow the compositor to remove the prompt. Preserve the last rejection
  // and its trusted viewport until matching actually succeeds.
  QTimer::singleShot(kActiveIntervalMs,
                     this,
                     [this, generation = m_generation]() {
                       if (generation != m_generation || !m_confirming) {
                         return;
                       }
                       m_confirming = false;
                       tick();
                     });
}

void ScrollCapturer::tick() {
  if (!m_running || m_confirming) { return; }
  if (m_requestGeneration != 0) {
    if (m_requestGeneration != m_generation) {
      m_timer.start(kStaleRequestGraceMs);
    }
    return;
  }
  if (m_elapsed.elapsed() > m_config.maxDurationMs) {
    finish(true, i18n::tr("Max duration reached"));
    return;
  }
  // A duplicate delivery from a completed request must not claim a later one.
  m_requestGeneration = ++m_generation;
  // First capture can require a permissions dialog. Only guard subsequent
  // requests, when we have a trusted view to retain and show on timeout.
  if (m_stitcher.started()) { m_timer.start(kFrameTimeoutMs); }
  const QPointer<ScrollCapturer> guard(this);
  const quint64                  generation     = m_generation;
  const qint64                   frameStartedMs = m_elapsed.elapsed();
  m_backend->captureRect(
      m_config.region,
      [guard, generation, frameStartedMs](const CaptureImage& image) {
        if (!guard || guard->m_requestGeneration != generation) { return; }
        if (guard->m_generation == generation) {
          guard->m_timer.stop();  // Exclude matching and UI work from the wait.
          guard->onCaptured(image);
          if (!guard || guard->m_requestGeneration != generation) { return; }
        }
        guard->m_requestGeneration = 0;
        if (!guard->m_running || guard->m_confirming) { return; }
        if (guard->m_generation != generation) {
          // Reset or restart while capturing. Discard the old
          // result and defer the new first frame to avoid recursion.
          guard->m_timer.start(0);
          return;
        }
        guard->scheduleNext(frameStartedMs);
      });
}

void ScrollCapturer::onFrameTimeout() {
  // Keep the old request ID until it returns or its grace period expires.
  // A late callback can wake sampling but cannot clear the warning itself.
  ++m_generation;
  const bool wasMissing = hasMissingView();
  if (!m_timedOut) { m_timer.start(kStaleRequestGraceMs); }
  // If the retry also stalls, wait for its callback or a user action. The
  // backend has no cancellation API, so unbounded retries can leak requests.
  m_timedOut = true;
  m_idle     = 0;
  m_rejectedFingerprint.reset();
  m_reusedRejections = 0;
  SS_WARN() << "[scroll] frame request timed out; keeping last matched view";
  if (!wasMissing) {
    showTrustedViewport();
    const QImage preview = m_preview;
    emit         previewUpdated(preview, 2);
  }
}

void ScrollCapturer::showTrustedViewport() {
  m_preview   = m_stitcher.trustedViewport().scaled(140,
                                                    260,
                                                    Qt::KeepAspectRatio,
                                                    Qt::SmoothTransformation);
  m_previewMs = m_elapsed.elapsed();
  m_previewDirty = false;
}

int ScrollCapturer::targetIntervalMs(qint64 now) const {
  if (m_config.intervalMs > 0) { return qMax(80, m_config.intervalMs); }
  // Retry briefly after a missed match, then back off even on animated pages.
  const bool active
      = m_rejected > 0 ? m_rejected < 4 : now - m_lastMotionMs < kIdleAfterMs;
  return active ? kActiveIntervalMs : kIdleIntervalMs;
}

void ScrollCapturer::scheduleNext(qint64 frameStartedMs) {
  const qint64 now  = m_elapsed.elapsed();
  const qint64 cost = now - frameStartedMs;
  // Count capture, matching, and synchronous UI work towards the target.
  // Leave time for input even when this frame used up the entire interval.
  const qint64 rest = qBound(qint64(8), cost / 4, qint64(50));
  m_timer.start(int(qMax(rest, targetIntervalMs(now) - cost)));
}

ScrollStitcher::Verdict ScrollCapturer::matchFrame(const QImage& frame) {
  // A rejection leaves both the reference and the canvas unchanged. Reuse
  // only consecutive failures, periodically retrying even on a hash match.
  std::optional<size_t> fingerprint;
  if (m_rejectedFingerprint && m_reusedRejections < kMaxReusedRejections) {
    fingerprint = frameFingerprint(frame);
    if (fingerprint == m_rejectedFingerprint) {
      ++m_reusedRejections;
      m_stitcher.noteRepeatedRejection();
      return ScrollStitcher::Verdict::Rejected;
    }
  }
  m_reusedRejections = 0;
  m_rejectedFingerprint.reset();
  const auto result = m_stitcher.absorb(frame);
  if (result.verdict == ScrollStitcher::Verdict::Rejected
      && result.residual >= 0) {
    m_rejectedFingerprint = fingerprint ? fingerprint : frameFingerprint(frame);
  }
  return result.verdict;
}

void ScrollCapturer::onCaptured(const CaptureImage& image) {
  if (!m_running) { return; }
  if (!image.ok()) {
    finish(false, i18n::tr("Frame capture failed: %1").arg(image.error));
    return;
  }
  ++m_samples;
  const bool wasRejected = hasMissingView();
  m_timedOut             = false;
  int       matchState   = 0;  // 0=ok/absorbed, 1=idle, 2=rejected
  const int oldHeight    = m_stitcher.height();
  const int oldOffset    = m_stitcher.viewportOffset();
  if (!m_stitcher.started()) {
    // Scale the default logical search distance once, on the actual scroll
    // axis. Keep 35% overlap where possible without reducing the old range.
    auto cfg = m_config.stitcher;
    if (cfg.maxDy == ScrollStitcher::Config{}.maxDy
        && std::isfinite(image.scale) && image.scale > 1.0) {
      const int extent = cfg.direction == ScrollStitcher::Direction::Horizontal
                             ? image.image.width()
                             : image.image.height();
      const int scaled = qRound(cfg.maxDy * qMin(3.0, image.scale));
      cfg.maxDy        = qMax(cfg.maxDy, qMin(scaled, int(extent * 0.65)));
      m_stitcher.setConfig(cfg);
    }
    m_stitcher.start(image.image);
    m_lastMotionMs = m_elapsed.elapsed();
  } else {
    switch (matchFrame(image.image)) {
      case ScrollStitcher::Verdict::Absorbed:
        m_lastMotionMs = m_elapsed.elapsed();
        m_idle         = 0;
        m_rejected     = 0;
        matchState     = 0;
        break;
      case ScrollStitcher::Verdict::NoMovement:
      case ScrollStitcher::Verdict::ScrolledBack:
        // Returning to the last trusted viewport after a failed jump can
        // also mean the user is scrolling back. Resume the active cadence.
        if (wasRejected || oldOffset != m_stitcher.viewportOffset()) {
          m_lastMotionMs = m_elapsed.elapsed();
        }
        if (oldOffset != m_stitcher.viewportOffset()) {
          m_idle = 0;
        } else {
          ++m_idle;
        }
        m_rejected = 0;
        matchState = 1;
        break;
      case ScrollStitcher::Verdict::Rejected:
        m_idle = 0;
        ++m_rejected;
        matchState = 2;
        break;
      case ScrollStitcher::Verdict::TooTall:
        finish(true, i18n::tr("Max height reached"), true);
        return;
    }
  }

  const int    height = m_stitcher.height();
  const qint64 now    = m_elapsed.elapsed();
  if (height != oldHeight || matchState == 0) {
    // outputSize() can sort column statistics. Idle and rejected samples
    // cannot change the export dimensions.
    const QSize output     = m_stitcher.outputSize();
    const bool  horizontal = m_stitcher.config().direction
                             == ScrollStitcher::Direction::Horizontal;
    m_outputLength         = horizontal ? output.width() : output.height();
    m_previewDirty         = true;
  }
  if (oldOffset != m_stitcher.viewportOffset()) { m_previewDirty = true; }
  const bool previewDue
      = m_previewMs < 0 || now - m_previewMs >= kPreviewIntervalMs;
  if (m_rejected > 0 && !wasRejected) {
    // On long captures the last good viewport can be only a few pixels in
    // the overview. Show it separately, once per uninterrupted mismatch.
    showTrustedViewport();
  } else if (m_rejected == 0
             && (wasRejected || (m_previewDirty && previewDue))) {
    m_preview      = m_stitcher.previewThumbnail(140, 260);
    m_previewMs    = now;
    m_previewDirty = false;
  }
  const QImage                   preview = m_preview;
  const QPointer<ScrollCapturer> guard(this);
  const quint64                  generation = m_generation;
  emit                           previewUpdated(preview, matchState);
  if (!guard || guard->m_generation != generation) { return; }
  emit progress(m_outputLength, m_stitcher.frameCount());
  // Synchronous slots may have stopped, restarted, or destroyed this capturer.
  if (!guard || guard->m_generation != generation) { return; }

  // Both idleFramesToStop and rejectedFramesToStop default to 0 (user stops
  // manually).
  if (m_config.idleFramesToStop > 0 && m_idle >= m_config.idleFramesToStop) {
    finish(
        true,
        i18n::tr("%1 consecutive frames without scrolling (auto-stop enabled)")
            .arg(m_idle));
    return;
  }
  if (m_config.rejectedFramesToStop > 0
      && m_rejected >= m_config.rejectedFramesToStop) {
    finish(true,
           i18n::tr("%1 consecutive frames failed to align (auto-stop enabled)")
               .arg(m_rejected));
    return;
  }
}

void ScrollCapturer::finish(bool ok, const QString& note, bool truncated) {
  if (!m_running) { return; }
  ++m_generation;
  m_running          = false;
  m_confirming       = false;
  m_partial          = ok && (truncated || hasMissingView());
  m_autoScrollActive = false;
  m_deadline.stop();
  m_autoScrollTimer.stop();
  m_timer.stop();
  const QPointer<ScrollCapturer> guard(this);
  const quint64                  generation = m_generation;
  emit                           stopped();
  if (!guard || guard->m_generation != generation) { return; }

  const QImage result = ok ? m_stitcher.image() : QImage();
  m_report            = i18n::tr("%1; took %2 ms; %3")
                            .arg(m_stitcher.report())
                            .arg(m_elapsed.elapsed())
                            .arg(note);
  m_report += QStringLiteral(" Samples=%1 Partial=%2")
                  .arg(m_samples)
                  .arg(m_partial ? 1 : 0);
  if (!ok || m_stitcher.outputSize().isEmpty() || m_stitcher.frameCount() < 1) {
    SS_WARN() << "[scroll] finished (failed):" << m_report;
    emit failed(m_report);
  } else {
    SS_INFO() << "[scroll] finished:" << m_report;
    emit finished(result, m_report);
  }
  // Synchronous consumers have finished streaming the strips to disk or
  // to the clipboard. History keeps the result, not a second set of strips.
  if (guard && guard->m_generation == generation) {
    guard->m_preview  = {};
    guard->m_stitcher = ScrollStitcher(guard->m_config.stitcher);
  }
}

}  // namespace pinpix
