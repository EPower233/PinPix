#include "editor/AnnotationInteraction.h"

#include <QLineF>
#include <QtMath>

#include <cmath>
#include <limits>

namespace pinpix::AnnotationInteraction {

bool isInteractive(const Annotation& item) {
  return item.visible && !item.locked && item.opacity > 0;
}

bool isFreehandTool(ToolKind kind) {
  return kind == ToolKind::Pen || kind == ToolKind::Highlight
         || kind == ToolKind::Eraser || kind == ToolKind::Inpaint;
}

bool canDuplicateOnAltDrag(ToolKind kind) {
  return kind == ToolKind::Rectangle || kind == ToolKind::Ellipse
         || kind == ToolKind::Arrow || kind == ToolKind::Text;
}

int hitAnnotation(const AnnotationDocument& document,
                  const QPointF&            imagePos,
                  double                    tolerance,
                  bool                      forCopy,
                  ToolKind                  activeTool) {
  for (int i = document.count() - 1; i >= 0; --i) {
    const Annotation& item = document.at(i);
    if (!isInteractive(item)) { continue; }
    if (forCopy) {
      if (activeTool != ToolKind::Select && activeTool != item.kind) {
        continue;
      }
      if (item.kind == ToolKind::Rectangle || item.kind == ToolKind::Ellipse) {
        // Alt-drag may start inside hollow shapes; normal selection respects
        // stroke and fill.
        Annotation solid = item;
        solid.filled     = true;
        if (solid.hitTest(imagePos, tolerance)) { return i; }
        continue;
      }
      if (!canDuplicateOnAltDrag(item.kind)) { continue; }
    }
    if (item.hitTest(imagePos, tolerance)) { return i; }
  }
  return -1;
}

int hitHandle(const AnnotationDocument& document,
              int                       index,
              const QPointF&            imagePos,
              double                    handleRadius) {
  if (index < 0 || index >= document.count()) { return -1; }
  const Annotation& item = document.at(index);
  if (!isInteractive(item)) { return -1; }
  const QVector<QPointF> handles = item.handles();
  int                    nearest = -1;
  double                 best    = handleRadius;
  for (int i = 0; i < handles.size(); ++i) {
    const double distance = QLineF(handles.at(i), imagePos).length();
    if (distance <= best) {
      nearest = i;
      best    = distance;
    }
  }
  return nearest;
}

bool isCoveredByRegionEffect(const AnnotationDocument& document,
                             int                       fromIndex) {
  if (fromIndex < 0) { return false; }
  for (int i = fromIndex; i < document.count(); ++i) {
    const auto& item = document.at(i);
    if (item.visible && item.opacity > 0 && isRegionEffect(item.kind)) {
      return true;
    }
  }
  return false;
}

bool isTextObscuredByRegionEffect(const AnnotationDocument& document,
                                  int                       textIndex) {
  if (textIndex < 0 || textIndex >= document.count()) { return false; }
  const QRectF bounds = document.at(textIndex).bounds();
  for (int i = textIndex + 1; i < document.count(); ++i) {
    const auto& above = document.at(i);
    if (above.visible && above.opacity > 0 && isRegionEffect(above.kind)
        && above.bounds().intersects(bounds)) {
      return true;
    }
  }
  return false;
}

QPointF constrainAxis(const QPointF& origin, const QPointF& current) {
  const QPointF delta = current - origin;
  if (qAbs(delta.x()) >= qAbs(delta.y())) {
    return QPointF(current.x(), origin.y());
  }
  return QPointF(origin.x(), current.y());
}

QPointF constrainAngle(const QPointF& origin,
                       const QPointF& current,
                       double         stepDegrees) {
  const QPointF d   = current - origin;
  const double  len = std::hypot(d.x(), d.y());
  if (len < 1e-3 || stepDegrees <= 0.0) { return current; }
  const double stepRad = qDegreesToRadians(stepDegrees);
  const double snapped
      = std::round(std::atan2(d.y(), d.x()) / stepRad) * stepRad;
  return origin + QPointF(std::cos(snapped) * len, std::sin(snapped) * len);
}

QString nextNumberText(const AnnotationDocument& document,
                       bool*                     overflow,
                       NumberStyle               style) {
  if (overflow) { *overflow = false; }
  quint64 largest = 0;
  quint64 count   = 0;
  for (const auto& item : document.items()) {
    if (item.kind == ToolKind::Number) {
      ++count;
      bool          ok = false;
      const quint64 v  = item.text.toULongLong(&ok);
      if (ok) { largest = qMax(largest, v); }
    }
  }
  const quint64 base
      = (style == NumberStyle::Decimal) ? largest : qMax(largest, count);
  if (base == std::numeric_limits<quint64>::max()) {
    if (overflow) { *overflow = true; }
    return {};
  }
  return formatNumberLabel(base + 1, style);
}

Annotation makeInitialAnnotation(ToolKind       kind,
                                 const QPointF& origin,
                                 const QColor&  color,
                                 int            width) {
  Annotation item;
  item.kind   = kind;
  item.color  = color;
  item.width  = width;
  item.points = {origin};
  if (!isFreehandTool(kind) && kind != ToolKind::Text
      && kind != ToolKind::Number && kind != ToolKind::Watermark
      && kind != ToolKind::Polyline) {
    item.points.append(origin);
  }
  return item;
}

}  // namespace pinpix::AnnotationInteraction
