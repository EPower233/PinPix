// Shared by the standalone editor and pin windows. Annotations stay in document
// coordinates; view transforms apply only at paint and input boundaries.
#pragma once

#include "editor/LayeredImage.h"

#include <QWidget>

class QLineEdit;

namespace pinpix {

class AnnotationCanvas : public QWidget {
  Q_OBJECT

public:
  explicit AnnotationCanvas(QWidget* parent = nullptr);
  ~AnnotationCanvas() override;

  void         setImage(const QImage& image);
  QImage       image() const { return m_image.renderBase(); }
  void         setLayeredImage(const LayeredImage& image);
  LayeredImage layeredImage() const { return m_image; }
  QImage       renderedImage() const;
  void         setEmbedded(bool enabled);

  void     setTool(ToolKind tool);
  ToolKind tool() const { return m_tool; }
  void     setColor(const QColor& color);
  QColor   color() const { return m_textEditing ? m_textDraft.color : m_color; }
  void     setStrokeWidth(int width);
  int      strokeWidth() const {
    return m_textEditing ? m_textDraft.width : m_width;
  }
  void finishTextEditing();
  bool isEditingText() const { return m_textEditing; }
  /// Until a gesture completes, the document and exports reflect the last
  /// committed layers.
  bool isGestureActive() const { return m_drawing || m_dragging || m_panning; }
  [[nodiscard]] bool requireIdleGesture(QString* error = nullptr);

  void   setZoom(double zoom);
  void   setFitToWindow(bool fit);
  bool   fitToWindow() const { return m_fitToWindow; }
  double zoom() const;
  void   zoomIn();
  void   zoomOut();
  void   zoomToFit() { setFitToWindow(true); }
  void   zoomTo100() { setZoom(1.0); }

  AnnotationDocument&       document() { return m_image.layers; }
  const AnnotationDocument& document() const { return m_image.layers; }
  int                       selectedIndex() const {
    return m_selected < document().count() ? m_selected : -1;
  }
  void selectAnnotation(int index);

  /// Unified input entry point shared by mouse events and tests.
  void    handleMousePress(const QPointF&        widgetPos,
                           Qt::MouseButton       button,
                           Qt::KeyboardModifiers modifiers = Qt::NoModifier);
  void    handleMouseMove(const QPointF&        widgetPos,
                          Qt::KeyboardModifiers modifiers = Qt::NoModifier);
  void    handleMouseRelease(const QPointF&        widgetPos,
                             Qt::MouseButton       button,
                             Qt::KeyboardModifiers modifiers = Qt::NoModifier);
  void    handleDoubleClick(const QPointF& widgetPos);
  QPointF imageToWidgetForTest(const QPointF& pos) const {
    return documentToWidget().map(pos);
  }
  double zoomForTest() const { return zoom(); }

  void invalidateComposedCache();
  bool documentHasRegionEffect() const;

public slots:
  void        undo();
  void        redo();
  void        deleteSelected();
  void        duplicateSelected();
  void        moveSelectedLayer(int delta);
  void        setSelectedVisible(bool visible);
  void        setSelectedLocked(bool locked);
  void        setSelectedOpacity(qreal opacity);
  void        setSelectedFilled(bool filled);
  void        setSelectedDashed(bool dashed);
  void        setSelectedCornerRadius(int radius);
  void        setSelectedRotation(double degrees);
  void        setSelectedShapeVariant(ShapeVariant variant);
  void        setSelectedArrowStyle(ArrowStyle style);
  void        setSelectedSmoothStroke(bool smooth);
  void        setSelectedFontFamily(const QString& family);
  void        setSelectedTextBackground(const QColor& color);
  void        setSelectedTextOutline(const QColor& color);
  void        setSelectedCallout(bool enabled);
  void        setSelectedHighlightMode(HighlightMode mode);
  void        setSelectedHighlightMultiply(bool multiply);
  void        setSelectedBrushMode(bool brush);
  void        setSelectedMagnifierZoom(double zoom);
  void        setSelectedWatermarkTiled(bool tiled);
  void        setNumberStyle(NumberStyle style);
  NumberStyle numberStyle() const { return m_numberStyle; }
  void        renumberNumbers();
  int         applyAutoPrivacyMosaic(bool runOcr = true);
  bool applyRemoveBackground(int tolerance = 36, const QImage& refineMask = {});

signals:
  void documentChanged();
  void textEditingChanged(bool active);
  void zoomChanged(double zoom);
  void panRequested(const QPoint& deltaPixels);
  void selectionChanged(int index);
  void statusMessage(const QString& message);

protected:
  void paintEvent(QPaintEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;
  void mouseDoubleClickEvent(QMouseEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;
  void wheelEvent(QWheelEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;
  bool eventFilter(QObject* watched, QEvent* event) override;

private:
  double     fitScale() const;
  void       updateGeometryForZoom();
  QRectF     imageDisplayRect() const;
  QTransform documentToWidget() const;
  double     documentScale() const;
  int        hitAnnotation(const QPointF& pos, bool forCopy = false) const;
  int        hitHandle(const QPointF& pos) const;
  void       beginTextEditing(const QPointF& pos, int editingIndex);
  void       positionTextEditor();
  void       cancelTextEditing();

  void   cancelGesture();
  void   updateGesture(QPointF               pos,
                       bool                  release,
                       Qt::KeyboardModifiers modifiers);
  void   applySelectedStyle(const Annotation& annotation);
  void   notifyChange(int selection);
  void   replayHistory(bool redo);
  void   drawSelectionOverlay(QPainter&         painter,
                              const Annotation& annotation) const;
  QImage composedLayers(int count) const;

  LayeredImage m_image;
  // Cached by document revision and layer count so dragging reuses lower
  // layers.
  mutable QImage m_composed;
  mutable int    m_composedRevision = -1;
  mutable int    m_composedCount    = -1;
  double         m_zoom             = 1.0;
  bool           m_fitToWindow      = true;
  bool           m_embedded         = false;
  bool           m_panning          = false;
  QPoint         m_panLastPos;
  ToolKind       m_tool = ToolKind::Rectangle;
  QColor         m_color{255, 64, 64};
  int            m_width          = 4;
  int            m_selected       = -1;
  NumberStyle    m_numberStyle    = NumberStyle::Decimal;
  bool           m_brushMosaic    = false;
  bool           m_destroying     = false;
  bool           m_polylineActive = false;

  Annotation m_draft;
  QRectF     m_draftBounds;
  QPointF    m_draftOffset;
  bool       m_drawing     = false;
  bool       m_dragging    = false;
  bool       m_copying     = false;
  int        m_handleIndex = -1;
  QPointF    m_pressPos;
  QPointF    m_lastPos;

  QLineEdit* m_textEditor       = nullptr;
  bool       m_textEditing      = false;
  int        m_textEditingIndex = -1;
  Annotation m_textDraft;
};

}  // namespace pinpix
