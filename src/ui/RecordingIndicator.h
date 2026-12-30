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
#include <QTimer>
#include <QVector>
#include <QWidget>

#include <optional>

class QToolButton;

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

  /// Visible pieces of the selection outline on one output, in global DIPs.
  /// Inside pieces require verified capture exclusion before the first frame.
  static QVector<QRect> computeScrollBorderRects(const QRect& region,
                                                 const QRect& screen,
                                                 bool         allowInside);

  void showFor(const QRectF& region, int fps, const QString& outputPath);
  void updateStats(int captured, int dropped, qint64 elapsedMs);
  void hideIndicator();

  /// Scroll capture (Phase D) reuses this indicator with a scroll title,
  /// stitched-height subtitle, and a Done button. Only verified Windows
  /// capture exclusion permits placing it inside a full-screen selection.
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
  void scrollControlsUnavailable();

protected:
  void closeEvent(QCloseEvent* event) override;
  void paintEvent(QPaintEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;
  void focusOutEvent(QFocusEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;
  void changeEvent(QEvent* event) override;

private:
  QRect   stopButtonRect() const;
  QRect   secondaryButtonRect() const;
  QRect   previewButtonRect() const;
  QString statusText() const;
  void    confirmReset();
  void    moveScrollBar(const QPoint& desired);
  void    toggleScrollPreview();
  void    placeScrollPreview();
  void    resetScrollProgress();
  void    showScrollBorder();
  void    clearScrollSurfaces();
  void    adjustWidthForText();
  void    ensureLayerShell();
  void    applyPosition(const QPoint& globalTopLeft);
  void    rebuildCache();
  void    invalidateCache();
  bool    reposition(const QRectF& region);

  QRectF                m_region;
  QString               m_outputPath;
  int                   m_fps              = 15;
  int                   m_captured         = 0;
  int                   m_dropped          = 0;
  qint64                m_elapsedMs        = 0;
  bool                  m_dotOn            = false;
  bool                  m_scrollMode       = false;
  int                   m_scrollHeight     = 0;
  int                   m_scrollMatchState = 0;
  bool                  m_paused           = false;
  bool                  m_captureCountdown = false;
  int                   m_countdownSeconds = 0;
  QString               m_scrollHint;
  QTimer                m_resetConfirmation;
  QTimer                m_matchRestored;
  std::optional<QPoint> m_dragOffset;
  bool                  m_previewHidden = false;
  QPointer<QToolButton> m_previewPopup;
  QVector<QWidget*>     m_scrollBorder;
#ifdef Q_OS_WIN
  bool m_indicatorExcluded = false;
#endif
  QImage        m_previewImage;
  bool          m_layerShellApplied        = false;
  bool          m_previewLayerShellApplied = false;
  QPoint        m_indicatorPos;
  QPixmap       m_cache;
  bool          m_cacheDirty = true;
  QElapsedTimer m_lastStatPaint;
  QTimer*       m_blink = nullptr;
};

}  // namespace pinpix
