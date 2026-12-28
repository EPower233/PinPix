#include "editor/LayeredImage.h"
#include "editor/AnnotationRenderer.h"

#include <limits>

namespace pinpix {

LayeredImage LayeredImage::flat(const QImage& image) {
  LayeredImage snapshot;
  snapshot.base = image;
  return snapshot;
}

qsizetype LayeredImage::estimatedBytes() const {
  constexpr auto maxSize       = std::numeric_limits<qsizetype>::max();
  const auto     documentBytes = layers.estimatedBytes();
  return documentBytes >= maxSize - base.sizeInBytes()
             ? maxSize
             : documentBytes + base.sizeInBytes();
}

QSize LayeredImage::displaySize() const {
  return orientation.m11() == 0 ? base.size().transposed() : base.size();
}

QTransform LayeredImage::pixelTransform() const {
  return QImage::trueMatrix(orientation, base.width(), base.height());
}

QTransform LayeredImage::documentTransform() const {
  return QTransform::fromScale(scale, scale) * pixelTransform();
}

QImage LayeredImage::render() const {
  if (base.isNull() || !qIsFinite(scale) || scale <= 0) { return {}; }
  const auto pixels
      = layers.count() ? renderAnnotations(base, layers.items(), scale) : base;
  return orientation.isIdentity() ? pixels : pixels.transformed(orientation);
}

QImage LayeredImage::renderBase() const {
  return orientation.isIdentity() ? base : base.transformed(orientation);
}

bool LayeredImage::reorient(const QTransform& operation) {
  const QTransform next = orientation * operation;
  // Rotation in right-angle steps and horizontal/vertical reflection. No
  // arbitrary resampling, enlargement, or translation of the document or its
  // undo history.
  if (!next.isAffine() || next.dx() != 0 || next.dy() != 0 || next.m33() != 1) {
    return false;
  }
  for (auto c : {next.m11(), next.m12(), next.m21(), next.m22()}) {
    if (c != 0 && c != 1 && c != -1) { return false; }
  }
  if (qAbs(next.m11()) + qAbs(next.m12()) != 1
      || qAbs(next.m21()) + qAbs(next.m22()) != 1
      || qAbs(next.determinant()) != 1) {
    return false;
  }
  orientation = next;
  return true;
}

}  // namespace pinpix
