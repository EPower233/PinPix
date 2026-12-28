// Internal styles and shared constants for src/overlay/*.cpp.
#pragma once

#include "editor/Annotation.h"
#include "ui/Theme.h"

#include <QColor>
#include <QIcon>
#include <QString>

namespace pinpix::overlay_style {

inline constexpr int kDimAlpha = 120;
inline const QColor  kAccent(0x3d, 0xae, 0xff);
inline constexpr int kHistoryLimit = 100;
inline const QString kSelectionHistory
    = QStringLiteral("capture/selectionHistory");

// Custom-painted toolbar layout and palette.
inline constexpr int kBarHeight = 40;
inline constexpr int kBarPad    = 6;
inline constexpr int kBtnSize   = 30;
inline constexpr int kBtnGap    = 2;
inline constexpr int kGroupGap
    = 10;  ///< Group separator width including horizontal padding.
inline constexpr int kIconInset
    = 6;  ///< Icon inset inside a button (18 px icon in 30 px button).
inline constexpr double kHitTolerance
    = 5.0;  ///< Annotation hit tolerance in 1:1 image/screen pixels.
inline constexpr double kHandleRadius
    = 5.0;  ///< Resize-handle hit radius in screen pixels.

// Color and stroke-width popup panels.
inline constexpr int kSwatchSize      = 26;
inline constexpr int kSwatchGap       = 6;
inline constexpr int kSwatchPad       = 8;
inline constexpr int kSwatchColumns   = 5;
inline constexpr int kPanelColorWidth = 2 * kSwatchPad
                                        + kSwatchColumns * kSwatchSize
                                        + (kSwatchColumns - 1) * kSwatchGap;
inline constexpr int kPanelColorHeight
    = 2 * kSwatchPad + 2 * kSwatchSize + kSwatchGap;

inline const QColor kBarBg(26, 28, 33, 238);
inline const QColor kBarBorder(255, 255, 255, 30);
inline const QColor kBtnHover(255, 255, 255, 30);
inline const QColor kBtnPress(255, 255, 255, 58);
inline const QColor kBtnActive(0x3d, 0xae, 0xff, 72);
inline const QColor kIconColor(0xe4, 0xe8, 0xf0);
inline const QColor kSizeTextColor(0xc2, 0xc9, 0xd6);
inline const QColor kSeparator(255, 255, 255, 38);

/// Returns the themed icon for a tool, or a null QIcon to fall back to custom
/// painting.
inline QIcon toolIconFor(ToolKind kind) {
  switch (kind) {
    case ToolKind::Select:
      return ui::iconToolSelect();
    case ToolKind::Arrow:
      return ui::iconToolArrow();
    case ToolKind::Rectangle:
      return ui::iconToolRectangle();
    case ToolKind::Ellipse:
      return ui::iconToolEllipse();
    case ToolKind::Pen:
      return ui::iconToolPen();
    case ToolKind::Text:
      return ui::iconToolText();
    case ToolKind::Highlight:
      return ui::iconToolHighlight();
    case ToolKind::Blur:
      return ui::iconToolBlur();
    case ToolKind::Mosaic:
      return ui::iconToolMosaic();
    case ToolKind::Number:
      return ui::iconToolNumber();
    default:
      break;
  }
  return QIcon();
}

}  // namespace pinpix::overlay_style
