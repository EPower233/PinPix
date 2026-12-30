// Pure backend selection logic (Wayland-first: KDE KWin -> wlroots/Smithay ->
// XDG Portal -> optional X11).
#pragma once

#include "backend/CaptureBackend.h"

namespace pinpix {

enum class BackendKind {
  Auto,
  Wayland,  ///< Compatibility alias: auto-selects the matching Wayland backend
            ///< (KWin/wlroots/Portal).
  WaylandKWin,
  WaylandWlroots,
  WaylandPortal,
  X11,
#ifdef Q_OS_WIN
  Windows,
#endif
};

struct BackendChoice {
  BackendKind kind = BackendKind::Auto;
  QString     reason;
};

class BackendFactory {
public:
  static BackendChoice resolve(BackendKind    requested,
                               const QString& sessionType,
                               const QString& waylandDisplay,
                               const QString& currentDesktop,
                               const QString& hyprlandSig = {},
                               const QString& swaySock    = {},
                               const QString& niriSock    = {},
                               bool           inFlatpak   = false);

  static CaptureBackend* create(const BackendChoice& choice, QString* error);
};

}  // namespace pinpix
