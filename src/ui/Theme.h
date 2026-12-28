// Unified PinPix visual specification (ISSUE-004)
//
// Design principles:
//  - All colors come from QPalette so Breeze light/dark themes are followed
//  automatically without hardcoded colors;
//  - All dimensions come from the spec constants below so the entire UI can be
//  tuned from one place;
//  - App icon uses an embedded transparent PNG; action icons use system theme
//  (Breeze) with fallbacks.
//
// Spec summary (mirrors docs/ui-spec.md):
//   Card radius 12px / Button radius 8px / Card padding 16px / Item spacing
//   10px Bottom bar height 48px / Button height 32px / Button horizontal
//   padding 16px / Icon 20px Font size +1pt relative to system default Card
//   border: 2px dark outer (alpha 100) + 2px accent inner for clear contrast on
//   light and dark backgrounds States: hover = +8% lighter, pressed = -15%
//   darker, disabled = 50% text opacity
//
// 2026-10-16 global scale-up: increased buttons/icons/spacing/font by ~30%
// after feedback that UI felt cramped. Previous version used 16px icons + 24px
// buttons + 6px spacing (too small on modern displays).
#pragma once

#include <QColor>
#include <QIcon>
#include <QPalette>
#include <QPixmap>
#include <QString>
#include <QStringList>

namespace pinpix::ui {

namespace spec {
inline constexpr int cardRadius   = 12;
inline constexpr int buttonRadius = 8;
inline constexpr int cardPadding  = 16;
inline constexpr int gap          = 10;
inline constexpr int barHeight    = 48;
inline constexpr int buttonHeight = 32;
inline constexpr int buttonPadX   = 16;
inline constexpr int iconSize     = 20;
/// Font size delta in pt relative to system default. Check pointSizeF() > 0
/// before adding a non-zero offset.
inline constexpr qreal fontDelta       = 1.0;
inline constexpr int   frameOuterWidth = 2;
inline constexpr int   frameInnerWidth = 2;
inline constexpr int   frameOuterAlpha = 100;
inline constexpr int   frameInnerAlpha = 235;
inline constexpr int   hoverLighten    = 108;
inline constexpr int   pressedDarker   = 118;
inline constexpr int   gapToPixels
    = 0;  // Placeholder so spec values remain visible at a glance
}  // namespace spec

/// Unified card/button palette (all derived from QPalette)
struct CardColors {
  QColor card;         ///< Card background (Window)
  QColor cardText;     ///< Card text (WindowText)
  QColor bar;          ///< Action bar background (Window + slight transparency)
  QColor button;       ///< Secondary button background (Button)
  QColor buttonText;   ///< Secondary button text (ButtonText)
  QColor primary;      ///< Primary button background (Highlight)
  QColor primaryText;  ///< Primary button text (HighlightedText)
  QColor border;       ///< Control border (Mid)
  QColor frameOuter;   ///< Card outer border
  QColor frameInner;   ///< Card inner border (theme highlight)
};

CardColors cardColors(const QPalette& palette);

/// Apply global theme (system / light / dark) and font configuration (P27)
void applyAppearance(const QString& themeMode,
                     const QString& fontFamily,
                     int            fontSizePt);

/// Fetch a system theme icon trying names in order; returns null QIcon if none
/// found (caller falls back to text)
QIcon icon(const QStringList& names);
QIcon icon(const QString& name);

/// Render a monochrome icon in logical pixels at the requested display scale.
QPixmap tintedIcon(const QIcon&  icon,
                   const QSize&  size,
                   qreal         dpr,
                   const QColor& color);

// -- Semantic icons (centralized here for easy theme changes) ----------
QIcon iconEdit();      ///< Edit
QIcon iconSaveAs();    ///< Save As
QIcon iconCopy();      ///< Copy
QIcon iconClose();     ///< Close
QIcon iconRecord();    ///< Record
QIcon iconStop();      ///< Stop
QIcon iconCapture();   ///< Capture
QIcon iconSettings();  ///< Settings
QIcon iconUndo();
QIcon iconRedo();
QIcon iconDelete();
QIcon iconSave();
QIcon iconRefresh();

/// Unified app icon: embedded transparent rounded PNG preserving original
/// resolution and alpha. Falls back to theme camera-photo if resource is
/// unavailable.
QPixmap appIconPixmap(int size);
QIcon   appIcon();

/// Editor tool icons
QIcon iconToolSelect();
QIcon iconToolArrow();
QIcon iconToolRectangle();
QIcon iconToolEllipse();
QIcon iconToolPen();
QIcon iconToolText();
QIcon iconToolHighlight();  ///< Highlight (marker)
QIcon iconToolBlur();       ///< Blur
QIcon iconToolMosaic();     ///< Mosaic
QIcon iconToolNumber();     ///< Counter / step number

}  // namespace pinpix::ui
