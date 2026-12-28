#pragma once

#include <QImage>
#include <QPoint>
#include <QRect>
#include <QVector>

namespace pinpix {

/// Detects rectangular widgets, images, and enclosing containers in a frozen
/// frame, sorted smallest-to-largest in image pixel coordinates. Only returns
/// rects containing point within bounds (never synthesizes full window/screen
/// rects), or empty if no reliable edges exist.
QVector<QRect> visualRegionsAt(const QImage& frame,
                               QPoint        point,
                               const QRect&  bounds);

}  // namespace pinpix
