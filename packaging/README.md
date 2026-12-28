# Packaging & Build Guide

PinPix supports **Wayland-first** desktops (KDE Plasma 6, Hyprland, Sway, Niri, GNOME, COSMIC) and **X11** desktops (XFCE, Cinnamon, MATE, KDE X11, i3, Openbox, LXQt).

After building or installing, run environment diagnostics:

```bash
pinpix --doctor
```

## 1. Fedora / RHEL / openSUSE (RPM)

### Build and runtime dependencies (Fedora 41+)

```bash
sudo dnf install gcc-c++ cmake ninja-build pkgconf-pkg-config \
  qt6-qtbase-devel qt6-qtdeclarative-devel qt6-qtwayland-devel qt6-qtimageformats \
  zlib-devel zxing-cpp-devel pipewire-devel \
  kf6-kglobalaccel-devel kf6-kstatusnotifieritem-devel layer-shell-qt-devel \
  libxcb-devel xcb-util-wm-devel \
  wl-clipboard ffmpeg-free tesseract tesseract-langpack-eng tesseract-langpack-chi_sim \
  pulseaudio-utils grim

# Optional: X11 clipboard/auto-scroll and offline ONNX AI runtime
sudo dnf install xclip xdotool onnxruntime
```

### Build `.rpm` from spec

```bash
sudo dnf install rpm-build dnf5-plugins
sudo dnf builddep ./packaging/pinpix.spec
git archive --format=tar.gz --prefix=pinpix-1.0.0/ -o ~/rpmbuild/SOURCES/pinpix-1.0.0.tar.gz HEAD
rpmbuild -bb ./packaging/pinpix.spec
```

### Pure Wayland build (no KF6, LayerShellQt, or X11)

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DPINPIX_ENABLE_KF6=OFF -DPINPIX_ENABLE_LAYERSHELL=OFF -DPINPIX_ENABLE_X11=OFF
cmake --build build
sudo cmake --install build
```

## 2. Arch Linux / EndeavourOS / Manjaro (PKGBUILD)

```bash
sudo pacman -S --needed base-devel cmake ninja pkgconf \
  qt6-base qt6-declarative qt6-wayland qt6-imageformats \
  zlib zxing-cpp pipewire wl-clipboard ffmpeg \
  tesseract tesseract-data-eng tesseract-data-chi_sim \
  kglobalaccel kstatusnotifieritem layer-shell-qt grim libpulse

# Optional: offline ONNX AI runtime and X11 helpers
sudo pacman -S --needed onnxruntime xclip xdotool

# Build and install locally with packaging/PKGBUILD
cd packaging && makepkg -si
```

## 3. Debian 13 (Trixie) / Ubuntu 24.04+ (DEB)

> Prebuilt `.deb` packages are built separately per distro (`*_debian13.deb` for Debian 13 / Qt 6.8, `*_ubuntu2604.deb` for Ubuntu 26.04 / Qt 6.10). Do not install an Ubuntu `.deb` on Debian 13; install the matching package or build locally below.

> **X11 tiling WMs (i3 / bspwm / dwm)**: PinPix sets `_NET_WM_WINDOW_TYPE_UTILITY` (`Qt::Tool`) on floating pins and HUDs so i3 floats them automatically without modifying tiled windows. If your i3 config overrides utility windows, add:
> `for_window [title="^pinpix-(pin|hud)$"] floating enable, border none`

```bash
sudo apt update && sudo apt install -y \
  build-essential cmake ninja-build pkgconf \
  qt6-base-dev qt6-declarative-dev qt6-wayland-dev qt6-image-formats-plugins \
  libzxing-dev zlib1g-dev libpipewire-0.3-dev \
  libxcb1-dev libxcb-shm0-dev libxcb-ewmh-dev \
  wl-clipboard ffmpeg tesseract-ocr tesseract-ocr-eng tesseract-ocr-chi-sim \
  pulseaudio-utils grim xclip xdotool

# Optional KDE Plasma 6 integration (skip on GNOME/XFCE/COSMIC if undesired)
sudo apt install -y libkf6globalaccel-dev libkf6statusnotifieritem-dev liblayershellqtinterface-dev

# Optional offline ONNX Runtime
sudo apt install -y libonnxruntime1.23 || true

cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build
sudo cmake --install build
```

Or build a `.deb` package directly:

```bash
cp -r packaging/debian debian
dpkg-buildpackage -us -uc -b
```

## 4. Portable AppImage

AppImage bundles Qt 6 and core libraries; optional CLI tools (`ffmpeg`, `tesseract`, `wl-clipboard`/`xclip`, `grim`) are resolved from the host `PATH`.

```bash
chmod +x packaging/appimage/build-appimage.sh
./packaging/appimage/build-appimage.sh
./dist/PinPix-1.0.0-x86_64.AppImage
```

## 5. Flatpak

```bash
flatpak-builder --user --install --force-clean build-flatpak \
  packaging/flatpak/local.pinpix.PinPix.yml
flatpak run local.pinpix.PinPix
```

## 6. Migrating from Legacy `pinkde` & Autostart Cleanup

System package uninstall (`apt purge` / `dnf remove`) intentionally leaves user files under `$HOME` untouched:

- Legacy `.pinkde` project files open directly in PinPix (**Open Project** lists both `*.pinpix` and `*.pinkde`).
- To migrate legacy settings manually, copy `~/.config/pinkde/pinkde.conf` to `~/.config/pinpix/pinpix.conf`.
- To disable autostart before or after uninstalling, uncheck **Launch at login** in **Settings → Interface** or remove `~/.config/autostart/pinpix.desktop`.
