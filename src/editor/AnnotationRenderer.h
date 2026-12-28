// Single rendering entry point for exporting and copying annotated images.
//
// NOTE: Blur and mosaic require sampling source pixels unavailable to
// Annotation::draw(). Both export rendering and canvas preview route through
// drawRegionEffect() to guarantee WYSIWYG.
#pragma once

#include "editor/Annotation.h"

#include <QImage>
#include <QPainter>
#include <QVector>

namespace pinpix {

/// Renders annotations onto a copy of source, preserving source dimensions and
/// alpha.
QImage renderAnnotations(const QImage&              source,
                         const QVector<Annotation>& annotations,
                         double                     annotationScale = 1.0);

/// Produces a premultiplied-alpha blur or mosaic patch for the clipped region
/// of source. Returns a null image if region is empty or outside source;
/// strength derives from width.
QImage regionEffectPatch(const QImage& source,
                         const QRectF& region,
                         ToolKind      kind,
                         int           width);

/// Composites a region effect onto painter (already transformed to image
/// coordinates). No-op for non-region-effect annotations.
void drawRegionEffect(QPainter&         painter,
                      const QImage&     source,
                      const Annotation& annotation,
                      double            annotationScale = 1.0);

}  // namespace pinpix
