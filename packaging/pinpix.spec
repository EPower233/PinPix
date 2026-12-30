Name:           pinpix
Version:        1.0.1
Release:        1%{?dist}
Summary:        Wayland-first screenshot, annotation, pinning, OCR and recording suite for Linux
License:        MIT
URL:            https://github.com/EPower233/PinPix
Source0:        %{name}-%{version}.tar.gz

BuildRequires:  gcc-c++
BuildRequires:  cmake >= 3.21
BuildRequires:  ninja-build
BuildRequires:  pkgconf-pkg-config
BuildRequires:  qt6-qtbase-devel >= 6.5
BuildRequires:  qt6-qtdeclarative-devel >= 6.5
BuildRequires:  qt6-qtwayland-devel
BuildRequires:  qt6-qtimageformats
BuildRequires:  zlib-devel
BuildRequires:  zxing-cpp-devel >= 2.2
BuildRequires:  kf6-kglobalaccel-devel
BuildRequires:  kf6-kstatusnotifieritem-devel
BuildRequires:  layer-shell-qt-devel
BuildRequires:  pipewire-devel
BuildRequires:  libxcb-devel
BuildRequires:  xcb-util-wm-devel

# Exercise the D-Bus mock, KWin script, real encoders, OOXML, JS engine and bilingual OCR.
BuildRequires:  desktop-file-utils
BuildRequires:  dbus-daemon
BuildRequires:  nodejs
BuildRequires:  /usr/bin/ffmpeg
BuildRequires:  /usr/bin/ffprobe
BuildRequires:  tesseract
BuildRequires:  tesseract-langpack-eng
BuildRequires:  tesseract-langpack-chi_sim
BuildRequires:  google-noto-sans-cjk-fonts

Requires:       qt6-qtwayland
Requires:       qt6-qtdeclarative
Requires:       qt6-qtimageformats
Requires:       wl-clipboard
Requires:       tesseract
Requires:       tesseract-langpack-eng
Requires:       tesseract-langpack-chi_sim
# Fedora ffmpeg-free and full FFmpeg both provide these executables.
Requires:       /usr/bin/ffmpeg
Requires:       /usr/bin/ffprobe
Recommends:     kf6-kservice
Recommends:     xdg-desktop-portal-kde
Recommends:     xdg-desktop-portal-gtk
Recommends:     xdg-desktop-portal-hyprland
Recommends:     grim
Recommends:     pulseaudio-utils
Recommends:     speech-dispatcher-utils
Suggests:       xclip
Suggests:       xdotool
Suggests:       onnxruntime

%description
PinPix is a Wayland-first screenshot, annotation, desktop pinning, offline AI OCR/vision,
long-screenshot, image stitching and screen recording suite built with Qt 6 / C++20.
It provides native KWin integration on KDE Plasma 6, wlr-layer-shell + grim support on
Hyprland/Sway/Niri, XDG Desktop Portal support on GNOME/COSMIC, and full X11 desktop
support (XFCE, Cinnamon, MATE, i3, Openbox, LXQt). Optional runtime-loaded ONNX Runtime
unlocks offline PP-OCRv4, Pix2Text-MFR formula OCR, ISNet/U2-Netp cutout, and Big-LaMa inpainting.

%prep
%autosetup
chmod 0644 LICENSE README.md README.zh-CN.md CHANGELOG.md CONTRIBUTING.md docs/ARCHITECTURE.md

%build
%cmake -G Ninja -DCMAKE_BUILD_TYPE=Release
%cmake_build

%install
%cmake_install

%check
desktop-file-validate %{buildroot}%{_datadir}/applications/%{name}.desktop
# Keep Qt settings and local sockets separate from the builder's session.
export HOME="$PWD/test-home"
export XDG_RUNTIME_DIR="$HOME/runtime"
export XDG_CONFIG_HOME="$HOME/.config"
export XDG_DATA_HOME="$HOME/.local/share"
export XDG_CACHE_HOME="$HOME/.cache"
install -d -m 0700 "$HOME" "$XDG_RUNTIME_DIR"
unset DISPLAY WAYLAND_DISPLAY DBUS_SESSION_BUS_ADDRESS
export QT_QPA_PLATFORM=offscreen
%ctest -- --timeout 120 --no-tests=error

%files
%license LICENSE
%doc README.md README.zh-CN.md CHANGELOG.md CONTRIBUTING.md docs/ARCHITECTURE.md
%{_bindir}/%{name}
%{_datadir}/applications/%{name}.desktop
%{_datadir}/metainfo/local.pinpix.PinPix.metainfo.xml
%{_datadir}/icons/hicolor/512x512/apps/%{name}.png
%{_mandir}/man1/%{name}.1*

%changelog
* Wed Dec 30 2026 E_Power <64777601+EPower233@users.noreply.github.com> - 1.0.1-1
- Support bidirectional scrolling capture with a movable preview bar.
- Warn about unmatched views and return exit code 5 for partial output.
- Improve cropping and alignment on pages with repeating patterns.

* Mon Dec 28 2026 E_Power <64777601+EPower233@users.noreply.github.com> - 1.0.0-1
- Initial public 1.0.0 release of PinPix (Wayland-first + X11 multi-desktop screenshot, annotation, pinning, offline ONNX AI vision, scrolling capture, and screen recording suite)
