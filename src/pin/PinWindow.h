// Floating pin window. Copy and save preserve rotation and flip while ignoring
// pan, zoom, and opacity.
//
// Shares the same layer-shell lessons as Toast (from 4 iterations of
// ISSUE-001):
//  - **Cover the entire output with the surface** and never move the surface
//  itself; only update image offset within it —
//    moving a layer-shell surface forces KWin to relayout the layer, causing
//    hundreds of relayouts/sec on a 240Hz mouse -> stutter.
//  - Restrict input region via **QWindow::setMask** (Qt Wayland maps this to
//  wl_surface.set_input_region)
//    to (pin union context menu): clicks outside the pin **pass through to the
//    desktop** without blocking normal work.
//  - Any layer-shell surface must configure shell **before show()** (see
//  docs/known-issues.md ISSUE-007),
//    otherwise Qt logs "Cannot set shell integration while there's already a
//    shell surface created", and both layerShell=1 and non-null get() are false
//    positives.
//  - Dragging submits damage only for old and new rects, covering border, hint,
//  toolbar, and menu.
//    QPainter still clears the full region passed by Qt with
//    CompositionMode_Source to prevent ghosting across buffer swaps.
#pragma once

#include <QImage>
#include <QPoint>
#include <QPointer>
#include <QRect>
#include <QRegion>
#include <QTimer>
#include <QWidget>

#include <functional>
#include "pin/PinState.h"

namespace pinpix {

class PinText;
class AnnotationCanvas;
class PinTools;
class AnimatedPin;
class LiveWindowFeed;
class PinCard;

class PinWindow : public QWidget {
  Q_OBJECT

public:
  /// Context menu item (custom-drawn instead of QMenu: popup stacking on
  /// layer-shell overlay is uncontrollable)
  enum class MenuItem {
    None,
    Copy,
    Save,
    Close,
    ToggleLock,
    ActualSize,
    Fit,
    ZoomIn,
    ZoomOut,
    MoreOpaque,
    LessOpaque,
    Edit,
    Ocr,
    Qr,
    ToggleText,
    TransformMenu,
    Back,
    RotateLeft,
    RotateRight,
    FlipHorizontal,
    FlipVertical,
    ResetOrientation,
    FullEditor,
    Thumbnail,
    Through,
    ToggleBorder,
    ToggleAnnotations,
    SourceMenu,
    CopySource,
    SaveSource,
    CopyEffect,
    SaveEffect,
    Duplicate,
    ViewMenu,
    ToggleTopmost,
    FilterMenu,
    FilterGrayscale,
    FilterInvert,
    FilterBrighter,
    FilterDarker,
    FilterHigherContrast,
    FilterLowerContrast,
    FilterReset,
    GroupMenu,
    HideThis,
    HideOthers,
    HideSelected,
    MoveToGroup,
    OpenPinFile,
    OpenPinFolder,
    Pause,
    Freeze,
    PreviousFrame,
    NextFrame,
    CopyFrame,
    SaveAnimation,
    ToggleFormat,
    SelectCardText
  };

  PinWindow(const QImage& image,
            const QPoint& globalTopLeft,
            QWidget*      parent = nullptr);

  PinWindow(const LayeredImage& image,
            const QPoint&       globalTopLeft,
            QWidget*            parent = nullptr);
  LayeredImage layeredImage() const { return m_content; }
  void         setLayeredImage(const LayeredImage& content);
  PinState     snapshot() const;
  void         restoreState(const PinState& state);
  void setPreferences(const PinPreferences& preferences, bool initial = false);
  /// Overrides auto-detected display scale (e.g. exact fractional scale from
  /// compositor IPC when Qt Wayland reports an integer ceil scale).
  void setDisplayScaleOverride(double scale);
  using OutputScaleResolver = std::function<double(const QScreen*)>;
  /// Optional backend scale resolver invoked on output migration so fractional
  /// Wayland scales (e.g. 100% -> 150%) take effect immediately.
  void           setOutputScaleResolver(OutputScaleResolver resolver);
  bool           isEditing() const { return m_canvas != nullptr; }
  bool           isClickThrough() const { return m_through; }
  bool           annotationsVisible() const { return m_showAnnotations; }
  void           setClickThrough(bool enabled);
  bool           isTopmost() const { return m_topmost; }
  void           setTopmost(bool topmost);
  bool           isSelected() const { return m_selected; }
  void           setSelected(bool selected);
  QString        groupName() const { return m_group; }
  void           setGroupName(const QString& group);
  PinImageFilter imageFilter() const { return m_filter; }
  void           setImageFilter(const PinImageFilter& filter);
  QImage         renderEffectImage() const;
  QRect          textActionBarRect() const;
  QString        activeFeedbackMessage() const;
  QRect          feedbackBadgeRect(QString* elidedMessage = nullptr) const;
  QRect          thumbnail() const { return m_thumbnail; }
  QRect          recoveryRect() const;  // local to the output surface
  void           setPayload(std::shared_ptr<const PinPayload> payload);
  void           attachFeed(LiveWindowFeed* feed);
  bool           isAnimated() const { return m_player != nullptr; }
  bool           isLive() const { return m_feed != nullptr; }
  bool           hasCard() const { return m_card != nullptr; }
  bool specialContent() const { return isAnimated() || isLive() || hasCard(); }
  void beginEditing();
  void finishEditing(bool accept);

  /// Show window (automatically applies layer-shell role). Anchor is provided
  /// by constructor.
  void showPin();
  void closePin();
  /// Marks this pin as closing due to application shutdown so closeEvent()
  /// never interprets QApplication::quit()'s closeAllWindows() as output loss.
  void        markClosingForQuit() { m_closingByUser = true; }
  static void setApplicationExiting(bool exiting);

  QImage image() const { return m_image; }
  double zoom() const { return m_zoom; }
  double pinOpacity() const { return m_opacity; }
  bool   isLocked() const { return m_locked; }
  bool   textMode() const { return m_textMode; }
  /// Pin bounding rect on screen (global coordinates)
  QRect    pinRect() const;
  bool     layerShellApplied() const { return m_layerShellApplied; }
  bool     menuOpen() const { return m_menuOpen; }
  MenuItem menuItemAt(const QPoint& localPos) const;
  QString  diagnostics() const;

  /// Diagnostics/acceptance: directly override host surface (not for normal
  /// use)
  void setSurfaceForTest(const QRect& surface);

  static constexpr double kMinZoom    = 0.2;
  static constexpr double kMaxZoom    = 5.0;
  static constexpr double kMinOpacity = 0.1;

signals:
  void copyRequested(const QImage& image);
  void saveRequested(const QImage& image);
  void editRequested(const QImage& image);
  void qrRequested(const QImage& image);
  void ocrRequested(const QImage& image);
  void translateRequested(const QString& text);
  void saveAnimationRequested(const QByteArray& bytes, const QString& format);
  void duplicateRequested();
  void selectionToggled(bool selected);
  void hideOthersRequested();
  void hideSelectedRequested();
  void moveToGroupRequested();
  void closed();

protected:
  bool eventFilter(QObject* object, QEvent* event) override;
  void changeEvent(QEvent* event) override;
  void showEvent(QShowEvent* event) override;
  void hideEvent(QHideEvent* event) override;
  void closeEvent(QCloseEvent* event) override;
  void paintEvent(QPaintEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseDoubleClickEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;
  void wheelEvent(QWheelEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;

private:
  QSize pinSize() const;  ///< Scaled pin size (logical pixels)
  QRect pinRectLocal() const;
  QRect menuRectLocal() const;
  QVector<QPair<MenuItem, QRect>> menuItems() const;
  double                          fitZoom() const;
  void                            placeInitially();
  void    setZoomAnchored(double zoom, const QPoint& anchorLocal);
  void    changeOpacity(double steps);
  void    showFeedback(const QString& text);
  void    setMenuOpen(bool open, MenuItem page = MenuItem::None);
  void    paintMenu(QPainter& painter) const;
  void    updateEditingGeometry();
  void    updateMediaGeometry();
  void    updatePlayback();
  void    togglePlayback();
  void    freezeFrame();
  void    presentFrame(const QImage& image, double scale);
  void    copyAnimation();
  void    attachCard();
  void    updateCard();
  bool    mediaKey(QKeyEvent* event);
  bool    paused() const;
  QString mediaMessage() const;
  void    scrollView(const QPoint&         pos,
                     double                steps,
                     Qt::KeyboardModifiers modifiers);
  bool    editingKey(QKeyEvent* event);
  void    openFullEditor();
  QRect   sourceRect() const;
  void    setThumbnail(const QRect& pixels);
  void    toggleThumbnail();
  void    moveThumbnail(const QPoint& position);
  void    applyCrop(const QPoint& position);
  void    cancelPointerAction();
  void    invalidateView();
  QRegion viewDamage() const;
  double  zoomStep() const { return 1.0 + m_preferences.zoomStep / 100.0; }
  void    transformImage(MenuItem item);
  void    refreshCursor();
  void    resetTextLayer();
  void    toggleTextMode();
  QPointF imagePoint(const QPointF& pos) const;
  void    copySelectedText();
  int     textActionAt(const QPoint& localPos) const;
  void    triggerTextAction(int actionIndex);
  const QImage& displayImage() const;
  void          rebuildFilteredCache();
  void          clampOffset();
  void          clampOffsetForDrag();
  void          syncAutoPixelRatio();
  void          attachWindowHandleFilter();
  QScreen*      findFallbackScreen() const;
  void          migrateToScreen(QScreen*      targetScreen,
                                const QPoint& targetGlobalTopLeft,
                                bool          forceShow = false);
  void          finishCrossMonitorDrag(const QPoint& localPointerPos);
  void          updateInputMask();
  void          ensureLayerShell();
  QRect         surfaceGeometry() const;
  void          activate(MenuItem item);

  LayeredImage                      m_content;
  PinPreferences                    m_preferences;
  std::shared_ptr<const PinPayload> m_payload;
  PinCard*                          m_card       = nullptr;
  AnimatedPin*                      m_player     = nullptr;
  LiveWindowFeed*                   m_feed       = nullptr;
  bool                              m_livePaused = false;
  AnnotationCanvas*                 m_canvas     = nullptr;
  PinTools*                         m_tools      = nullptr;
  QRect                             m_thumbnail;
  QRect                             m_editThumbnail;
  QRect                             m_savedThumb;
  QPoint                            m_editOffset;
  QRegion                           m_lastDamage;
  bool                              m_through     = false;
  bool                              m_topmost     = true;
  bool                              m_selected    = false;
  QString                           m_group       = QStringLiteral("Default");
  qint64                            m_createdAtMs = 0;
  PinImageFilter                    m_filter;
  QImage                            m_filteredImage;
  bool                              m_border          = true;
  bool                              m_showAnnotations = true;
  QImage                            m_unmarked;
  bool                              m_cropping        = false;
  bool                              m_panning         = false;
  bool                              m_recoveryPressed = false;
  QPoint                            m_cropStart, m_cropEnd;
  QRect                             m_panStart;
  QImage                            m_image;
  bool                              m_closed        = false;
  bool                              m_closingByUser = false;
  bool                              m_migrating     = false;
  QPointer<QScreen>                 m_hostScreen;
  QString                           m_hostScreenName;
  OutputScaleResolver               m_outputScaleResolver;
  QRect    m_surface;  ///< Fixed host surface for pin (= output geometry)
  bool     m_customSurfaceForTest = false;
  bool     m_autoPixelRatio       = false;
  double   m_displayScaleOverride = 0.0;
  double   m_pixelRatio           = 1.0;
  double   m_zoom                 = 1.0;
  double   m_opacity              = 1.0;
  bool     m_locked               = false;
  QTimer   m_feedbackTimer;
  QString  m_feedback;
  PinText* m_text        = nullptr;
  bool     m_textMode    = false;
  bool     m_recognizing = false;
  bool     m_selecting   = false;
  QString  m_textError;
  QPoint   m_offset{0, 0};  ///< Pin top-left corner (surface-local coordinates)
  bool     m_layerShellApplied = false;

  bool   m_dragging = false;
  QPoint m_dragOrigin;
  QPoint m_dragStartPos;

  bool     m_menuOpen = false;
  MenuItem m_menuPage = MenuItem::None;
  QSize    m_menuSize;
  QPoint   m_menuAnchor;  ///< Menu anchor (surface-local coordinates)
  MenuItem m_hoverItem   = MenuItem::None;
  MenuItem m_pressedItem = MenuItem::None;
};

}  // namespace pinpix
