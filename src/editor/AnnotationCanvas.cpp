#include "editor/AnnotationCanvas.h"
#include "config/ShortcutMap.h"
#include "editor/AnnotationInteraction.h"
#include "editor/ImageSmartTools.h"
#include "i18n/I18n.h"

#include <QEvent>
#include <QFocusEvent>
#include <QGuiApplication>
#include <QInputMethod>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>
#include <QtMath>

#include <cmath>
#include <limits>

namespace pinpix {

namespace {
constexpr double kHandleRadius = AnnotationInteraction::kDefaultHandleRadius;
constexpr double kHitTolerance
    = AnnotationInteraction::kDefaultHitTolerance;  // widget pixels
constexpr int kOverlayMargin = 8;

bool freehand(ToolKind kind) {
  return AnnotationInteraction::isFreehandTool(kind);
}

bool interactive(const Annotation& item) {
  return AnnotationInteraction::isInteractive(item);
}

bool fileShortcut(const QKeyEvent& event) {
  const QString mapped
      = ShortcutMap::matchAction(ShortcutMap::Context::Editor, &event);
  if (mapped == QLatin1String("save") || mapped == QLatin1String("print")) {
    return true;
  }
  const int key       = event.key();
  auto      modifiers = event.modifiers();
  modifiers.setFlag(Qt::KeypadModifier, false);
  if (modifiers == Qt::ControlModifier) {
    return key == Qt::Key_Return || key == Qt::Key_Enter || key == Qt::Key_T
           || key == Qt::Key_O;
  }
  return key == Qt::Key_S
         && (modifiers == (Qt::ControlModifier | Qt::ShiftModifier)
             || modifiers == (Qt::ControlModifier | Qt::AltModifier));
}
}  // namespace

AnnotationCanvas::AnnotationCanvas(QWidget* parent) : QWidget(parent) {
  setFocusPolicy(Qt::StrongFocus);
  setAutoFillBackground(false);
  setCursor(Qt::CrossCursor);
}

AnnotationCanvas::~AnnotationCanvas() {
  m_destroying  = true;
  m_textEditing = false;
  if (m_textEditor) {
    m_textEditor->removeEventFilter(this);
    disconnect(m_textEditor, nullptr, this, nullptr);
  }
}

void AnnotationCanvas::setImage(const QImage& image) {
  setLayeredImage(LayeredImage::flat(image));
}

void AnnotationCanvas::setLayeredImage(const LayeredImage& image) {
  cancelTextEditing();
  cancelGesture();
  m_image = image;
  invalidateComposedCache();
  m_fitToWindow = true;
  selectAnnotation(-1);
  updateGeometryForZoom();
  emit zoomChanged(zoom());
}

void AnnotationCanvas::setEmbedded(bool enabled) {
  if (m_embedded == enabled) { return; }
  m_embedded    = enabled;
  m_fitToWindow = true;
  setAutoFillBackground(false);
  updateGeometryForZoom();
  emit zoomChanged(zoom());
}

double AnnotationCanvas::fitScale() const {
  const QSize size = m_image.displaySize();
  if (size.isEmpty() || width() <= 0 || height() <= 0) { return 1.0; }
  const double scale
      = qMin(double(width()) / size.width(), double(height()) / size.height());
  return m_embedded ? scale : qMin(1.0, scale);
}

double AnnotationCanvas::zoom() const {
  return m_fitToWindow ? fitScale() : m_zoom;
}

void AnnotationCanvas::setZoom(double zoomLevel) {
  if (m_embedded || !std::isfinite(zoomLevel) || !requireIdleGesture()) {
    return;
  }
  m_fitToWindow = false;
  m_zoom        = qBound(0.05, zoomLevel, 8.0);
  updateGeometryForZoom();
  emit zoomChanged(zoom());
}

void AnnotationCanvas::setFitToWindow(bool fit) {
  if (m_embedded || m_fitToWindow == fit || !requireIdleGesture()) { return; }
  m_zoom        = zoom();
  m_fitToWindow = fit;
  updateGeometryForZoom();
  emit zoomChanged(zoom());
}

void AnnotationCanvas::zoomIn() {
  setZoom(zoom() * 1.25);
}

void AnnotationCanvas::zoomOut() {
  setZoom(zoom() / 1.25);
}

void AnnotationCanvas::updateGeometryForZoom() {
  // Do not lock minimumSize to the current image size in fit-to-window mode, or
  // the scroll area cannot shrink.
  const QSizeF scaled = QSizeF(m_image.displaySize()) * zoom();
  setMinimumSize(m_fitToWindow
                     ? QSize(0, 0)
                     : QSize(qCeil(scaled.width()), qCeil(scaled.height())));
  positionTextEditor();
  updateGeometry();
  update();
}

void AnnotationCanvas::wheelEvent(QWheelEvent* event) {
  if (!m_embedded
      && (event->modifiers() & (Qt::ControlModifier | Qt::MetaModifier))) {
    if (event->angleDelta().y() > 0) {
      zoomIn();
    } else if (event->angleDelta().y() < 0) {
      zoomOut();
    }
    event->accept();
    return;
  }
  event->ignore();
}

QRectF AnnotationCanvas::imageDisplayRect() const {
  if (m_image.isNull()) { return {}; }
  const QSizeF scaled = QSizeF(m_image.displaySize()) * zoom();
  return QRectF(
      QPointF((width() - scaled.width()) / 2, (height() - scaled.height()) / 2),
      scaled);
}

QTransform AnnotationCanvas::documentToWidget() const {
  QTransform    view;
  const QPointF origin = imageDisplayRect().topLeft();
  view.translate(origin.x(), origin.y());
  view.scale(zoom(), zoom());
  return m_image.documentTransform() * view;
}

double AnnotationCanvas::documentScale() const {
  const auto transform = documentToWidget();
  return std::hypot(transform.m11(), transform.m12());
}

bool AnnotationCanvas::requireIdleGesture(QString* error) {
  if (!isGestureActive()) { return true; }
  const QString message = i18n::tr(
      "Release the mouse button to finish dragging, or press Esc to cancel, "
      "then try again.");
  if (error) { *error = message; }
  emit statusMessage(message);
  return false;
}

void AnnotationCanvas::setTool(ToolKind tool) {
  if (tool == m_tool || !requireIdleGesture()) { return; }
  finishTextEditing();
  m_tool = tool;
  cancelGesture();
  if (tool != ToolKind::Select) { selectAnnotation(-1); }
  update();
}

void AnnotationCanvas::setColor(const QColor& color) {
  if (!color.isValid() || !requireIdleGesture()) { return; }
  m_color = color;
  if (m_textEditing) {
    m_textDraft.color = color;
  } else if (selectedIndex() >= 0) {
    Annotation item = document().at(m_selected);
    item.color      = color;
    applySelectedStyle(item);
  }
}

void AnnotationCanvas::setStrokeWidth(int width) {
  if (!requireIdleGesture()) { return; }
  m_width = qBound(1, width, 128);
  if (m_textEditing) {
    m_textDraft.width = m_width;
  } else if (selectedIndex() >= 0) {
    Annotation item = document().at(m_selected);
    item.width      = m_width;
    applySelectedStyle(item);
  }
  positionTextEditor();
}

void AnnotationCanvas::selectAnnotation(int index) {
  if (index < 0 || index >= document().count()) { index = -1; }
  if (index == m_selected || !requireIdleGesture()) { return; }
  finishTextEditing();
  cancelGesture();
  m_selected = index;
  emit selectionChanged(m_selected);
  update();
}

void AnnotationCanvas::notifyChange(int selection) {
  invalidateComposedCache();
  selectAnnotation(selection);
  emit documentChanged();
  update();
}

void AnnotationCanvas::applySelectedStyle(const Annotation& item) {
  if (selectedIndex() < 0 || item.locked || document().at(m_selected) == item
      || !requireIdleGesture()) {
    return;
  }
  cancelGesture();
  document().update(m_selected, item);
  notifyChange(m_selected);
}

void AnnotationCanvas::setSelectedOpacity(qreal opacity) {
  if (selectedIndex() < 0 || !std::isfinite(opacity)) { return; }
  if (m_textEditing) {
    m_textDraft.opacity = qBound(0.0, opacity, 1.0);
    return;
  }
  Annotation item = document().at(m_selected);
  item.opacity    = qBound(0.0, opacity, 1.0);
  applySelectedStyle(item);
}

void AnnotationCanvas::setSelectedFilled(bool filled) {
  if (selectedIndex() < 0) { return; }
  Annotation item = document().at(m_selected);
  if (item.kind != ToolKind::Rectangle && item.kind != ToolKind::Ellipse
      && item.kind != ToolKind::Spotlight && item.kind != ToolKind::Magnifier
      && item.kind != ToolKind::Eraser && item.kind != ToolKind::Inpaint) {
    return;
  }
  item.filled = filled;
  applySelectedStyle(item);
}

void AnnotationCanvas::setSelectedDashed(bool dashed) {
  if (selectedIndex() < 0) { return; }
  Annotation item = document().at(m_selected);
  item.dashed     = dashed;
  applySelectedStyle(item);
}

void AnnotationCanvas::setSelectedCornerRadius(int radius) {
  if (selectedIndex() < 0) { return; }
  Annotation item   = document().at(m_selected);
  item.cornerRadius = qBound(0, radius, 128);
  applySelectedStyle(item);
}

void AnnotationCanvas::setSelectedRotation(double degrees) {
  if (selectedIndex() < 0 || !std::isfinite(degrees)) { return; }
  Annotation item  = document().at(m_selected);
  item.rotationDeg = qBound(-360.0, degrees, 360.0);
  applySelectedStyle(item);
}

void AnnotationCanvas::setSelectedShapeVariant(ShapeVariant variant) {
  if (selectedIndex() < 0) { return; }
  Annotation item = document().at(m_selected);
  if (item.kind != ToolKind::Ellipse) { return; }
  item.shapeVariant = variant;
  applySelectedStyle(item);
}

void AnnotationCanvas::setSelectedArrowStyle(ArrowStyle style) {
  if (selectedIndex() < 0) { return; }
  Annotation item = document().at(m_selected);
  if (item.kind != ToolKind::Arrow) { return; }
  item.arrowStyle = style;
  applySelectedStyle(item);
}

void AnnotationCanvas::setSelectedSmoothStroke(bool smooth) {
  if (selectedIndex() < 0) { return; }
  Annotation item   = document().at(m_selected);
  item.smoothStroke = smooth;
  applySelectedStyle(item);
}

void AnnotationCanvas::setSelectedFontFamily(const QString& family) {
  if (selectedIndex() < 0) { return; }
  Annotation item = document().at(m_selected);
  item.fontFamily = family;
  applySelectedStyle(item);
}

void AnnotationCanvas::setSelectedTextBackground(const QColor& color) {
  if (selectedIndex() < 0) { return; }
  Annotation item     = document().at(m_selected);
  item.textBackground = color;
  applySelectedStyle(item);
}

void AnnotationCanvas::setSelectedTextOutline(const QColor& color) {
  if (selectedIndex() < 0) { return; }
  Annotation item  = document().at(m_selected);
  item.textOutline = color;
  applySelectedStyle(item);
}

void AnnotationCanvas::setSelectedCallout(bool enabled) {
  if (selectedIndex() < 0) { return; }
  Annotation item = document().at(m_selected);
  if (item.kind != ToolKind::Text || item.points.isEmpty()) { return; }
  item.hasCallout = enabled;
  if (enabled && item.calloutTarget.isNull()) {
    item.calloutTarget = item.points.first() + QPointF(-24, 36);
  }
  applySelectedStyle(item);
}

void AnnotationCanvas::setSelectedHighlightMode(HighlightMode mode) {
  if (selectedIndex() < 0) { return; }
  Annotation item = document().at(m_selected);
  if (item.kind != ToolKind::Highlight) { return; }
  item.highlightMode = mode;
  applySelectedStyle(item);
}

void AnnotationCanvas::setSelectedHighlightMultiply(bool multiply) {
  if (selectedIndex() < 0) { return; }
  Annotation item = document().at(m_selected);
  if (item.kind != ToolKind::Highlight) { return; }
  item.highlightMultiply = multiply;
  applySelectedStyle(item);
}

void AnnotationCanvas::setSelectedBrushMode(bool brush) {
  m_brushMosaic = brush;
  if (selectedIndex() < 0) { return; }
  Annotation item = document().at(m_selected);
  if (!isRegionEffect(item.kind)) { return; }
  item.brushMode = brush;
  applySelectedStyle(item);
}

void AnnotationCanvas::setSelectedMagnifierZoom(double zoom) {
  if (selectedIndex() < 0 || !std::isfinite(zoom)) { return; }
  Annotation item = document().at(m_selected);
  if (item.kind != ToolKind::Magnifier) { return; }
  item.magnifierZoom = qBound(1.2, zoom, 6.0);
  applySelectedStyle(item);
}

void AnnotationCanvas::setSelectedWatermarkTiled(bool tiled) {
  if (selectedIndex() < 0) { return; }
  Annotation item = document().at(m_selected);
  if (item.kind != ToolKind::Watermark) { return; }
  item.watermarkTiled = tiled;
  applySelectedStyle(item);
}

void AnnotationCanvas::setNumberStyle(NumberStyle style) {
  m_numberStyle = style;
  if (selectedIndex() >= 0
      && document().at(m_selected).kind == ToolKind::Number) {
    renumberNumbers();
  }
}

void AnnotationCanvas::renumberNumbers() {
  if (!requireIdleGesture()) { return; }
  finishTextEditing();
  if (document().renumberSequential(m_numberStyle) > 0) {
    notifyChange(selectedIndex());
  }
}

int AnnotationCanvas::applyAutoPrivacyMosaic(bool runOcr) {
  if (!requireIdleGesture() || m_image.isNull()) { return 0; }
  finishTextEditing();
  const QImage snapshot = renderedImage();
  const auto regions = ImageSmartTools::detectPrivacyRegions(snapshot, runOcr);
  const auto layers
      = ImageSmartTools::privacyRegionsToMosaicLayers(regions,
                                                      m_image.scale,
                                                      10);
  for (const Annotation& layer : layers) { document().add(layer); }
  if (!layers.isEmpty()) { notifyChange(document().count() - 1); }
  return layers.size();
}

bool AnnotationCanvas::applyRemoveBackground(int           tolerance,
                                             const QImage& refineMask) {
  if (!requireIdleGesture() || m_image.isNull()) { return false; }
  finishTextEditing();
  const QImage cutout
      = ImageSmartTools::removeBackground(m_image.base, tolerance, refineMask);
  if (cutout.isNull()) { return false; }
  m_image.base = cutout;
  invalidateComposedCache();
  emit documentChanged();
  update();
  return true;
}

void AnnotationCanvas::setSelectedVisible(bool visible) {
  if (!requireIdleGesture()) { return; }
  finishTextEditing();
  if (selectedIndex() < 0 || document().at(m_selected).visible == visible) {
    return;
  }
  cancelGesture();
  document().setVisible(m_selected, visible);
  notifyChange(m_selected);
}

void AnnotationCanvas::setSelectedLocked(bool locked) {
  if (!requireIdleGesture()) { return; }
  finishTextEditing();
  if (selectedIndex() < 0 || document().at(m_selected).locked == locked) {
    return;
  }
  cancelGesture();
  document().setLocked(m_selected, locked);
  notifyChange(m_selected);
}

void AnnotationCanvas::duplicateSelected() {
  if (!requireIdleGesture()) { return; }
  finishTextEditing();
  if (selectedIndex() < 0) { return; }
  const int copy = document().duplicateLayer(m_selected);
  if (copy >= 0) { notifyChange(copy); }
}

void AnnotationCanvas::moveSelectedLayer(int delta) {
  if (!requireIdleGesture()) { return; }
  finishTextEditing();
  if (selectedIndex() < 0) { return; }
  const qint64 requested = qint64(m_selected) + delta;
  const int    target
      = int(qBound(qint64(0), requested, qint64(document().count() - 1)));
  if (target != m_selected && document().moveLayer(m_selected, target)) {
    notifyChange(target);
  }
}

void AnnotationCanvas::deleteSelected() {
  if (!requireIdleGesture()) { return; }
  finishTextEditing();
  if (selectedIndex() < 0 || document().at(m_selected).locked) { return; }
  document().removeAt(m_selected);
  notifyChange(-1);
}

void AnnotationCanvas::undo() {
  replayHistory(false);
}

void AnnotationCanvas::redo() {
  replayHistory(true);
}

void AnnotationCanvas::replayHistory(bool redo) {
  if (!requireIdleGesture()) { return; }
  if (m_textEditing) {
    if (redo) {
      m_textEditor->redo();
    } else {
      m_textEditor->undo();
    }
    return;
  }
  cancelGesture();
  int index = selectedIndex();
  if (redo ? document().redo(&index) : document().undo(&index)) {
    notifyChange(index);
  }
}

int AnnotationCanvas::hitAnnotation(const QPointF& pos, bool forCopy) const {
  const double tolerance = kHitTolerance / documentScale();
  return AnnotationInteraction::hitAnnotation(document(),
                                              pos,
                                              tolerance,
                                              forCopy,
                                              m_tool);
}

int AnnotationCanvas::hitHandle(const QPointF& pos) const {
  return AnnotationInteraction::hitHandle(document(),
                                          selectedIndex(),
                                          pos,
                                          kHandleRadius / documentScale());
}

void AnnotationCanvas::cancelGesture() {
  if (m_drawing || m_dragging || m_polylineActive) { update(); }
  m_drawing        = false;
  m_dragging       = false;
  m_copying        = false;
  m_panning        = false;
  m_polylineActive = false;
  m_handleIndex    = -1;
  m_draft          = {};
  m_draftBounds    = {};
  m_draftOffset    = {};
  setCursor(m_tool == ToolKind::Select ? Qt::ArrowCursor : Qt::CrossCursor);
}

void AnnotationCanvas::handleMousePress(const QPointF&        widgetPos,
                                        Qt::MouseButton       button,
                                        Qt::KeyboardModifiers modifiers) {
  if (m_image.isNull()) { return; }
  if (button == Qt::RightButton) {
    if (m_polylineActive && m_draft.points.size() >= 2) {
      const Annotation done = m_draft;
      cancelGesture();
      if (done.isValid()) {
        document().add(done);
        notifyChange(document().count() - 1);
      }
      return;
    }
    cancelTextEditing();
    cancelGesture();
    selectAnnotation(-1);
    return;
  }
  if (isGestureActive()) { return; }
  if (button == Qt::MiddleButton) {
    m_panning    = true;
    m_panLastPos = mapToGlobal(widgetPos.toPoint());
    setCursor(Qt::ClosedHandCursor);
    return;
  }
  if (button != Qt::LeftButton) { return; }

  // Polyline appends vertices on successive left clicks; avoid cancelGesture()
  // while active.
  if (m_tool == ToolKind::Polyline && m_polylineActive) {
    if (imageDisplayRect().contains(widgetPos)) {
      const QPointF pos = documentToWidget().inverted().map(widgetPos);
      m_draft.points.append(pos);
      m_draftBounds = m_draft.bounds();
      update();
    }
    return;
  }

  finishTextEditing();
  cancelGesture();
  if (!imageDisplayRect().contains(widgetPos)) {
    selectAnnotation(-1);
    return;
  }
  const QPointF pos = documentToWidget().inverted().map(widgetPos);
  m_pressPos = m_lastPos = pos;
  const bool copy        = modifiers.testFlag(Qt::AltModifier);
  if (m_tool == ToolKind::Select || copy) {
    if (!copy) { m_handleIndex = hitHandle(pos); }
    if (m_handleIndex < 0) { selectAnnotation(hitAnnotation(pos, copy)); }
    if (selectedIndex() >= 0) {
      m_dragging = true;
      m_copying  = copy;
      if (copy) { setCursor(Qt::DragCopyCursor); }
      m_draft       = document().at(m_selected);
      m_draftBounds = m_draft.bounds();
    }
    return;
  }

  selectAnnotation(-1);
  if (m_tool == ToolKind::Text) {
    beginTextEditing(pos, -1);
    return;
  }
  if (m_tool == ToolKind::Number) {
    bool          overflow = false;
    const QString nextText
        = AnnotationInteraction::nextNumberText(document(),
                                                &overflow,
                                                m_numberStyle);
    if (overflow) {
      emit statusMessage(i18n::tr("Maximum step number reached"));
      return;
    }
    Annotation badge
        = AnnotationInteraction::makeInitialAnnotation(ToolKind::Number,
                                                       pos,
                                                       m_color,
                                                       m_width);
    badge.numberStyle = m_numberStyle;
    badge.text        = nextText;
    document().add(badge);
    notifyChange(document().count() - 1);
    return;
  }
  if (m_tool == ToolKind::Watermark) {
    Annotation wm
        = AnnotationInteraction::makeInitialAnnotation(ToolKind::Watermark,
                                                       pos,
                                                       m_color,
                                                       qMax(5, m_width));
    wm.text           = QStringLiteral("PinPix %DATETIME%");
    wm.opacity        = 0.35;
    wm.watermarkTiled = true;
    document().add(wm);
    notifyChange(document().count() - 1);
    return;
  }
  if (m_tool == ToolKind::Polyline) {
    if (!m_polylineActive) {
      m_draft = AnnotationInteraction::makeInitialAnnotation(ToolKind::Polyline,
                                                             pos,
                                                             m_color,
                                                             m_width);
      m_polylineActive = true;
    } else {
      m_draft.points.append(pos);
    }
    m_draftBounds = m_draft.bounds();
    update();
    return;
  }

  m_draft = AnnotationInteraction::makeInitialAnnotation(m_tool,
                                                         pos,
                                                         m_color,
                                                         m_width);
  if (isRegionEffect(m_tool) && m_brushMosaic) {
    m_draft.brushMode = true;
    m_draft.points    = {pos};
  }
  m_drawing = true;
}

void AnnotationCanvas::updateGesture(QPointF               pos,
                                     bool                  release,
                                     Qt::KeyboardModifiers modifiers) {
  if (m_dragging && selectedIndex() < 0) {
    cancelGesture();
    return;
  }
  if (m_dragging && modifiers.testFlag(Qt::ShiftModifier)) {
    // Document-to-widget transform only uses right-angle rotations, flips, and
    // uniform scale, so axis lock is equivalent in both spaces.
    pos = AnnotationInteraction::constrainAxis(m_pressPos, pos);
  }
  const auto view = documentToWidget();
  const bool brushStroke
      = freehand(m_tool) || (isRegionEffect(m_tool) && m_draft.brushMode);
  if (m_drawing && brushStroke) {
    if ((m_tool == ToolKind::Pen || m_tool == ToolKind::Highlight)
        && modifiers.testFlag(Qt::ShiftModifier)) {
      const QPointF snapped
          = AnnotationInteraction::constrainAngle(m_pressPos, pos, 45.0);
      m_draft.points = {m_pressPos, snapped};
      m_draftBounds  = m_draft.bounds();
      update();
      return;
    }
    const auto last = m_draft.points.constLast();
    if (!release && QLineF(last, pos).length() * documentScale() < 1.5) {
      return;
    }
    if (pos == last && m_draft.points.size() > 1) { return; }
    m_draft.points.append(pos);
    const double pad     = m_width * 1.5 * documentScale() + 2;
    const QRectF segment = view.mapRect(QRectF(last, pos).normalized());
    update(segment.adjusted(-pad, -pad, pad, pad).toAlignedRect());
    return;
  }

  if (pos == m_lastPos) { return; }
  const auto updateDraft = [&] {
    const auto rect = view.mapRect(m_draftBounds.translated(m_draftOffset));
    update(rect.adjusted(-kOverlayMargin,
                         -kOverlayMargin,
                         kOverlayMargin,
                         kOverlayMargin)
               .toAlignedRect());
  };
  updateDraft();
  if (m_drawing) {
    m_draft.points[1] = pos;
  } else if (m_handleIndex >= 0) {
    m_draft = document().at(m_selected);
    if (pos != m_pressPos) {
      const auto handle = m_draft.handles().value(m_handleIndex);
      m_draft.moveHandle(m_handleIndex, handle + (pos - m_pressPos));
    }
  } else {
    // Dragging only shifts the paint transform; apply translation on release to
    // avoid per-frame vertex walks and rounding drift.
    m_draftOffset = pos - m_pressPos;
  }
  if (m_drawing || m_handleIndex >= 0) { m_draftBounds = m_draft.bounds(); }
  m_lastPos = pos;
  updateDraft();
}

void AnnotationCanvas::handleMouseMove(const QPointF&        widgetPos,
                                       Qt::KeyboardModifiers modifiers) {
  if (m_panning) {
    // Widget origin shifts during scrolling; only global coordinates reflect
    // actual pointer motion.
    const QPoint now = mapToGlobal(widgetPos.toPoint());
    emit         panRequested(now - m_panLastPos);
    m_panLastPos = now;
  } else if (m_drawing || m_dragging) {
    updateGesture(documentToWidget().inverted().map(widgetPos),
                  false,
                  modifiers);
  }
}

void AnnotationCanvas::handleMouseRelease(const QPointF&        widgetPos,
                                          Qt::MouseButton       button,
                                          Qt::KeyboardModifiers modifiers) {
  if (button == Qt::MiddleButton && m_panning) {
    m_panning = false;
    setCursor(m_tool == ToolKind::Select ? Qt::ArrowCursor : Qt::CrossCursor);
    return;
  }
  if (button != Qt::LeftButton || (!m_drawing && !m_dragging)) { return; }

  // Rapid drags may coalesce move events; treat the release position as
  // authoritative.
  updateGesture(documentToWidget().inverted().map(widgetPos), true, modifiers);
  const bool adding = m_drawing;
  const bool moved  = m_dragging && m_lastPos != m_pressPos;
  if (m_copying) {
    // Temporary copy never enters the document; insert once above the source
    // layer on release for single-step undo.
    const auto offset = m_draftOffset;
    cancelGesture();
    if (moved && selectedIndex() >= 0
        && interactive(document().at(m_selected))) {
      const int copy = document().duplicateLayer(m_selected, offset);
      if (copy >= 0) { notifyChange(copy); }
    }
    return;
  }
  if (moved) { m_draft.translate(m_draftOffset); }
  const Annotation draft = m_draft;
  cancelGesture();
  if (isRegionEffect(draft.kind)) {
    const QRectF pixels = m_image.documentTransform().mapRect(draft.bounds());
    if (!draft.isValid()
        || !pixels.intersects(QRectF(QPointF(), m_image.displaySize()))) {
      emit statusMessage(
          i18n::tr("Mask unchanged. Drag out an area with non-zero width and "
                   "height inside the image."));
      return;
    }
  }
  if (!draft.isValid()) { return; }
  if (adding) {
    document().add(draft);
    notifyChange(document().count() - 1);
  } else if (moved && selectedIndex() >= 0
             && interactive(document().at(m_selected))
             && draft != document().at(m_selected)) {
    document().update(m_selected, draft);
    notifyChange(m_selected);
  }
}

void AnnotationCanvas::handleDoubleClick(const QPointF& widgetPos) {
  if (m_polylineActive && m_draft.points.size() >= 2) {
    const Annotation done = m_draft;
    cancelGesture();
    if (done.isValid()) {
      document().add(done);
      notifyChange(document().count() - 1);
    }
    return;
  }
  if (isGestureActive() || m_tool != ToolKind::Select
      || !imageDisplayRect().contains(widgetPos)) {
    return;
  }
  const int index = hitAnnotation(documentToWidget().inverted().map(widgetPos));
  if (index >= 0 && document().at(index).kind == ToolKind::Text) {
    // Locked layers ignore hit-testing, but still prevent inline text editing
    // from exposing obscured text above a redaction.
    if (AnnotationInteraction::isTextObscuredByRegionEffect(document(),
                                                            index)) {
      emit statusMessage(
          i18n::tr("Text is obscured by an upper annotation; please adjust the "
                   "overlapping region first."));
      return;
    }
    cancelGesture();
    selectAnnotation(index);
    beginTextEditing(document().at(index).points.value(0), index);
  }
}

void AnnotationCanvas::beginTextEditing(const QPointF& pos, int editingIndex) {
  if (!m_textEditor) {
    m_textEditor = new QLineEdit(this);
    m_textEditor->setAccessibleName(i18n::tr("Annotation Text"));
    m_textEditor->setMaxLength(
        32'768);  // matches per-layer project file text limit
    m_textEditor->setStyleSheet(
        QStringLiteral("QLineEdit{background:rgba(20,20,24,220);color:white;"
                       "border:1px solid #3daeff;"
                       "padding:2px 4px;}"));
    m_textEditor->installEventFilter(this);
    connect(m_textEditor,
            &QLineEdit::returnPressed,
            this,
            &AnnotationCanvas::finishTextEditing);
    connect(m_textEditor,
            &QLineEdit::editingFinished,
            this,
            &AnnotationCanvas::finishTextEditing);
  }
  m_textEditing      = true;
  m_textEditingIndex = editingIndex;
  if (editingIndex >= 0) {
    m_textDraft = document().at(editingIndex);
  } else {
    m_textDraft        = {};
    m_textDraft.kind   = ToolKind::Text;
    m_textDraft.points = {pos};
    m_textDraft.color  = m_color;
    m_textDraft.width  = m_width;
  }
  m_textEditor->setText(m_textDraft.text);
  positionTextEditor();
  m_textEditor->show();
  m_textEditor->setFocus(Qt::MouseFocusReason);
  emit textEditingChanged(true);
  emit statusMessage(
      i18n::tr("Enter text and press Enter to confirm, Esc to cancel"));
}

void AnnotationCanvas::positionTextEditor() {
  if (!m_textEditing) { return; }
  const QPoint anchor
      = documentToWidget().map(m_textDraft.points.first()).toPoint();
  auto viewport = visibleRegion().boundingRect();
  if (viewport.isEmpty()) { viewport = rect(); }
  QFont     font      = m_textDraft.textFont();
  const int maxPixels = qBound(12, (viewport.height() - 10) * 3 / 4, 72);
  font.setPixelSize(
      qBound(12, qRound(font.pixelSize() * documentScale()), maxPixels));
  m_textEditor->setFont(font);
  // Keep the editor upright and clamped to the viewport so the cursor stays
  // visible after rotation, flip, or shrink.
  const int w = qMin(viewport.width(), qMax(160, font.pixelSize() * 8));
  const int h = qMin(viewport.height(),
                     qMax(26, m_textEditor->fontMetrics().height() + 10));
  m_textEditor->setGeometry(
      qBound(viewport.x(), anchor.x(), viewport.right() + 1 - w),
      qBound(viewport.y(), anchor.y(), viewport.bottom() + 1 - h),
      w,
      h);
}

void AnnotationCanvas::finishTextEditing() {
  if (!m_textEditing) { return; }
  if (m_textEditor->hasFocus()) { QGuiApplication::inputMethod()->commit(); }
  m_textDraft.text       = m_textEditor->text();
  const int        index = m_textEditingIndex;
  const Annotation item  = m_textDraft;
  cancelTextEditing();
  if (!item.isValid()) { return; }
  if (index < 0) {
    document().add(item);
    notifyChange(document().count() - 1);
  } else if (index < document().count() && interactive(document().at(index))
             && document().at(index) != item) {
    document().update(index, item);
    notifyChange(index);
  }
}

void AnnotationCanvas::cancelTextEditing() {
  if (!m_textEditing) { return; }
  // hide() can synchronously emit editingFinished; end the transaction first to
  // avoid double-commit or overriding Esc.
  m_textEditing          = false;
  m_textEditingIndex     = -1;
  m_textDraft            = {};
  const bool returnFocus = m_textEditor->hasFocus();
  m_textEditor->hide();
  if (returnFocus) { setFocus(Qt::OtherFocusReason); }
  emit textEditingChanged(false);
  update();
}

void AnnotationCanvas::invalidateComposedCache() {
  m_composed         = {};
  m_composedRevision = -1;
  m_composedCount    = -1;
}

QImage AnnotationCanvas::composedLayers(int count) const {
  if (m_composedRevision == document().revision() && m_composedCount == count) {
    return m_composed;
  }
  m_composed = {};
  if (count == document().count()) {
    m_composed = m_image.render();
  } else {
    LayeredImage prefix = m_image;
    prefix.layers.reset(document().items().mid(0, count));
    m_composed = prefix.render();
  }
  m_composedRevision = document().revision();
  m_composedCount    = count;
  return m_composed;
}

QImage AnnotationCanvas::renderedImage() const {
  return composedLayers(document().count());
}

bool AnnotationCanvas::documentHasRegionEffect() const {
  for (const auto& item : document().items()) {
    if (item.visible && item.opacity > 0 && isRegionEffect(item.kind)) {
      return true;
    }
  }
  return false;
}

void AnnotationCanvas::drawSelectionOverlay(QPainter&         painter,
                                            const Annotation& item) const {
  if (!item.visible || item.opacity <= 0) { return; }
  const auto   view = documentToWidget();
  const QColor accent
      = item.locked ? QColor(190, 190, 190) : QColor(61, 174, 255);
  painter.setPen(QPen(accent, 1, Qt::DashLine));
  painter.setBrush(Qt::NoBrush);
  const auto bounds = m_drawing || m_dragging
                          ? m_draftBounds.translated(m_draftOffset)
                          : item.bounds();
  painter.drawRect(view.mapRect(bounds));

  painter.setRenderHint(QPainter::Antialiasing);
  painter.setPen(QPen(accent, 1.5));
  painter.setBrush(Qt::white);
  for (const QPointF& handle : item.handles()) {
    painter.drawEllipse(view.map(handle + m_draftOffset),
                        kHandleRadius,
                        kHandleRadius);
  }
}

void AnnotationCanvas::paintEvent(QPaintEvent*) {
  QPainter painter(this);
  if (!m_embedded) { painter.fillRect(rect(), QColor(32, 34, 38)); }
  if (m_image.isNull()) {
    if (!m_embedded) {
      painter.setPen(Qt::white);
      painter.drawText(rect(), Qt::AlignCenter, i18n::tr("No image"));
    }
    return;
  }

  const QRectF display = imageDisplayRect();
  const bool   dragging
      = m_dragging && selectedIndex() >= 0 && m_lastPos != m_pressPos;
  // Keep the last composited image while dragging if moving would alter a
  // redaction effect; never redraw obscured text on top of an
  // already-composited blur/mosaic region.
  bool previewDrag = dragging;
  if (dragging) {
    for (int i = m_selected; i < document().count(); ++i) {
      const auto& item = document().at(i);
      if (item.visible && item.opacity > 0 && isRegionEffect(item.kind)) {
        previewDrag = false;
        break;
      }
    }
  }
  // Keep the source layer when copying and omit it when moving; both previews
  // draw beneath upper layers.
  const int baked
      = previewDrag ? m_selected + int(m_copying) : document().count();

  painter.save();
  painter.setClipRect(display);
  painter.setRenderHint(QPainter::SmoothPixmapTransform);
  const QImage pixels = composedLayers(baked);
  if (pixels.width() > 16384 || pixels.height() > 16384) {
    const QImage thumb = pixels.scaled(qMin(pixels.width(), 2048),
                                       qMin(pixels.height(), 2048),
                                       Qt::KeepAspectRatio,
                                       Qt::SmoothTransformation);
    painter.drawImage(display, thumb, QRectF(thumb.rect()));
  } else {
    painter.drawImage(display, pixels, QRectF(pixels.rect()));
  }
  painter.setRenderHint(QPainter::SmoothPixmapTransform, false);
  painter.save();
  painter.setWorldTransform(documentToWidget());
  if (previewDrag) {
    painter.save();
    painter.translate(m_draftOffset);
    m_draft.draw(painter);
    painter.restore();
    for (int i = m_selected + 1; i < document().count(); ++i) {
      document().at(i).draw(painter);
    }
  }
  if ((m_drawing || m_polylineActive) && !isRegionEffect(m_draft.kind)) {
    if (m_draft.isValid()) {
      m_draft.draw(painter);
    } else if (m_polylineActive && m_draft.points.size() == 1) {
      painter.setPen(
          QPen(m_draft.color, qMax(1.5, double(m_draft.width) * 0.5)));
      painter.setBrush(Qt::white);
      painter.drawEllipse(m_draft.points.first(), 4.0, 4.0);
    }
  }
  painter.restore();
  if ((m_drawing || dragging) && isRegionEffect(m_draft.kind)) {
    // Protect both old and new positions until release with a temporary solid
    // cover (never written to layers or cache).
    const auto target = m_draftBounds.translated(m_draftOffset);
    if (!target.isEmpty()) {
      painter.fillRect(documentToWidget().mapRect(target).toAlignedRect(),
                       QColor(42, 48, 58));
    }
  }
  if (m_drawing && isRegionEffect(m_draft.kind) && m_draft.isValid()) {
    drawSelectionOverlay(painter, m_draft);
  } else if (selectedIndex() >= 0) {
    drawSelectionOverlay(painter,
                         dragging ? m_draft : document().at(m_selected));
  }
  painter.restore();
}

void AnnotationCanvas::mousePressEvent(QMouseEvent* event) {
  setFocus(Qt::MouseFocusReason);
  handleMousePress(event->position(), event->button(), event->modifiers());
  event->accept();
}

void AnnotationCanvas::mouseMoveEvent(QMouseEvent* event) {
  handleMouseMove(event->position(), event->modifiers());
  event->accept();
}

void AnnotationCanvas::mouseReleaseEvent(QMouseEvent* event) {
  handleMouseRelease(event->position(), event->button(), event->modifiers());
  event->accept();
}

void AnnotationCanvas::mouseDoubleClickEvent(QMouseEvent* event) {
  if (event->button() == Qt::LeftButton
      && !event->modifiers().testFlag(Qt::AltModifier)) {
    handleDoubleClick(event->position());
  }
  event->accept();
}

void AnnotationCanvas::keyPressEvent(QKeyEvent* event) {
  const int  key       = event->key();
  const auto modifiers = event->modifiers();
  const bool control   = modifiers == Qt::ControlModifier;
  const bool plain     = modifiers == Qt::NoModifier;
  if (m_textEditing) {
    // Consume unrecognized key combinations so they do not propagate to the pin
    // window.
    if (key == Qt::Key_Escape) { cancelTextEditing(); }
  } else if (m_polylineActive
             && (key == Qt::Key_Return || key == Qt::Key_Enter)) {
    const Annotation done = m_draft;
    cancelGesture();
    if (done.points.size() >= 2 && done.isValid()) {
      document().add(done);
      notifyChange(document().count() - 1);
    }
  } else if (m_polylineActive && key == Qt::Key_Backspace) {
    if (m_draft.points.size() > 1) {
      m_draft.points.removeLast();
      m_draftBounds = m_draft.bounds();
      update();
    } else {
      cancelGesture();
    }
  } else if (!m_embedded
             && ShortcutMap::matchAction(ShortcutMap::Context::Editor, event)
                    == QLatin1String("undo")) {
    undo();
  } else if (!m_embedded
             && ShortcutMap::matchAction(ShortcutMap::Context::Editor, event)
                    == QLatin1String("redo")) {
    redo();
  } else if (m_embedded && control && key == Qt::Key_Z) {
    undo();
  } else if (m_embedded
             && ((control && key == Qt::Key_Y)
                 || (modifiers == (Qt::ControlModifier | Qt::ShiftModifier)
                     && key == Qt::Key_Z))) {
    redo();
  } else if (control && key == Qt::Key_D) {
    duplicateSelected();
  } else if (plain && key == Qt::Key_Delete) {
    deleteSelected();
  } else if (plain
             && (key == Qt::Key_BracketLeft || key == Qt::Key_BracketRight)) {
    moveSelectedLayer(key == Qt::Key_BracketLeft ? -1 : 1);
  } else if (key == Qt::Key_Escape
             && (m_drawing || m_dragging || m_panning || m_polylineActive
                 || (plain && selectedIndex() >= 0))) {
    cancelGesture();
    selectAnnotation(-1);
  } else {
    QWidget::keyPressEvent(event);
    return;
  }
  event->accept();
}

void AnnotationCanvas::resizeEvent(QResizeEvent* event) {
  QWidget::resizeEvent(event);
  positionTextEditor();
  if (m_fitToWindow) { emit zoomChanged(zoom()); }
}

bool AnnotationCanvas::eventFilter(QObject* watched, QEvent* event) {
  if (m_destroying) { return QWidget::eventFilter(watched, event); }
  if (watched == m_textEditor && m_textEditing) {
    if (event->type() == QEvent::ShortcutOverride) {
      // Standalone editor file shortcuts commit text first; copy, undo, and
      // editing keys stay in the line edit.
      event->setAccepted(m_embedded
                         || !fileShortcut(*static_cast<QKeyEvent*>(event)));
      return true;
    }
    if (m_embedded && event->type() == QEvent::KeyPress) {
      const auto key = static_cast<QKeyEvent*>(event)->key();
      // QLineEdit emits returnPressed and can then propagate the same
      // key to the pin, accidentally accepting two levels of editing.
      if (key == Qt::Key_Return || key == Qt::Key_Enter) {
        event->accept();
        finishTextEditing();
        return true;
      }
    }
    if (event->type() == QEvent::KeyPress
        && static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape) {
      cancelTextEditing();
      return true;
    }
    if (event->type() == QEvent::FocusOut
        && static_cast<QFocusEvent*>(event)->reason() != Qt::PopupFocusReason) {
      finishTextEditing();
    }
  }
  return QWidget::eventFilter(watched, event);
}

}  // namespace pinpix
