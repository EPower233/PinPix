// Recording indicator bar docked outside the capture region's top-left corner
// (REC + timer + frames + stop button)
//
// Placed **outside** the region (above, or below if no room) so even on
// backends without self-exclusion (X11) it is never recorded into the GIF. Uses
// layer-shell to stay visible and clickable above fullscreen apps.
#pragma once

#include <QElapsedTimer>
#include <QImage>
#include <QPixmap>
#include <QPointer>
#include <QRect>
#include <QRectF>
#include <QString>
#include <QWidget>

#include <optional>

namespace pinpix {

class RecordingIndicator : public QWidget {
  Q_OBJECT

public:
  explicit RecordingIndicator(QWidget* parent = nullptr);
  ~RecordingIndicator() override;

  /// Compute a safe dock rect for the recording/scroll indicator strictly
  /// outside region (same screen top/bottom/left/right first, then other
  /// monitors' available geometry); returns std::nullopt if no non-overlapping
  /// space exists (e.g., single-screen fullscreen), in which case callers must
  /// hide the indicator to keep controls out of the recording.
  static std::optional<QPoint> computeIndicatorPosition(
      const QRect&          region,
      const QSize&          barSize,
      const QVector<QRect>& screenAvailableRects,
      int                   gap = 6);

  /// Compute a safe dock rect for the scroll-capture preview strictly outside
  /// region and indicatorRect; returns std::nullopt if no non-overlapping space
  /// fits (callers must hide the preview so it is not captured).
  static std::optional<QPoint> computePreviewPosition(
      const QRect& region,
      const QRect& indicatorRect,
      const QSize& popupSize,
      const QRect& availableBounds,
      int          gap = 8);

  void showFor(const QRectF& region, int fps, const QString& outputPath);
  void updateStats(int captured, int dropped, qint64 elapsedMs);
  void hideIndicator();

  /// Scroll capture (Phase D) reuses this indicator with a scroll title,
  /// stitched-height subtitle, and a Done button. Placed **outside** the region
  /// with self-exclusion so it never enters captured frames.
  void showForScroll(const QRectF& region, const QString& hint);
  void updateScrollStats(int heightPx, int frames);
  void updateScrollPreview(const QImage& thumbnail, int matchState);
  void setScrollStatusText(const QString& hint);
  void setPaused(bool paused);
  void showCountdown(const QRectF& region, int secondsRemaining);
  void showCaptureCountdown(int secondsRemaining);

signals:
  void stopRequested();
  void pauseToggleRequested();
  void resetRequested();
  void autoScrollToggled();

protected:
  void paintEvent(QPaintEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;
  void changeEvent(QEvent* event) override;

private:
  QRect   stopButtonRect() const;
  QRect   secondaryButtonRect() const;
  QString statusText() const;
  void    adjustWidthForText();
  void    ensureLayerShell();
  void    applyPosition(const QPoint& globalTopLeft);
  void    rebuildCache();
  void    invalidateCache();
  bool    reposition(const QRectF& region);

  QRectF            m_region;
  QString           m_outputPath;
  int               m_fps              = 15;
  int               m_captured         = 0;
  int               m_dropped          = 0;
  qint64            m_elapsedMs        = 0;
  bool              m_dotOn            = false;
  bool              m_scrollMode       = false;
  int               m_scrollHeight     = 0;
  int               m_scrollFrames     = 0;
  int               m_scrollMatchState = 0;
  bool              m_paused           = false;
  bool              m_captureCountdown = false;
  int               m_countdownSeconds = 0;
  QString           m_scrollHint;
  QPointer<QWidget> m_previewPopup;
  QImage            m_previewImage;
  bool              m_layerShellApplied        = false;
  bool              m_previewLayerShellApplied = false;
  QPoint            m_indicatorPos;
  QPixmap           m_cache;
  bool              m_cacheDirty = true;
  QElapsedTimer     m_lastStatPaint;
  QTimer*           m_blink = nullptr;
};

}  // namespace pinpix
