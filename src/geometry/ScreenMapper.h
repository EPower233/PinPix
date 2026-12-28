// Single source of truth for logical-coordinate <-> physical-pixel conversions.
//
// KWin may report fractional logical frame geometries, while
// org.kde.KWin.ScreenShot2's CaptureArea takes logical coordinates and returns
// physical pixels plus scale.
#pragma once

#include "core/Types.h"

namespace pinpix {

class ScreenMapper {
public:
  void                setOutputs(const QVector<OutputInfo>& outputs);
  QVector<OutputInfo> outputs() const { return m_outputs; }

  /// Returns the output containing logicalPoint, falling back to the first
  /// output.
  const OutputInfo* outputAt(const QPointF& logicalPoint) const;
  const OutputInfo* outputByName(const QString& name) const;

  /// Converts a global logical rect to physical pixels relative to the output's
  /// top-left.
  QRect toPhysical(const QRectF& logical, const OutputInfo& out) const;

  /// Converts an output-relative physical pixel rect to global logical
  /// coordinates.
  QRectF toLogical(const QRect& physical, const OutputInfo& out) const;

  /// Converts a physical pixel size to logical size on the given output.
  QSizeF toLogicalSize(const QSize& physical, const OutputInfo& out) const;

  /// Rounds to nearest integer consistently across positive and negative
  /// coordinates.
  static int roundCoord(double v);

private:
  QVector<OutputInfo> m_outputs;
};

}  // namespace pinpix
