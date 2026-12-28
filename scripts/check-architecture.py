#!/usr/bin/env python3
"""Verify PinPix Clean Architecture invariants across src/.

Invariants enforced:
  1. Zero cyclic dependencies between top-level modules under src/.
  2. Zero QtWidgets includes and zero ui/ includes in all 12 pure
     core/domain/engine/adapter modules.
  3. Zero ui/ includes in platform/ (FloatingSurface.cpp is the sole
     allowed QWidget -> QWindow adapter for LayerShellQt).
"""

from __future__ import annotations

import pathlib
import re
import sys
from collections import defaultdict

ROOT = pathlib.Path(__file__).resolve().parent.parent
SRC = ROOT / "src"

PURE_MODULES = {
    "ai",
    "backend",
    "config",
    "core",
    "geometry",
    "hotkey",
    "i18n",
    "ocr",
    "record",
    "script",
    "scroll",
    "util",
}

QTWIDGETS_RE = re.compile(
    r'^\s*#\s*include\s*<(QtWidgets(?:/[^>]+)?|QApplication|QWidget|QDialog|'
    r'QMainWindow|QMessageBox|QFileDialog|QInputDialog|QLabel|QPushButton|'
    r'QToolButton|QCheckBox|QComboBox|QSpinBox|QDoubleSpinBox|QSlider|'
    r'QLineEdit|QTextEdit|QPlainTextEdit|QListWidget|QTabWidget|QScrollArea|'
    r'QFormLayout|QVBoxLayout|QHBoxLayout|QGridLayout|QDialogButtonBox|'
    r'QMenu|QMenuBar|QToolBar|QStatusBar|QSystemTrayIcon|QStyle|QGraphics[^>]+)>',
    re.MULTILINE,
)
LOCAL_INC_RE = re.compile(r'^\s*#\s*include\s*"([a-zA-Z0-9_]+)/[^"]+"', re.MULTILINE)


def find_cycles(edges: dict[str, set[str]]) -> list[list[str]]:
    state: dict[str, int] = {}  # 0=unvisited, 1=visiting, 2=done
    stack: list[str] = []
    cycles: list[list[str]] = []

    def dfs(node: str) -> None:
        state[node] = 1
        stack.append(node)
        for nxt in sorted(edges.get(node, ())):
            if nxt == node:
                continue
            st = state.get(nxt, 0)
            if st == 1:
                idx = stack.index(nxt)
                cycles.append(stack[idx:] + [nxt])
            elif st == 0:
                dfs(nxt)
        stack.pop()
        state[node] = 2

    for node in sorted(edges):
        if state.get(node, 0) == 0:
            dfs(node)
    return cycles


def main() -> int:
    edges: dict[str, set[str]] = defaultdict(set)
    widget_violations: list[str] = []
    ui_violations: list[str] = []

    for path in sorted(SRC.rglob("*")):
        if path.suffix not in (".h", ".cpp"):
            continue
        rel = path.relative_to(SRC)
        module = rel.parts[0] if len(rel.parts) > 1 else "root"
        edges.setdefault(module, set())

        text = path.read_text(encoding="utf-8")
        for match in LOCAL_INC_RE.finditer(text):
            target = match.group(1)
            if target != module:
                edges[module].add(target)
                if target == "ui" and (module in PURE_MODULES or module == "platform"):
                    ui_violations.append(f"{rel.as_posix()}: includes ui/")

        if module in PURE_MODULES:
            hits = sorted(set(QTWIDGETS_RE.findall(text)))
            if hits:
                widget_violations.append(f"{rel.as_posix()}: {', '.join(hits)}")

    cycles = find_cycles(edges)

    ok = True
    if cycles:
        ok = False
        print("FAIL: Module dependency cycles detected:", file=sys.stderr)
        for cycle in cycles:
            print("  " + " -> ".join(cycle), file=sys.stderr)
    if widget_violations:
        ok = False
        print("FAIL: QtWidgets includes in pure modules:", file=sys.stderr)
        for item in widget_violations:
            print("  " + item, file=sys.stderr)
    if ui_violations:
        ok = False
        print("FAIL: ui/ includes in pure/platform modules:", file=sys.stderr)
        for item in ui_violations:
            print("  " + item, file=sys.stderr)

    if ok:
        print(
            f"OK: {len(edges)} modules verified as a strict DAG "
            f"(0 cycles, 0 QtWidgets violations, 0 ui/ violations in "
            f"{len(PURE_MODULES)} pure modules)."
        )
        return 0
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
