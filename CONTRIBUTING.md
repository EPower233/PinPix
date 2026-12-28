# Contributing to PinPix

Thank you for your interest in contributing to PinPix.

## Development Setup

### Prerequisites
- C++20 compiler (`g++ >= 12` or `clang++ >= 16`)
- CMake `>= 3.21`, Ninja, `pkgconf`
- Qt 6 (`Qt6Core`, `Qt6Gui`, `Qt6Widgets`, `Qt6DBus`, `Qt6Network`, `Qt6Concurrent`, `Qt6PrintSupport`, `Qt6Qml`, `Qt6Test`, `Qt6WaylandClient`)
- `zxing-cpp >= 2.2`, `zlib`, `libpipewire-0.3` (optional), `libxcb` + `xcb-ewmh` (optional), KDE Frameworks 6 (`KF6GlobalAccel`, `KF6StatusNotifierItem`, `LayerShellQt`, all optional)
- Test runtime tools: `dbus-daemon`, `nodejs`, `ffmpeg`, `tesseract` (`eng` + `chi_sim`), `fonts-dejavu-core` / `fonts-noto-cjk`

See [packaging/README.md](packaging/README.md) for single-command dependency installation on Fedora, Debian/Ubuntu, and Arch Linux.

### Building and Testing

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build
QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure
```

To verify pure-Wayland builds without KDE Frameworks or X11:

```bash
cmake -S . -B build-wayland -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DPINPIX_ENABLE_KF6=OFF -DPINPIX_ENABLE_LAYERSHELL=OFF -DPINPIX_ENABLE_X11=OFF
cmake --build build-wayland
QT_QPA_PLATFORM=offscreen ctest --test-dir build-wayland --output-on-failure
```

To build the developer probes under `tools/probes/`:

```bash
cmake -S . -B build -DPINPIX_BUILD_PROBES=ON
cmake --build build --target pinpix_hover pinpix_interactions pinpix_perf
```

## Code Style & Architecture Rules

1. **English-native source**: All comments, internal logs, CMake messages, and `i18n::tr(...)` source strings must be written in clear English. Add or update Simplified Chinese translations in `resources/i18n/pinpix_zh_CN.ts`.
2. **Formatting**: Format modified C++ files with `clang-format` using the repository's `.clang-format` and use LF line endings (`.editorconfig` / `.gitattributes`).
3. **Strict DAG & UI isolation**: PinPix enforces a cycle-free module graph and keeps `QtWidgets` / `ui/` headers out of all 12 core, domain, and engine modules (`ai`, `backend`, `config`, `core`, `geometry`, `hotkey`, `i18n`, `ocr`, `record`, `script`, `scroll`, `util`). Verify before opening a PR:
   ```bash
   python3 scripts/check-architecture.py
   ```
4. **Zero compiler warnings**: Keep `-Wall -Wextra -Wno-unused-parameter` clean on both GCC and Clang.

## Pull Request Checklist

- [ ] Code compiles cleanly with zero warnings (standard build and, when touching backends/platform code, pure-Wayland build).
- [ ] `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure` passes.
- [ ] `python3 scripts/check-architecture.py` passes.
- [ ] Modified C++ files are formatted with `.clang-format` and use LF endings.
- [ ] New features or bug fixes include targeted unit tests under `tests/`.
