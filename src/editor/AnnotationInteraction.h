// Shared annotation interaction helpers used by the capture overlay and
// AnnotationCanvas.
#pragma once

#include "editor/AnnotationDocument.h"

namespace pinpix {

namespace AnnotationInteraction {

inline constexpr double kDefaultHitTolerance = 5.0;
inline constexpr double kDefaultHandleRadius = 5.0;

bool isInteractive(const Annotation& item);
bool isFreehandTool(ToolKind kind);
bool canDuplicateOnAltDrag(ToolKind kind);

/// Top-to-bottom hit test. When forCopy is true, applies Alt-drag copy rules
/// (hollow rectangles/ellipses hit their interior; restricted to the active
/// tool or Select).
int hitAnnotation(const AnnotationDocument& document,
                  const QPointF&            imagePos,
                  double                    tolerance  = kDefaultHitTolerance,
                  bool                      forCopy    = false,
                  ToolKind                  activeTool = ToolKind::Select);

/// Handle hit test for the selected layer; returns the nearest handle index or
/// -1.
int hitHandle(const AnnotationDocument& document,
              int                       index,
              const QPointF&            imagePos,
              double                    handleRadius = kDefaultHandleRadius);

/// Returns true if any visible region effect (blur/mosaic) exists at or above
/// fromIndex.
bool isCoveredByRegionEffect(const AnnotationDocument& document, int fromIndex);

/// Returns true if a visible region effect above textIndex intersects its
/// bounds.
bool isTextObscuredByRegionEffect(const AnnotationDocument& document,
                                  int                       textIndex);

/// Shift axis lock: constrains current horizontally or vertically relative to
/// origin.
QPointF constrainAxis(const QPointF& origin, const QPointF& current);

/// Snaps current onto a line through origin in stepDegrees increments (for
/// Shift-straightened strokes).
QPointF constrainAngle(const QPointF& origin,
                       const QPointF& current,
                       double         stepDegrees = 15.0);

/// Computes the next sequential step label; returns empty and sets
/// overflow=true at quint64 max.
QString nextNumberText(const AnnotationDocument& document,
                       bool*                     overflow = nullptr,
                       NumberStyle               style = NumberStyle::Decimal);

/// Constructs an initial annotation draft for the given tool.
Annotation makeInitialAnnotation(ToolKind       kind,
                                 const QPointF& origin,
                                 const QColor&  color,
                                 int            width);

}  // namespace AnnotationInteraction

}  // namespace pinpix
