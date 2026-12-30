# Changelog

All notable changes to PinPix are documented in this file.

## [1.0.1] - 2026-12-30

### Scrolling capture
- Start midway down a page and scroll in either direction. Revisiting a captured section no longer duplicates it.
- Drag the floating bar by its status text. Click the thumbnail to hide it and **Preview** to show it again.
- A red indicator warns when a view does not match. Scroll back to resume or keep the matched portion. The CLI prints `SCROLL partial` and exits with code `5` for partial output. Save failures take precedence and return `4`.
- Improved fixed-bar and scrollbar cropping to preserve page content. Repeating patterns and similar chat cards are less likely to cause false matches.

### 长截图
- 可从页面中间开始向上或向下滚动，滚回已截区域时不会重复拼接。
- 拖动状态文字可移动浮条。点击缩略图收起预览，点击“预览”可重新打开。
- 画面无法拼接时浮条会亮红灯，可滚回原处继续截图，或仅保留已拼接的部分。命令行输出部分截图时会打印 `SCROLL partial` 并返回退出码 `5`。若保存失败，优先返回 `4`。
- 改进了固定栏和滚动条的自动裁切，减少正文被误裁的情况，也降低了重复纹理和相似聊天卡片导致的拼接错误。

## [1.0.0] - 2026-12-28

### Added
- Wayland-first multi-desktop capture architecture supporting KDE Plasma 6 (KWin `ScreenShot2` + `KWinBridge`), wlroots/Smithay compositors (`grim` + IPC + `wlr-layer-shell`), GNOME/COSMIC (`xdg-desktop-portal`), and full X11 desktops (XCB + MIT-SHM + RandR + XFixes + EWMH + XShape + `XGrabKey`).
- Full in-place and standalone layered annotation editor (shapes, arrows, polylines, pen, highlighter, IME-aware text, auto-renumbering steps, mosaic, blur, spotlight, magnifier, watermarks, eraser, `.pinpix` project files, and print/PDF export).
- Floating desktop pin suite for images, animated GIF/WebP/APNG, plain/rich text, color swatches, file lists, rendered LaTeX math cards, and live window feeds with click-through recovery, groups, color filters, in-pin OCR/translation, and session persistence.
- Optional runtime-loaded offline ONNX AI vision engines (PP-OCRv4 Mobile, Pix2Text-MFR INT8, ISNet-INT8 / U2-Netp, Big-LaMa INT8) with SHA-256 verification and zero-dependency classic fallbacks.
- Structured table/document OCR (CSV, `.xlsx`, Markdown, `.docx`), 1D/2D barcode scanning, and text/in-place image translation.
- Vertical and horizontal scrolling screenshots (SSE2-accelerated alignment, no 32,767 px height cap), freeform image stitcher, and `QJSEngine` automation scripts.
- Pipelined screen recording (PipeWire / ScreenShot2 / X11 MIT-SHM) to MP4, GIF, and animated WebP with bounded frame queuing, dual-track audio, input HUD, V4L2 webcam PiP, post-recording editor, and crash recovery.
- English-native UI/CLI with embedded Simplified Chinese translation (`pinpix_zh_CN.ts`) and runtime language switching.
- Multi-distro packaging manifests for Fedora/RHEL (`.spec`), Debian/Ubuntu (`debian/`), Arch Linux (`PKGBUILD`), Flatpak, AppImage, and AppStream metadata.
- Backward-compatible read support for legacy `.pinkde` project files and `PinKDE-S` pin session files.
