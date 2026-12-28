#!/usr/bin/env bash
# Build a portable Linux AppImage for PinPix using linuxdeploy + linuxdeploy-plugin-qt.
# Usage: ./packaging/appimage/build-appimage.sh [build-dir] [output-dir]
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/../.." && pwd)"
BUILD_DIR="${1:-$ROOT_DIR/build-appimage}"
OUT_DIR="${2:-$ROOT_DIR/dist}"
APPDIR="$BUILD_DIR/AppDir"
ARCH="${ARCH:-$(uname -m)}"
VERSION="$(sed -n 's/^project(PinPix VERSION \([0-9.]*\).*/\1/p' "$ROOT_DIR/CMakeLists.txt" | head -n1)"
VERSION="${VERSION:-1.0.0}"

mkdir -p "$BUILD_DIR" "$OUT_DIR"

echo "==> Configuring PinPix $VERSION for AppImage ($ARCH)..."
# Disable distro-specific KF6/LayerShell dev plugins if absent, or enable auto-detection cleanly
cmake -S "$ROOT_DIR" -B "$BUILD_DIR/cmake-build" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX=/usr \
    -DPINPIX_ENABLE_KF6="${PINPIX_APPIMAGE_KF6:-OFF}" \
    -DPINPIX_ENABLE_LAYERSHELL="${PINPIX_APPIMAGE_LAYERSHELL:-OFF}" \
    -DPINPIX_ENABLE_X11="${PINPIX_APPIMAGE_X11:-ON}"

echo "==> Building PinPix..."
JOBS="${JOBS:-$(nproc)}"
cmake --build "$BUILD_DIR/cmake-build" -j"$JOBS" --target pinpix

echo "==> Staging AppDir..."
rm -rf "$APPDIR"
DESTDIR="$APPDIR" cmake --install "$BUILD_DIR/cmake-build"
# AppImage desktop entry must use bare Exec=pinpix so linuxdeploy resolves usr/bin/pinpix into AppRun
sed -i -E 's#^(Try)?Exec=/usr/bin/pinpix#\1Exec=pinpix#' "$APPDIR/usr/share/applications/pinpix.desktop"

# Locate or download linuxdeploy, linuxdeploy-plugin-qt, and AppImage type2 runtime
TOOLS_DIR="$BUILD_DIR/tools"
mkdir -p "$TOOLS_DIR"
LD_BIN="${LINUXDEPLOY:-$TOOLS_DIR/linuxdeploy-${ARCH}.AppImage}"
LD_QT="${LINUXDEPLOY_PLUGIN_QT:-$TOOLS_DIR/linuxdeploy-plugin-qt-${ARCH}.AppImage}"
AI_RUNTIME="${APPIMAGE_RUNTIME_FILE:-$TOOLS_DIR/runtime-${ARCH}}"

if [ ! -x "$LD_BIN" ]; then
    curl -fSL "https://github.com/linuxdeploy/linuxdeploy/releases/download/continuous/linuxdeploy-${ARCH}.AppImage" -o "$LD_BIN"
    chmod +x "$LD_BIN"
fi
if [ ! -x "$LD_QT" ]; then
    curl -fSL "https://github.com/linuxdeploy/linuxdeploy-plugin-qt/releases/download/continuous/linuxdeploy-plugin-qt-${ARCH}.AppImage" -o "$LD_QT"
    chmod +x "$LD_QT"
fi
if [ ! -s "$AI_RUNTIME" ]; then
    curl -fSL "https://github.com/AppImage/type2-runtime/releases/download/continuous/runtime-${ARCH}" -o "$AI_RUNTIME"
fi

# Detect qmake6 for linuxdeploy-plugin-qt
if [ -z "${QMAKE:-}" ]; then
    for cand in qmake6 /usr/lib/qt6/bin/qmake /usr/bin/qmake-qt6 qmake; do
        if command -v "$cand" >/dev/null 2>&1; then
            export QMAKE="$(command -v "$cand")"
            break
        fi
    done
fi
echo "==> Using QMAKE=${QMAKE:-auto}"

export APPIMAGE_EXTRACT_AND_RUN=1
QT_PLUGIN_DIR=""
if [ -n "${QMAKE:-}" ]; then
    QT_PLUGIN_DIR="$("$QMAKE" -query QT_INSTALL_PLUGINS 2>/dev/null || true)"
fi
WAYLAND_PLATFORMS=""
if [ -n "$QT_PLUGIN_DIR" ] && [ -d "$QT_PLUGIN_DIR/platforms" ]; then
    for p in "$QT_PLUGIN_DIR"/platforms/libqwayland*.so "$QT_PLUGIN_DIR"/platforms/libqoffscreen.so; do
        [ -f "$p" ] || continue
        WAYLAND_PLATFORMS="${WAYLAND_PLATFORMS:+${WAYLAND_PLATFORMS};}$(basename "$p")"
    done
fi
export EXTRA_PLATFORM_PLUGINS="${WAYLAND_PLATFORMS:-libqwayland.so}"
export EXTRA_QT_PLUGINS="wayland-graphics-integration-client;wayland-shell-integration;wayland-decoration-client;imageformats;tls"
export LDAI_RUNTIME_FILE="$AI_RUNTIME"
export LDAI_OUTPUT="$OUT_DIR/PinPix-${VERSION}-${ARCH}.AppImage"
export OUTPUT="$LDAI_OUTPUT"

"$LD_BIN" \
    --appdir "$APPDIR" \
    --executable "$APPDIR/usr/bin/pinpix" \
    --desktop-file "$APPDIR/usr/share/applications/pinpix.desktop" \
    --icon-file "$APPDIR/usr/share/icons/hicolor/512x512/apps/pinpix.png" \
    --plugin qt \
    --output appimage

echo "==> Built AppImage: $OUTPUT"
ls -lh "$OUTPUT"
