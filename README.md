# PinPix

> **Windows x64 Preview 4** · [Download and build instructions](WINDOWS.md). This tag contains the Windows port. The feature and packaging guide below describes the [Linux edition](https://github.com/EPower233/PinPix/tree/main).

English | [简体中文](README.zh-CN.md) · [Source guide](docs/SOURCE_GUIDE.md) · [中文源码导读](docs/SOURCE_GUIDE.zh-CN.md)

A native Qt 6 / C++20 screenshot, annotation, desktop pinning, offline OCR/AI, and screen recording suite for Linux. Designed Wayland-first (KDE Plasma 6 / KWin, wlroots/Smithay compositors, GNOME / COSMIC via XDG Desktop Portal) with full X11 desktop support.

PinPix is an independent MIT-licensed implementation inspired by the workflow and ergonomics of PixPin, with no third-party proprietary code, models, or cloud account requirements.

## Features

- **Cross-desktop capture**:
  - **KDE Plasma 6 (Wayland)**: KWin `ScreenShot2` zero-popup frozen-frame capture, KWin window tree integration, and `wlr-layer-shell` overlays.
  - **Hyprland / Sway / Niri (wlroots / Smithay)**: `grim` capture, compositor IPC window tree, and `wlr-layer-shell` surfaces.
  - **GNOME / COSMIC**: `xdg-desktop-portal` Screenshot, ScreenCast, and GlobalShortcuts (builds cleanly without KDE Frameworks or X11).
  - **X11 (XFCE / Cinnamon / MATE / i3 / Openbox / LXQt)**: XCB + MIT-SHM (16/24/32-bit, HiDPI-aware), RandR multi-monitor, XFixes cursor compositing, EWMH window filtering, XShape click-through + floating utility hints for tiling WMs, `XGrabKey` global shortcuts, and `xclip` persistent clipboard for images, GIFs, file lists, and text (`xsel` persists plain text only).
  - Smart window and UI element snapping (`Tab` / wheel hierarchy cycling), single-screen vs. virtual-desktop toggle (`M`), pixel loupe & multi-format color picker (`Alt` + `WASD` + `C`), delayed/preset/freeform/polygon/multi-region capture, alignment guides, and rounded-corner/shadow framing.
- **In-place annotation & layered editor**:
  - Rectangles, ellipses, arrows, polylines, pen, highlighter, text (with Fcitx5/IBus IME preedit), auto-renumbering step badges, mosaic, blur, spotlight, magnifier, tiled watermarks, and eraser.
  - Full non-destructive layer panel, `.pinpix` project save/reopen, and print/PDF export.
- **Floating desktop pins**:
  - Images, animated GIF/WebP/APNG, plain/rich text, color swatches, file lists, rendered LaTeX math cards, and live window feeds.
  - Damage-tracked fixed surfaces for smooth high-refresh dragging, click-through mode with draggable exit handle (`P`), in-pin OCR text selection and translation (`T`), thumbnail cropping, non-destructive color filters, groups, and cross-session restore.
- **Offline ONNX AI vision (optional, zero compile-time dependency)**:
  - Dynamically loads system `libonnxruntime.so` at runtime via `QLibrary` and downloads SHA-256 verified open-source weights on demand, falling back cleanly to classic offline engines when absent:
    - **PP-OCRv4 Mobile** (bilingual OCR, pin text selection, privacy redaction) -> Tesseract fallback
    - **Pix2Text-MFR INT8** (math formula to LaTeX / MathML / OMML) -> CLI / heuristic fallback
    - **ISNet-INT8 / U2-Netp** (background removal with brush refinement) -> border flood-fill fallback
    - **Big-LaMa INT8** (object removal / watermark inpainting) -> Poisson diffusion fallback
  - Table extraction to CSV / `.xlsx`, document layout export to Markdown / `.docx`, ZXing 1D/2D barcode scanning, and text/in-place image translation.
- **Scrolling capture, image stitcher, recording & scripting**:
  - Vertical and horizontal scrolling screenshots (SSE2-accelerated overlap alignment, fixed-bar cropping, >32k px support) and a freeform multi-image stitcher.
  - Select a region and press `Ctrl+L` to capture in either direction. Drag the status text to move the bar. Click the thumbnail to hide it and **Preview** to reopen it. With the bar focused, press `R` twice within five seconds to discard progress and restart here.
  - A red indicator means the current view is missing. Scroll back to the view shown in the preview, then scroll slowly. **Done** lets you resume or keep just the matched part. In resident mode the screenshot shortcut also finishes capture. The CLI reports `SCROLL partial` and exits with code `5` for incomplete output. If the bar cannot be shown in a one-shot capture, select a smaller area or set `--scroll-ms`.
  - Pipelined screen recording (PipeWire / ScreenShot2 / X11 MIT-SHM) to MP4, GIF, or animated WebP with dual-track audio mixing, key/mouse HUD, V4L2 webcam PiP, post-recording trim/crop/speed editor, and crash recovery.
  - Built-in `QJSEngine` shortcut scripting (`--run-script` / `--script-file` / custom tray actions).
- **Internationalization**: English native UI and CLI with embedded Simplified Chinese (`pinpix_zh_CN.ts`), runtime switching via `--lang` or Settings, and drop-in `.ts`/`.qm` translations under `~/.local/share/pinpix/i18n/`.

## Installation

Download prebuilt packages from [GitHub Releases](https://github.com/EPower233/PinPix/releases) and verify `SHA256SUMS` (choose the `.deb` matching your distro's Qt 6 baseline — Debian 13 and Ubuntu 26.04 packages are built separately):

```bash
# Fedora / RHEL
sudo dnf install ./pinpix-1.0.0-1.*.rpm

# Debian 13 (Trixie)
sudo apt install ./pinpix_1.0.0-1_*_debian13.deb

# Ubuntu 26.04
sudo apt install ./pinpix_1.0.0-1_*_ubuntu2604.deb

# Arch Linux
cd packaging && makepkg -si
```

> **Upgrading from legacy `pinkde` / uninstalling**: Package removal does not delete user configuration or autostart files under `$HOME`. Existing `.pinkde` projects can be opened directly via **Open Project**; to migrate old settings manually, copy `~/.config/pinkde/pinkde.conf` to `~/.config/pinpix/pinpix.conf`. Before or after uninstalling, disable autostart in **Settings → Interface** or remove `~/.config/autostart/pinpix.desktop`.

Verify your runtime environment after installation:

```bash
pinpix --doctor
pinpix
```

See [packaging/README.md](packaging/README.md) for full distro dependency lists, Flatpak, AppImage, and pure-Wayland (no KF6 / no X11) build instructions.

## Desktop Compatibility

| Desktop / Compositor | Protocol | Default Backend | Overlay / Pin Mechanism | Global Hotkeys |
| --- | --- | --- | --- | --- |
| **KDE Plasma 6** | Wayland | `WaylandBackend` (KWin ScreenShot2) | `wlr-layer-shell` + `set_input_region` | `KGlobalAccel` / Portal |
| **Hyprland / Sway / Niri** | Wayland | `WlrootsBackend` (`grim` + IPC) | `wlr-layer-shell` | XDG Portal / compositor |
| **GNOME / COSMIC** | Wayland | `PortalWaylandBackend` | Frameless always-on-top windows | `XDG GlobalShortcuts` |
| **XFCE / Cinnamon / MATE / i3 / Openbox / LXQt** | X11 | `X11Backend` (XCB + MIT-SHM + RandR + XFixes) | `XCB_SHAPE_SK_INPUT` | `XGrabKey` |

## Common Shortcuts

| Workflow | Shortcuts |
| --- | --- |
| **Capture** | `pinpix --capture`, tray click, or configured global shortcut |
| **Smart selection** | Click window/element, `Tab` mode switch, wheel hierarchy, `R` / `Shift+R` history rect, `M` monitor toggle |
| **Fine tuning & color** | Arrow keys (1px), `Shift+Arrow` (10px), `Ctrl+Arrow` expand, `Ctrl+Alt+Arrow` shrink. Hold `Alt` for the magnifier. Use `WASD` to move the sampling point and `C` to copy the color. |
| **Shapes & guides** | `F` lasso, `V` polygon (`B` curve), `U` multi-region, `G` guides/grid, `K` lock ratio, `F2` exact geometry, `Ctrl+B` frame/shadow |
| **Annotate & export** | `1`-`9`/`0` tools, `Ctrl+Z`/`Ctrl+Y` undo/redo, `Enter` default action, `Ctrl+C` copy, `Ctrl+S` save, `Ctrl+Shift+S` quick save, `E` editor |
| **Pins** | `Ctrl+T` pin, `Ctrl+Shift+T` live window pin, wheel zoom, `Ctrl+Wheel` opacity, `P` click-through, `T` text select, `L` lock |
| **OCR, scroll & record** | `Ctrl+O` / `Shift+C` OCR, `Ctrl+Shift+C` OCR & copy, `Q` QR/barcode, `Ctrl+L` scroll capture, `Ctrl+G` record, `Ctrl+P` print |

## Building from Source

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure
```

To build without KDE Frameworks, `LayerShellQt`, or X11:

```bash
cmake -S . -B build-wayland -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DPINPIX_ENABLE_KF6=OFF -DPINPIX_ENABLE_LAYERSHELL=OFF -DPINPIX_ENABLE_X11=OFF
cmake --build build-wayland
```

Optional developer probes under `tools/probes/` can be enabled with `-DPINPIX_BUILD_PROBES=ON`.

## Documentation

- [Source guide · From a mouse drag to a PNG](docs/SOURCE_GUIDE.md) — Trace a screenshot, check capture timing with QtTest, and explore recording cancellation and the writer thread.
- [CHANGELOG.md](CHANGELOG.md)
- [CONTRIBUTING.md](CONTRIBUTING.md)
- [SECURITY.md](SECURITY.md)
- [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)
- [docs/Desktop-Verification-Checklist.md](docs/Desktop-Verification-Checklist.md)
- [packaging/README.md](packaging/README.md)

## License

MIT License. Evolved from the MIT-licensed SeaShot project (`f890ec4f1ca10b48fb2cac427cbcaee1c6026a39`); original copyright notice is preserved in [LICENSE](LICENSE).
