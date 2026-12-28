#include "platform/FloatingSurface.h"

#include "util/Log.h"

#include <QGuiApplication>
#include <QLibrary>
#include <QScreen>
#include <QVector>
#include <QWidget>
#include <QWindow>

#include <cstdint>
#include <cstdlib>
#include <cstring>

#ifdef PINPIX_HAVE_LAYERSHELL
#include <LayerShellQt/Window>
#endif

#ifdef PINPIX_WITH_X11
#include <xcb/xcb.h>
#endif

namespace pinpix {

namespace {

#ifdef PINPIX_WITH_X11
constexpr uint8_t kXcbShapeSoSet           = 0;
constexpr uint8_t kXcbShapeSkInput         = 2;
constexpr uint8_t kXcbClipOrderingUnsorted = 0;

struct XShapeApi {
  using RectanglesFn = xcb_void_cookie_t (*)(xcb_connection_t*,
                                             uint8_t,
                                             uint8_t,
                                             uint8_t,
                                             xcb_window_t,
                                             int16_t,
                                             int16_t,
                                             uint32_t,
                                             const xcb_rectangle_t*);
  QLibrary     lib;
  bool         loaded     = false;
  RectanglesFn rectangles = nullptr;

  XShapeApi() {
    lib.setFileNameAndVersion(QStringLiteral("xcb-shape"), 0);
    if (!lib.load()) {
      lib.setFileName(QStringLiteral("libxcb-shape.so.0"));
      if (!lib.load()) { return; }
    }
    rectangles
        = reinterpret_cast<RectanglesFn>(lib.resolve("xcb_shape_rectangles"));
    loaded = rectangles != nullptr;
  }
};

const XShapeApi& xshapeApi() {
  static const XShapeApi api;
  return api;
}

xcb_connection_t* qtX11Connection() {
#if QT_CONFIG(xcb)
  if (auto* x11App
      = qGuiApp ? qGuiApp->nativeInterface<QNativeInterface::QX11Application>()
                : nullptr) {
    return x11App->connection();
  }
#endif
  return nullptr;
}

xcb_atom_t internAtom(xcb_connection_t* conn, const char* name) {
  if (!conn || !name) { return XCB_ATOM_NONE; }
  xcb_intern_atom_reply_t* reply = xcb_intern_atom_reply(
      conn,
      xcb_intern_atom(conn, 0, uint16_t(std::strlen(name)), name),
      nullptr);
  if (!reply) { return XCB_ATOM_NONE; }
  const xcb_atom_t atom = reply->atom;
  std::free(reply);
  return atom;
}

bool isX11CompositorRunning(xcb_connection_t* conn) {
  if (!conn) { return false; }
  static xcb_connection_t* cachedConn = nullptr;
  static xcb_atom_t        cmAtom     = XCB_ATOM_NONE;
  if (cachedConn != conn) {
    cachedConn = conn;
    cmAtom     = internAtom(conn, "_NET_WM_CM_S0");
  }
  if (cmAtom == XCB_ATOM_NONE) { return false; }
  xcb_get_selection_owner_reply_t* reply
      = xcb_get_selection_owner_reply(conn,
                                      xcb_get_selection_owner(conn, cmAtom),
                                      nullptr);
  const bool active = reply && reply->owner != XCB_NONE;
  std::free(reply);
  return active;
}

void applyX11WindowStateHints(QWidget* widget, bool topmost, bool utilityType) {
  xcb_connection_t* conn = qtX11Connection();
  if (!conn || !widget) { return; }
  const auto win = xcb_window_t(widget->winId());
  if (!win) { return; }
  if (utilityType) {
    const xcb_atom_t typeAtom = internAtom(conn, "_NET_WM_WINDOW_TYPE");
    const xcb_atom_t utilAtom = internAtom(conn, "_NET_WM_WINDOW_TYPE_UTILITY");
    if (typeAtom != XCB_ATOM_NONE && utilAtom != XCB_ATOM_NONE) {
      xcb_change_property(conn,
                          XCB_PROP_MODE_REPLACE,
                          win,
                          typeAtom,
                          XCB_ATOM_ATOM,
                          32,
                          1,
                          &utilAtom);
    }
  }
  const xcb_atom_t stateAtom   = internAtom(conn, "_NET_WM_STATE");
  const xcb_atom_t skipTaskbar = internAtom(conn, "_NET_WM_STATE_SKIP_TASKBAR");
  const xcb_atom_t skipPager   = internAtom(conn, "_NET_WM_STATE_SKIP_PAGER");
  const xcb_atom_t above       = internAtom(conn, "_NET_WM_STATE_ABOVE");
  if (stateAtom == XCB_ATOM_NONE) { return; }
  xcb_atom_t atoms[3]{};
  uint32_t   count = 0;
  if (skipTaskbar != XCB_ATOM_NONE) { atoms[count++] = skipTaskbar; }
  if (skipPager != XCB_ATOM_NONE) { atoms[count++] = skipPager; }
  if (topmost && above != XCB_ATOM_NONE) { atoms[count++] = above; }
  if (count > 0) {
    xcb_change_property(conn,
                        XCB_PROP_MODE_REPLACE,
                        win,
                        stateAtom,
                        XCB_ATOM_ATOM,
                        32,
                        count,
                        atoms);
    xcb_flush(conn);
  }
}
#endif

}  // namespace

bool FloatingSurface::isLayerShellAvailable() {
#ifdef PINPIX_HAVE_LAYERSHELL
  return QGuiApplication::platformName().startsWith(QLatin1String("wayland"));
#else
  return false;
#endif
}

bool FloatingSurface::apply(QWidget* widget, const Config& config) {
  if (!widget) { return false; }

  const QString platform = QGuiApplication::platformName();
  const bool    isX11    = platform.startsWith(QLatin1String("xcb"));
  if (isX11 && config.role == Role::FullscreenOverlay) {
    widget->setWindowFlags(widget->windowFlags()
                           | Qt::X11BypassWindowManagerHint);
  } else if (isX11
             && (config.role == Role::FullscreenPin
                 || config.role == Role::AnchoredPanel)) {
    // Use Qt::Tool (_NET_WM_WINDOW_TYPE_UTILITY) on X11 so tiling window
    // managers (i3, bspwm, dwm, etc.) automatically float pin/HUD surfaces
    // instead of tiling them alongside user applications.
    const Qt::WindowFlags utilFlags
        = (widget->windowFlags() & ~Qt::WindowType_Mask) | Qt::Tool;
    if (utilFlags != widget->windowFlags()) {
      widget->setWindowFlags(utilFlags);
    }
  }

  if (!isLayerShellAvailable()) {
    // Non-layer-shell desktops (e.g., GNOME Mutter or X11): keep frameless and
    // apply stays-on-top flag.
    const Qt::WindowFlags flags   = widget->windowFlags();
    const Qt::WindowFlags desired = config.topmost
                                        ? (flags | Qt::WindowStaysOnTopHint)
                                        : (flags & ~Qt::WindowStaysOnTopHint);
    if (desired != flags) { widget->setWindowFlags(desired); }
    widget->createWinId();
#ifdef PINPIX_WITH_X11
    if (isX11
        && (config.role == Role::FullscreenPin
            || config.role == Role::AnchoredPanel)) {
      applyX11WindowStateHints(widget, config.topmost, true);
    }
#endif
    return false;
  }

#ifdef PINPIX_HAVE_LAYERSHELL
  widget->createWinId();
  QWindow* handle = widget->windowHandle();
  if (!handle) {
    SS_WARN() << "[surface] Missing QWindow handle; cannot apply layer-shell";
    return false;
  }
  if (QScreen* target = widget->screen();
      target && handle->screen() != target) {
    handle->setScreen(target);
  }
  if (auto* layerShell = LayerShellQt::Window::get(handle)) {
    layerShell->setLayer(config.topmost ? LayerShellQt::Window::LayerOverlay
                                        : LayerShellQt::Window::LayerTop);
    layerShell->setScope(config.scope);
    if (config.role == Role::AnchoredPanel) {
      layerShell->setAnchors(LayerShellQt::Window::Anchors(
          LayerShellQt::Window::AnchorTop | LayerShellQt::Window::AnchorLeft));
    } else {
      layerShell->setAnchors(LayerShellQt::Window::Anchors(
          LayerShellQt::Window::AnchorTop | LayerShellQt::Window::AnchorBottom
          | LayerShellQt::Window::AnchorLeft
          | LayerShellQt::Window::AnchorRight));
      layerShell->setMargins(QMargins(0, 0, 0, 0));
    }
    layerShell->setExclusiveZone(-1);
    const auto kb = config.keyboard == Keyboard::Exclusive
                        ? LayerShellQt::Window::KeyboardInteractivityExclusive
                    : config.keyboard == Keyboard::None
                        ? LayerShellQt::Window::KeyboardInteractivityNone
                        : LayerShellQt::Window::KeyboardInteractivityOnDemand;
    layerShell->setKeyboardInteractivity(kb);
    return true;
  }
#endif
  return false;
}

bool FloatingSurface::setTopmost(QWidget* widget,
                                 bool     topmost,
                                 bool     layerShellApplied) {
  if (!widget) { return false; }
#ifdef PINPIX_HAVE_LAYERSHELL
  if (layerShellApplied) {
    if (QWindow* handle = widget->windowHandle()) {
      if (auto* layerShell = LayerShellQt::Window::get(handle)) {
        layerShell->setLayer(topmost ? LayerShellQt::Window::LayerOverlay
                                     : LayerShellQt::Window::LayerBottom);
        return true;
      }
    }
  }
#else
  Q_UNUSED(layerShellApplied)
#endif
  const bool            wasVisible = widget->isVisible();
  const Qt::WindowFlags flags      = widget->windowFlags();
  const Qt::WindowFlags desired = topmost ? (flags | Qt::WindowStaysOnTopHint)
                                          : (flags & ~Qt::WindowStaysOnTopHint);
  if (desired != flags) {
    widget->setWindowFlags(desired);
#ifdef PINPIX_WITH_X11
    if (QGuiApplication::platformName().startsWith(QLatin1String("xcb"))) {
      widget->createWinId();
      applyX11WindowStateHints(
          widget,
          topmost,
          (widget->windowFlags() & Qt::WindowType_Mask) == Qt::Tool);
    }
#endif
    if (wasVisible) { widget->show(); }
  }
  return true;
}

void FloatingSurface::setMargins(QWidget*        widget,
                                 const QMargins& margins,
                                 bool            layerShellApplied) {
#ifdef PINPIX_HAVE_LAYERSHELL
  if (layerShellApplied && widget) {
    if (QWindow* handle = widget->windowHandle()) {
      if (auto* layerShell = LayerShellQt::Window::get(handle)) {
        layerShell->setMargins(margins);
      }
    }
  }
#else
  Q_UNUSED(widget)
  Q_UNUSED(margins)
  Q_UNUSED(layerShellApplied)
#endif
}

void FloatingSurface::setKeyboardInteractivity(QWidget* widget,
                                               Keyboard keyboard,
                                               bool     layerShellApplied) {
#ifdef PINPIX_HAVE_LAYERSHELL
  if (layerShellApplied && widget) {
    if (QWindow* handle = widget->windowHandle()) {
      if (auto* layerShell = LayerShellQt::Window::get(handle)) {
        const auto kb
            = keyboard == Keyboard::Exclusive
                  ? LayerShellQt::Window::KeyboardInteractivityExclusive
              : keyboard == Keyboard::None
                  ? LayerShellQt::Window::KeyboardInteractivityNone
                  : LayerShellQt::Window::KeyboardInteractivityOnDemand;
        layerShell->setKeyboardInteractivity(kb);
      }
    }
  }
#else
  Q_UNUSED(widget)
  Q_UNUSED(keyboard)
  Q_UNUSED(layerShellApplied)
#endif
}

void FloatingSurface::setInputRegion(QWidget*       widget,
                                     const QRegion& region,
                                     const QRegion& visualRegion) {
  if (!widget) { return; }
  QWindow* handle = widget->windowHandle();
  if (!handle) { return; }

#ifdef PINPIX_WITH_X11
  if (QGuiApplication::platformName().startsWith(QLatin1String("xcb"))) {
    if (xcb_connection_t* conn = qtX11Connection();
        conn && xshapeApi().loaded) {
      const bool composited = isX11CompositorRunning(conn);
      // Under a composited X11 WM (KDE X11, XFCE, Cinnamon, MATE, picom), clear
      // SK_BOUNDING and rely on ARGB transparency; on uncomposited X11
      // (Openbox, i3, Xvfb), clip SK_BOUNDING to visualRegion to avoid a black
      // backdrop while using SK_INPUT for hit-testing.
      const QRegion bounding
          = composited ? QRegion()
                       : (visualRegion.isEmpty() ? region : visualRegion);
      if (handle->mask() != bounding) { handle->setMask(bounding); }

      const qreal dpr
          = handle->devicePixelRatio() > 0.0 ? handle->devicePixelRatio() : 1.0;
      QVector<xcb_rectangle_t> rects;
      if (region.isEmpty()) {
        xcb_rectangle_t full{};
        full.x     = 0;
        full.y     = 0;
        full.width = uint16_t(qBound(1, qRound(widget->width() * dpr), 32767));
        full.height
            = uint16_t(qBound(1, qRound(widget->height() * dpr), 32767));
        rects.append(full);
      } else {
        rects.reserve(region.rectCount());
        for (const QRect& r : region) {
          xcb_rectangle_t xr{};
          xr.x      = int16_t(qBound(-32768, qRound(r.x() * dpr), 32767));
          xr.y      = int16_t(qBound(-32768, qRound(r.y() * dpr), 32767));
          xr.width  = uint16_t(qBound(1, qRound(r.width() * dpr), 32767));
          xr.height = uint16_t(qBound(1, qRound(r.height() * dpr), 32767));
          rects.append(xr);
        }
      }
      xshapeApi().rectangles(conn,
                             kXcbShapeSoSet,
                             kXcbShapeSkInput,
                             kXcbClipOrderingUnsorted,
                             xcb_window_t(handle->winId()),
                             0,
                             0,
                             uint32_t(rects.size()),
                             rects.constData());
      xcb_flush(conn);
      return;
    }
  }
#else
  Q_UNUSED(visualRegion)
#endif

  if (handle->mask() != region) { handle->setMask(region); }
}

void FloatingSurface::prepareScreen(QWidget* widget,
                                    QScreen* screen,
                                    bool&    layerShellApplied) {
  if (!widget || !screen) { return; }
  const bool widgetChanged = (screen != widget->screen());
  QWindow*   handle        = widget->windowHandle();
  const bool handleChanged = (handle && handle->screen() != screen);
  if (!widgetChanged && !handleChanged) { return; }
  if (widgetChanged) { widget->setScreen(screen); }
  if (handleChanged) { handle->setScreen(screen); }
  layerShellApplied = false;
}

}  // namespace pinpix
