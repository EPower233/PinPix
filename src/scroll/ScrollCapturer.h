// Frame-capture loop for scrolling screenshots.
//
// By default this does not inject scroll events: the user scrolls manually
// (wheel, touchpad, or scrollbar) while frames are periodically captured and
// fed to ScrollStitcher.
//
// Stop conditions (user-controlled by default):
//   - User clicks Finish on the indicator or presses Esc (primary)
//   - Maximum stitched height reached
//   - Safety timeout (default 30 min to bound memory)
//   - Frame capture failure
// Idle frames do not stop capture by default so capture never terminates before
// the user starts scrolling.
#pragma once

#include "core/Types.h"
#include "scroll/ScrollStitcher.h"

#include <QElapsedTimer>
#include <QObject>
#include <QPointer>
#include <QRectF>
#include <QString>
#include <QTimer>
#include <optional>

namespace pinpix {

class CaptureBackend;

class ScrollCapturer : public QObject {
  Q_OBJECT

public:
  struct Config {
    QRectF region;  ///< Capture region in logical coordinates.
    /// 0 selects adaptive capture (~15 fps active, ~5 fps idle). Positive
    /// values select a fixed target interval with the legacy 80 ms minimum.
    int intervalMs = 0;
    /// NOTE: 0 disables idle auto-stop so capture waits for the user to finish
    /// (auto-stopping after a few unchanged frames terminates before the user
    /// begins scrolling).
    int idleFramesToStop = 0;
    /// 0 disables auto-stop on alignment failures (animated frames are
    /// skipped).
    int rejectedFramesToStop = 0;
    /// Safety duration cap (default 30 min) to bound memory usage.
    int maxDurationMs = 30 * 60 * 1000;
    /// On a user stop with a missing view, pause until the host responds.
    /// Automatic limits and unattended captures never wait for a prompt.
    bool confirmPartialStop = false;
    /// Auto-scroll input injection (requires ydotool, dotool, or xdotool).
    bool                   autoScroll           = false;
    int                    autoScrollIntervalMs = 380;
    int                    autoScrollStep       = 3;
    ScrollStitcher::Config stitcher;
  };

  explicit ScrollCapturer(CaptureBackend* backend, QObject* parent = nullptr);

  void start(const Config& config);
  /// Clears stitched frames and restarts scrolling capture in place.
  void reset();
  /// Toggles auto-scroll; returns false with an error if no input-injection
  /// backend is available.
  bool           setAutoScrollEnabled(bool enabled, QString* error = nullptr);
  bool           autoScrollEnabled() const { return m_autoScrollActive; }
  static QString availableAutoScrollBackend();
  /// Sets stitch direction (resets immediately if currently running).
  void setDirection(ScrollStitcher::Direction dir);
  /// Requests an interactive stop. Repeated requests cannot confirm a loss.
  void stop();
  /// Untimed one-shot capture cannot run without a reachable stop control.
  void stopWithoutControls();
  void resolvePartialStop(bool keepPartial);
  /// True during finished() and until the next start for incomplete results.
  bool isPartial() const { return m_partial; }
  bool isRunning() const { return m_running; }
  /// Live strips are retained through synchronous finished() delivery.
  /// Use report() for diagnostics after the capture has been released.
  const ScrollStitcher& stitcher() const { return m_stitcher; }
  /// Summary report for diagnostics and testing.
  QString report() const { return m_report; }

signals:
  void started(const QRectF& region, const QString& hint);
  /// Output length after cropping, and frames that contributed new content.
  void progress(int lengthPx, int stitchedFrames);
  void partialStopRequested();
  void previewUpdated(const QImage& thumbnail, int matchState);
  void statusTextChanged(const QString& text);
  void stopped();
  void finished(const QImage& image, const QString& report);
  void failed(const QString& error);

private:
  friend class TestApplication;
  friend class TestScrollTiming;
  void resetFrames();
  void tick();
  void onFrameTimeout();
  void showTrustedViewport();
  bool hasMissingView() const { return m_timedOut || m_rejected > 0; }
  int  targetIntervalMs(qint64 now) const;
  void scheduleNext(qint64 frameStartedMs);
  void injectAutoScroll();
  ScrollStitcher::Verdict matchFrame(const QImage& frame);
  void                    onCaptured(const CaptureImage& image);
  void finish(bool ok, const QString& note, bool truncated = false);

  CaptureBackend*       m_backend = nullptr;
  Config                m_config;
  ScrollStitcher        m_stitcher;
  QTimer                m_timer;
  QTimer                m_deadline;
  QTimer                m_autoScrollTimer;
  bool                  m_autoScrollActive = false;
  QElapsedTimer         m_elapsed;
  qint64                m_lastMotionMs = 0;
  QImage                m_preview;
  qint64                m_previewMs         = -1;
  bool                  m_previewDirty      = false;
  quint64               m_generation        = 0;
  bool                  m_running           = false;
  bool                  m_confirming        = false;
  bool                  m_partial           = false;
  bool                  m_timedOut          = false;
  quint64               m_requestGeneration = 0;
  int                   m_idle              = 0;
  int                   m_rejected          = 0;
  std::optional<size_t> m_rejectedFingerprint;
  int                   m_reusedRejections = 0;
  int                   m_samples          = 0;
  int                   m_outputLength     = 0;
  QString               m_report;
};

}  // namespace pinpix
