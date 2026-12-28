#include "editor/Annotation.h"

#include <QDateTime>
#include <QFontMetricsF>
#include <QPainterPath>
#include <QPainterPathStroker>
#include <QTransform>
#include <QtMath>
#include "i18n/I18n.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace pinpix {

namespace {

double pointSegmentDistance(const QPointF& point,
                            const QPointF& a,
                            const QPointF& b) {
  const QPointF ab            = b - a;
  const double  lengthSquared = ab.x() * ab.x() + ab.y() * ab.y();
  if (lengthSquared <= 0.0) { return QLineF(point, a).length(); }
  double t = ((point.x() - a.x()) * ab.x() + (point.y() - a.y()) * ab.y())
             / lengthSquared;
  t        = qBound(0.0, t, 1.0);
  const QPointF projection(a.x() + t * ab.x(), a.y() + t * ab.y());
  return QLineF(point, projection).length();
}

double polylineDistance(const QPointF& point, const QVector<QPointF>& points) {
  if (points.isEmpty()) { return std::numeric_limits<double>::max(); }
  if (points.size() == 1) { return QLineF(point, points.first()).length(); }
  double best = std::numeric_limits<double>::max();
  for (int i = 1; i < points.size(); ++i) {
    best = qMin(best,
                pointSegmentDistance(point, points.at(i - 1), points.at(i)));
  }
  return best;
}

QPainterPath smoothPolylinePath(const QVector<QPointF>& points) {
  QPainterPath path;
  if (points.isEmpty()) { return path; }
  path.moveTo(points.first());
  if (points.size() == 2) {
    path.lineTo(points.at(1));
    return path;
  }
  for (int i = 1; i + 1 < points.size(); ++i) {
    const QPointF mid = (points.at(i) + points.at(i + 1)) * 0.5;
    path.quadTo(points.at(i), mid);
  }
  path.lineTo(points.last());
  return path;
}

QPainterPath arrowPath(const Annotation& arrow) {
  if (arrow.points.size() < 2) { return {}; }
  const QPointF start = arrow.points.at(0);
  const QPointF end   = arrow.points.at(1);
  QPainterPath  path(start);
  QPointF       endDir   = end - start;
  QPointF       startDir = start - end;
  if (arrow.points.size() > 2) {
    // Quadratic Bezier passes through handle at t=0.5; arrowheads follow
    // endpoint tangents.
    const QPointF control = 2 * arrow.points.at(2) - (start + end) / 2;
    path.quadTo(control, end);
    if (control != end) { endDir = end - control; }
    if (control != start) { startDir = start - control; }
  } else {
    path.lineTo(end);
  }
  const double length = qMax(12.0, arrow.width * 4.0);
  const double spread = M_PI / 7.0;

  auto addHead = [&](const QPointF& tip, const QPointF& dir) {
    const double angle = std::atan2(dir.y(), dir.x());
    const auto   wing  = [&](double a) {
      return tip - length * QPointF(std::cos(a), std::sin(a));
    };
    path.moveTo(wing(angle - spread));
    path.lineTo(tip);
    path.lineTo(wing(angle + spread));
  };

  addHead(end, endDir);
  if (arrow.arrowStyle == ArrowStyle::Double
      || arrow.arrowStyle == ArrowStyle::Dimension) {
    addHead(start, startDir);
  }

  if (arrow.arrowStyle == ArrowStyle::Dimension) {
    const double len = QLineF(start, end).length();
    if (len > 1.0) {
      const QPointF perp(-(end.y() - start.y()) / len,
                         (end.x() - start.x()) / len);
      const double  tick = qMax(8.0, arrow.width * 2.5);
      path.moveTo(start - perp * tick);
      path.lineTo(start + perp * tick);
      path.moveTo(end - perp * tick);
      path.lineTo(end + perp * tick);
    }
  }
  return path;
}

bool hitsStroke(const QPainterPath& path, const QPointF& point, double radius) {
  QPainterPathStroker stroke;
  stroke.setCapStyle(Qt::RoundCap);
  stroke.setJoinStyle(Qt::RoundJoin);
  stroke.setWidth(2 * radius);
  return stroke.createStroke(path).contains(point);
}

QStringList textLines(QString text) {
  return text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"))
      .replace(QLatin1Char('\r'), QLatin1Char('\n'))
      .split(QLatin1Char('\n'));
}

QTransform rotationTransform(const QRectF& rect, double degrees) {
  if (qFuzzyIsNull(degrees)) { return {}; }
  const QPointF c = rect.center();
  QTransform    t;
  t.translate(c.x(), c.y());
  t.rotate(degrees);
  t.translate(-c.x(), -c.y());
  return t;
}

QRectF pointsBoundingRect(const QVector<QPointF>& points) {
  if (points.isEmpty()) { return {}; }
  QRectF rect(points.first(), points.first());
  for (const QPointF& p : points) {
    rect.setLeft(qMin(rect.left(), p.x()));
    rect.setRight(qMax(rect.right(), p.x()));
    rect.setTop(qMin(rect.top(), p.y()));
    rect.setBottom(qMax(rect.bottom(), p.y()));
  }
  return rect;
}

}  // namespace

QString toolName(ToolKind kind) {
  switch (kind) {
    case ToolKind::Select:
      return i18n::tr("Select");
    case ToolKind::Arrow:
      return i18n::tr("Arrow");
    case ToolKind::Rectangle:
      return i18n::tr("Rectangle");
    case ToolKind::Ellipse:
      return i18n::tr("Ellipse");
    case ToolKind::Pen:
      return i18n::tr("Pen");
    case ToolKind::Text:
      return i18n::tr("Text");
    case ToolKind::Highlight:
      return i18n::tr("Highlight");
    case ToolKind::Blur:
      return i18n::tr("Blur");
    case ToolKind::Mosaic:
      return i18n::tr("Mosaic");
    case ToolKind::Number:
      return i18n::tr("Step Number");
    case ToolKind::Polyline:
      return i18n::tr("Polyline");
    case ToolKind::Spotlight:
      return i18n::tr("Spotlight");
    case ToolKind::Magnifier:
      return i18n::tr("Magnifier");
    case ToolKind::Watermark:
      return i18n::tr("Watermark");
    case ToolKind::Eraser:
      return i18n::tr("Eraser");
    case ToolKind::Inpaint:
      return i18n::tr("Smart Inpaint");
  }
  return QStringLiteral("?");
}

QString formatNumberLabel(quint64 value, NumberStyle style) {
  const quint64 v = qMax<quint64>(1, value);
  if (style == NumberStyle::Decimal) { return QString::number(v); }
  if (style == NumberStyle::UpperAlpha || style == NumberStyle::LowerAlpha) {
    const char base = (style == NumberStyle::UpperAlpha) ? 'A' : 'a';
    QString    out;
    quint64    n = v;
    while (n > 0) {
      --n;
      out.prepend(QChar::fromLatin1(char(base + (n % 26))));
      n /= 26;
    }
    return out;
  }
  // Roman numerals (1..3999, fallback decimal beyond)
  if (v > 3999) { return QString::number(v); }
  static const QPair<int, const char*> table[] = {{1000, "M"},
                                                  {900, "CM"},
                                                  {500, "D"},
                                                  {400, "CD"},
                                                  {100, "C"},
                                                  {90, "XC"},
                                                  {50, "L"},
                                                  {40, "XL"},
                                                  {10, "X"},
                                                  {9, "IX"},
                                                  {5, "V"},
                                                  {4, "IV"},
                                                  {1, "I"}};
  int                                  rem     = int(v);
  QString                              roman;
  for (const auto& entry : table) {
    while (rem >= entry.first) {
      roman += QLatin1String(entry.second);
      rem -= entry.first;
    }
  }
  return roman;
}

QString expandWatermarkText(const QString& templ) {
  const QDateTime now = QDateTime::currentDateTime();
  const QString   dateTimeStr
      = now.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
  const QString dateStr  = now.toString(QStringLiteral("yyyy-MM-dd"));
  const QString timeStr  = now.toString(QStringLiteral("HH:mm:ss"));
  const QString yearStr  = now.toString(QStringLiteral("yyyy"));
  const QString monthStr = now.toString(QStringLiteral("MM"));
  const QString dayStr   = now.toString(QStringLiteral("dd"));
  const QString hourStr  = now.toString(QStringLiteral("HH"));
  const QString minStr   = now.toString(QStringLiteral("mm"));
  const QString secStr   = now.toString(QStringLiteral("ss"));

  QString out = templ.isEmpty() ? QStringLiteral("PinPix %DATETIME%") : templ;
  out.replace(QStringLiteral("%DATETIME%"), dateTimeStr);
  out.replace(QStringLiteral("%DATE%"), dateStr);
  out.replace(QStringLiteral("%TIME%"), timeStr);
  out.replace(QStringLiteral("%YYYY%"), yearStr);
  out.replace(QStringLiteral("%MM%"), monthStr);
  out.replace(QStringLiteral("%DD%"), dayStr);
  out.replace(QStringLiteral("%HH%"), hourStr);
  out.replace(QStringLiteral("%mm%"), minStr);
  out.replace(QStringLiteral("%ss%"), secStr);
  out.replace(QStringLiteral("{datetime}"), dateTimeStr, Qt::CaseInsensitive);
  out.replace(QStringLiteral("{date}"), dateStr, Qt::CaseInsensitive);
  out.replace(QStringLiteral("{time}"), timeStr, Qt::CaseInsensitive);
  out.replace(QStringLiteral("{yyyy}"), yearStr, Qt::CaseInsensitive);
  out.replace(QStringLiteral("{MM}"), monthStr);
  out.replace(QStringLiteral("{dd}"), dayStr, Qt::CaseInsensitive);
  out.replace(QStringLiteral("{HH}"), hourStr);
  out.replace(QStringLiteral("{mm}"), minStr);
  out.replace(QStringLiteral("{ss}"), secStr, Qt::CaseInsensitive);
  return out;
}

bool Annotation::hasExtendedProperties() const {
  const bool isV2Tool
      = (kind == ToolKind::Polyline || kind == ToolKind::Spotlight
         || kind == ToolKind::Magnifier || kind == ToolKind::Watermark
         || kind == ToolKind::Eraser || kind == ToolKind::Inpaint);
  if (isV2Tool) { return true; }
  return dashed || cornerRadius != 0 || shapeVariant != ShapeVariant::Normal
         || startAngleDeg != 0 || spanAngleDeg != 270
         || !qFuzzyIsNull(rotationDeg) || smoothStroke
         || arrowStyle != ArrowStyle::Single || !fontFamily.isEmpty()
         || textBackground.alpha() != 0 || textOutline.alpha() != 0
         || hasCallout || numberStyle != NumberStyle::Decimal
         || highlightMode != HighlightMode::Freehand || !highlightMultiply
         || brushMode || !qFuzzyCompare(magnifierZoom, 2.5) || !watermarkTiled
         || !qFuzzyCompare(watermarkAngle, -30.0);
}

QFont Annotation::textFont() const {
  QFont font;
  if (!fontFamily.isEmpty()) { font.setFamily(fontFamily); }
  font.setPixelSize(qMax(10, width * 4));
  return font;
}

double Annotation::magnifierSourceRadius() const {
  if (points.size() < 2) { return 24.0; }
  return qMax(10.0, QLineF(points.at(0), points.at(1)).length());
}

QPointF Annotation::magnifierLensCenter() const {
  if (points.size() >= 3) { return points.at(2); }
  if (points.isEmpty()) { return {}; }
  const double r = magnifierSourceRadius();
  return points.at(0) + QPointF(r * (magnifierZoom + 1.4), -r * 0.6);
}

bool Annotation::isValid() const {
  if (kind == ToolKind::Text || kind == ToolKind::Watermark) {
    return !text.trimmed().isEmpty() && !points.isEmpty();
  }
  if (kind == ToolKind::Number) { return !points.isEmpty(); }
  if (points.size() < 2) { return false; }
  if (kind == ToolKind::Pen || kind == ToolKind::Highlight
      || kind == ToolKind::Polyline || kind == ToolKind::Eraser
      || kind == ToolKind::Inpaint) {
    return points.size() >= 2;
  }
  if (kind == ToolKind::Magnifier) {
    return QLineF(points.at(0), points.at(1)).length() >= 4.0;
  }
  if (isRegionEffect(kind) && (brushMode || points.size() > 2)) {
    return points.size() >= 2;
  }
  const QRectF rect = normalizedRect();
  return rect.width() >= 2.0 || rect.height() >= 2.0;
}

QRectF Annotation::normalizedRect() const {
  if (points.size() < 2) { return {}; }
  const QPointF a = points.first();
  const QPointF b = points.at(1);
  return QRectF(QPointF(qMin(a.x(), b.x()), qMin(a.y(), b.y())),
                QPointF(qMax(a.x(), b.x()), qMax(a.y(), b.y())));
}

QRectF Annotation::bounds() const {
  if (kind == ToolKind::Text) {
    if (points.isEmpty()) { return {}; }
    const QFontMetricsF metrics(textFont());
    QPointF baseline = points.first() + QPointF(0, metrics.ascent());
    QRectF  rect;
    for (const QString& line : textLines(text)) {
      rect |= metrics.boundingRect(line).translated(baseline);
      baseline.ry() += metrics.lineSpacing();
    }
    if (textBackground.alpha() > 0) { rect.adjust(-6, -4, 6, 4); }
    if (hasCallout) {
      rect |= QRectF(calloutTarget, calloutTarget).adjusted(-4, -4, 4, 4);
    }
    return rect;
  }
  if (kind == ToolKind::Watermark) {
    if (points.isEmpty()) { return {}; }
    const QFontMetricsF metrics(textFont());
    const QString       expanded = expandWatermarkText(text);
    const QRectF        r        = metrics.boundingRect(expanded).translated(
        points.first() + QPointF(0, metrics.ascent()));
    return r.adjusted(-8, -8, 8, 8);
  }
  if (kind == ToolKind::Number) {
    if (points.isEmpty()) { return {}; }
    const double r = numberRadius();
    return QRectF(points.first().x() - r, points.first().y() - r, r * 2, r * 2);
  }
  if (kind == ToolKind::Spotlight) { return normalizedRect(); }
  if (kind == ToolKind::Magnifier) {
    if (points.size() < 2) { return {}; }
    const double  sr = magnifierSourceRadius();
    const double  lr = sr * qBound(1.2, magnifierZoom, 6.0);
    const QPointF sc = points.at(0);
    const QPointF lc = magnifierLensCenter();
    return QRectF(sc.x() - sr, sc.y() - sr, sr * 2, sr * 2)
           | QRectF(lc.x() - lr, lc.y() - lr, lr * 2, lr * 2);
  }
  if (isRegionEffect(kind)) {
    if (brushMode || points.size() > 2) {
      const double pad = qMax(4.0, width * 1.5);
      return pointsBoundingRect(points).adjusted(-pad, -pad, pad, pad);
    }
    return normalizedRect();
  }
  if (kind == ToolKind::Eraser || kind == ToolKind::Inpaint) {
    const double pad = qMax(4.0, width * 1.5);
    return (filled ? normalizedRect() : pointsBoundingRect(points))
        .adjusted(-pad, -pad, pad, pad);
  }
  const double slack = kind == ToolKind::Highlight ? width * 1.5 : width;
  if (kind == ToolKind::Arrow) {
    QRectF r = arrowPath(*this).boundingRect().adjusted(-slack,
                                                        -slack,
                                                        slack,
                                                        slack);
    if (!text.trimmed().isEmpty() && points.size() >= 2) {
      const QPointF       mid = points.size() > 2
                                    ? points.at(2)
                                    : (points.at(0) + points.at(1)) * 0.5;
      const QFontMetricsF m(textFont());
      const QRectF        tr = m.boundingRect(text);
      r |= QRectF(mid.x() - tr.width() * 0.5 - 6,
                  mid.y() - tr.height() - 6,
                  tr.width() + 12,
                  tr.height() + 8);
    }
    return r;
  }
  if (kind == ToolKind::Pen || kind == ToolKind::Polyline
      || (kind == ToolKind::Highlight
          && highlightMode != HighlightMode::Rect)) {
    if (points.isEmpty()) { return {}; }
    if (kind == ToolKind::Highlight && highlightMode == HighlightMode::Straight
        && points.size() >= 2) {
      return QRectF(points.first(), points.last())
          .normalized()
          .adjusted(-slack, -slack, slack, slack);
    }
    return pointsBoundingRect(points).adjusted(-slack, -slack, slack, slack);
  }
  QRectF r = normalizedRect();
  if (!qFuzzyIsNull(rotationDeg)) {
    r = rotationTransform(r, rotationDeg).mapRect(r);
  }
  return r.adjusted(-slack, -slack, slack, slack);
}

bool Annotation::hitTest(const QPointF& point, double tolerance) const {
  if (locked || !visible || opacity <= 0 || points.isEmpty()) { return false; }
  const double slack = tolerance + width / 2.0;
  switch (kind) {
    case ToolKind::Text:
    case ToolKind::Watermark:
      return bounds()
          .adjusted(-tolerance, -tolerance, tolerance, tolerance)
          .contains(point);
    case ToolKind::Pen:
    case ToolKind::Polyline:
      if (smoothStroke && points.size() >= 3) {
        return hitsStroke(smoothPolylinePath(points), point, slack);
      }
      return polylineDistance(point, points) <= slack;
    case ToolKind::Number:
      return points.size() == 1
             && QLineF(point, points.first()).length()
                    <= numberRadius() + tolerance;
    case ToolKind::Highlight:
      if (highlightMode == HighlightMode::Rect) {
        return normalizedRect()
            .adjusted(-tolerance, -tolerance, tolerance, tolerance)
            .contains(point);
      }
      if (highlightMode == HighlightMode::Straight && points.size() >= 2) {
        return polylineDistance(point, {points.first(), points.last()})
               <= tolerance + width * 1.5;
      }
      if (smoothStroke && points.size() >= 3) {
        return hitsStroke(smoothPolylinePath(points),
                          point,
                          tolerance + width * 1.5);
      }
      return polylineDistance(point, points) <= tolerance + width * 1.5;
    case ToolKind::Blur:
    case ToolKind::Mosaic:
      if (brushMode || points.size() > 2) {
        return polylineDistance(point, points) <= tolerance + width * 1.5;
      }
      return normalizedRect()
          .adjusted(-tolerance, -tolerance, tolerance, tolerance)
          .contains(point);
    case ToolKind::Spotlight:
      return normalizedRect()
          .adjusted(-tolerance, -tolerance, tolerance, tolerance)
          .contains(point);
    case ToolKind::Magnifier: {
      if (points.size() < 2) { return false; }
      const double sr = magnifierSourceRadius();
      const double lr = sr * qBound(1.2, magnifierZoom, 6.0);
      return QLineF(point, points.at(0)).length() <= sr + tolerance
             || QLineF(point, magnifierLensCenter()).length() <= lr + tolerance;
    }
    case ToolKind::Eraser:
    case ToolKind::Inpaint:
      if (filled) {
        return normalizedRect()
            .adjusted(-tolerance, -tolerance, tolerance, tolerance)
            .contains(point);
      }
      return polylineDistance(point, points) <= tolerance + width * 1.5;
    case ToolKind::Arrow:
      return hitsStroke(arrowPath(*this), point, slack);
    case ToolKind::Rectangle:
    case ToolKind::Ellipse: {
      const QRectF  r = normalizedRect();
      const QPointF localPt
          = qFuzzyIsNull(rotationDeg)
                ? point
                : rotationTransform(r, -rotationDeg).map(point);
      QPainterPath path;
      if (kind == ToolKind::Rectangle) {
        if (cornerRadius > 0) {
          path.addRoundedRect(r, cornerRadius, cornerRadius);
        } else {
          path.addRect(r);
        }
      } else {
        path.addEllipse(r);
      }
      return (filled && path.contains(localPt))
             || hitsStroke(path, localPt, slack);
    }
    case ToolKind::Select:
      break;
  }
  return false;
}

void Annotation::translate(const QPointF& delta) {
  if (!locked) { translateCoordinates(delta); }
}

void Annotation::translateCoordinates(const QPointF& delta) {
  if (delta.isNull()) { return; }
  for (QPointF& point : points) { point += delta; }
  if (hasCallout) { calloutTarget += delta; }
}

QVector<QPointF> Annotation::handles() const {
  if (locked || !visible || points.size() < 2) {
    if (!locked && visible && kind == ToolKind::Text && hasCallout
        && !points.isEmpty()) {
      return {points.first(), calloutTarget};
    }
    return {};
  }
  if (kind == ToolKind::Arrow && points.size() == 2) {
    return {points.first(),
            points.last(),
            (points.first() + points.last()) / 2};
  }
  if (kind == ToolKind::Magnifier) {
    return {points.at(0), points.at(1), magnifierLensCenter()};
  }
  if (kind == ToolKind::Polyline) { return points; }
  if (kind == ToolKind::Rectangle || kind == ToolKind::Ellipse
      || kind == ToolKind::Arrow || kind == ToolKind::Spotlight
      || (isRegionEffect(kind) && !brushMode && points.size() == 2)
      || (kind == ToolKind::Highlight && highlightMode == HighlightMode::Rect)
      || ((kind == ToolKind::Eraser || kind == ToolKind::Inpaint) && filled)) {
    return points;
  }
  return {};
}

void Annotation::moveHandle(int index, const QPointF& position) {
  if (locked || !visible) { return; }
  if (kind == ToolKind::Text && hasCallout && index == 1) {
    calloutTarget = position;
    return;
  }
  if (kind == ToolKind::Arrow && index == 2 && points.size() == 2) {
    if (position != (points.first() + points.last()) / 2) {
      points.append(position);
    }
    return;
  }
  if (kind == ToolKind::Magnifier && index == 2) {
    if (points.size() == 2) {
      points.append(position);
    } else if (points.size() >= 3) {
      points[2] = position;
    }
    return;
  }
  if (index >= 0 && index < points.size()) { points[index] = position; }
}

void Annotation::draw(QPainter& painter) const {
  if (!visible || opacity <= 0 || points.isEmpty()) { return; }
  painter.save();
  painter.setOpacity(painter.opacity() * qBound(0.0, opacity, 1.0));
  painter.setRenderHint(QPainter::Antialiasing, true);
  QPen pen(color,
           width,
           dashed ? Qt::DashLine : Qt::SolidLine,
           Qt::RoundCap,
           Qt::RoundJoin);
  painter.setPen(pen);
  painter.setBrush(Qt::NoBrush);

  switch (kind) {
    case ToolKind::Rectangle:
    case ToolKind::Ellipse: {
      QRectF rect = normalizedRect();
      if (!qFuzzyIsNull(rotationDeg)) {
        painter.setTransform(rotationTransform(rect, rotationDeg), true);
      }
      if (filled && shapeVariant != ShapeVariant::Ring) {
        const double half = width / 2.0;
        rect.adjust(-half, -half, half, half);
        painter.setPen(Qt::NoPen);
        painter.setBrush(color);
      }
      if (kind == ToolKind::Rectangle) {
        if (cornerRadius > 0) {
          painter.drawRoundedRect(rect, cornerRadius, cornerRadius);
        } else {
          painter.drawRect(rect);
        }
      } else {
        if (shapeVariant == ShapeVariant::Ring) {
          const double ringW = qMax(double(width) * 2.0,
                                    qMin(rect.width(), rect.height()) * 0.18);
          QRectF       inner = rect.adjusted(ringW, ringW, -ringW, -ringW);
          QPainterPath ring;
          ring.setFillRule(Qt::OddEvenFill);
          ring.addEllipse(rect);
          if (inner.width() > 2.0 && inner.height() > 2.0) {
            ring.addEllipse(inner);
          }
          if (filled) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(color);
          }
          painter.drawPath(ring);
        } else if (shapeVariant == ShapeVariant::Sector) {
          painter.drawPie(rect, startAngleDeg * 16, spanAngleDeg * 16);
        } else {
          painter.drawEllipse(rect);
        }
      }
      break;
    }
    case ToolKind::Pen:
    case ToolKind::Polyline:
    case ToolKind::Highlight:
      if (points.size() >= 2) {
        if (kind == ToolKind::Highlight) {
          QColor highlight = color;
          highlight.setAlphaF(highlight.alphaF() * (110.0 / 255.0));
          painter.setCompositionMode(
              highlightMultiply ? QPainter::CompositionMode_Multiply
                                : QPainter::CompositionMode_SourceOver);
          if (highlightMode == HighlightMode::Rect) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(highlight);
            painter.drawRect(normalizedRect());
            break;
          }
          painter.setPen(QPen(highlight,
                              width * 3.0,
                              dashed ? Qt::DashLine : Qt::SolidLine,
                              Qt::RoundCap,
                              Qt::RoundJoin));
          if (highlightMode == HighlightMode::Straight) {
            painter.drawLine(points.first(), points.last());
            break;
          }
        }
        if (std::all_of(
                points.cbegin() + 1,
                points.cend(),
                [&](const QPointF& p) { return p == points.first(); })) {
          painter.drawPoint(points.first());
        } else if (smoothStroke && points.size() >= 3) {
          painter.drawPath(smoothPolylinePath(points));
        } else {
          painter.drawPolyline(points.constData(), points.size());
        }
      }
      break;
    case ToolKind::Arrow: {
      painter.drawPath(arrowPath(*this));
      QString label = text.trimmed();
      if (label.isEmpty() && arrowStyle == ArrowStyle::Dimension
          && points.size() >= 2) {
        label = QStringLiteral("%1 px").arg(
            qRound(QLineF(points.at(0), points.at(1)).length()));
      }
      if (!label.isEmpty() && points.size() >= 2) {
        const QPointF mid = points.size() > 2
                                ? points.at(2)
                                : (points.at(0) + points.at(1)) * 0.5;
        QFont         f   = textFont();
        painter.setFont(f);
        const QFontMetricsF fm(f);
        const QRectF        br = fm.boundingRect(label);
        const QRectF        pill(mid.x() - br.width() * 0.5 - 6,
                                 mid.y() - br.height() - 6,
                                 br.width() + 12,
                                 br.height() + 6);
        painter.setPen(Qt::NoPen);
        painter.setBrush(color);
        painter.drawRoundedRect(pill, 4, 4);
        painter.setPen(Qt::white);
        painter.drawText(pill, Qt::AlignCenter, label);
      }
      break;
    }
    case ToolKind::Number: {
      if (points.isEmpty()) { break; }
      const QPointF center = points.first();
      const double  radius = numberRadius();
      painter.setPen(Qt::NoPen);
      painter.setBrush(color);
      painter.drawEllipse(center, radius, radius);
      QFont badge;
      badge.setPixelSize(qMax(10, int(radius * 1.15)));
      badge.setBold(true);
      painter.setFont(badge);
      painter.setPen(QColor(255, 255, 255));
      painter.drawText(QRectF(center.x() - radius,
                              center.y() - radius,
                              radius * 2,
                              radius * 2),
                       Qt::AlignCenter,
                       text);
      break;
    }
    case ToolKind::Watermark: {
      const QString rendered = expandWatermarkText(text);
      if (rendered.isEmpty()) { break; }
      QFont f = textFont();
      painter.setFont(f);
      const QFontMetricsF fm(f);
      if (watermarkTiled) {
        const QRectF clip = painter.clipBoundingRect();
        const QRectF area
            = clip.isEmpty()
                  ? QRectF(points.first() - QPointF(400, 400), QSizeF(800, 800))
                  : clip;
        const double stepX = qMax(140.0, fm.horizontalAdvance(rendered) + 64.0);
        const double stepY = qMax(90.0, fm.height() * 3.2);
        painter.setPen(color);
        for (double y = area.top() - stepY; y <= area.bottom() + stepY;
             y += stepY) {
          for (double x = area.left() - stepX; x <= area.right() + stepX;
               x += stepX) {
            painter.save();
            painter.translate(x, y);
            painter.rotate(watermarkAngle);
            painter.drawText(QPointF(0, 0), rendered);
            painter.restore();
          }
        }
      } else {
        painter.save();
        painter.translate(points.first());
        painter.rotate(watermarkAngle);
        painter.setPen(color);
        painter.drawText(QPointF(0, fm.ascent()), rendered);
        painter.restore();
      }
      break;
    }
    case ToolKind::Blur:
    case ToolKind::Mosaic:
    case ToolKind::Spotlight:
    case ToolKind::Magnifier:
    case ToolKind::Eraser:
    case ToolKind::Inpaint:
      // Pixel-sampling annotations are rendered by AnnotationRenderer.
      break;
    case ToolKind::Text:
      if (!points.isEmpty()) {
        const QFont font = textFont();
        painter.setFont(font);
        const QFontMetricsF metrics(font);
        const QStringList   lines = textLines(text);
        QPointF baseline = points.first() + QPointF(0, metrics.ascent());
        QRectF  textRect;
        {
          QPointF probe = baseline;
          for (const QString& line : lines) {
            textRect |= metrics.boundingRect(line).translated(probe);
            probe.ry() += metrics.lineSpacing();
          }
        }
        const QRectF box = textRect.adjusted(-6, -4, 6, 4);
        if (hasCallout) {
          painter.save();
          QPen leaderPen(textBackground.alpha() > 0 ? textBackground : color,
                         qMax(2.0, width * 0.5),
                         Qt::SolidLine,
                         Qt::RoundCap,
                         Qt::RoundJoin);
          painter.setPen(leaderPen);
          painter.drawLine(box.center(), calloutTarget);
          painter.setPen(Qt::NoPen);
          painter.setBrush(textBackground.alpha() > 0 ? textBackground : color);
          painter.drawEllipse(calloutTarget, 3.5, 3.5);
          painter.restore();
        }
        if (textBackground.alpha() > 0) {
          painter.save();
          painter.setPen(Qt::NoPen);
          painter.setBrush(textBackground);
          painter.drawRoundedRect(box, 6, 6);
          painter.restore();
        }
        if (textOutline.alpha() > 0) {
          QPainterPath textPath;
          QPointF      p = baseline;
          for (const QString& line : lines) {
            textPath.addText(p, font, line);
            p.ry() += metrics.lineSpacing();
          }
          painter.save();
          painter.strokePath(textPath,
                             QPen(textOutline,
                                  qMax(2.0, font.pixelSize() * 0.14),
                                  Qt::SolidLine,
                                  Qt::RoundCap,
                                  Qt::RoundJoin));
          painter.fillPath(textPath, color);
          painter.restore();
        } else {
          painter.setPen(color);
          for (const QString& line : lines) {
            painter.drawText(baseline, line);
            baseline.ry() += metrics.lineSpacing();
          }
        }
      }
      break;
    case ToolKind::Select:
      break;
  }
  painter.restore();
}

}  // namespace pinpix
