#include "backend/AccessibleRegions.h"
namespace pinpix {
QVector<QRectF> accessibleRegionsAt(const WindowInfo&, QPointF, int) {return {};}
QVector<WindowInfo> accessibleTopLevelWindows(int) {return {};}
}
