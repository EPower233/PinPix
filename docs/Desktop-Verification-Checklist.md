# Desktop & VM Verification Guide

Automated unit tests (`ctest`) and virtual compositors validate protocol correctness, pixel parity, and memory safety. Before tagging a release, verify the hardware- and session-dependent interactions below inside a full Linux desktop (bare metal or VM).

## 1. Target Desktop Matrix

| Desktop | Reference Distro | Session | Focus Areas |
| --- | --- | --- | --- |
| **KDE Plasma 6** *(Primary)* | Fedora KDE / Debian KDE | Wayland | KWin `ScreenShot2`, `KWinBridge`, `wlr-layer-shell`, `KGlobalAccel`, KSNI tray, live occluded window pin |
| **GNOME** | Ubuntu / Fedora Workstation | Wayland | `xdg-desktop-portal` Screenshot/ScreenCast/GlobalShortcuts, non-KF6 fallback |
| **Hyprland / Sway** | Arch / EndeavourOS | Wayland (wlroots) | `grim`, `hyprctl`/`swaymsg`, `wlr-layer-shell` floating pins |
| **XFCE / Cinnamon / i3** | Debian / Linux Mint | X11 | `X11Backend` (MIT-SHM, RandR, XFixes, XShape click-through, `XGrabKey`, `xclip` persistence, with and without compositor) |

## 2. Automated Verification (`scripts/desktop-verify.sh`)

Run the turnkey acceptance script inside an active graphical session:

```bash
./scripts/desktop-verify.sh
```

It checks:
- [ ] `pinpix --doctor` exits 0 and identifies the active compositor, backend, encoders, OCR, and optional ONNX Runtime status.
- [ ] `PINPIX_TEST_CLIPBOARD=1 pinpix --selftest` passes every check (including clipboard persistence).
- [ ] `pinpix --list-windows` and `--window` return valid geometry and reject invalid handles.
- [ ] `pinpix --capture-screen --save ...` produces a valid PNG.
- [ ] `pinpix --inplace-demo` reports `INPLACE_DEMO ALL PASS` (`exactMismatch=0`, `maxChannelDiff=0`).
- [ ] `pinpix --pin-demo` reports `PIN_DEMO PASS`.
- [ ] `pinpix --record --seconds 1 --save ...` produces a playable recording.

## 3. Interactive Sign-Off (8 Checks)

1. **System Tray & Single-Instance Routing**: Launch `pinpix`, verify tray icon and click actions, and confirm `pinpix --capture` from another terminal forwards cleanly.
2. **Global Hotkeys (Wayland & X11)**: Bind a capture shortcut in **Settings -> Shortcuts**, trigger from an unrelated focused app, and confirm ignored-app rules work.
3. **Multi-Monitor & Fractional HiDPI Scaling**: Toggle single-screen vs. all-screens capture (`M`), verify crisp 1:1 frozen rendering and exact loupe color sampling, and drag a pin across outputs.
4. **In-Place Annotation + CJK IME (Fcitx5 / IBus)**: Type composed text with the Text tool, verify preedit positioning, grapheme backspace, and `Esc` cancelling preedit without closing the overlay.
5. **Click-Through Pin & Recovery Handle**: Press `P` on a pin, confirm clicks pass through to underlying windows while the exit handle remains clickable and draggable on both Wayland and X11.
6. **Live Occluded Window Pin**: Pin a live window (`Ctrl+Shift+T`), move another window over the source window, and confirm the pinned view keeps updating (`Space` pause, `Enter` freeze).
7. **Screen Recording with Audio + Input HUD + Webcam PiP**: Record 5 seconds with audio, HUD, and webcam enabled; trim/change speed in the post-editor and export GIF and MP4.
8. **Offline ONNX AI Vision (`Settings -> AI & OCR`)**: With `libonnxruntime` installed, download models, disconnect network, and verify PP-OCRv4, Pix2Text-MFR formula OCR, background removal, and object removal work fully offline.
