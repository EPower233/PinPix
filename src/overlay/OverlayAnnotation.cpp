#include "i18n/I18n.h"
#include "overlay/Overlay.h"
#include "overlay/OverlayStyle.h"

#include "core/CapturePostProcess.h"
#include "editor/AnnotationInteraction.h"
#include "editor/AnnotationRenderer.h"
#include "editor/ProjectFile.h"
#include "util/Log.h"

#include <QFontMetrics>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QInputMethod>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QLineF>
#include <QPainter>
#include <QPainterPath>

#include <cmath>

namespace pinpix {

using namespace overlay_style;

void Overlay::updateSelectedStyle(bool color) {
  if (m_currentTool != ToolKind::Select || m_textDraftActive || m_drawing
      || m_annotDragActive || m_selectedIndex < 0
      || m_selectedIndex >= m_document.count()) {
    return;
  }
  Annotation item = m_document.at(m_selectedIndex);
  if (item.locked || !item.visible) { return; }
  if (color) {
    item.color = m_annotationColor;
  } else {
    item.width = m_annotationWidth;
  }
  if (m_toolbar.isWidthDragging() && !color) {
    // Preview while the slider moves. A release commits a single undoable
    // change.
    auto preview             = m_document.items();
    preview[m_selectedIndex] = item;
    m_composedSelection      = renderAnnotations(frozenSelection(), preview);
    return;
  }
  if (item == m_document.at(m_selectedIndex)) {
    refreshComposed();
    return;
  }
  m_document.update(m_selectedIndex, item);
  refreshComposed();
  emit annotationsChanged();
}

void Overlay::setAnnotationColor(const QColor& color) {
  if (!color.isValid()) { return; }
  m_annotationColor = color;
  updateSelectedStyle(true);
  SS_INFO() << "[overlay] annotation color:" << color.name();
  update();
}

void Overlay::setAnnotationWidth(int width) {
  const int bounded = qBound(minWidth(), width, maxWidth());
  m_annotationWidth = bounded;
  updateSelectedStyle(false);
  if (m_textDraftActive) {
    QGuiApplication::inputMethod()->update(Qt::ImCursorRectangle);
  }
  SS_INFO() << "[overlay] annotation width:" << m_annotationWidth << "px";
  update();
}

Annotation Overlay::makeAnnotation(ToolKind kind, const QPointF& at) const {
  Annotation annotation
      = AnnotationInteraction::makeInitialAnnotation(kind,
                                                     at,
                                                     m_annotationColor,
                                                     m_annotationWidth);
  if (annotation.points.size() == 1
      && AnnotationInteraction::isFreehandTool(kind)) {
    annotation.points.append(at);
  }
  return annotation;
}

int Overlay::nextNumber() const {
  const QString text = AnnotationInteraction::nextNumberText(m_document);
  return text.isEmpty() ? 99999999 : qBound(1, text.toInt(), 99999999);
}

int Overlay::hitAnnotation(const QPointF& imagePos) const {
  return AnnotationInteraction::hitAnnotation(m_document,
                                              imagePos,
                                              kHitTolerance,
                                              false,
                                              m_currentTool);
}

int Overlay::copyHit(const QPointF& imagePos) const {
  return AnnotationInteraction::hitAnnotation(m_document,
                                              imagePos,
                                              kHitTolerance,
                                              true,
                                              m_currentTool);
}

void Overlay::syncSelectedStyle() {
  if (m_currentTool != ToolKind::Select || m_selectedIndex < 0
      || m_selectedIndex >= m_document.count()) {
    return;
  }
  const auto& item  = m_document.at(m_selectedIndex);
  m_annotationColor = item.color;
  m_annotationWidth = qBound(minWidth(), item.width, maxWidth());
}

void Overlay::applyLayerKey(int key) {
  if (m_drawing || m_annotDragActive || m_textDraftActive || m_selectionDrag
      || m_selectedIndex < 0 || m_selectedIndex >= m_document.count()) {
    return;
  }
  if (key == Qt::Key_D) {
    m_selectedIndex = m_document.duplicateLayer(m_selectedIndex);
  } else {
    const int next = m_selectedIndex + (key == Qt::Key_BracketLeft ? -1 : 1);
    if (!m_document.moveLayer(m_selectedIndex, next)) { return; }
    m_selectedIndex = next;
  }
  refreshComposed();
  update();
  emit annotationsChanged();
}

int Overlay::hitHandle(int index, const QPointF& imagePos) const {
  return AnnotationInteraction::hitHandle(m_document,
                                          index,
                                          imagePos,
                                          kHandleRadius);
}

bool Overlay::coveredByEffect(int from) const {
  return AnnotationInteraction::isCoveredByRegionEffect(m_document, from);
}

void Overlay::annotationPress(const QPointF& local, Qt::MouseButton button) {
  const QPointF imagePos = toImage(local);
  m_pressImagePos        = imagePos;

  if (button == Qt::RightButton) {
    if (m_polylineActive) {
      m_polylineActive = false;
      m_drawing        = false;
      if (m_draft.points.size() >= 2) {
        commitDraft();
      } else {
        m_draft = Annotation();
        update();
      }
      return;
    }
    // Right-click cancels any transient draft/drag/selection first, then exits
    // (same as Esc).
    if (!cancelTransient()) { emit annotationCancelled(); }
    return;
  }
  if (button != Qt::LeftButton) { return; }

  if (m_textDraftActive) {
    commitTextDraft();  // Clicking elsewhere commits the active text draft.
  }

  m_protectedDrag = m_duplicateDrag = false;
  if (m_copyGesture) {
    const int index = copyHit(imagePos);
    if (index < 0) { return; }
    m_selectedIndex = index;
    m_duplicateDrag = m_annotDragActive = true;
    m_protectedDrag                     = coveredByEffect(index);
    m_handleIndex                       = -1;
    m_draft = m_dragOriginal = m_document.at(index);
    setCursor(Qt::DragCopyCursor);
    update();
    return;
  }
  if (m_currentTool == ToolKind::Select) {
    m_handleIndex = hitHandle(m_selectedIndex, imagePos);
    if (m_handleIndex >= 0) {
      m_annotDragActive = true;
      m_dragOriginal    = m_document.at(m_selectedIndex);
      m_draft           = m_dragOriginal;
      m_protectedDrag   = coveredByEffect(m_selectedIndex);
      if (!m_protectedDrag) { refreshComposed(m_selectedIndex); }
      update();
      return;
    }
    const int index = hitAnnotation(imagePos);
    m_selectedIndex = index;
    syncSelectedStyle();
    if (index >= 0) {
      m_annotDragActive = true;
      m_handleIndex     = -1;
      m_dragOriginal    = m_document.at(index);
      m_draft           = m_dragOriginal;
      m_protectedDrag   = coveredByEffect(index);
      if (!m_protectedDrag) { refreshComposed(index); }
    }
    update();
    return;
  }

  if (m_currentTool == ToolKind::Text) {
    beginTextDraft(imagePos);
    SS_INFO()
        << "[overlay] started text draft (Enter to commit, Esc to cancel)";
    return;
  }

  if (m_currentTool == ToolKind::Number) {
    Annotation badge = makeAnnotation(ToolKind::Number, imagePos);
    badge.points     = {imagePos};
    badge.text       = QString::number(nextNumber());
    m_document.add(badge);
    m_selectedIndex = m_document.count() - 1;
    refreshComposed();
    SS_INFO() << "[overlay] added annotation:" << toolName(badge.kind)
              << "total=" << m_document.count();
    update();
    return;
  }

  if (m_currentTool == ToolKind::Polyline) {
    if (!m_polylineActive) {
      m_draft          = makeAnnotation(ToolKind::Polyline, imagePos);
      m_draft.points   = {imagePos};
      m_polylineActive = true;
      m_drawing        = true;
    } else {
      m_draft.points.append(imagePos);
    }
    update();
    return;
  }

  m_draft   = makeAnnotation(m_currentTool, imagePos);
  m_drawing = true;
  update();
}

void Overlay::annotationMove(const QPointF& local) {
  if (!m_drawing && !m_annotDragActive) { return; }
  if (m_polylineActive) {
    update();
    return;
  }
  const QPointF imagePos = toImage(local);
  if (m_drawing) {
    if (m_polylineActive) {
      return;  // Polylines are built vertex by vertex and finished with
               // right-click, double-click, or Enter.
    }
    if ((m_draft.kind == ToolKind::Pen || m_draft.kind == ToolKind::Highlight)
        && m_lockAxis) {
      const QPointF snapped
          = AnnotationInteraction::constrainAngle(m_pressImagePos,
                                                  imagePos,
                                                  45.0);
      m_draft.points = {m_pressImagePos, snapped};
    } else if (AnnotationInteraction::isFreehandTool(m_draft.kind)) {
      if (QLineF(m_draft.points.last(), imagePos).length() >= 1.5) {
        m_draft.points.append(imagePos);
      }
    } else if (m_draft.points.size() >= 2) {
      m_draft.points[1] = imagePos;
    }
    update();
    return;
  }

  m_draft = m_dragOriginal;
  if (m_handleIndex >= 0) {
    m_draft.moveHandle(m_handleIndex, imagePos);
  } else {
    const QPointF target
        = m_lockAxis
              ? AnnotationInteraction::constrainAxis(m_pressImagePos, imagePos)
              : imagePos;
    m_draft.translate(target - m_pressImagePos);
  }
  update();
}

void Overlay::annotationRelease(const QPointF& local, Qt::MouseButton button) {
  if (button != Qt::LeftButton) { return; }
  const QPointF imagePos = toImage(local);

  if (m_drawing) {
    if (m_polylineActive) {
      return;  // Polylines are built vertex by vertex and finished with
               // right-click, double-click, or Enter.
    }
    if ((m_draft.kind == ToolKind::Pen || m_draft.kind == ToolKind::Highlight)
        && m_lockAxis) {
      const QPointF snapped
          = AnnotationInteraction::constrainAngle(m_pressImagePos,
                                                  imagePos,
                                                  45.0);
      m_draft.points = {m_pressImagePos, snapped};
    } else if (AnnotationInteraction::isFreehandTool(m_draft.kind)) {
      m_draft.points.append(imagePos);
    } else if (m_draft.points.size() >= 2) {
      m_draft.points[1] = imagePos;
    }
    m_drawing = false;
    commitDraft();
    return;
  }

  if (m_annotDragActive) {
    if (imagePos != m_pressImagePos || m_handleIndex < 0) {
      annotationMove(local);
    } else {
      m_draft = m_dragOriginal;
    }
    m_protectedDrag = m_annotDragActive = false;
    const int index                     = m_selectedIndex;
    m_handleIndex                       = -1;
    if (index >= 0 && m_draft.isValid()) {
      if (m_duplicateDrag) {
        if (m_draft != m_dragOriginal) {
          const auto offset
              = m_draft.points.first() - m_dragOriginal.points.first();
          m_selectedIndex = m_document.duplicateLayer(index, offset);
        }
        m_duplicateDrag = false;
        setCursor(m_currentTool == ToolKind::Select ? Qt::ArrowCursor
                                                    : Qt::CrossCursor);
      } else {
        m_document.update(index, m_draft);
      }
      syncSelectedStyle();
      if (m_draft != m_dragOriginal) { emit annotationsChanged(); }
      SS_INFO() << "[overlay] transformed annotation:"
                << toolName(m_draft.kind);
    }
    m_draft = Annotation();
    refreshComposed();
    update();
  }
}

void Overlay::commitDraft() {
  if (m_draft.isValid()) {
    m_document.add(m_draft);
    m_selectedIndex = m_document.count() - 1;
    refreshComposed();
    SS_INFO() << "[overlay] added annotation:" << toolName(m_draft.kind)
              << "total=" << m_document.count();
  }
  m_draft = Annotation();
  update();
}

bool Overlay::cancelTransient() {
  if (m_toolbar.isWidthDragging()) {
    m_toolbar.endWidthDrag();
    m_annotationWidth = m_toolbar.originalWidth();
    refreshComposed();
    update();
    return true;
  }
  if (m_selectionDrag) {
    m_selectionDrag = false;
    m_grip          = Grip::None;
    update();
    return true;
  }
  if (m_textDraftActive) {
    clearTextDraft();
    refreshComposed();
    update();
    return true;
  }
  if (m_drawing || m_polylineActive || m_annotDragActive) {
    m_drawing        = false;
    m_polylineActive = false;
    if (m_duplicateDrag) {
      setCursor(m_currentTool == ToolKind::Select ? Qt::ArrowCursor
                                                  : Qt::CrossCursor);
    }
    m_protectedDrag = m_duplicateDrag = m_annotDragActive = false;
    m_draft                                               = Annotation();
    m_handleIndex                                         = -1;
    refreshComposed();
    update();
    return true;
  }
  if (m_selectedIndex >= 0) {
    m_selectedIndex = -1;
    update();
    return true;
  }
  return false;
}

void Overlay::beginTextDraft(const QPointF& anchor, int editIndex) {
  clearTextDraft();
  m_textDraftActive = true;
  m_textAnchor      = anchor;
  m_textEditIndex   = editIndex;
  if (editIndex >= 0
      && AnnotationInteraction::isTextObscuredByRegionEffect(m_document,
                                                             editIndex)) {
    clearTextDraft();
    showNotice(
        i18n::tr("Text overlaps a mosaic/blur region; please adjust in the "
                 "Layer Editor"));
    return;
  }
  if (editIndex >= 0) {
    m_textDraft  = m_document.at(editIndex).text;
    m_textCursor = m_textDraft.size();
    refreshComposed(editIndex);
  }
  setAttribute(Qt::WA_InputMethodEnabled);
  setFocus(Qt::MouseFocusReason);
  updateTextDraft();
}

void Overlay::clearTextDraft() {
  if (!m_textDraftActive) { return; }
  m_textDraftActive = false;
  m_textDraft.clear();
  m_textCursor    = 0;
  m_textEditIndex = -1;
  m_preedit.clear();
  m_preeditCursor        = 0;
  m_preeditCursorVisible = true;
  if (hasFocus()) { QGuiApplication::inputMethod()->reset(); }
  setAttribute(Qt::WA_InputMethodEnabled, false);
}

void Overlay::updateTextDraft() {
  QGuiApplication::inputMethod()->update(Qt::ImQueryInput);
  update();
}

void Overlay::replaceDraftText(QString text, int start, int length) {
  // Text annotations are single-line; flatten pasted line breaks into spaces.
  text.replace(QStringLiteral("\r\n"), QStringLiteral(" "));
  text.replace(u'\n', u' ').replace(u'\r', u' ').replace(u'\t', u' ');
  const qsizetype offset = qsizetype(m_textCursor) + start;
  const auto      from   = qBound<qsizetype>(0, offset, m_textDraft.size());
  const auto to = qBound<qsizetype>(from, offset + length, m_textDraft.size());
  if (text.size()
      > kMaxAnnotationTextLength - (m_textDraft.size() - (to - from))) {
    showNotice(i18n::tr("Text is too long; please keep each text annotation "
                        "within %1 characters")
                   .arg(kMaxAnnotationTextLength));
    return;
  }
  m_textDraft.replace(from, to - from, text);
  m_textCursor = from + text.size();
}

void Overlay::inputMethodEvent(QInputMethodEvent* event) {
  if (!m_textDraftActive) {
    event->ignore();
    return;
  }
  if (!event->commitString().isEmpty() || event->replacementLength() != 0) {
    replaceDraftText(event->commitString(),
                     event->replacementStart(),
                     event->replacementLength());
  }
  // Preedit text is preview-only and must not enter the document or
  // surrounding-text IME queries.
  m_preedit              = event->preeditString();
  m_preeditCursor        = m_preedit.size();
  m_preeditCursorVisible = true;
  for (const auto& attribute : event->attributes()) {
    if (attribute.type == QInputMethodEvent::Cursor) {
      m_preeditCursor = qBound(0, attribute.start, int(m_preedit.size()));
      m_preeditCursorVisible = attribute.length != 0;
    }
  }
  event->accept();
  updateTextDraft();
}

QRectF Overlay::draftCursorRect() const {
  const QFontMetricsF metrics(
      makeAnnotation(ToolKind::Text, m_textAnchor).textFont());
  const QString before
      = m_textDraft.left(m_textCursor) + m_preedit.left(m_preeditCursor);
  return QRectF(
      m_textAnchor + QPointF(metrics.horizontalAdvance(before) + 1, 0),
      QSizeF(1, metrics.height()));
}

QVariant Overlay::inputMethodQuery(Qt::InputMethodQuery query) const {
  if (query == Qt::ImEnabled) { return m_textDraftActive; }
  if (m_textDraftActive) {
    switch (query) {
      case Qt::ImCursorRectangle:
      case Qt::ImAnchorRectangle:
        return draftCursorRect().translated(localSelectionRect().topLeft());
      case Qt::ImFont:
        return makeAnnotation(ToolKind::Text, m_textAnchor).textFont();
      case Qt::ImCursorPosition:
      case Qt::ImAnchorPosition:
      case Qt::ImAbsolutePosition:
        return m_textCursor;
      case Qt::ImSurroundingText:
        return m_textDraft;
      case Qt::ImTextBeforeCursor:
        return m_textDraft.left(m_textCursor);
      case Qt::ImTextAfterCursor:
        return m_textDraft.mid(m_textCursor);
      case Qt::ImCurrentSelection:
        return QString();
      default:
        break;
    }
  }
  return QWidget::inputMethodQuery(query);
}

void Overlay::commitTextDraft() {
  if (!m_textDraftActive) { return; }
  if (!m_preedit.isEmpty() && hasFocus()) {
    QGuiApplication::inputMethod()->commit();
  }
  const QString text      = m_textDraft;
  const int     editIndex = m_textEditIndex;
  clearTextDraft();

  if (!text.trimmed().isEmpty()) {
    Annotation annotation;
    annotation.kind  = ToolKind::Text;
    annotation.text  = text;
    annotation.color = m_annotationColor;
    annotation.width = m_annotationWidth;
    if (editIndex >= 0 && editIndex < m_document.count()) {
      annotation.points = {m_document.at(editIndex).points.value(0)};
      m_document.update(editIndex, annotation);
      m_selectedIndex = editIndex;
    } else {
      annotation.points = {m_textAnchor};
      m_document.add(annotation);
      m_selectedIndex = m_document.count() - 1;
    }
    refreshComposed();
    SS_INFO() << "[overlay] committed text annotation, total="
              << m_document.count();
  } else if (editIndex >= 0) {
    refreshComposed();
  }
  update();
}

void Overlay::undoAnnotation() {
  if (m_drawing || m_annotDragActive || m_textDraftActive) {
    cancelTransient();  // Cancel in-progress operation first to avoid
                        // inconsistent state.
    return;
  }
  if (!m_document.undo(&m_selectedIndex)) {
    SS_INFO() << "[overlay] nothing to undo";
    return;
  }
  syncSelectedStyle();
  refreshComposed();
  update();
  emit annotationsChanged();
  SS_INFO() << "[overlay] undo, remaining annotations=" << m_document.count();
}

void Overlay::redoAnnotation() {
  if (m_drawing || m_annotDragActive || m_textDraftActive) {
    cancelTransient();
    return;
  }
  if (!m_document.redo(&m_selectedIndex)) {
    SS_INFO() << "[overlay] nothing to redo";
    return;
  }
  syncSelectedStyle();
  refreshComposed();
  update();
  emit annotationsChanged();
  SS_INFO() << "[overlay] redo, annotations=" << m_document.count();
}

void Overlay::deleteSelectedAnnotation() {
  if (m_selectedIndex < 0 || m_selectedIndex >= m_document.count()) { return; }
  const QString name = toolName(m_document.at(m_selectedIndex).kind);
  m_document.removeAt(m_selectedIndex);
  m_selectedIndex = -1;
  refreshComposed();
  update();
  emit annotationsChanged();
  SS_INFO() << "[overlay] deleted annotation:" << name
            << "remaining=" << m_document.count();
}

QImage Overlay::renderSelection(const QImage& source) const {
  // Export/copy and preview share renderAnnotations() directly.
  return renderAnnotations(source, m_document.items());
}

LayeredImage Overlay::layeredCapture() const {
  LayeredImage result;
  if (m_externalCaptureProvider && !m_selection.logicalRect.isEmpty()
      && !QRectF(m_virtualGeometry).contains(m_selection.logicalRect)) {
    const CaptureImage ext = m_externalCaptureProvider(m_selection.logicalRect);
    if (ext.ok()) {
      result.scale  = ext.scale > 0.0 ? ext.scale : 1.0;
      result.base   = ext.image;
      result.layers = m_document;
      return result;
    }
  }
  result.scale       = m_frozenScale;
  const QRectF local = localSelectionRect();
  if (local.width() <= 0.0 || local.height() <= 0.0) { return result; }
  const int   x1     = qRound(local.left() * result.scale);
  const int   y1     = qRound(local.top() * result.scale);
  const int   x2     = qMax(x1 + 1, qRound(local.right() * result.scale));
  const int   y2     = qMax(y1 + 1, qRound(local.bottom() * result.scale));
  const QRect pixels = QRect(x1, y1, x2 - x1, y2 - y1)
                           .intersected(m_frozenPhysicalFrame.rect());
  if (!pixels.isEmpty()) {
    result.base   = pixels == m_frozenPhysicalFrame.rect()
                        ? m_frozenPhysicalFrame
                        : m_frozenPhysicalFrame.copy(pixels);
    result.layers = m_document;
  }
  return result;
}

void Overlay::drawSyntheticCursor(QPainter& painter, const QPointF& pos) const {
  painter.save();
  painter.setRenderHint(QPainter::Antialiasing, true);
  QPainterPath arrow;
  arrow.moveTo(pos);
  arrow.lineTo(pos + QPointF(0, 18));
  arrow.lineTo(pos + QPointF(4.5, 13.5));
  arrow.lineTo(pos + QPointF(8.5, 20.5));
  arrow.lineTo(pos + QPointF(11.0, 19.0));
  arrow.lineTo(pos + QPointF(7.2, 12.2));
  arrow.lineTo(pos + QPointF(13.0, 12.2));
  arrow.closeSubpath();
  painter.setPen(
      QPen(Qt::white, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
  painter.setBrush(QColor(20, 20, 24));
  painter.drawPath(arrow);
  painter.restore();
}

CaptureImage Overlay::annotatedCapture() const {
  CaptureImage       result;
  const LayeredImage layered = layeredCapture();
  result.scale               = layered.scale;
  QImage rendered            = layered.render();
  if (!rendered.isNull() && m_includeCursor && m_syntheticCursorPos.x() >= 0.0
      && m_syntheticCursorPos.y() >= 0.0) {
    const QRectF local = localSelectionRect();
    if (local.contains(m_syntheticCursorPos)) {
      QPainter p(&rendered);
      p.scale(result.scale, result.scale);
      drawSyntheticCursor(p, m_syntheticCursorPos - local.topLeft());
    }
  }
  if (!rendered.isNull()) {
    rendered = applyCapturePostProcess(rendered, m_selection, result.scale);
  }
  result.image = rendered;
  if (result.image.isNull()) {
    result.error = i18n::tr("Frozen selection image is empty");
  }
  return result;
}

const QImage& Overlay::frozenSelection() const {
  if (m_frozenSelection.isNull()) {
    if (m_externalCaptureProvider && !m_selection.logicalRect.isEmpty()
        && !QRectF(m_virtualGeometry).contains(m_selection.logicalRect)) {
      const CaptureImage ext
          = m_externalCaptureProvider(m_selection.logicalRect);
      if (ext.ok()) {
        const QSize logicalSize(
            qMax(1, qRound(m_selection.logicalRect.width())),
            qMax(1, qRound(m_selection.logicalRect.height())));
        m_frozenSelection = ext.image.size() == logicalSize
                                ? ext.image
                                : ext.image.scaled(logicalSize,
                                                   Qt::IgnoreAspectRatio,
                                                   Qt::SmoothTransformation);
        m_frozenSelection.setDevicePixelRatio(1);
      }
    } else if (!m_frozenFrame.isNull()) {
      const QRect crop = localSelectionRect().toAlignedRect().intersected(
          m_frozenFrame.rect());
      if (!crop.isEmpty()) {
        m_frozenSelection = crop == m_frozenFrame.rect()
                                ? m_frozenFrame
                                : m_frozenFrame.copy(crop);
      }
    }
  }
  return m_frozenSelection;
}

void Overlay::refreshComposed(int skipIndex) {
  if (!m_document.count() || frozenSelection().isNull()) {
    m_composedSelection = QImage();
    return;
  }
  if (skipIndex < 0) {
    // Preview uses the exact same renderAnnotations() output as export.
    m_composedSelection
        = renderAnnotations(m_frozenSelection, m_document.items());
    return;
  }
  QVector<Annotation> items = m_document.items();
  if (skipIndex < items.size()) { items.removeAt(skipIndex); }
  m_composedSelection = renderAnnotations(m_frozenSelection, items);
}

void Overlay::drawAnnotations(QPainter&     painter,
                              const QRectF& selection) const {
  painter.save();
  painter.setClipRect(selection);
  painter.setRenderHint(QPainter::Antialiasing, true);

  if (!m_composedSelection.isNull()) {
    painter.drawImage(selection.topLeft(), m_composedSelection);
  }

  // Draft preview: initial polyline vertex, region-effect outline, or live
  // vector shape.
  if (m_polylineActive && m_draft.points.size() == 1) {
    painter.save();
    painter.translate(selection.topLeft());
    painter.setPen(QPen(m_draft.color, qMax(1.5, double(m_draft.width) * 0.5)));
    painter.setBrush(Qt::white);
    painter.drawEllipse(m_draft.points.first(), 4.0, 4.0);
    painter.restore();
  } else if (m_draft.isValid()) {
    if (isRegionEffect(m_draft.kind) || m_protectedDrag) {
      // Keep the last complete composite intact when a lifted layer
      // could reveal redacted text. Only draw the prospective outline.
      if (isRegionEffect(m_draft.kind)) {
        const auto box
            = QRectF(m_draft.points.first(), m_draft.points.at(1)).normalized();
        const auto initial = m_dragOriginal.isValid() && m_annotDragActive
                                 ? QRectF(m_dragOriginal.points.first(),
                                          m_dragOriginal.points.at(1))
                                       .normalized()
                                 : QRectF();
        painter.save();
        painter.translate(selection.topLeft());
        QPainterPath pending;
        pending.addRect(box);
        if (!initial.isEmpty()) {
          QPainterPath old;
          old.addRect(initial);
          pending = pending.subtracted(old);
        }
        painter.fillPath(pending, QColor(64, 72, 86));
        painter.restore();
      }
      painter.setBrush(Qt::NoBrush);
      painter.setPen(QPen(QColor(255, 255, 255, 180), 1.0, Qt::DashLine));
      painter.drawRect(m_draft.bounds().translated(selection.topLeft()));
    } else {
      painter.save();
      painter.translate(selection.topLeft());
      m_draft.draw(painter);
      painter.restore();
    }
  }

  if (m_textDraftActive) {
    painter.save();
    painter.translate(selection.topLeft());
    drawTextDraft(painter);
    painter.restore();
  }

  if (m_selectedIndex >= 0 && !m_annotDragActive && !m_drawing
      && !m_textDraftActive && m_selectedIndex < m_document.count()) {
    painter.save();
    painter.translate(selection.topLeft());
    drawAnnotationSelection(painter, m_document.at(m_selectedIndex));
    painter.restore();
  }

  painter.restore();
}

void Overlay::drawAnnotationSelection(QPainter&         painter,
                                      const Annotation& annotation) const {
  const QRectF bounds = annotation.bounds();
  painter.setBrush(Qt::NoBrush);
  painter.setPen(QPen(kAccent, 1.0, Qt::DashLine));
  painter.drawRect(bounds);

  painter.setPen(QPen(QColor(255, 255, 255), 1.0));
  painter.setBrush(kAccent);
  for (const QPointF& handle : annotation.handles()) {
    painter.drawEllipse(handle, kHandleRadius, kHandleRadius);
  }
}

void Overlay::drawTextDraft(QPainter& painter) const {
  Annotation preview;
  preview.kind   = ToolKind::Text;
  preview.points = {m_textAnchor};
  preview.text   = m_textDraft;
  preview.text.insert(m_textCursor, m_preedit);
  preview.color = m_annotationColor;
  preview.width = m_annotationWidth;
  preview.draw(painter);  // Same rendering path as committed text for WYSIWYG.

  painter.setPen(QPen(m_annotationColor, 1.5));
  const QRectF cursor = draftCursorRect();
  if (!m_preedit.isEmpty()) {
    const QFontMetricsF metrics(preview.textFont());
    const double        x
        = m_textAnchor.x()
          + metrics.horizontalAdvance(m_textDraft.left(m_textCursor));
    painter.drawLine(
        QPointF(x, cursor.bottom()),
        QPointF(x + metrics.horizontalAdvance(m_preedit), cursor.bottom()));
  }
  if (m_preeditCursorVisible) {
    painter.drawLine(cursor.topLeft(), cursor.bottomLeft());
  }
}

QString Overlay::annotationStatus() const {
  return i18n::tr(
             "Annotations=%1 Selected=%2 Drawing=%3 Dragging=%4 TextDraft=%5 "
             "SelectionImg=%6x%7 Color=%8 Thickness=%9 Panel=%10")
      .arg(m_document.count())
      .arg(m_selectedIndex)
      .arg(m_drawing ? 1 : 0)
      .arg(m_annotDragActive ? 1 : 0)
      .arg(m_textDraftActive ? 1 : 0)
      .arg(qRound(localSelectionRect().width()))
      .arg(qRound(localSelectionRect().height()))
      .arg(m_annotationColor.name())
      .arg(m_annotationWidth)
      .arg(OverlayToolbar::panelName(m_toolbar.openPanel()));
}

void Overlay::trackSample(const QPointF& local) {
  if (!hasFrozenFrame() || m_intent != Intent::Screenshot) { return; }
  if (m_loupe.track(local, m_frozenPhysicalFrame, m_frozenScale)) { update(); }
}

bool Overlay::handleSampleKey(QKeyEvent* event) {
  const auto res
      = m_loupe.handleKey(event,
                          m_frozenPhysicalFrame,
                          m_selectionDrag || m_annotDragActive,
                          isAnnotating() && m_currentTool != ToolKind::Select);
  switch (res.outcome) {
    case OverlayLoupe::KeyOutcome::Ignored:
      return false;
    case OverlayLoupe::KeyOutcome::Consumed:
      return true;
    case OverlayLoupe::KeyOutcome::Updated:
      if (!res.notice.isEmpty()) {
        showNotice(res.notice);
      } else {
        update();
      }
      return true;
    case OverlayLoupe::KeyOutcome::ApplyColor:
      setAnnotationColor(res.pickedColor);
      return true;
    case OverlayLoupe::KeyOutcome::CopiedAndClose:
      // Reuse the cancel flow so the full selection image is not subsequently
      // written to clipboard.
      if (isAnnotating()) {
        emit annotationCancelled();
      } else {
        emit selectionCancelled();
      }
      return true;
  }
  return false;
}

void Overlay::drawInfoBox(QPainter&      painter,
                          const QPoint&  anchor,
                          const QString& title,
                          const QString& detail) const {
  const QFontMetrics metrics(painter.font());
  const int          textWidth = qMin(qMax(1, width() - 28),
                                      qMax(metrics.horizontalAdvance(title),
                                           metrics.horizontalAdvance(detail)));
  const int          boxHeight = metrics.height() * 2 + 16;
  const QRect box(qBound(4, anchor.x(), qMax(4, width() - textWidth - 24)),
                  qBound(4, anchor.y(), qMax(4, height() - boxHeight - 4)),
                  textWidth + 20,
                  boxHeight);
  painter.setPen(Qt::NoPen);
  painter.setBrush(QColor(0, 0, 0, 200));
  painter.drawRoundedRect(box, 6, 6);
  painter.setPen(QColor(255, 255, 255));
  painter.drawText(box.adjusted(10, 6, -10, 0),
                   Qt::AlignLeft | Qt::AlignTop,
                   metrics.elidedText(title, Qt::ElideRight, textWidth));
  painter.setPen(QColor(200, 200, 200));
  painter.drawText(box.adjusted(10, 6 + metrics.height(), -10, 0),
                   Qt::AlignLeft | Qt::AlignTop,
                   metrics.elidedText(detail, Qt::ElideRight, textWidth));
}

void Overlay::showNotice(const QString& text) {
  m_notice = text;
  m_noticeTimer.start(1900);
  update();
}

}  // namespace pinpix
