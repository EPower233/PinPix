#pragma once

#include <QPoint>
#include <QRect>
#include <QString>
#include <memory>
#include "editor/LayeredImage.h"

namespace pinpix {

struct PinPayload;

/// Non-destructive pin display filters (P15: grayscale, invert, brightness,
/// contrast)
struct PinImageFilter {
  bool grayscale  = false;
  bool invert     = false;
  int  brightness = 0;  ///< -100 .. +100
  int  contrast   = 0;  ///< -100 .. +100

  bool isIdentity() const {
    return !grayscale && !invert && brightness == 0 && contrast == 0;
  }
  bool operator==(const PinImageFilter&) const = default;
};

/// Apply filters to a copy of the pin image (preserving alpha and
/// devicePixelRatio)
QImage applyPinImageFilter(const QImage& src, const PinImageFilter& filter);

// Recoverable user state. Transient menus, active OCR and click-through are not
// restored.
struct PinState {
  LayeredImage content;
  QPoint       topLeft;  // global logical coordinates on the desktop
  QString      outputName;
  double       zoom    = 1.0;
  double       opacity = 1.0;
  bool         locked  = false;
  bool         border  = true;
  bool         hidden  = false;
  QRect thumbnail;  // source rectangle in oriented pixels, empty for the entire
                    // image
  std::shared_ptr<const PinPayload>
                 payload;  // transient: never reopen files or programs on login
  bool           topmost = true;
  QString        group;
  PinImageFilter filter;
  qint64         createdAtMs = 0;
  qint64         closedAtMs  = 0;
};

struct PinPreferences {
  int     zoomStep           = 10;
  int     zoomAnchor         = 0;  // 0 mouse, 1 top left, 2 centre
  int     defaultOpacity     = 100;
  bool    border             = true;
  bool    autoOcr            = false;
  QString leftDblClickAction = QStringLiteral("close");
  QString middleClickAction  = QStringLiteral("reset");
  QString wheelAction        = QStringLiteral("zoom");
  QString ctrlWheelAction    = QStringLiteral("opacity");
};

}  // namespace pinpix
