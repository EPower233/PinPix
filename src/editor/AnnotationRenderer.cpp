#include "editor/AnnotationRenderer.h"

#include "ai/InpaintOnnxEngine.h"
#include "editor/ImageSmartTools.h"

#include <QPainter>
#include <QPainterPath>
#include <QPainterPathStroker>

#include <algorithm>
#include <utility>

namespace pinpix {

namespace {

// Average premultiplied-alpha pixels so residual RGB in transparent pixels
// never bleeds into neighbors.
struct ChannelSum {
  int a = 0, r = 0, g = 0, b = 0;

  void add(QRgb pixel) {
    a += qAlpha(pixel);
    r += qRed(pixel);
    g += qGreen(pixel);
    b += qBlue(pixel);
  }

  void remove(QRgb pixel) {
    a -= qAlpha(pixel);
    r -= qRed(pixel);
    g -= qGreen(pixel);
    b -= qBlue(pixel);
  }

  QRgb average(int count) const {
    return qRgba(r / count, g / count, b / count, a / count);
  }

  QRgb averageMul(quint64 inv) const {
    return qRgba(int((quint64(r) * inv) >> 24),
                 int((quint64(g) * inv) >> 24),
                 int((quint64(b) * inv) >> 24),
                 int((quint64(a) * inv) >> 24));
  }
};

const QRgb* row(const QImage& image, int y) {
  return reinterpret_cast<const QRgb*>(image.constScanLine(y));
}

// Both passes scan row-major; the vertical sliding window only retains one row
// of column sums.
void blurPass(QImage&              image,
              QImage&              temp,
              int                  radius,
              QVector<ChannelSum>& columns) {
  const int w     = image.width();
  const int h     = image.height();
  const int count = radius * 2 + 1;
  // Fixed-point reciprocal multiply replaces 4 integer divisions in the hot
  // loop (bit-exact for count <= 255).
  const bool    useFastMul = count > 0 && count <= 255;
  const quint64 inv
      = useFastMul ? (((1ULL << 24) + quint64(count) - 1ULL) / quint64(count))
                   : 0ULL;
  for (int y = 0; y < h; ++y) {
    const QRgb* src = row(image, y);
    auto*       dst = reinterpret_cast<QRgb*>(temp.scanLine(y));
    ChannelSum  sum;
    for (int dx = -radius; dx <= radius; ++dx) {
      sum.add(src[qBound(0, dx, w - 1)]);
    }
    for (int x = 0; x < w; ++x) {
      dst[x] = useFastMul ? sum.averageMul(inv) : sum.average(count);
      sum.remove(src[qMax(0, x - radius)]);
      sum.add(src[qMin(w - 1, x + radius + 1)]);
    }
  }

  columns.fill(ChannelSum());
  ChannelSum* sums = columns.data();
  for (int dy = -radius; dy <= radius; ++dy) {
    const QRgb* src = row(temp, qBound(0, dy, h - 1));
    for (int x = 0; x < w; ++x) { sums[x].add(src[x]); }
  }
  for (int y = 0; y < h; ++y) {
    const QRgb* out = row(temp, qMax(0, y - radius));
    const QRgb* in  = row(temp, qMin(h - 1, y + radius + 1));
    auto*       dst = reinterpret_cast<QRgb*>(image.scanLine(y));
    for (int x = 0; x < w; ++x) {
      dst[x] = useFastMul ? sums[x].averageMul(inv) : sums[x].average(count);
      sums[x].remove(out[x]);
      sums[x].add(in[x]);
    }
  }
}

QImage boxBlur(QImage image, int radius) {
  const QSize originalSize = image.size();
  const bool  downscale    = qint64(image.width()) * image.height() > 400 * 400;
  if (downscale) {
    image  = image.scaled(qMax(1, image.width() / 2),
                          qMax(1, image.height() / 2),
                          Qt::IgnoreAspectRatio,
                          Qt::SmoothTransformation);
    radius = qMax(1, radius / 2);
  }
  QImage temp(image.size(), image.format());
  if (temp.isNull()) { return {}; }
  QVector<ChannelSum> columns(image.width());
  for (int pass = 0; pass < 2; ++pass) {
    blurPass(image, temp, radius, columns);
  }
  if (downscale) {
    image = image.scaled(originalSize,
                         Qt::IgnoreAspectRatio,
                         Qt::SmoothTransformation);
  }
  return image;
}

QPainterPath strokeClipPath(const QVector<QPointF>& points,
                            double                  strokeWidth) {
  QPainterPath line;
  if (points.isEmpty()) { return line; }
  line.moveTo(points.first());
  for (int i = 1; i < points.size(); ++i) { line.lineTo(points.at(i)); }
  QPainterPathStroker stroker;
  stroker.setWidth(qMax(4.0, strokeWidth));
  stroker.setCapStyle(Qt::RoundCap);
  stroker.setJoinStyle(Qt::RoundJoin);
  return stroker.createStroke(line);
}

void drawSpotlight(QPainter&         painter,
                   const QSize&      pixelSize,
                   const Annotation& a,
                   double            scale) {
  if (!a.visible || a.opacity <= 0 || a.points.size() < 2) { return; }
  const QRectF full(0,
                    0,
                    pixelSize.width() / scale,
                    pixelSize.height() / scale);
  const QRectF lit = a.bounds();
  QPainterPath outer;
  outer.addRect(full);
  QPainterPath hole;
  if (a.filled) {
    hole.addEllipse(lit);
  } else if (a.cornerRadius > 0) {
    hole.addRoundedRect(lit, a.cornerRadius, a.cornerRadius);
  } else {
    hole.addRect(lit);
  }

  painter.save();
  painter.setRenderHint(QPainter::Antialiasing, true);
  QColor dim(0, 0, 0);
  dim.setAlphaF(qBound(0.08, a.opacity * 0.62, 0.92));
  painter.fillPath(outer.subtracted(hole), dim);
  QColor borderColor = a.color.isValid() ? a.color : QColor(255, 255, 255);
  borderColor.setAlpha(210);
  painter.setPen(QPen(borderColor, qMax(1.0, double(a.width) * 0.5)));
  painter.setBrush(Qt::NoBrush);
  painter.drawPath(hole);
  painter.restore();
}

void drawMagnifier(QPainter&         painter,
                   const QImage&     currentTarget,
                   const Annotation& a,
                   double            scale) {
  if (!a.visible || a.opacity <= 0 || a.points.size() < 2) { return; }
  const QPointF sc   = a.points.at(0);
  const double  sr   = a.magnifierSourceRadius();
  const double  zoom = qBound(1.2, a.magnifierZoom, 6.0);
  const double  lr   = sr * zoom;
  const QPointF lc   = a.magnifierLensCenter();

  const QRectF srcRectPx((sc.x() - sr) * scale,
                         (sc.y() - sr) * scale,
                         sr * 2 * scale,
                         sr * 2 * scale);
  const QRectF lensRect(lc.x() - lr, lc.y() - lr, lr * 2, lr * 2);

  // Copy source pixels before drawing so the magnifier never samples itself.
  const QRect clamped
      = srcRectPx.toAlignedRect().intersected(currentTarget.rect());
  if (clamped.isEmpty()) { return; }
  const QImage sample = currentTarget.copy(clamped);

  painter.save();
  painter.setOpacity(painter.opacity() * qBound(0.0, a.opacity, 1.0));
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setRenderHint(QPainter::SmoothPixmapTransform, true);

  // Connecting line between source boundary and lens boundary.
  const QPointF diff = lc - sc;
  const double  dist = std::hypot(diff.x(), diff.y());
  if (dist > sr + lr) {
    const QPointF unit = diff / dist;
    painter.setPen(QPen(a.color, qMax(1.5, double(a.width) * 0.6)));
    painter.drawLine(sc + unit * sr, lc - unit * lr);
  }

  // Source sampling frame.
  painter.setPen(QPen(a.color,
                      qMax(1.5, double(a.width) * 0.5),
                      a.dashed ? Qt::DashLine : Qt::SolidLine));
  painter.setBrush(Qt::NoBrush);
  if (a.filled) {
    painter.drawRect(QRectF(sc.x() - sr, sc.y() - sr, sr * 2, sr * 2));
  } else {
    painter.drawEllipse(sc, sr, sr);
  }

  // Magnified lens.
  QPainterPath lensClip;
  if (a.filled) {
    lensClip.addRoundedRect(lensRect, 8, 8);
  } else {
    lensClip.addEllipse(lensRect);
  }

  painter.save();
  painter.setClipPath(lensClip);
  painter.drawImage(lensRect, sample, sample.rect());
  painter.restore();

  painter.setPen(QPen(a.color, qMax(2.0, double(a.width) * 0.75)));
  painter.drawPath(lensClip);
  painter.restore();
}

void drawEraser(QPainter&         painter,
                const QImage&     cleanBase,
                const Annotation& a,
                double            scale) {
  if (!a.visible || a.opacity <= 0 || a.points.size() < 2) { return; }
  painter.save();
  painter.setRenderHint(QPainter::Antialiasing, true);
  if (a.filled) {
    painter.setClipRect(a.bounds());
  } else {
    painter.setClipPath(strokeClipPath(a.points, a.width * 3.0));
  }
  painter.setCompositionMode(QPainter::CompositionMode_Source);
  painter.drawImage(
      QRectF(0, 0, cleanBase.width() / scale, cleanBase.height() / scale),
      cleanBase,
      cleanBase.rect());
  painter.restore();
}

void drawInpaint(QPainter&         painter,
                 const QImage&     currentTarget,
                 const Annotation& a,
                 double            scale) {
  if (!a.visible || a.opacity <= 0 || a.points.size() < 2) { return; }
  const QRectF b = a.bounds();
  const double pad
      = InpaintOnnxEngine::isQuickReady()
            ? qBound(48.0, qMax(b.width(), b.height()) * 0.75, 160.0)
            : 16.0;
  const QRectF regionDoc = b.adjusted(-pad, -pad, pad, pad);
  const QRect  area      = QRectF(regionDoc.x() * scale,
                                  regionDoc.y() * scale,
                                  regionDoc.width() * scale,
                                  regionDoc.height() * scale)
                               .toAlignedRect()
                               .intersected(currentTarget.rect());
  if (area.isEmpty()) { return; }

  const QImage patch = currentTarget.copy(area);
  QImage       mask(area.size(), QImage::Format_Grayscale8);
  mask.fill(0);
  {
    QPainter mp(&mask);
    mp.setRenderHint(QPainter::Antialiasing, true);
    mp.translate(-area.topLeft());
    mp.scale(scale, scale);
    mp.setPen(Qt::NoPen);
    mp.setBrush(Qt::white);
    if (a.filled) {
      mp.drawRect(QRectF(a.points.first(), a.points.at(1)).normalized());
    } else {
      mp.drawPath(strokeClipPath(a.points, a.width * 3.0));
    }
  }

  const QImage repaired = ImageSmartTools::inpaintMask(patch, mask, 40);
  painter.save();
  painter.setRenderHint(QPainter::Antialiasing, false);
  painter.setCompositionMode(QPainter::CompositionMode_Source);
  painter.setOpacity(painter.opacity() * qBound(0.0, a.opacity, 1.0));
  painter.drawImage(
      QRectF(QPointF(area.topLeft()) / scale, QSizeF(area.size()) / scale),
      repaired);
  painter.restore();
}

}  // namespace

QImage regionEffectPatch(const QImage& source,
                         const QRectF& region,
                         ToolKind      kind,
                         int           width) {
  if (source.isNull() || !isRegionEffect(kind) || region.isEmpty()) {
    return {};
  }
  const QRect area = region.toAlignedRect().intersected(source.rect());
  if (area.isEmpty()) { return {}; }

  // Crop before format conversion to avoid copying an entire HiDPI screenshot
  // for a small patch.
  QImage patch
      = source.copy(area).convertToFormat(QImage::Format_ARGB32_Premultiplied);
  if (patch.isNull()) { return {}; }
  patch.setDevicePixelRatio(1);
  const int strength = qBound(2, width, 64);
  if (kind == ToolKind::Mosaic) {
    // Downsample by block average then nearest-neighbor upscale so no single
    // source pixel is exposed.
    const QSize small(qMax(1, area.width() / strength),
                      qMax(1, area.height() / strength));
    return patch.scaled(small, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
        .scaled(area.size(), Qt::IgnoreAspectRatio, Qt::FastTransformation);
  }
  return boxBlur(std::move(patch), strength);
}

void drawRegionEffect(QPainter&         painter,
                      const QImage&     source,
                      const Annotation& annotation,
                      double            annotationScale) {
  if (!annotation.visible || annotation.opacity <= 0
      || !isRegionEffect(annotation.kind) || !qIsFinite(annotationScale)
      || annotationScale <= 0) {
    return;
  }
  const QRectF region = annotation.bounds();
  if (region.isEmpty()) { return; }
  const QRectF pixels(region.x() * annotationScale,
                      region.y() * annotationScale,
                      region.width() * annotationScale,
                      region.height() * annotationScale);
  const QRect  area = pixels.toAlignedRect().intersected(source.rect());
  if (area.isEmpty()) { return; }
  const QImage patch
      = regionEffectPatch(source,
                          area,
                          annotation.kind,
                          qMax(1, qRound(annotation.width * annotationScale)));
  if (patch.isNull()) { return; }

  // Composite only over sampled physical pixels using Source mode so alpha
  // replaces cleanly.
  painter.save();
  const bool isBrush = annotation.brushMode || annotation.points.size() > 2;
  if (isBrush) {
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setClipPath(
        strokeClipPath(annotation.points, annotation.width * 3.0));
  } else {
    painter.setRenderHint(QPainter::Antialiasing, false);
  }
  painter.setRenderHint(QPainter::SmoothPixmapTransform, false);
  painter.setCompositionMode(QPainter::CompositionMode_Source);
  painter.setOpacity(painter.opacity() * qBound(0.0, annotation.opacity, 1.0));
  painter.drawImage(QRectF(QPointF(area.topLeft()) / annotationScale,
                           QSizeF(area.size()) / annotationScale),
                    patch);
  painter.restore();
}

QImage renderAnnotations(const QImage&              source,
                         const QVector<Annotation>& annotations,
                         double                     annotationScale) {
  if (source.isNull()) { return source; }
  const bool hasActive = qIsFinite(annotationScale) && annotationScale > 0
                         && std::any_of(annotations.cbegin(),
                                        annotations.cend(),
                                        [](const Annotation& a) {
                                          return a.visible && a.opacity > 0;
                                        });
  if (!hasActive) {
    return (source.format() == QImage::Format_ARGB32
            || source.format() == QImage::Format_RGB32)
               ? source
               : source.convertToFormat(QImage::Format_ARGB32);
  }

  const bool needsCleanBase = std::any_of(
      annotations.cbegin(),
      annotations.cend(),
      [](const Annotation& a) {
        return a.visible && a.opacity > 0 && a.kind == ToolKind::Eraser;
      });

  // Deep-copy RGB32 screenshots in place to avoid an extra full-frame format
  // conversion on 4K captures.
  QImage target
      = (source.format() == QImage::Format_ARGB32
         || (source.format() == QImage::Format_RGB32 && !needsCleanBase))
            ? source.copy()
            : source.convertToFormat(QImage::Format_ARGB32);
  if (target.isNull()) { return target; }

  QImage cleanBase;
  if (needsCleanBase) {
    cleanBase = target.copy();
    cleanBase.setDevicePixelRatio(1);
  }

  // Interpret annotation coordinates in image pixels without double-applying
  // the image DPR.
  const auto dpr = target.devicePixelRatio();
  target.setDevicePixelRatio(1);
  QPainter painter(&target);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setRenderHint(QPainter::TextAntialiasing, true);
  painter.scale(annotationScale, annotationScale);
  for (const Annotation& annotation : annotations) {
    if (isRegionEffect(annotation.kind)) {
      drawRegionEffect(painter, target, annotation, annotationScale);
    } else if (annotation.kind == ToolKind::Spotlight) {
      drawSpotlight(painter, target.size(), annotation, annotationScale);
    } else if (annotation.kind == ToolKind::Magnifier) {
      drawMagnifier(painter, target, annotation, annotationScale);
    } else if (annotation.kind == ToolKind::Eraser) {
      drawEraser(painter, cleanBase, annotation, annotationScale);
    } else if (annotation.kind == ToolKind::Inpaint) {
      drawInpaint(painter, target, annotation, annotationScale);
    } else {
      annotation.draw(painter);
    }
  }
  painter.end();
  target.setDevicePixelRatio(dpr);
  return target;
}

}  // namespace pinpix
