// Pure selection logic (backend-independent for unit testing).
#pragma once

#include "core/Types.h"

namespace pinpix {

/// Returns the topmost selectable window under logicalPoint, or an invalid
/// WindowInfo on miss.
/// - Considers only normal, visible, non-minimized windows.
/// - Skips capture overlays and compositor-excluded windows (settings/editor
/// windows stay pickable).
/// - Higher stackIndex wins; ties or unknown (-1) prefer the later entry in
/// list order.
WindowInfo pickWindowAt(const QVector<WindowInfo>& windows,
                        const QPointF&             logicalPoint);

/// Normalizes two drag corner points into a non-negative width/height
/// rectangle.
QRectF normalizeDragRect(const QPointF& a, const QPointF& b);

/// Returns true if the drag distance exceeds the click threshold to start a
/// region selection.
bool dragExceedsClickThreshold(const QPointF& a,
                               const QPointF& b,
                               double         threshold = 4.0);

}  // namespace pinpix
