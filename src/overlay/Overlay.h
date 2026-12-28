// Fullscreen selection and in-place annotation overlay (layer-shell +
// QPainter).
//
// Two stages:
//   Selecting : Dimmed screen, window hover highlight, drag selection, size
//               tooltip. Left-click captures hovered window/element; drag
//               selects a rectangle; Esc/right-click cancels.
//   Annotating: Selection is fixed and the frozen desktop is rendered 1:1 in
//               place without opening a separate window, along with selection
//               handles, custom-painted toolbar (OverlayToolbar), pixel loupe
//               (OverlayLoupe), and undoable annotations.
//
// Coordinate convention:
//   * Annotations are stored in selection-image coordinates (origin = selection
//     top-left), matching the exported image space so preview and export share
//     renderAnnotations() without coordinate conversion.
//   * m_frozenSelection is the frozen screen cropped to the selection
//     (unannotated export source).
#pragma once

#include "core/Types.h"
#include "editor/LayeredImage.h"
#include "ocr/QrReader.h"
#include "overlay/OverlayLoupe.h"
#include "overlay/OverlayToolbar.h"
#include "overlay/SmartSelection.h"

#include <QPointF>
#include <QSizeF>
#include <QTimer>
#include <QWidget>

#include <functional>

class QEnterEvent;
class QScreen;

namespace pinpix {

class Overlay : public QWidget {
  Q_OBJECT

public:
  enum class Intent { Screenshot, Record };

  enum class ConfirmAction {
    Plain,
    Copy,
    Save,
    Pin,
    Scroll,
    Ocr,
    QuickSave,
    Record,
    Qr,
    CopyOcr,
    Editor,
    LivePin,
    Print
  };
  Q_ENUM(ConfirmAction)

  using ColorFormat  = OverlayLoupe::ColorFormat;
  using Panel        = OverlayToolbar::Panel;
  using ToolButton   = OverlayToolbar::ToolButton;
  using ActionButton = OverlayToolbar::ActionButton;
  using ExternalCaptureProvider
      = std::function<CaptureImage(const QRectF& logicalRect)>;

  explicit Overlay(QWidget* parent = nullptr);
  QVariant inputMethodQuery(Qt::InputMethodQuery query) const override;

  void   setIntent(Intent intent);
  Intent intent() const { return m_intent; }
  void   setWindows(const QVector<WindowInfo>& windows);
  void   setVirtualGeometry(const QRect& logicalGeometry);
  QRect  virtualGeometry() const { return m_virtualGeometry; }
  void   setTargetScreen(QScreen* screen);
  void   setExternalCaptureProvider(ExternalCaptureProvider provider);
  void   setPeerSelectionRect(const QRectF& logicalRect);
  void   setPassiveSibling(bool passive);
  void   setKeyboardGrabActive(bool active);
  QPoint samplePixel() const { return m_loupe.samplePixel(); }

  void setAnnotationEnabled(bool enabled) { m_annotationEnabled = enabled; }
  bool annotationEnabled() const { return m_annotationEnabled; }
  bool isAnnotating() const { return m_stage == Stage::Annotating; }

  /// Shows the overlay using layer-shell (Wayland) or bypass-WM fullscreen
  /// (X11).
  void startSelection(const CaptureImage& frozen = {}, bool grabKeys = true);
  void stopSelection();
  bool hasFrozenFrame() const { return !m_frozenPhysicalFrame.isNull(); }
  void beginAnnotating(const SelectionResult& selection);
  void beginAnnotating(const SelectionResult& selection,
                       const QImage&          frozenPhysical,
                       double                 frozenScale = 1.0);

  void updateFrozenFrameInPlace(const QImage& physical, double scale = 1.0);
  void blankSurfaceForHide();
  void blankSurfaceForRefresh();
  void restoreFromBlank();
  bool isBlanked() const { return m_blankMode != BlankMode::None; }
  void temporarilyHide();
  void restoreVisibility();

  void           setPresetSize(const QSize& size);
  QSize          presetSize() const { return m_presetSize; }
  void           setSelectionShape(SelectionShape shape);
  SelectionShape selectionShape() const { return m_selectionShape; }
  bool           curvedPolygon() const { return m_curvedPolygon; }
  void           setCurvedPolygon(bool curved);

  void setAspectRatioLocked(bool locked);
  bool aspectRatioLocked() const { return m_aspectRatioLocked; }
  void openGeometryDialog();

  void setAlignmentGuidesEnabled(bool enabled);
  bool alignmentGuidesEnabled() const { return m_alignmentGuides; }
  void setRuleOfThirdsEnabled(bool enabled);
  bool ruleOfThirdsEnabled() const { return m_ruleOfThirds; }

  // Loupe & color picker (composed via OverlayLoupe)
  void setColorFormatTemplate(const QString& tpl) {
    m_loupe.setColorFormatTemplate(tpl);
  }
  QString colorFormatTemplate() const { return m_loupe.colorFormatTemplate(); }
  ColorFormat    colorFormat() const { return m_loupe.colorFormat(); }
  static QString formatColor(const QColor&  color,
                             ColorFormat    format,
                             const QString& customTemplate = {},
                             const QPoint&  pixel          = {}) {
    return OverlayLoupe::formatColor(color, format, customTemplate, pixel);
  }

  void setIncludeCursor(bool include);
  bool includeCursor() const { return m_includeCursor; }
  void setSyntheticCursorPos(const QPointF& localPos) {
    m_syntheticCursorPos = localPos;
  }

  void         setCaptureStyle(const CaptureStyle& style);
  CaptureStyle captureStyle() const { return m_selection.style; }

  bool autoRefreshEnabled() const { return m_autoRefreshTimer.isActive(); }
  void setAutoRefreshEnabled(bool enabled);

  bool    layerShellApplied() const { return m_layerShellApplied; }
  QString diagnostics() const;

  // Custom-painted toolbar & popup panels (composed via OverlayToolbar)
  QRectF toolbarRect() const { return m_toolbar.toolbarRect(toolbarContext()); }
  QVector<ToolButton> toolButtons() const {
    return m_toolbar.toolButtons(toolbarContext());
  }
  QVector<ActionButton> actionButtons() const {
    return m_toolbar.actionButtons(toolbarContext());
  }
  ToolKind currentTool() const { return m_currentTool; }
  int      hoveredCellIndex() const { return m_toolbar.hoveredCellIndex(); }
  static QString toolIconDiagnostics() {
    return OverlayToolbar::toolIconDiagnostics();
  }
  QColor                   annotationColor() const { return m_annotationColor; }
  int                      annotationWidth() const { return m_annotationWidth; }
  void                     setAnnotationColor(const QColor& color);
  void                     setAnnotationWidth(int width);
  Panel                    openPanel() const { return m_toolbar.openPanel(); }
  static QVector<QColor>   palette() { return OverlayToolbar::palette(); }
  static QVector<ToolKind> extraTools() { return OverlayToolbar::extraTools(); }
  static int               minWidth() { return OverlayToolbar::minWidth(); }
  static int               maxWidth() { return OverlayToolbar::maxWidth(); }
  QRectF panelRect() const { return m_toolbar.panelRect(toolbarContext()); }
  QRectF colorButtonRect() const {
    return m_toolbar.colorButtonRect(toolbarContext());
  }
  QRectF widthButtonRect() const {
    return m_toolbar.widthButtonRect(toolbarContext());
  }
  QRectF moreToolsButtonRect() const {
    return m_toolbar.moreToolsButtonRect(toolbarContext());
  }
  QRectF recordButtonRect() const {
    return m_toolbar.recordButtonRect(toolbarContext());
  }
  int colorIndexAt(const QPointF& position) const {
    return m_toolbar.colorIndexAt(toolbarContext(), position);
  }
  int extraToolIndexAt(const QPointF& position) const {
    return m_toolbar.extraToolIndexAt(toolbarContext(), position);
  }
  QRectF extraToolRect(int index) const {
    return m_toolbar.extraToolRect(toolbarContext(), index);
  }
  QRectF widthTrackRect() const {
    return m_toolbar.widthTrackRect(toolbarContext());
  }
  QRectF widthHandleRect() const {
    return m_toolbar.widthHandleRect(toolbarContext());
  }
  int widthFromPosition(const QPointF& position) const {
    return m_toolbar.widthFromPosition(toolbarContext(), position);
  }
  QRectF panelAnchorRect(Panel panel) const {
    return m_toolbar.panelAnchorRect(toolbarContext(), panel);
  }
  QRectF swatchRect(int index) const {
    return m_toolbar.swatchRect(toolbarContext(), index);
  }

  // Annotations & selection export
  const AnnotationDocument& document() const { return m_document; }
  const QImage&             frozenSelection() const;
  const QImage&             composedSelection() const {
    return m_composedSelection.isNull() ? frozenSelection()
                                        : m_composedSelection;
  }
  QImage       renderSelection(const QImage& source) const;
  CaptureImage annotatedCapture() const;
  LayeredImage layeredCapture() const;
  void setLivePinAvailable(bool available) { m_liveAvailable = available; }
  WindowInfo liveTarget() const;
  QRectF     liveRegion() const;
  void       setDetection(const SmartSelection::Options& options) {
    m_detection = options;
  }
  const SmartSelection& smartSelection() const { return m_smart; }
  int                   selectedIndex() const { return m_selectedIndex; }
  QString               annotationStatus() const;
  void                  applySelectionLocal(const QRectF& localRect);

  // Diagnostics & inspection
  QString       annotationDiagnostics() const;
  const QImage& frozenFrame() const { return m_frozenFrame; }
  QRectF localSelectionRect() const { return toLocal(m_selection.logicalRect); }
  const QVector<BarcodeItem>& detectedBarcodes() const {
    return m_detectedBarcodes;
  }
  int detectedBarcodeCount() const { return m_detectedBarcodes.size(); }

signals:
  void selectionFinished(const SelectionResult& result);
  void selectionCancelled();
  void annotationConfirmed(const SelectionResult& result,
                           Overlay::ConfirmAction action);
  void annotationCancelled();
  void annotationsChanged();
  void selectionChanged(const QRectF& logicalRect);
  void refreshFrameRequested();
  void refreshCancelRequested();
  void includeCursorToggled(bool include);
  void toggleAllScreensRequested();
  void pointerEntered();
  void dragRectChanged(const QRectF& logicalRect);

protected:
  void paintEvent(QPaintEvent* event) override;
  void enterEvent(QEnterEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;
  void mouseDoubleClickEvent(QMouseEvent* event) override;
  bool event(QEvent* event) override;
  void wheelEvent(QWheelEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;
  void keyReleaseEvent(QKeyEvent* event) override;
  void inputMethodEvent(QInputMethodEvent* event) override;

private:
  enum class Stage { Selecting, Annotating };
  enum class BlankMode { None, Refresh, Dismiss };
  enum class Grip {
    None,
    TopLeft,
    Top,
    TopRight,
    Left,
    Right,
    BottomLeft,
    Bottom,
    BottomRight,
    Inside
  };

  OverlayToolbar::Context toolbarContext() const;
  void                    selectTool(ToolKind tool);
  void                    activateToolbarCell(int index);

  void  applyLayerShell();
  void  setFrozenFrame(const QImage& physical, double scale);
  void  drawFrozenFrame(QPainter& painter) const;
  void  paintSelecting(QPainter& painter);
  void  paintAnnotating(QPainter& painter);
  void  confirm(ConfirmAction action, bool approved = false);
  void  answerLiveCapture(bool approved);
  QRect liveCard() const;
  QRect liveProceed() const;
  void  recallSelection(bool newer);
  void  finishRectSelection(const QRectF& logical);
  void  finishIrregularSelection(SelectionShape            shape,
                                 const QVector<QPolygonF>& addLocal,
                                 const QVector<QPolygonF>& subLocal,
                                 bool                      curved);
  void  drawGuidesAndGrid(QPainter& painter, const QRectF& selection) const;
  void  drawIrregularSelecting(QPainter& painter) const;
  void  drawSyntheticCursor(QPainter& painter, const QPointF& pos) const;
  void  trackSample(const QPointF& local);
  bool  handleSampleKey(QKeyEvent* event);
  QVector<QPointF> handlePoints() const;
  QPointF          toImage(const QPointF& local) const;
  QPointF          toLogical(const QPointF& local) const;
  QRectF           toLocal(const QRectF& logical) const;
  void             updateHover(const QPointF& local);
  QRectF           currentDragRect() const;
  void             drawInfoBox(QPainter&      painter,
                               const QPoint&  anchor,
                               const QString& title,
                               const QString& detail) const;
  void             showNotice(const QString& text);

  // Selection resize & move
  Grip gripAt(const QPointF& local) const;
  void selectionPress(const QPointF& local, Grip grip);
  void selectionMoveTo(const QPointF& local, Qt::KeyboardModifiers modifiers);
  QRegion                selectionDamage() const;
  void                   replaceSelectionLocal(const QRectF& next);
  void                   selectAllSurface();
  void                   nudgeSelection(double dx, double dy);
  void                   updateCursorFor(const QPointF& local);
  static Qt::CursorShape cursorForGrip(Grip grip);

  // Annotation editing & IME text draft
  void       annotationPress(const QPointF& local, Qt::MouseButton button);
  void       annotationMove(const QPointF& local);
  void       annotationRelease(const QPointF& local, Qt::MouseButton button);
  void       updateSelectedStyle(bool color);
  int        copyHit(const QPointF& imagePos) const;
  void       syncSelectedStyle();
  void       applyLayerKey(int key);
  int        hitAnnotation(const QPointF& imagePos) const;
  int        hitHandle(int index, const QPointF& imagePos) const;
  bool       coveredByEffect(int from) const;
  bool       cancelTransient();
  void       beginTextDraft(const QPointF& anchor, int editIndex = -1);
  void       clearTextDraft();
  void       updateTextDraft();
  void       replaceDraftText(QString text, int start = 0, int length = 0);
  QRectF     draftCursorRect() const;
  void       commitTextDraft();
  void       commitDraft();
  void       scheduleAutoBarcodeScan();
  void       undoAnnotation();
  void       redoAnnotation();
  void       deleteSelectedAnnotation();
  Annotation makeAnnotation(ToolKind kind, const QPointF& at) const;
  void       refreshComposed(int skipIndex = -1);
  void       drawAnnotations(QPainter& painter, const QRectF& selection) const;
  void       drawAnnotationSelection(QPainter&         painter,
                                     const Annotation& annotation) const;
  void       drawTextDraft(QPainter& painter) const;
  int        nextNumber() const;

  static constexpr double kGripTolerance = 6.0;
  static constexpr double kMinSelection  = 16.0;

  // Composed collaborators
  SmartSelection          m_smart;
  SmartSelection::Options m_detection;
  OverlayLoupe            m_loupe;
  OverlayToolbar          m_toolbar;
  AnnotationDocument      m_document;

  // Surface & selection state
  QVector<WindowInfo>     m_windows;
  Intent                  m_intent = Intent::Screenshot;
  QRect                   m_virtualGeometry;
  int                     m_wheelDelta = 0;
  WindowInfo              m_hover;
  QRect                   m_highlight;
  int                     m_infoY    = 0;
  bool                    m_hasHover = false;
  bool                    m_dragging = false;
  QPointF                 m_dragStart;
  QPointF                 m_dragCurrent;
  bool                    m_layerShellApplied = false;
  Stage                   m_stage             = Stage::Selecting;
  BlankMode               m_blankMode         = BlankMode::None;
  ConfirmAction           m_livePrompt        = ConfirmAction::Plain;
  bool                    m_annotationEnabled = false;
  bool                    m_liveAvailable     = false;
  QImage                  m_frozenFrame;
  QImage                  m_frozenPhysicalFrame;
  double                  m_frozenScale = 1.0;
  SelectionResult         m_selection;
  int                     m_historyIndex = -1;
  QSize                   m_presetSize;
  QPointF                 m_pointerLocal;
  bool                    m_hasPointerSample = false;
  bool                    m_passiveSibling   = false;
  QRectF                  m_peerSelectionRect;
  ExternalCaptureProvider m_externalCaptureProvider;
  SelectionShape          m_selectionShape = SelectionShape::Rect;
  bool                    m_curvedPolygon  = false;
  QPolygonF               m_freehandLocal;
  QPolygonF               m_polygonLocal;
  QVector<QPolygonF>      m_multiAddLocal;
  QVector<QPolygonF>      m_multiSubLocal;
  bool                    m_multiSubtracting  = false;
  bool                    m_aspectRatioLocked = false;
  double                  m_lockedRatio       = 1.0;
  bool                    m_alignmentGuides   = false;
  bool                    m_ruleOfThirds      = false;
  bool                    m_includeCursor     = false;
  QPointF                 m_syntheticCursorPos{-1.0, -1.0};
  CaptureStyle            m_defaultStyle;
  QTimer                  m_autoRefreshTimer;
  QTimer                  m_noticeTimer;
  QString                 m_notice;

  // Annotation & resize interaction state
  mutable QImage       m_frozenSelection;
  QImage               m_composedSelection;
  QColor               m_annotationColor{255, 64, 64};
  int                  m_annotationWidth = 4;
  ToolKind             m_currentTool     = ToolKind::Select;
  Annotation           m_draft;
  Annotation           m_dragOriginal;
  QPointF              m_pressImagePos;
  int                  m_selectedIndex   = -1;
  int                  m_handleIndex     = -1;
  bool                 m_drawing         = false;
  bool                 m_polylineActive  = false;
  bool                 m_annotDragActive = false;
  bool                 m_protectedDrag   = false;
  bool                 m_duplicateDrag   = false;
  bool                 m_lockAxis        = false;
  bool                 m_copyGesture     = false;
  bool                 m_textDraftActive = false;
  QString              m_textDraft;
  int                  m_textCursor = 0;
  QString              m_preedit;
  int                  m_preeditCursor        = 0;
  bool                 m_preeditCursorVisible = true;
  QPointF              m_textAnchor;
  int                  m_textEditIndex = -1;
  Grip                 m_grip          = Grip::None;
  bool                 m_selectionDrag = false;
  QRectF               m_gripStartRect;
  QPointF              m_gripStartPos;
  QVector<BarcodeItem> m_detectedBarcodes;
  quint64              m_barcodeScanSeq = 0;
};

}  // namespace pinpix
