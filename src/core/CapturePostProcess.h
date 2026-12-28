// Capture post-processing: irregular selection masking
// (freehand/polygon/multi-region) and optional rounded corners, borders, and
// drop shadows.
#pragma once

#include "core/Types.h"

#include <QImage>
#include <QPainterPath>

namespace pinpix {

/// Builds the clip path in selection-local pixel coordinates.
/// originLogical is the logical top-left of the image; scale is
/// physical/logical pixel ratio.
QPainterPath buildSelectionClipPath(const SelectionResult& selection,
                                    const QPointF&         originLogical,
                                    double                 scale = 1.0);

/// Applies irregular transparency masks, rounded corners, borders, and drop
/// shadows. Returns the input image unchanged (zero overhead) for plain
/// rectangles with an empty style.
QImage applyCapturePostProcess(const QImage&          source,
                               const SelectionResult& selection,
                               double                 scale = 1.0);

}  // namespace pinpix
