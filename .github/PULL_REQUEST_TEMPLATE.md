## Summary

<!-- Briefly describe what this PR changes and why. -->

## Verification

- [ ] Built cleanly with zero warnings (`-Wall -Wextra -Wno-unused-parameter`)
- [ ] `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure` passes
- [ ] `python3 scripts/check-architecture.py` passes
- [ ] Formatted modified C++ files with `.clang-format` (LF endings)
- [ ] Verified on a real Wayland/X11 desktop (if UI, compositor, or hotkey behavior changed)

## Desktop / Compositor Notes

<!-- Mention any compositor-specific impact (KDE Plasma 6, wlroots, GNOME/Portal, X11) if applicable. -->
