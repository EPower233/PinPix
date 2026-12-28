#pragma once

#include <QImage>
#include <QTransform>
#include "editor/AnnotationDocument.h"

namespace pinpix {

// A value snapshot. QImage and the document containers share their storage
// until edited. base is only the cropped pixels. scale maps document
// coordinates to those pixels. orientation is one of the eight
// rotation/reflection matrices, without translation.
struct LayeredImage {
  QImage             base;
  AnnotationDocument layers;
  double             scale = 1.0;
  QTransform         orientation;

  static LayeredImage flat(const QImage& image);
  bool                isNull() const { return base.isNull(); }
  bool                hasLayers() const {
    return layers.count() != 0 || layers.canUndo() || layers.canRedo();
  }
  qsizetype  estimatedBytes() const;
  QSize      displaySize() const;
  QTransform pixelTransform()
      const;  // source pixel -> oriented displayed pixel
  QTransform documentTransform()
      const;                  // annotation -> oriented displayed pixel
  QImage render() const;      // flattened full resolution output
  QImage renderBase() const;  // oriented unannotated pixels (editor only)
  bool   reorient(const QTransform& operation);
};

}  // namespace pinpix

Q_DECLARE_METATYPE(pinpix::LayeredImage)
