# Changelog

All notable changes to PinPix are documented in this file.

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
