// Capture backend abstraction shared by KDE Wayland, wlroots Wayland, XDG
// Portal Wayland, and X11.
#pragma once

#include "core/Types.h"

#include <QFlags>
#include <QKeySequence>
#include <QMap>
#include <QObject>
#include <QRect>
#include <QString>

#include <functional>

namespace pinpix {

class CaptureBackend : public QObject {
  Q_OBJECT

public:
  enum Capability {
    CapNone = 0,
    CapWindowList
    = 1 << 0,  ///< Can enumerate visible window geometries and stacking order.
    CapSelfExclusion
    = 1 << 1,  ///< Can exclude this process's helper overlays from captures.
    CapIsolatedWindow
    = 1 << 2,  ///< Can capture an occluded window's client area in isolation.
    CapCursorOption
    = 1 << 3,  ///< Supports toggling whether the mouse cursor is included.
    CapNativeHotkey
    = 1 << 4,  ///< Supports compositor/native global hotkey registration.
    CapCurrentOutput
    = 1
      << 5,  ///< Can query the output containing the pointer or active window.
    CapPerOutputOverlay = 1 << 6,  ///< Overlays are bound to a single output
                                   ///< (Wayland layer-shell constraint).
  };
  Q_DECLARE_FLAGS(Capabilities, Capability)

  using ImageCallback        = std::function<void(const CaptureImage&)>;
  using HotkeyCallback       = std::function<void()>;
  using ActionHotkeyCallback = std::function<void(const QString&)>;

  explicit CaptureBackend(QObject* parent = nullptr) : QObject(parent) {}

  ~CaptureBackend() override = default;

  /// Backend identifier used for "--backend" and diagnostics.
  virtual QString name() const = 0;

  /// Feature bitmask used by callers to adapt UI behavior without dynamic_cast.
  virtual Capabilities capabilities() const { return CapNone; }

  /// Establish backend connections or load helper components (KWin script,
  /// wlroots IPC, Portal, X11, etc.).
  virtual bool initialize(QString* error) = 0;
  virtual void shutdown() {}

  virtual QVector<OutputInfo> outputs() const = 0;

  /// Logical geometry of the output containing the pointer/focus (invalid rect
  /// means full virtual desktop).
  virtual QRect currentOutputGeometry() const { return {}; }

  /// Current window snapshot from the active backend.
  virtual QVector<WindowInfo> windows() const = 0;
  virtual void                refresh() {}

  /// Whether window captures retain drop-shadow margins (enabled by default).
  virtual void setKeepShadowMargin(bool keep) { m_keepShadowMargin = keep; }
  bool         keepShadowMargin() const { return m_keepShadowMargin; }

  /// Whether captures include the mouse cursor.
  virtual void setIncludeCursor(bool include) { m_includeCursor = include; }
  bool         includeCursor() const { return m_includeCursor; }

  /// Exclude this process's capture overlays from screenshots while keeping
  /// normal windows visible.
  virtual bool excludeOwnWindows(bool value, QString* error) {
    Q_UNUSED(value)
    if (error) {
      *error = QStringLiteral("This backend does not support self-exclusion");
    }
    return false;
  }

  /// Capture a window as shown on screen (including title bar, borders, rounded
  /// corners, and shadows).
  virtual void captureWindow(const WindowInfo& window, ImageCallback callback)
      = 0;

  /// Isolated client-area window capture for live pins (only return true if
  /// occlusion-safe).
  virtual bool supportsIsolatedWindowCapture() const { return false; }
  virtual void captureWindowClient(const WindowInfo&, ImageCallback callback) {
    if (callback) {
      callback({{},
                1.,
                QStringLiteral(
                    "This backend does not support isolated window capture")});
    }
  }

  /// Capture a screen region given in global logical coordinates.
  virtual void captureRect(const QRectF& logicalRect, ImageCallback callback)
      = 0;

  /// Register a global hotkey (empty sequence unbinds). Portal is preferred;
  /// backends may provide a native fallback.
  virtual bool setHotkey(const QKeySequence& sequence, QString* error) {
    Q_UNUSED(sequence)
    if (error) {
      *error = QStringLiteral(
          "This backend does not support native hotkeys; use the desktop "
          "portal or system settings");
    }
    return false;
  }

  void setHotkeyCallback(HotkeyCallback callback) {
    m_hotkeyCallback = std::move(callback);
  }
  void setActionHotkeyCallback(ActionHotkeyCallback callback) {
    m_actionHotkeyCallback = std::move(callback);
  }
  /// Register multiple action hotkeys (defaults to registering only the primary
  /// "capture" shortcut).
  virtual bool setActionHotkeys(const QMap<QString, QKeySequence>& actions,
                                QString*                           error) {
    return setHotkey(actions.value(QStringLiteral("capture")), error);
  }
  virtual QString hotkeyStatus() const { return {}; }
  virtual QString limitations() const { return {}; }
  virtual QString diagnostics() const { return {}; }

protected:
  HotkeyCallback       m_hotkeyCallback;
  ActionHotkeyCallback m_actionHotkeyCallback;
  bool                 m_keepShadowMargin = true;
  bool                 m_includeCursor    = false;
};

Q_DECLARE_OPERATORS_FOR_FLAGS(CaptureBackend::Capabilities)

}  // namespace pinpix
