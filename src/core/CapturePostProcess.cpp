#include "core/CapturePostProcess.h"

#include <QPainter>
#include <QtMath>

#include <algorithm>

namespace pinpix {

namespace {

QPainterPath polygonToPath(const QPolygonF& polygon,
                           const QPointF&   originLogical,
                           double           scale,
                           bool             curved) {
  QPainterPath path;
  if (polygon.size() < 3) { return path; }

  auto mapPt = [&](const QPointF& pt) {
    return QPointF((pt.x() - originLogical.x()) * scale,
                   (pt.y() - originLogical.y()) * scale);
  };

  if (!curved || polygon.size() < 3) {
    path.moveTo(mapPt(polygon.at(0)));
    for (int i = 1; i < polygon.size(); ++i) {
      path.lineTo(mapPt(polygon.at(i)));
    }
    path.closeSubpath();
    return path;
  }

  // Closed smooth quadratic Bezier curve using midpoints as anchors and
  // vertices as control points.
  const int        n = polygon.size();
  QVector<QPointF> pts;
  pts.reserve(n);
  for (const QPointF& p : polygon) { pts.append(mapPt(p)); }

  const QPointF firstMid = (pts.last() + pts.first()) * 0.5;
  path.moveTo(firstMid);
  for (int i = 0; i < n; ++i) {
    const QPointF& curr = pts.at(i);
    const QPointF& next = pts.at((i + 1) % n);
    path.quadTo(curr, (curr + next) * 0.5);
  }
  path.closeSubpath();
  return path;
}

void blurAlphaChannel(QImage& image, int radius) {
  if (image.isNull() || radius <= 0) { return; }
  const int    w = image.width();
  const int    h = image.height();
  QImage       temp(w, h, QImage::Format_ARGB32_Premultiplied);
  const int    count = radius * 2 + 1;
  QVector<int> colA(w), colR(w), colG(w), colB(w);

  for (int pass = 0; pass < 2; ++pass) {
    for (int y = 0; y < h; ++y) {
      const auto* src = reinterpret_cast<const QRgb*>(image.constScanLine(y));
      auto*       dst = reinterpret_cast<QRgb*>(temp.scanLine(y));
      int         sa = 0, sr = 0, sg = 0, sb = 0;
      for (int dx = -radius; dx <= radius; ++dx) {
        const QRgb px = src[qBound(0, dx, w - 1)];
        sa += qAlpha(px);
        sr += qRed(px);
        sg += qGreen(px);
        sb += qBlue(px);
      }
      for (int x = 0; x < w; ++x) {
        dst[x] = qRgba(sr / count, sg / count, sb / count, sa / count);
        const QRgb outPx = src[qMax(0, x - radius)];
        const QRgb inPx  = src[qMin(w - 1, x + radius + 1)];
        sa += qAlpha(inPx) - qAlpha(outPx);
        sr += qRed(inPx) - qRed(outPx);
        sg += qGreen(inPx) - qGreen(outPx);
        sb += qBlue(inPx) - qBlue(outPx);
      }
    }
    colA.fill(0);
    colR.fill(0);
    colG.fill(0);
    colB.fill(0);
    for (int dy = -radius; dy <= radius; ++dy) {
      const auto* src = reinterpret_cast<const QRgb*>(
          temp.constScanLine(qBound(0, dy, h - 1)));
      for (int x = 0; x < w; ++x) {
        colA[x] += qAlpha(src[x]);
        colR[x] += qRed(src[x]);
        colG[x] += qGreen(src[x]);
        colB[x] += qBlue(src[x]);
      }
    }
    for (int y = 0; y < h; ++y) {
      const auto* outRow = reinterpret_cast<const QRgb*>(
          temp.constScanLine(qMax(0, y - radius)));
      const auto* inRow = reinterpret_cast<const QRgb*>(
          temp.constScanLine(qMin(h - 1, y + radius + 1)));
      auto* dst = reinterpret_cast<QRgb*>(image.scanLine(y));
      for (int x = 0; x < w; ++x) {
        dst[x] = qRgba(colR[x] / count,
                       colG[x] / count,
                       colB[x] / count,
                       colA[x] / count);
        colA[x] += qAlpha(inRow[x]) - qAlpha(outRow[x]);
        colR[x] += qRed(inRow[x]) - qRed(outRow[x]);
        colG[x] += qGreen(inRow[x]) - qGreen(outRow[x]);
        colB[x] += qBlue(inRow[x]) - qBlue(outRow[x]);
      }
    }
  }
}

}  // namespace

QPainterPath buildSelectionClipPath(const SelectionResult& selection,
                                    const QPointF&         originLogical,
                                    double                 scale) {
  const double s = (std::isfinite(scale) && scale > 0.0) ? scale : 1.0;
  const QRectF bounds(0.0,
                      0.0,
                      selection.logicalRect.width() * s,
                      selection.logicalRect.height() * s);
  QPainterPath clip;
  clip.setFillRule(Qt::WindingFill);

  if (selection.shape == SelectionShape::Rect
      || selection.customRegions.isEmpty()) {
    const double radius
        = qMin(double(qMax(0, selection.style.cornerRadius)) * s,
               qMin(bounds.width(), bounds.height()) * 0.5);
    if (radius > 0.0) {
      clip.addRoundedRect(bounds, radius, radius);
    } else {
      clip.addRect(bounds);
    }
    return clip;
  }

  const bool curved
      = (selection.shape == SelectionShape::Polygon && selection.curvedPolygon);
  for (const QPolygonF& region : selection.customRegions) {
    const QPainterPath sub = polygonToPath(region, originLogical, s, curved);
    if (!sub.isEmpty()) { clip = clip.isEmpty() ? sub : clip.united(sub); }
  }
  for (const QPolygonF& hole : selection.subtractedRegions) {
    const QPainterPath sub = polygonToPath(hole, originLogical, s, false);
    if (!sub.isEmpty() && !clip.isEmpty()) { clip = clip.subtracted(sub); }
  }
  if (clip.isEmpty()) { clip.addRect(bounds); }
  return clip;
}

QImage applyCapturePostProcess(const QImage&          source,
                               const SelectionResult& selection,
                               double                 scale) {
  if (source.isNull()) { return source; }
  const bool irregular = (selection.shape != SelectionShape::Rect
                          && !selection.customRegions.isEmpty());
  if (!irregular && selection.style.isEmpty()) { return source; }

  const double s   = (std::isfinite(scale) && scale > 0.0) ? scale : 1.0;
  const auto   dpr = source.devicePixelRatio();
  QImage src = source.convertToFormat(QImage::Format_ARGB32_Premultiplied);
  src.setDevicePixelRatio(1.0);

  QPainterPath clip
      = buildSelectionClipPath(selection, selection.logicalRect.topLeft(), s);

  // 1) Clip irregular or rounded shapes onto a transparent canvas.
  QImage clipped(src.size(), QImage::Format_ARGB32_Premultiplied);
  clipped.fill(Qt::transparent);
  {
    QPainter p(&clipped);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setClipPath(clip);
    p.drawImage(0, 0, src);
  }

  // 2) Compute outer margins for shadow, border, and padding.
  const int borderPx  = qMax(0, qRound(selection.style.borderWidth * s));
  const int shadowRad = qMax(0, qRound(selection.style.shadowRadius * s));
  const int shadowDy
      = shadowRad > 0 ? qRound(selection.style.shadowOffsetY * s) : 0;
  const int padPx = qMax(0, qRound(selection.style.padding * s));

  const int marginLeft  = padPx + borderPx + shadowRad * 2;
  const int marginRight = padPx + borderPx + shadowRad * 2;
  const int marginTop
      = padPx + borderPx + qMax(shadowRad * 2, shadowRad * 2 - shadowDy);
  const int marginBottom
      = padPx + borderPx + qMax(shadowRad * 2, shadowRad * 2 + shadowDy);

  const QSize outSize(src.width() + marginLeft + marginRight,
                      src.height() + marginTop + marginBottom);
  QImage      output(outSize, QImage::Format_ARGB32_Premultiplied);
  output.fill(Qt::transparent);

  const QPointF      offset(marginLeft, marginTop);
  const QPainterPath translatedClip = clip.translated(offset);

  // 3) Render blurred drop-shadow layer.
  if (shadowRad > 0 && selection.style.shadowColor.alpha() > 0) {
    QImage shadow(outSize, QImage::Format_ARGB32_Premultiplied);
    shadow.fill(Qt::transparent);
    {
      QPainter sp(&shadow);
      sp.setRenderHint(QPainter::Antialiasing, true);
      sp.setPen(Qt::NoPen);
      sp.setBrush(selection.style.shadowColor);
      sp.drawPath(translatedClip.translated(0.0, shadowDy));
    }
    blurAlphaChannel(shadow, qBound(1, shadowRad, 48));
    QPainter op(&output);
    op.drawImage(0, 0, shadow);
  }

  // 4) Composite clipped image and optional border.
  {
    QPainter op(&output);
    op.setRenderHint(QPainter::Antialiasing, true);
    op.drawImage(offset, clipped);
    if (borderPx > 0 && selection.style.borderColor.alpha() > 0) {
      QPen pen(selection.style.borderColor,
               borderPx,
               Qt::SolidLine,
               Qt::RoundCap,
               Qt::RoundJoin);
      op.setPen(pen);
      op.setBrush(Qt::NoBrush);
      op.drawPath(translatedClip);
    }
  }

  output.setDevicePixelRatio(dpr);
  return output;
}

}  // namespace pinpix
