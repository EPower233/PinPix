#include "backend/BackendFactory.h"

#ifdef Q_OS_WIN
#include "backend/WindowsBackend.h"

namespace pinpix {

BackendChoice BackendFactory::resolve(BackendKind,
                                      const QString&,
                                      const QString&,
                                      const QString&,
                                      const QString&,
                                      const QString&,
                                      const QString&,
                                      bool) {
  return {BackendKind::Windows, QStringLiteral("Windows desktop (Win32)")};
}

CaptureBackend* BackendFactory::create(const BackendChoice&, QString* error) {
  if (error) { error->clear(); }
  return new WindowsBackend;
}

}  // namespace pinpix

#else
#include "backend/wayland/PortalWaylandBackend.h"
#include "backend/wayland/WaylandBackend.h"
#include "backend/wayland/WlrootsBackend.h"
#include "i18n/I18n.h"
#ifdef PINPIX_WITH_X11
#include "backend/x11/X11Backend.h"
#endif

namespace pinpix {

namespace {

bool isWlrootsDesktop(const QString& currentDesktop,
                      const QString& hyprlandSig,
                      const QString& swaySock,
                      const QString& niriSock) {
  if (!hyprlandSig.isEmpty() || !swaySock.isEmpty() || !niriSock.isEmpty()) {
    return true;
  }
  for (const char* keyword :
       {"Hyprland", "sway", "niri", "river", "wayfire", "wlroots"}) {
    if (currentDesktop.contains(QLatin1String(keyword), Qt::CaseInsensitive)) {
      return true;
    }
  }
  return false;
}

}  // namespace

BackendChoice BackendFactory::resolve(BackendKind    requested,
                                      const QString& sessionType,
                                      const QString& waylandDisplay,
                                      const QString& currentDesktop,
                                      const QString& hyprlandSig,
                                      const QString& swaySock,
                                      const QString& niriSock,
                                      bool           inFlatpak) {
  if (requested == BackendKind::X11) {
    return {BackendKind::X11, i18n::tr("Explicitly request the X11 backend")};
  }
  if (requested == BackendKind::WaylandKWin) {
    return {BackendKind::WaylandKWin,
            i18n::tr("Explicitly request the KDE KWin Wayland backend")};
  }
  if (requested == BackendKind::WaylandWlroots) {
    return {BackendKind::WaylandWlroots,
            i18n::tr("Explicitly request the wlroots Wayland backend")};
  }
  if (requested == BackendKind::WaylandPortal) {
    return {BackendKind::WaylandPortal,
            i18n::tr("Explicitly request the XDG Portal Wayland backend")};
  }

  const bool isWaylandSession
      = !waylandDisplay.isEmpty()
        && sessionType.compare(QLatin1String("wayland"), Qt::CaseInsensitive)
               == 0;

  if (requested == BackendKind::Wayland || isWaylandSession) {
    if (inFlatpak) {
      return {BackendKind::WaylandPortal,
              i18n::tr("Wayland session inside Flatpak sandbox (%1): using XDG "
                       "Screenshot portal backend")
                  .arg(currentDesktop.isEmpty() ? i18n::tr("Unknown Desktop")
                                                : currentDesktop)};
    }
    if (currentDesktop.contains(QLatin1String("KDE"), Qt::CaseInsensitive)) {
      return {BackendKind::WaylandKWin,
              i18n::tr("Wayland session + KDE desktop (WAYLAND_DISPLAY=%1)")
                  .arg(waylandDisplay)};
    }
    if (isWlrootsDesktop(currentDesktop, hyprlandSig, swaySock, niriSock)) {
      return {BackendKind::WaylandWlroots,
              i18n::tr("Wayland session + wlroots/Smithay desktop (%1)")
                  .arg(currentDesktop)};
    }
    if (requested == BackendKind::Wayland && currentDesktop.isEmpty()
        && waylandDisplay.isEmpty()) {
      return {BackendKind::WaylandKWin,
              i18n::tr(
                  "Explicitly request the Wayland backend (defaults to KWin)")};
    }
    return {
        BackendKind::WaylandPortal,
        i18n::tr(
            "Wayland session (%1): using generic XDG Screenshot portal backend")
            .arg(currentDesktop.isEmpty() ? i18n::tr("Unknown Desktop")
                                          : currentDesktop)};
  }

  return {
      BackendKind::X11,
      i18n::tr("Not a Wayland session (XDG_SESSION_TYPE=%1)").arg(sessionType)};
}

CaptureBackend* BackendFactory::create(const BackendChoice& choice,
                                       QString*             error) {
  switch (choice.kind) {
    case BackendKind::Wayland:
    case BackendKind::WaylandKWin:
      return new WaylandBackend();
    case BackendKind::WaylandWlroots:
      return new WlrootsBackend();
    case BackendKind::WaylandPortal:
      return new PortalWaylandBackend();
    case BackendKind::X11: {
#ifdef PINPIX_WITH_X11
      return new X11Backend();
#else
      if (error) {
        *error = i18n::tr(
            "X11 backend is not enabled in this build; please run in a Wayland "
            "session");
      }
      return nullptr;
#endif
    }
    case BackendKind::Auto:
    default:
      if (error) { *error = i18n::tr("Unresolved backend type"); }
      return nullptr;
  }
}

}  // namespace pinpix
#endif  // Q_OS_WIN
