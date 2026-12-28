// Cross-compositor floating surface abstraction:
// - Applies wlr-layer-shell roles before show() on supporting Wayland
// compositors
//   (KDE KWin, Hyprland, Sway, Niri, COSMIC).
// - Falls back to frameless always-on-top/fullscreen windows on GNOME Mutter,
// X11, and offscreen runs.
#pragma once

#include <QMargins>
#include <QRegion>
#include <QString>

class QScreen;
class QWidget;

namespace pinpix {

class FloatingSurface {
public:
  enum class Role {
    FullscreenOverlay,  // Anchored to all 4 edges for capture/recording
                        // overlays.
    FullscreenPin,  // Anchored to all 4 edges with input-region click-through
                    // for pins.
    AnchoredPanel,  // Top-left anchored with margin positioning for
                    // recording/scroll indicators.
  };

  enum class Keyboard {
    None,
    OnDemand,
    Exclusive,
  };

  struct Config {
    Role     role     = Role::FullscreenPin;
    Keyboard keyboard = Keyboard::OnDemand;
    QString  scope    = QStringLiteral("on-screen-display");
    bool     topmost  = true;
  };

  /// Returns whether wlr-layer-shell is compiled in and running on a Wayland
  /// platform.
  static bool isLayerShellAvailable();

  /// Configures surface role before show(); returns true if layer-shell was
  /// applied.
  static bool apply(QWidget* widget, const Config& config);

  /// Dynamically toggles always-on-top stacking order.
  static bool setTopmost(QWidget* widget, bool topmost, bool layerShellApplied);

  /// Sets margins relative to the current output's top-left for AnchoredPanel
  /// surfaces.
  static void setMargins(QWidget*        widget,
                         const QMargins& margins,
                         bool            layerShellApplied);

  /// Dynamically updates layer-shell keyboard interactivity (e.g., Exclusive
  /// Esc during countdown).
  static void setKeyboardInteractivity(QWidget* widget,
                                       Keyboard keyboard,
                                       bool     layerShellApplied);

  /// Configures the hit-testing input region for click-through overlays:
  /// - Wayland: maps QWindow::setMask to wl_surface.set_input_region.
  /// - X11: sets XCB_SHAPE_SK_INPUT via runtime-loaded libxcb-shape.so.0 so
  /// click-through
  ///   restricts pointer hit-testing without clipping visuals; on uncomposited
  ///   X11, visualRegion constrains the visible bounding shape.
  static void setInputRegion(QWidget*       widget,
                             const QRegion& region,
                             const QRegion& visualRegion = {});

  /// Moves a floating surface to target screen, resetting layerShellApplied on
  /// screen change.
  static void prepareScreen(QWidget* widget,
                            QScreen* screen,
                            bool&    layerShellApplied);
};

}  // namespace pinpix
