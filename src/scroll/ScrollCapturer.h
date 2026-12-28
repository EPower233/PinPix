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

namespace pinpix {

class CaptureBackend;

class ScrollCapturer : public QObject {
  Q_OBJECT

public:
  struct Config {
    QRectF region;            ///< Capture region in logical coordinates.
    int    intervalMs = 250;  ///< Frame capture interval in milliseconds.
    /// NOTE: 0 disables idle auto-stop so capture waits for the user to finish
    /// (auto-stopping after a few unchanged frames terminates before the user
    /// begins scrolling).
    int idleFramesToStop = 0;
    /// 0 disables auto-stop on alignment failures (animated frames are
    /// skipped).
    int rejectedFramesToStop = 0;
    /// Safety duration cap (default 30 min) to bound memory usage.
    int maxDurationMs = 30 * 60 * 1000;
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
  /// Stops capture and delivers the stitched result collected so far.
  void                  stop();
  bool                  isRunning() const { return m_running; }
  const ScrollStitcher& stitcher() const { return m_stitcher; }
  /// Summary report for diagnostics and testing.
  QString report() const { return m_report; }

signals:
  void started(const QRectF& region, const QString& hint);
  void progress(int heightPx, int frames);
  void previewUpdated(const QImage& thumbnail, int matchState);
  void statusTextChanged(const QString& text);
  void stopped();
  void finished(const QImage& image, const QString& report);
  void failed(const QString& error);

private:
  friend class TestApplication;
  void tick();
  void injectAutoScroll();
  void onCaptured(const CaptureImage& image);
  void finish(bool ok, const QString& note);

  CaptureBackend* m_backend = nullptr;
  Config          m_config;
  ScrollStitcher  m_stitcher;
  QTimer          m_timer;
  QTimer          m_autoScrollTimer;
  bool            m_autoScrollActive = false;
  QElapsedTimer   m_elapsed;
  QImage          m_lastFrame;
  quint64         m_generation = 0;
  bool            m_running    = false;
  bool            m_capturing  = false;
  int             m_idle       = 0;
  int             m_rejected   = 0;
  int             m_frames     = 0;
  QString         m_report;
};

}  // namespace pinpix
