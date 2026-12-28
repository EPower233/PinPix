// UI-independent annotation data model.
//
// All coordinates are stored in zoom-independent image pixels so export
// requires no rescaling; the canvas maps between image space and widget space.
#pragma once

#include <QColor>
#include <QPainter>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QVector>

namespace pinpix {

enum class ToolKind {
  Select,
  Arrow,
  Rectangle,
  Ellipse,
  Pen,
  Text,
  Highlight,  ///< Semi-transparent broad stroke (freehand/straight/rect;
              ///< multiply or normal blend)
  Blur,       ///< Box-blur privacy region (rectangle or freehand brush)
  Mosaic,     ///< Pixelated privacy region (rectangle or freehand brush)
  Number,     ///< Circular step badge (decimal, alphabetic, or Roman numerals)
  Polyline,   ///< Multi-vertex polyline with individually editable nodes
  Spotlight,  ///< Keeps target region lit while dimming surrounding pixels
  Magnifier,  ///< Source loupe, magnified lens, and connecting leader line
  Watermark,  ///< Timestamped text watermark (tiled or anchored)
  Eraser,     ///< Restores unannotated base image along a stroke or rectangle
  Inpaint,  ///< Removes objects and fills background texture along a stroke or
            ///< rectangle
};

enum class ShapeVariant : quint8 { Normal = 0, Ring = 1, Sector = 2 };
enum class ArrowStyle : quint8 { Single = 0, Double = 1, Dimension = 2 };
enum class NumberStyle : quint8 {
  Decimal    = 0,
  UpperAlpha = 1,
  LowerAlpha = 2,
  Roman      = 3
};
enum class HighlightMode : quint8 { Freehand = 0, Straight = 1, Rect = 2 };

/// Privacy redaction effects (blur/mosaic) with drag-leak and text-exposure
/// guards.
inline bool isRegionEffect(ToolKind kind) {
  return kind == ToolKind::Blur || kind == ToolKind::Mosaic;
}

/// Annotations that sample base or composited pixels and are rendered by
/// AnnotationRenderer.
inline bool needsPixelSource(ToolKind kind) {
  return isRegionEffect(kind) || kind == ToolKind::Spotlight
         || kind == ToolKind::Magnifier || kind == ToolKind::Eraser
         || kind == ToolKind::Inpaint;
}

QString toolName(ToolKind kind);
QString formatNumberLabel(quint64 value, NumberStyle style);
QString expandWatermarkText(const QString& templ);

struct Annotation {
  ToolKind kind = ToolKind::Rectangle;
  /// Rectangle/Ellipse/Spotlight: two corners. Arrow: start, end, optional bend
  /// midpoint. Pen/Polyline/Eraser/Inpaint/brush mosaic: stroke vertices.
  /// Text/Number/Watermark: anchor. Magnifier: points[0]=source center,
  /// points[1]=source rim point, points[2]=optional lens center.
  QVector<QPointF> points;
  QString          text;
  QColor           color = QColor(255, 64, 64);
  /// Stroke width in pixels for shapes; font size step for text (pixel size =
  /// max(10, width * 4)).
  int   width   = 4;
  bool  visible = true;
  bool  locked  = false;
  qreal opacity = 1.0;
  bool  filled  = false;

  // Extended v2 appearance properties (defaults preserve v1 project
  // compatibility).
  bool         dashed       = false;  ///< Dashed stroke
  int          cornerRadius = 0;      ///< Rectangle corner radius
  ShapeVariant shapeVariant
      = ShapeVariant::Normal;   ///< Ellipse ring or sector variant
  int    startAngleDeg = 0;     ///< Sector start angle in degrees
  int    spanAngleDeg  = 270;   ///< Sector span angle in degrees
  double rotationDeg   = 0.0;   ///< Arbitrary rotation in degrees
  bool   smoothStroke = false;  ///< Quadratic Bezier smoothing for pen/polyline
  ArrowStyle arrowStyle
      = ArrowStyle::Single;  ///< Single, double, or dimension arrow
  QString fontFamily;        ///< Font family for text and watermarks
  QColor  textBackground = QColor(0, 0, 0, 0);  ///< Text pill background fill
  QColor  textOutline    = QColor(0, 0, 0, 0);  ///< Text outline color
  bool    hasCallout     = false;               ///< Leader-line callout toggle
  QPointF calloutTarget;                        ///< Leader-line target point
  NumberStyle numberStyle
      = NumberStyle::Decimal;  ///< Step badge numbering style
  HighlightMode highlightMode
      = HighlightMode::Freehand;    ///< Highlighter geometry mode
  bool   highlightMultiply = true;  ///< Multiply vs normal source-over blending
  bool   brushMode         = false;  ///< Freehand brush mode for blur/mosaic
  double magnifierZoom     = 2.5;    ///< Magnifier lens zoom factor
  bool   watermarkTiled    = true;   ///< Tile watermark across image
  double watermarkAngle    = -30.0;  ///< Watermark rotation angle in degrees

  bool operator==(const Annotation&) const = default;

  /// Returns true if v2-only tools or non-default extended properties are used.
  bool hasExtendedProperties() const;

  /// Step badge radius in image pixels, derived from width.
  double numberRadius() const { return qMax(9.0, width * 2.5); }

  bool isValid() const;

  /// Bounding box in image coordinates (computed from font metrics for text).
  QRectF bounds() const;

  /// Hit test in image coordinates with extra pixel tolerance.
  bool hitTest(const QPointF& point, double tolerance = 4.0) const;

  void translate(const QPointF& delta);

  /// Control handles: endpoints + bend midpoint for arrows, vertices for
  /// polylines, source/rim/lens for magnifier.
  QVector<QPointF> handles() const;
  void             moveHandle(int index, const QPointF& position);

  /// Draws in image coordinates (painter must already hold the view transform).
  void draw(QPainter& painter) const;

  QFont textFont() const;

  /// Source radius and lens center geometry shared by drawing and rendering.
  double  magnifierSourceRadius() const;
  QPointF magnifierLensCenter() const;

private:
  friend class AnnotationDocument;
  void   translateCoordinates(const QPointF& delta);
  QRectF normalizedRect() const;
};

}  // namespace pinpix
