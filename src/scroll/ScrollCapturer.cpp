#include "scroll/ScrollCapturer.h"

#include "backend/CaptureBackend.h"
#include "i18n/I18n.h"
#include "util/Clipboard.h"
#include "util/Log.h"

#include <QProcess>
#include <QStandardPaths>

namespace pinpix {

ScrollCapturer::ScrollCapturer(CaptureBackend* backend, QObject* parent)
    : QObject(parent), m_backend(backend) {
  connect(&m_timer, &QTimer::timeout, this, &ScrollCapturer::tick);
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

void ScrollCapturer::reset() {
  if (!m_running) { return; }
  ++m_generation;
  m_capturing = false;
  m_idle      = 0;
  m_rejected  = 0;
  m_frames    = 0;
  m_lastFrame = QImage();
  m_stitcher  = ScrollStitcher(m_config.stitcher);
  emit progress(0, 0);
  SS_INFO() << "[scroll] reset scrolling capture in place";
  tick();
}

void ScrollCapturer::injectAutoScroll() {
  if (!m_running || !m_autoScrollActive) { return; }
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
  ++m_generation;
  m_config    = config;
  m_stitcher  = ScrollStitcher(config.stitcher);
  m_running   = true;
  m_capturing = false;
  m_idle      = 0;
  m_rejected  = 0;
  m_frames    = 0;
  m_lastFrame = QImage();
  m_report.clear();
  m_elapsed.start();

  emit started(m_config.region, i18n::tr("Scroll page · R Reset · Esc Finish"));
  m_timer.start(qMax(80, m_config.intervalMs));
  if (m_config.autoScroll) { setAutoScrollEnabled(true); }
  SS_INFO() << "[scroll] started scrolling capture: region=" << m_config.region
            << " intervalMs=" << m_config.intervalMs;
  tick();  // Capture the first frame immediately instead of waiting an
           // interval.
}

void ScrollCapturer::stop() {
  if (m_running) { finish(true, i18n::tr("Ended by user")); }
}

void ScrollCapturer::tick() {
  if (!m_running || m_capturing) {
    return;  // Previous async capture is still in flight; skip this tick.
  }
  if (m_elapsed.elapsed() > m_config.maxDurationMs) {
    finish(true, i18n::tr("Max duration reached"));
    return;
  }
  m_capturing = true;
  const QPointer<ScrollCapturer> guard(this);
  const quint64                  generation = m_generation;
  m_backend->captureRect(m_config.region,
                         [guard, generation](const CaptureImage& image) {
                           // Ignore late callbacks from a previous capture
                           // generation.
                           if (!guard || guard->m_generation != generation) {
                             return;
                           }
                           guard->m_capturing = false;
                           guard->onCaptured(image);
                         });
}

void ScrollCapturer::onCaptured(const CaptureImage& image) {
  if (!m_running) { return; }
  if (!image.ok()) {
    finish(false, i18n::tr("Frame capture failed: %1").arg(image.error));
    return;
  }
  ++m_frames;
  int matchState = 0;  // 0=ok/absorbed, 1=idle, 2=rejected
  if (!m_stitcher.started()) {
    m_stitcher.start(image.image);
    m_lastFrame = image.image;
  } else {
    const ScrollStitcher::AbsorbResult result = m_stitcher.absorb(image.image);
    switch (result.verdict) {
      case ScrollStitcher::Verdict::Absorbed:
        m_idle     = 0;
        m_rejected = 0;
        matchState = 0;
        break;
      case ScrollStitcher::Verdict::NoMovement:
      case ScrollStitcher::Verdict::ScrolledBack:
        ++m_idle;
        m_rejected = 0;
        matchState = 1;
        break;
      case ScrollStitcher::Verdict::Rejected:
        ++m_rejected;
        matchState = 2;
        break;
      case ScrollStitcher::Verdict::TooTall:
        finish(true, i18n::tr("Max height reached"));
        return;
    }
  }

  const int    height  = m_stitcher.height();
  const QImage preview = m_stitcher.previewThumbnail(140, 260);
  const QPointer<ScrollCapturer> guard(this);
  const quint64                  generation = m_generation;
  emit                           previewUpdated(preview, matchState);
  emit                           progress(height, m_frames);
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

void ScrollCapturer::finish(bool ok, const QString& note) {
  if (!m_running) { return; }
  ++m_generation;
  m_running          = false;
  m_capturing        = false;
  m_autoScrollActive = false;
  m_autoScrollTimer.stop();
  m_timer.stop();
  emit stopped();

  const QImage result = m_stitcher.image();
  m_report            = i18n::tr("%1; took %2 ms; %3")
                            .arg(m_stitcher.report())
                            .arg(m_elapsed.elapsed())
                            .arg(note);
  if (!ok || m_stitcher.outputSize().isEmpty() || m_stitcher.frameCount() < 1) {
    SS_WARN() << "[scroll] finished (failed):" << m_report;
    emit failed(m_report);
    return;
  }
  SS_INFO() << "[scroll] finished:" << m_report;
  emit finished(result, m_report);
}

}  // namespace pinpix
