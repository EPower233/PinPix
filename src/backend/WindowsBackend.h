// Win32 desktop backend. Included only by BackendFactory.cpp on Windows.
#pragma once

#include <QtCore/qt_windows.h>
#include <dwmapi.h>
#include <QAbstractNativeEventFilter>
#include <QCursor>
#include <QGuiApplication>
#include <QPainter>
#include <QScreen>
#include <QStringList>
#include <QTimer>
#include <algorithm>
#include <utility>
#include "backend/CaptureBackend.h"

namespace pinpix {

class WindowsBackend final : public CaptureBackend,
                             public QAbstractNativeEventFilter {
  struct Monitor {
    OutputInfo output;
    QRect      native;
  };

  static QRect rect(const RECT& r) {
    return QRect(r.left, r.top, r.right - r.left, r.bottom - r.top);
  }

  static QVector<Monitor> monitors() {
    QVector<Monitor> result;
    for (QScreen* screen : QGuiApplication::screens()) {
      const QRect geometry = screen->geometry();
      // Qt on Windows retains each monitor's native origin but scales its
      // local coordinates. Do not multiply virtual desktop origins by DPR.
      const POINT origin{geometry.x(), geometry.y()};
      MONITORINFO info{};
      info.cbSize = sizeof(info);
      if (GetMonitorInfoW(MonitorFromPoint(origin, MONITOR_DEFAULTTONULL),
                          &info)) {
        result.append(
            Monitor{{screen->name(), geometry, screen->devicePixelRatio()},
                    rect(info.rcMonitor)});
      }
    }
    return result;
  }

  static QRectF logicalBounds(const QRect&            native,
                              const QVector<Monitor>& screens) {
    QRectF bounds;
    for (const auto& m : screens) {
      const QRect piece = native.intersected(m.native);
      if (piece.isEmpty()) { continue; }
      const QRectF local(piece.translated(-m.native.topLeft()));
      const auto   s = m.output.scale;
      const QRectF mapped(local.topLeft() / s, local.size() / s);
      bounds
          = bounds.united(mapped.translated(m.output.logicalGeometry.topLeft())
                              .intersected(QRectF(m.output.logicalGeometry)));
    }
    return bounds;
  }

  static QRect nativeRect(const Monitor& m, const QRectF& logical) {
    const QRect  screen = m.output.logicalGeometry;
    const QRectF local  = logical.translated(-screen.topLeft());
    const auto   s      = m.output.scale;
    // An integer Qt screen size may round down at fractional DPI. Always
    // include the final native row/column when capturing to the outer edge.
    const int x      = qRound(local.x() * s);
    const int y      = qRound(local.y() * s);
    const int right  = local.right() >= screen.width()
                           ? m.native.width()
                           : qRound(local.right() * s);
    const int bottom = local.bottom() >= screen.height()
                           ? m.native.height()
                           : qRound(local.bottom() * s);
    return QRect(x, y, qMax(1, right - x), qMax(1, bottom - y))
        .translated(m.native.topLeft())
        .intersected(m.native);
  }

  struct WindowList {
    QVector<Monitor>     screens;
    HWND                 foreground = GetForegroundWindow();
    QVector<WindowInfo>  entries;
    QMap<DWORD, QString> processNames;
    QString              processName(DWORD pid) {
      if (processNames.contains(pid)) { return processNames.value(pid); }
      QString name;
      HANDLE  process
          = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
      if (process) {
        wchar_t path[1024];
        DWORD   count = 1024;
        if (QueryFullProcessImageNameW(process, 0, path, &count)) {
          name = QString::fromWCharArray(path, count)
                     .section(QLatin1Char('\\'), -1);
        }
        CloseHandle(process);
      }
      processNames.insert(pid, name);
      return name;
    }
  };

  static BOOL CALLBACK collectWindow(HWND hwnd, LPARAM context) {
    if (!IsWindowVisible(hwnd) || IsIconic(hwnd) || hwnd == GetShellWindow()) {
      return TRUE;
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (!pid || pid == GetCurrentProcessId()) { return TRUE; }
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd,
                                        DWMWA_CLOAKED,
                                        &cloaked,
                                        sizeof(cloaked)))
        && cloaked) {
      return TRUE;
    }
    wchar_t cls[256] = {};
    GetClassNameW(hwnd, cls, 256);
    const QString className = QString::fromWCharArray(cls);
    if (className == QLatin1String("Progman")
        || className == QLatin1String("WorkerW")
        || className == QLatin1String("Shell_TrayWnd")
        || className == QLatin1String("Shell_SecondaryTrayWnd")
        || className == QLatin1String("tooltips_class32")) {
      return TRUE;
    }
    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if ((style & WS_EX_TRANSPARENT) && (style & WS_EX_LAYERED)) { return TRUE; }

    auto& list = *reinterpret_cast<WindowList*>(context);
    RECT  frame{};
    if (FAILED(DwmGetWindowAttribute(hwnd,
                                     DWMWA_EXTENDED_FRAME_BOUNDS,
                                     &frame,
                                     sizeof(frame)))
        && !GetWindowRect(hwnd, &frame)) {
      return TRUE;
    }
    WindowInfo info;
    info.frameGeometry = logicalBounds(rect(frame), list.screens);
    if (info.frameGeometry.width() < 2 || info.frameGeometry.height() < 2) {
      return TRUE;
    }
    RECT  client{};
    POINT offset{};
    if (GetClientRect(hwnd, &client) && ClientToScreen(hwnd, &offset)) {
      info.clientGeometry
          = logicalBounds(rect(client).translated(offset.x, offset.y),
                          list.screens)
                .intersected(info.frameGeometry);
    }
    info.id = QStringLiteral("0x%1").arg(
        qulonglong(reinterpret_cast<quintptr>(hwnd)),
        0,
        16);
    info.pid   = int(pid);
    info.appId = list.processName(pid);
    if (info.appId.isEmpty()) { info.appId = className; }
    wchar_t   title[1024] = {};
    const int length      = GetWindowTextW(hwnd, title, 1024);
    info.title            = QString::fromWCharArray(title, length);
    info.active           = hwnd == list.foreground;
    list.entries.append(std::move(info));
    return TRUE;
  }

  static void drawCursor(HDC target, const QRect& area) {
    CURSORINFO cursor{};
    cursor.cbSize = sizeof(cursor);
    ICONINFO icon{};
    if (!GetCursorInfo(&cursor) || !(cursor.flags & CURSOR_SHOWING)
        || !GetIconInfo(cursor.hCursor, &icon)) {
      return;
    }
    DrawIconEx(target,
               cursor.ptScreenPos.x - int(icon.xHotspot) - area.x(),
               cursor.ptScreenPos.y - int(icon.yHotspot) - area.y(),
               cursor.hCursor,
               0,
               0,
               0,
               nullptr,
               DI_NORMAL);
    if (icon.hbmMask) { DeleteObject(icon.hbmMask); }
    if (icon.hbmColor) { DeleteObject(icon.hbmColor); }
  }

  static QImage grab(const QRect& area, bool cursor) {
    if (area.isEmpty()) { return {}; }
    HDC desktop = GetDC(nullptr);
    if (!desktop) { return {}; }
    BITMAPINFO format{};
    format.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    format.bmiHeader.biWidth       = area.width();
    format.bmiHeader.biHeight      = -area.height();
    format.bmiHeader.biPlanes      = 1;
    format.bmiHeader.biBitCount    = 32;
    format.bmiHeader.biCompression = BI_RGB;
    void*   bits                   = nullptr;
    HDC     target                 = CreateCompatibleDC(desktop);
    HBITMAP bitmap
        = CreateDIBSection(desktop, &format, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ previous
        = (target && bitmap) ? SelectObject(target, bitmap) : nullptr;
    QImage image;
    if (previous && previous != HGDI_ERROR) {
      if (BitBlt(target,
                 0,
                 0,
                 area.width(),
                 area.height(),
                 desktop,
                 area.x(),
                 area.y(),
                 SRCCOPY | CAPTUREBLT)) {
        if (cursor) { drawCursor(target, area); }
        GdiFlush();
        image = QImage(area.size(), QImage::Format_RGB32);
        if (!image.isNull()) {
          // GDI's unused high byte is undefined. Qt RGB32 requires opaque
          // alpha.
          const auto* source = static_cast<const QRgb*>(bits);
          auto*       pixels = reinterpret_cast<QRgb*>(image.bits());
          std::transform(source,
                         source + qsizetype(area.width()) * area.height(),
                         pixels,
                         [](QRgb pixel) { return pixel | 0xff000000u; });
        }
      }
      SelectObject(target, previous);
    }
    if (target) { DeleteDC(target); }
    if (bitmap) { DeleteObject(bitmap); }
    ReleaseDC(nullptr, desktop);
    return image;
  }

  CaptureImage capture(const QRectF& request) const {
    const auto screens = monitors();
    QRectF     bounds;
    double     scale = 0;
    int        hits  = 0;
    for (const auto& m : screens) {
      const QRectF visible
          = request.intersected(QRectF(m.output.logicalGeometry));
      if (visible.isEmpty()) { continue; }
      bounds = bounds.united(visible);
      scale  = qMax(scale, m.output.scale);
      ++hits;
    }
    if (!request.isValid() || !hits) {
      return {{},
              1.,
              QStringLiteral("Requested rectangle is empty or off-screen")};
    }
    const QSize size = (bounds.size() * scale).toSize();
    if (qint64(size.width()) * size.height() > 134217728) {
      return {{}, 1., QStringLiteral("Desktop capture exceeds 512 MiB")};
    }
    QImage image;
    if (hits > 1) {
      image = QImage(size, QImage::Format_ARGB32_Premultiplied);
      if (image.isNull()) {
        return {{}, 1., QStringLiteral("Cannot allocate desktop image")};
      }
      image.fill(Qt::transparent);
    }
    for (const auto& m : screens) {
      const QRectF visible
          = request.intersected(QRectF(m.output.logicalGeometry));
      if (visible.isEmpty()) { continue; }
      QImage piece = grab(nativeRect(m, visible), includeCursor());
      if (piece.isNull()) {
        return {{},
                1.,
                QStringLiteral("Windows screen capture failed on %1")
                    .arg(m.output.name)};
      }
      if (hits == 1) { return {piece, scale, {}}; }
      const QRectF local = visible.translated(-bounds.topLeft());
      QPainter     painter(&image);
      painter.setRenderHint(QPainter::SmoothPixmapTransform,
                            !qFuzzyCompare(m.output.scale, scale));
      painter.drawImage(
          QRectF(local.topLeft() * scale, local.size() * scale).toRect(),
          piece);
    }
    return {image, scale, {}};
  }

  struct Hotkey {
    QString      action;
    QKeySequence sequence;
    UINT         modifiers = 0;
    UINT         key       = 0;
  };

  static UINT virtualKey(Qt::Key key, UINT& modifiers) {
    if ((key >= Qt::Key_A && key <= Qt::Key_Z)
        || (key >= Qt::Key_0 && key <= Qt::Key_9)) {
      return UINT(key);
    }
    if (key >= Qt::Key_F1 && key <= Qt::Key_F24) {
      return VK_F1 + UINT(key - Qt::Key_F1);
    }
    switch (key) {
      case Qt::Key_Print:
        return VK_SNAPSHOT;
      case Qt::Key_Pause:
        return VK_PAUSE;
      case Qt::Key_ScrollLock:
        return VK_SCROLL;
      case Qt::Key_Insert:
        return VK_INSERT;
      case Qt::Key_Delete:
        return VK_DELETE;
      case Qt::Key_Home:
        return VK_HOME;
      case Qt::Key_End:
        return VK_END;
      case Qt::Key_PageUp:
        return VK_PRIOR;
      case Qt::Key_PageDown:
        return VK_NEXT;
      case Qt::Key_Left:
        return VK_LEFT;
      case Qt::Key_Up:
        return VK_UP;
      case Qt::Key_Right:
        return VK_RIGHT;
      case Qt::Key_Down:
        return VK_DOWN;
      case Qt::Key_Return:
      case Qt::Key_Enter:
        return VK_RETURN;
      case Qt::Key_Tab:
        return VK_TAB;
      case Qt::Key_Backspace:
        return VK_BACK;
      case Qt::Key_Escape:
        return VK_ESCAPE;
      default:
        break;
    }
    if (key >= Qt::Key_Space && key <= Qt::Key_AsciiTilde) {
      const SHORT code = VkKeyScanW(wchar_t(key));
      if (code != -1) {
        if (HIBYTE(code) & 1) { modifiers |= MOD_SHIFT; }
        if (HIBYTE(code) & 2) { modifiers |= MOD_CONTROL; }
        if (HIBYTE(code) & 4) { modifiers |= MOD_ALT; }
        return LOBYTE(code);
      }
    }
    return 0;
  }

  static bool translate(Hotkey& binding) {
    if (binding.sequence.count() != 1) { return false; }
    const auto combo = binding.sequence[0];
    const auto mods  = combo.keyboardModifiers();
    // Win+ combinations and F12 are reserved by Windows.
    if (mods
        & (Qt::MetaModifier | Qt::KeypadModifier | Qt::GroupSwitchModifier)) {
      return false;
    }
    if (mods & Qt::ShiftModifier) { binding.modifiers |= MOD_SHIFT; }
    if (mods & Qt::ControlModifier) { binding.modifiers |= MOD_CONTROL; }
    if (mods & Qt::AltModifier) { binding.modifiers |= MOD_ALT; }
    binding.key = virtualKey(combo.key(), binding.modifiers);
    if (!binding.key || binding.key == VK_F12) { return false; }
    if (binding.key == VK_SNAPSHOT
        && !(binding.modifiers & (MOD_CONTROL | MOD_SHIFT))) {
      return false;
    }
    if (binding.modifiers == MOD_ALT
        && (binding.key == VK_TAB || binding.key == VK_F4)) {
      return false;
    }
    // Never turn an unmodified typing key into a system-wide shortcut.
    return (binding.modifiers & (MOD_CONTROL | MOD_ALT))
           || (binding.key >= VK_F1 && binding.key <= VK_F24)
           || binding.key == VK_SNAPSHOT || binding.key == VK_PAUSE
           || binding.key == VK_SCROLL;
  }

  void releaseHotkeys() {
    for (auto it = m_bindings.cbegin(); it != m_bindings.cend(); ++it) {
      UnregisterHotKey(nullptr, it.key());
    }
    m_bindings.clear();
  }

  bool nativeEventFilter(const QByteArray& type,
                         void*             message,
                         qintptr*          result) override {
    if (!message
        || (type != QByteArrayLiteral("windows_dispatcher_MSG")
            && type != QByteArrayLiteral("windows_generic_MSG"))) {
      return false;
    }
    const auto* msg = static_cast<const MSG*>(message);
    if (msg->message != WM_HOTKEY || msg->hwnd) { return false; }
    const int  id = int(msg->wParam);
    const auto it = m_bindings.constFind(id);
    if (it == m_bindings.cend() || HIWORD(msg->lParam) != it->key
        || LOWORD(msg->lParam) != it->modifiers) {
      return false;
    }
    if (result) { *result = 0; }
    QTimer::singleShot(0, this, [this, id]() {
      const auto found = m_bindings.constFind(id);
      if (found == m_bindings.cend()) { return; }
      const QString action = found->action;
      if (auto callback = m_actionHotkeyCallback) {
        callback(action);
      } else if (action == QLatin1String("capture")) {
        if (auto primary = m_hotkeyCallback) { primary(); }
      }
    });
    return true;
  }

  QMap<int, Hotkey> m_bindings;
  int               m_nextId    = 0x5100;
  bool              m_installed = false;

public:
  ~WindowsBackend() override { shutdown(); }
  QString      name() const override { return QStringLiteral("windows"); }
  Capabilities capabilities() const override {
    return CapWindowList | CapCurrentOutput | CapCursorOption | CapNativeHotkey
           | CapPerOutputOverlay;
  }
  bool initialize(QString* error) override {
    if (!QCoreApplication::instance() || monitors().isEmpty()) {
      if (error) { *error = QStringLiteral("No Windows display available"); }
      return false;
    }
    if (!m_installed) {
      QCoreApplication::instance()->installNativeEventFilter(this);
      m_installed = true;
    }
    return true;
  }
  void shutdown() override {
    releaseHotkeys();
    if (m_installed && QCoreApplication::instance()) {
      QCoreApplication::instance()->removeNativeEventFilter(this);
    }
    m_installed = false;
  }

  QVector<OutputInfo> outputs() const override {
    QVector<OutputInfo> result;
    for (const auto& m : monitors()) { result.append(m.output); }
    return result;
  }

  QRect currentOutputGeometry() const override {
    QScreen* screen = QGuiApplication::screenAt(QCursor::pos());
    if (screen) { return screen->geometry(); }
    POINT point{};
    if (GetCursorPos(&point)) {
      for (const auto& m : monitors()) {
        if (m.native.contains(point.x, point.y)) {
          return m.output.logicalGeometry;
        }
      }
    }
    screen = QGuiApplication::primaryScreen();
    return screen ? screen->geometry() : QRect{};
  }

  QVector<WindowInfo> windows() const override {
    WindowList list;
    list.screens = monitors();
    EnumWindows(&collectWindow, reinterpret_cast<LPARAM>(&list));
    int index = int(list.entries.size());
    for (auto& window : list.entries) { window.stackIndex = --index; }
    return list.entries;
  }

  void captureWindow(const WindowInfo& window,
                     ImageCallback     callback) override {
    captureRect(!keepShadowMargin() && !window.clientGeometry.isEmpty()
                    ? window.clientGeometry
                    : window.frameGeometry,
                std::move(callback));
  }

  void captureRect(const QRectF& logicalRect, ImageCallback callback) override {
    if (!callback) { return; }
    // Freeze before selection changes focus, but never reenter the caller.
    QTimer::singleShot(0,
                       this,
                       [callback = std::move(callback),
                        frame = capture(logicalRect)]() { callback(frame); });
  }

  bool setHotkey(const QKeySequence& sequence, QString* error) override {
    QMap<QString, QKeySequence> actions;
    for (const auto& binding : std::as_const(m_bindings)) {
      actions.insert(binding.action, binding.sequence);
    }
    actions.insert(QStringLiteral("capture"), sequence);
    return setActionHotkeys(actions, error);
  }

  bool setActionHotkeys(const QMap<QString, QKeySequence>& actions,
                        QString*                           error) override {
    if (!m_installed) {
      if (error) {
        *error = QStringLiteral("Windows backend is not initialized");
      }
      return false;
    }
    releaseHotkeys();
    QStringList warnings;
    for (auto it = actions.cbegin(); it != actions.cend(); ++it) {
      if (it.value().isEmpty()) { continue; }
      Hotkey        binding{it.key(), it.value()};
      const QString label = it.key() + QLatin1Char('=') + it.value().toString();
      if (!translate(binding)) {
        warnings << label
                        + QStringLiteral(" (reserved or unsupported shortcut)");
        continue;
      }
      if (std::any_of(m_bindings.cbegin(),
                      m_bindings.cend(),
                      [&](const Hotkey& other) {
                        return binding.key == other.key
                               && binding.modifiers == other.modifiers;
                      })) {
        warnings << label + QStringLiteral(" (duplicate shortcut)");
        continue;
      }
      if (m_nextId > 0xbfff) { m_nextId = 0x5100; }
      const int id = m_nextId++;
      if (!RegisterHotKey(nullptr,
                          id,
                          binding.modifiers | MOD_NOREPEAT,
                          binding.key)) {
        const DWORD code = GetLastError();
        warnings << label
                        + QStringLiteral(
                              " (RegisterHotKey failed, Win32 error %1)")
                              .arg(code);
        continue;
      }
      m_bindings.insert(id, binding);
    }
    if (error) { *error = warnings.join(QStringLiteral("; ")); }
    return warnings.isEmpty() || !m_bindings.isEmpty();
  }

  QString hotkeyStatus() const override {
    QStringList status;
    for (const auto& binding : m_bindings) {
      status << binding.action + QLatin1Char('=') + binding.sequence.toString();
    }
    return status.isEmpty() ? QStringLiteral("(Unbound)")
                            : status.join(QStringLiteral("; "));
  }
  QString limitations() const override {
    return QStringLiteral(
        "Windows captures visible screen pixels. Occluded areas show "
        "overlapping windows and protected content may appear blank.");
  }
  QString diagnostics() const override {
    return QStringLiteral(
               "Backend: windows (Win32 GDI)\nOutputs: %1\nBound hotkeys: "
               "%2\n%3")
        .arg(outputs().size())
        .arg(hotkeyStatus(), limitations());
  }
};

}  // namespace pinpix
