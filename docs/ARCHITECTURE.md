# PinPix Architecture Guide

PinPix is a native **Qt 6 / C++20** Linux screenshot, annotation, pinning, scrolling-capture, screen-recording, and offline AI vision suite — designed Wayland-first (KDE Plasma 6 / KWin, wlroots/Hyprland/Sway/Niri, GNOME/Portal) with full X11 desktop support (XFCE, Cinnamon, MATE, i3, Openbox, LXQt).

## 1. Layered Dependency Graph (Strict DAG)

PinPix is structured into four unidirectional layers with **zero cyclic module dependencies**. All 12 foundation, engine, and adapter modules are strictly isolated from `QtWidgets` and `src/ui/` presentation dialogs.

```mermaid
flowchart TB
    Entry["src/main.cpp (CLI & Process Entry)"] --> App["Layer 4 · Application Orchestration<br/>app/ (Application, ActionRouter, HotkeyController,<br/>RecordingController, RecognitionCoordinator, DiagnosticsRunner, Tray)"]

    App --> Overlay["Layer 3 · Interactive Surfaces & Views<br/>overlay/ (Overlay, OverlayLoupe, OverlayToolbar, SmartSelection)"]
    App --> Pin["pin/ (PinManager, PinWindow, PinCard, PinSession, LiveWindowFeed)"]
    App --> Editor["editor/ (EditorWindow, AnnotationCanvas, AnnotationDocument, LayeredImage)"]
    App --> Stitch["stitch/ (StitchWindow)"]
    App --> UI["ui/ (SettingsDialog, SaveExportDialog, OcrWindow, TranslateWindow,<br/>StructuredOcrDialogs, CapturePresetDialog, ScriptManagerDialog,<br/>RecordingIndicator, FloatingBall, Theme)"]

    App --> Engines["Layer 2 · Headless Domain Engines & Adapters (0 QtWidgets)<br/>backend/ · ocr/ · record/ · scroll/ · ai/ · hotkey/ · script/ · config/"]
    Overlay --> Editor
    Overlay --> Platform["platform/ FloatingSurface<br/>(wlr-layer-shell / XCB Shape)"]
    Pin --> Editor
    Pin --> Platform
    UI --> Engines

    Engines --> Foundation["Layer 1 · Foundation (0 QtWidgets)<br/>core/ · geometry/ · i18n/ · util/"]
```

## 2. Module Map (`src/`)

PinPix compiles a shared static library `pinpix_core` (consumed by both the `pinpix` executable and all 55 QtTest suites) organized into 19 focused modules:

| Layer | Module | Responsibility | Key Files |
| --- | --- | --- | --- |
| **Foundation** | `src/core/` | Core data types, selection model, visual element segmentation, and capture post-processing | `Types.h`, `SelectionModel.*`, `VisualRegions.*`, `CapturePostProcess.*` |
| **Foundation** | `src/geometry/` | Multi-monitor / fractional-DPI logical-to-physical coordinate mapping | `ScreenMapper.{h,cpp}` |
| **Foundation** | `src/i18n/` | Translation catalog loader (English-native source, embedded `pinpix_zh_CN.ts`, external `.ts`/`.qm`) | `I18n.{h,cpp}` |
| **Foundation** | `src/util/` | Clipboard persistence, desktop integration, pure-C++ LaTeX renderer, OOXML `.xlsx`/`.docx` writer, logging | `Clipboard.*`, `DesktopServices.*`, `LatexRenderer.*`, `OoxmlWriter.*`, `Log.h` |
| **Config** | `src/config/` | Typed configuration models (`ConfigModels.h`), persistent `QSettings` store, shortcut bindings, capture presets | `ConfigModels.h`, `Settings.*`, `SettingsStorage.cpp`, `ShortcutMap.*`, `CapturePreset.*` |
| **Engines** | `src/ai/` | Zero-header runtime `libonnxruntime.so` loader (`QLibrary`), SHA-256 model downloader, and offline neural cutout/inpaint engines | `OnnxRuntimeLoader.*`, `OnnxModelDownloader.*`, `BgRemovalOnnxEngine.*`, `InpaintOnnxEngine.*` |
| **Engines** | `src/backend/` | Display-server capture and window-enumeration backends (KWin, wlroots, Portal, X11) and AT-SPI2 accessible regions | `CaptureBackend.h`, `BackendFactory.*`, `AccessibleRegions.*`, `wayland/*`, `x11/*` |
| **Engines** | `src/hotkey/` | `org.freedesktop.portal.GlobalShortcuts` D-Bus integration | `GlobalShortcutsPortal.{h,cpp}` |
| **Engines** | `src/ocr/` | Offline text OCR (PP-OCRv4 ONNX + Tesseract fallback), Pix2Text-MFR formula OCR, structured table/doc OCR, QR/barcodes, translation, pin text selection | `OcrEngine.*`, `PaddleOcrOnnxEngine.*`, `FormulaOnnxEngine.*`, `StructuredOcr.*`, `QrReader.*`, `Translator.*`, `PinText.*` |
| **Engines** | `src/record/` | Screen recording (PipeWire / ScreenShot2 / X11 MIT-SHM), pipelined FFmpeg writer, GIF/MP4/WebP export, audio mixing, input HUD, webcam PiP | `GifRecorder.*`, `GifEncoder.*`, `PortalScreencast.*`, `PipeWireFrameSource.*`, `AudioCapturer.*`, `InputHud.*`, `WebcamOverlay.*` |
| **Engines** | `src/scroll/` | Automated scrolling capture (Wayland/X11 scroll injection + SSE2 overlap alignment) and vertical/horizontal stitching | `ScrollCapturer.{h,cpp}`, `ScrollStitcher.{h,cpp}` |
| **Engines** | `src/script/` | `QJSEngine`-based shortcut script automation engine and store | `ScriptEngine.{h,cpp}` |
| **Platform** | `src/platform/` | Floating overlay/pin surface abstraction (`wlr-layer-shell` + X11 `XCB_SHAPE_SK_INPUT`) | `FloatingSurface.{h,cpp}` |
| **Views** | `src/ui/` | Standalone dialogs, windows, HUD widgets, and theme styling | `Theme.*`, `SettingsDialog*`, `SaveExportDialog.*`, `OcrWindow.*`, `StructuredOcrDialogs.*`, `TranslateWindow.*`, `CapturePresetDialog.*`, `ScriptManagerDialog.*`, `RecordingIndicator.*`, `FloatingBall.*` |
| **Views** | `src/editor/` | Non-destructive layered annotation document, undo/redo history, renderer, canvas, editor window, project `.pinpix` files, printing, smart tools | `Annotation.*`, `AnnotationDocument.*`, `AnnotationRenderer.*`, `AnnotationInteraction.*`, `AnnotationCanvas.*`, `LayeredImage.*`, `LayerPanel.*`, `ProjectFile.*`, `EditorWindow.*`, `ImageSmartTools.*`, `ImagePrint.*` |
| **Views** | `src/overlay/` | Fullscreen frozen-frame selection and in-place annotation composed from `SmartSelection`, `OverlayLoupe`, and `OverlayToolbar` | `Overlay.{h,cpp}`, `OverlayLoupe.*`, `OverlayToolbar.*`, `OverlayPaint.cpp`, `OverlaySelection.cpp`, `OverlayAnnotation.cpp`, `SmartSelection.*` |
| **Views** | `src/pin/` | Floating desktop pin manager, windows, cards, live window feeds, animated pins, tools, and session persistence | `PinManager.*`, `PinWindow.*`, `PinMenu.cpp`, `PinEditing.cpp`, `PinView.cpp`, `PinMedia.cpp`, `PinCard.*`, `PinContent.*`, `PinSession.*`, `PinState.h`, `PinTools.*`, `LiveWindowFeed.*`, `AnimatedPin.*` |
| **Views** | `src/stitch/` | Multi-image manual and freeform stitch studio | `StitchWindow.{h,cpp}` |
| **Orchestration** | `src/app/` | Thin application orchestrator, single-instance Unix socket router, hotkey/recording/recognition/diagnostics coordinators, capture history, tray, self-test | `Application.{h,cpp}`, `ApplicationCapture.cpp`, `ActionRouter.*`, `HotkeyController.*`, `RecordingController.*`, `RecognitionCoordinator.*`, `DiagnosticsRunner.*`, `CaptureHistory.*`, `Tray.*`, `SelfTest.*` |

## 3. Automated Architecture Invariants

The repository includes a zero-dependency verifier run in CI on every push and pull request:

```bash
python3 scripts/check-architecture.py
```

It enforces three structural invariants:
1. **Strict Acyclic Graph**: Full DFS cycle detection across all top-level `src/` modules must report **0 cycles**.
2. **Pure Core & Engine Isolation**: All 12 non-UI modules (`ai`, `backend`, `config`, `core`, `geometry`, `hotkey`, `i18n`, `ocr`, `record`, `script`, `scroll`, `util`) must contain **0 `QtWidgets` includes** and **0 `ui/` includes**.
3. **Platform Boundary**: `platform/` must contain **0 `ui/` includes** (`FloatingSurface.cpp` is the sole `QWidget*` -> `QWindow*` adapter required by `LayerShellQt`).

## 4. Display Server & Backend Selection (`BackendFactory`)

`BackendFactory::create()` auto-selects the capture backend for the active session (or honors `--backend wayland|kwin|wlroots|portal|x11`):

1. **KDE Plasma / KWin (Wayland)**: `WaylandBackend` uses `org.kde.KWin.ScreenShot2` D-Bus FD transfer for zero-popup frozen-frame capture plus an embedded KWin JavaScript helper (`resources/pinpix-kwin.js` via `KWinBridge`) for window stacking and cursor geometry.
2. **wlroots Compositors (Hyprland, Sway, River, Niri, Labwc)**: `WlrootsBackend` captures via `grim` and queries window geometry via `hyprctl` / `swaymsg` / `niri`.
3. **GNOME & Generic Wayland**: `PortalWaylandBackend` uses `org.freedesktop.portal.Screenshot`, `ScreenCast`, and `GlobalShortcuts`.
4. **X11 Desktops (XFCE, Cinnamon, MATE, KDE X11, i3, Openbox, LXQt)**: `X11Backend` uses XCB + MIT-SHM with runtime-loaded `libxcb-randr.so.0`, `libxcb-xfixes.so.0`, and `libxcb-shape.so.0`, EWMH window filtering (`src/backend/x11/Ewmh.cpp`), `XGrabKey` global shortcuts, and `xclip`/`xsel` clipboard persistence.

### Optional Build-Time Flags
- `-DPINPIX_ENABLE_KF6=OFF`: compile without `KF6::GlobalAccel` / `KF6::StatusNotifierItem`.
- `-DPINPIX_ENABLE_LAYERSHELL=OFF`: compile without `LayerShellQt`.
- `-DPINPIX_ENABLE_X11=OFF`: compile a pure Wayland binary without `xcb`.
- `-DPINPIX_BUILD_PROBES=ON`: enable developer diagnostic and benchmark probes under `tools/probes/`.
- `libonnxruntime.so`, `libxcb-shape.so.0`, `libxcb-randr.so.0`, and `libxcb-xfixes.so.0` are loaded dynamically at runtime via `QLibrary`.

## 5. Key Design Invariants

1. **Frozen-Frame 1:1 Coordinate Invariant (`Overlay`)**
   - `Overlay` covers the output surface (`LayerOverlay`, 4-edge anchored on Wayland) and paints the frozen capture at logical 1:1 scale.
   - Pixel sampling and color picking are encapsulated in `OverlayLoupe`, and custom-painted toolbars/popup panels are encapsulated in `OverlayToolbar` with explicit read-only `OverlayToolbar::Context` snapshots (no child `QWidget`s on layer-shell surfaces).
   - Annotations live in selection-local logical coordinates (`AnnotationDocument`) and use the same `renderAnnotations()` pipeline for both live preview and export.
   - Moving or resizing the selection reverse-translates `AnnotationDocument` so annotations stay pinned to underlying pixels.
2. **Fixed-Surface Damage-Tracked Pin Windows (`PinManager` / `PinWindow`)**
   - `PinManager` owns active pins, live feeds, groups, duplicate policies, and cross-session restore independently of `Application`.
   - `PinWindow` keeps its layer-shell surface fixed to output geometry and moves only `m_offset` plus `QWindow::setMask` (`wl_surface.set_input_region` on Wayland, `XCB_SHAPE_SK_INPUT` on X11) to avoid compositor relayout jank and support click-through with a recovery handle.
3. **Zero-Header Offline ONNX AI Pipeline (`src/ai/`)**
   - `OnnxRuntimeLoader` resolves the frozen ORT C API vtable (`OrtGetApiBase()->GetApi(17)`) via `QLibrary`, sharing a single process-wide `OrtEnv` and CPU `OrtMemoryInfo`.
   - `OnnxModelDownloader` performs atomic `.part` writes and SHA-256 verification into `~/.local/share/pinpix/models/`.
   - All four offline neural engines cascade cleanly to classic fallbacks when ONNX Runtime or weights are absent.

## 6. Threading Model

- **Main / GUI Thread**: `QWidget` painting, overlay/pin input, D-Bus dispatch, and `QSettings` access.
- **Worker Threads (`QtConcurrent::run` / `QThread` / `std::thread`)**:
  - Background barcode scanning on entering overlay annotation stage.
  - Asynchronous OCR and pin text selection (`RecognitionCoordinator`).
  - Visual element segmentation (`SmartSelection` / `VisualRegions`).
  - Dedicated pipelined recording writer thread (`GifEncoder`) with bounded frame queue, PipeWire frame acquisition, audio capture, and asynchronous model downloads (`QNetworkAccessManager`).

## 7. Build & Verification

```bash
# Standard build and full test suite
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build
QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure

# Architecture invariant check
python3 scripts/check-architecture.py

# Pure Wayland build (no KF6, LayerShellQt, or X11)
cmake -S . -B build-pure -G Ninja \
  -DPINPIX_ENABLE_KF6=OFF -DPINPIX_ENABLE_LAYERSHELL=OFF -DPINPIX_ENABLE_X11=OFF
cmake --build build-pure

# Runtime diagnostics and self-test
./build/src/pinpix --doctor
./build/src/pinpix --selftest
```
