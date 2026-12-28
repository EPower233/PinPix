// Shared PinPix core data structures.
#pragma once

#include <QColor>
#include <QImage>
#include <QPointF>
#include <QPolygonF>
#include <QRect>
#include <QRectF>
#include <QString>
#include <QVector>

namespace pinpix {

/// Application ID used by the KWin helper script to identify and exclude our
/// overlays.
inline constexpr const char* kOwnAppId = "pinpix";

/// Display output descriptor. logicalGeometry is in compositor logical
/// coordinates.
struct OutputInfo {
  QString name;
  QRect   logicalGeometry;
  double  scale = 1.0;
};

/// Window descriptor. frameGeometry includes decorations (e.g., title bar) and
/// may have fractional logical coordinates on Wayland/KWin.
struct WindowInfo {
  QString
      id;  ///< KWin internalId (e.g., "{uuid}") or X11 window ID (hex string).
  int pid = 0;
  QString appId;
  QString title;
  QRectF  frameGeometry;
  QRectF  clientGeometry;
  int     stackIndex = -1;  ///< Higher means closer to the top; -1 if unknown.
  bool    active     = false;
  bool    minimized  = false;
  bool    normal     = true;
  bool    visible    = true;
  bool    excludedFromCapture
      = false;  ///< Compositor exclude-from-capture flag (diagnostics).
  bool captureOverlay
      = false;  ///< PinPix selection overlay, pin, OSD, or recording indicator.

  bool isValid() const { return !id.isEmpty() && !frameGeometry.isEmpty(); }
};

enum class SelectionMode { Window, Rect };

/// Capture selection shape (rectangle, freehand lasso, polygon, or multi-region
/// union).
enum class SelectionShape { Rect, Freehand, Polygon, MultiRegion };

/// Output decoration style (rounded corners, border, drop shadow, padding).
struct CaptureStyle {
  int    cornerRadius  = 0;
  int    borderWidth   = 0;
  QColor borderColor   = Qt::transparent;
  int    shadowRadius  = 0;
  int    shadowOffsetY = 6;
  QColor shadowColor   = QColor(0, 0, 0, 96);
  int    padding       = 0;

  bool isEmpty() const {
    return cornerRadius <= 0 && borderWidth <= 0 && shadowRadius <= 0
           && padding <= 0;
  }
  bool operator==(const CaptureStyle&) const = default;
};

/// Completed user capture selection.
struct SelectionResult {
  SelectionMode mode = SelectionMode::Rect;
  WindowInfo    window;  ///< Valid when mode == Window.
  QRectF logicalRect;  ///< Logical coordinates; equals window.frameGeometry in
                       ///< Window mode.
  QString        outputName;
  SelectionShape shape = SelectionShape::Rect;
  QVector<QPolygonF>
      customRegions;  ///< Positive contours for irregular/multi-region shapes
                      ///< (logical coords).
  QVector<QPolygonF>
       subtractedRegions;      ///< Subtracted cutout regions (logical coords).
  bool curvedPolygon = false;  ///< Smooth polygon edges with quadratic curves.
  CaptureStyle style;  ///< Optional rounded corners, border, and drop shadow.
};

/// Result of a single capture operation.
struct CaptureImage {
  QImage  image;
  double  scale = 1.0;
  QString error;

  bool ok() const { return error.isEmpty() && !image.isNull(); }
  bool noAuthorized() const {
    return error.contains(QLatin1String("NoAuthorized"));
  }
};

}  // namespace pinpix
