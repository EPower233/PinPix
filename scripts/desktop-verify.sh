#!/usr/bin/env bash
# PinPix Real Linux Desktop / VM Acceptance Script
# Runs automated checks inside any real Wayland or X11 desktop session
# (KDE Plasma 6, GNOME, Hyprland, Sway, Niri, XFCE, Cinnamon, MATE, i3, Openbox)
# and prints a structured summary + interactive sign-off checklist.
set -euo pipefail

BIN="${1:-$(command -v pinpix || true)}"
if [ -z "$BIN" ] || [ ! -x "$BIN" ]; then
    echo "ERROR: pinpix binary not found. Pass path as first argument: $0 /path/to/pinpix" >&2
    exit 1
fi

OUT_DIR="$(mktemp -d /tmp/pinpix-verify-XXXXXX)"
trap 'rm -rf "$OUT_DIR"' EXIT

PASS=0
FAIL=0
SKIP=0

step_pass() { echo "[PASS] $1"; PASS=$((PASS + 1)); }
step_fail() { echo "[FAIL] $1"; FAIL=$((FAIL + 1)); }
step_skip() { echo "[SKIP] $1"; SKIP=$((SKIP + 1)); }

echo "============================================================"
echo " PinPix Real Linux Desktop Acceptance"
echo " Binary : $BIN"
echo " Desktop: ${XDG_CURRENT_DESKTOP:-unknown} (${XDG_SESSION_TYPE:-unknown})"
echo " Display: WAYLAND_DISPLAY=${WAYLAND_DISPLAY:-none} DISPLAY=${DISPLAY:-none}"
echo " Output : $OUT_DIR"
echo "============================================================"
echo

export PINPIX_NO_FIRST_RUN_ASK=1

# 1. Doctor diagnostics
echo "--- [1/7] Environment & dependency diagnostics (--doctor) ---"
if "$BIN" --doctor >"$OUT_DIR/doctor.txt" 2>&1; then
    cat "$OUT_DIR/doctor.txt"
    step_pass "--doctor exited 0"
else
    cat "$OUT_DIR/doctor.txt"
    step_fail "--doctor exited non-zero"
fi
echo

# 2. Built-in self-test (including clipboard persistence probe)
echo "--- [2/7] Built-in self-test (PINPIX_TEST_CLIPBOARD=1 --selftest) ---"
if PINPIX_TEST_CLIPBOARD=1 "$BIN" --selftest >"$OUT_DIR/selftest.txt" 2>&1; then
    cat "$OUT_DIR/selftest.txt"
    step_pass "--selftest passed"
else
    cat "$OUT_DIR/selftest.txt"
    step_fail "--selftest reported failure"
fi
echo

# 3. Window enumeration & window target validation
echo "--- [3/7] Window enumeration & target validation (--list-windows / --window) ---"
if "$BIN" --list-windows >"$OUT_DIR/windows.txt" 2>&1; then
    head -n 20 "$OUT_DIR/windows.txt"
    WIN_COUNT="$(awk '/^WINDOWS / {print $2; exit}' "$OUT_DIR/windows.txt" || true)"
    WIN_COUNT="${WIN_COUNT:-0}"
    WIN_ID="$(awk 'found {print $1; exit} /^WINDOWS / {found=1}' "$OUT_DIR/windows.txt" || true)"
    # Invalid window handle must fail cleanly without creating output file
    if "$BIN" --window pinpix-nonexistent-window-id --save "$OUT_DIR/invalid-win.png" --no-copy >"$OUT_DIR/invalid-win.txt" 2>&1; then
        cat "$OUT_DIR/invalid-win.txt"
        step_fail "--window accepted nonexistent ID"
    elif [ -e "$OUT_DIR/invalid-win.png" ]; then
        step_fail "--window created output file for nonexistent ID"
    elif [ -n "$WIN_ID" ]; then
        if "$BIN" --window "$WIN_ID" --save "$OUT_DIR/window.png" --no-copy >"$OUT_DIR/window.txt" 2>&1 && [ -s "$OUT_DIR/window.png" ]; then
            ls -lh "$OUT_DIR/window.png"
            step_pass "--list-windows ($WIN_COUNT found), --window $WIN_ID captured valid PNG, invalid ID rejected"
        else
            cat "$OUT_DIR/window.txt"
            step_fail "--window $WIN_ID failed"
        fi
    else
        step_pass "--list-windows succeeded (0 windows on empty desktop) and invalid --window rejected"
    fi
else
    cat "$OUT_DIR/windows.txt"
    step_fail "--list-windows failed"
fi
echo

# 4. Fullscreen non-interactive capture
echo "--- [4/7] Non-interactive screen capture (--capture-screen) ---"
if "$BIN" --capture-screen --save "$OUT_DIR/screen.png" --no-copy >"$OUT_DIR/capture.txt" 2>&1 && [ -s "$OUT_DIR/screen.png" ]; then
    ls -lh "$OUT_DIR/screen.png"
    step_pass "--capture-screen saved valid PNG"
else
    cat "$OUT_DIR/capture.txt"
    step_fail "--capture-screen failed"
fi
echo

# 5. In-place frozen-frame overlay pixel-exactness demo
echo "--- [5/7] In-place overlay pixel parity (--inplace-demo) ---"
if "$BIN" --inplace-demo "$OUT_DIR/inplace" >"$OUT_DIR/inplace.txt" 2>&1 && grep -q "INPLACE_DEMO ALL PASS" "$OUT_DIR/inplace.txt"; then
    grep -E "INPLACE_DEMO" "$OUT_DIR/inplace.txt"
    step_pass "--inplace-demo ALL PASS (exactMismatch=0)"
else
    tail -n 30 "$OUT_DIR/inplace.txt"
    step_fail "--inplace-demo did not pass"
fi
echo

# 6. Floating pin interaction demo (drag / zoom / menu / copy / save / close)
echo "--- [6/7] Floating pin workflow (--pin-demo) ---"
if "$BIN" --pin-demo "$OUT_DIR/pin" >"$OUT_DIR/pin.txt" 2>&1 && grep -q "PIN_DEMO PASS" "$OUT_DIR/pin.txt"; then
    grep -E "PIN_" "$OUT_DIR/pin.txt"
    step_pass "--pin-demo PASS"
else
    tail -n 30 "$OUT_DIR/pin.txt"
    step_fail "--pin-demo did not pass"
fi
echo

# 7. Short region recording (1s GIF)
echo "--- [7/7] Short 1s region recording (--record --seconds 1) ---"
if command -v ffmpeg >/dev/null 2>&1; then
    if "$BIN" --record --rect 64,64,320,200 --seconds 1 --save "$OUT_DIR/rec.gif" >"$OUT_DIR/record.txt" 2>&1 && [ -s "$OUT_DIR/rec.gif" ]; then
        ls -lh "$OUT_DIR/rec.gif"
        step_pass "--record produced non-empty GIF"
    else
        tail -n 25 "$OUT_DIR/record.txt"
        step_fail "--record failed"
    fi
else
    step_skip "ffmpeg not installed; skipped --record"
fi

echo
echo "============================================================"
echo " Automated Summary: PASS=$PASS  FAIL=$FAIL  SKIP=$SKIP"
echo "============================================================"
echo " Next: complete the 8 human-in-the-loop desktop checks in"
echo "       docs/Desktop-Verification-Checklist.md"
echo "       (Tray, Global Hotkeys, HiDPI Multi-Monitor, Fcitx5/IBus IME,"
echo "        Live-Window Occlusion, Audio+Mic+Webcam Recording,"
echo "        Click-Through Pin Recovery, Offline ONNX AI Model Download)."

[ "$FAIL" -eq 0 ]
