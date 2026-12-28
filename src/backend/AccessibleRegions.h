#pragma once

#include "core/Types.h"

namespace pinpix {

/// Call on a worker thread only when explicitly enabled by the user.
/// Callers must first filter out processes that own multiple windows under the
/// same PID. Returns hit widget rects in global logical coordinates sorted by
/// ascending area, or empty if uncertain.
QVector<QRectF> accessibleRegionsAt(const WindowInfo& target,
                                    QPointF           globalPoint,
                                    int               timeoutMs = 140);

/// Fallback for Wayland desktops without compositor window IPC (e.g., GNOME,
/// COSMIC): enumerates visible top-level windows via AT-SPI.
QVector<WindowInfo> accessibleTopLevelWindows(int timeoutMs = 180);

}  // namespace pinpix
