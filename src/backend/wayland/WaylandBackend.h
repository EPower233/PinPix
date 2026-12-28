// Wayland (KWin) capture backend:
// - Window enumeration and geometries come from the KWin helper script.
// - Pixel capture uses org.kde.KWin.ScreenShot2 (with include-decoration=true
// for WYSIWYG window shots).
#pragma once

#include "backend/CaptureBackend.h"
#include "backend/wayland/KWinBridge.h"
#include "backend/wayland/ScreenShot2.h"
#include "geometry/ScreenMapper.h"

#include <QAction>

namespace pinpix {

class WaylandBackend : public CaptureBackend {
  Q_OBJECT

public:
  explicit WaylandBackend(QObject* parent = nullptr);
  ~WaylandBackend() override;

  QString      name() const override { return QStringLiteral("wayland"); }
  Capabilities capabilities() const override;
  bool         initialize(QString* error) override;
  void         shutdown() override;
  QVector<OutputInfo> outputs() const override { return m_outputs; }
  QRect               currentOutputGeometry() const override;
  QVector<WindowInfo> windows() const override { return m_bridge.windows(); }
  void                refresh() override;
  bool                excludeOwnWindows(bool value, QString* error) override;
  void captureWindow(const WindowInfo& window, ImageCallback callback) override;
  bool supportsIsolatedWindowCapture() const override;
  void captureWindowClient(const WindowInfo& window,
                           ImageCallback     callback) override;
  void captureRect(const QRectF& logicalRect, ImageCallback callback) override;
  bool setHotkey(const QKeySequence& sequence, QString* error) override;
  QString hotkeyStatus() const override;
  QString limitations() const override;
  QString diagnostics() const override;

  /// Whether ScreenShot2 authorization probe succeeded (used by diagnostics).
  bool    permissionOk() const { return m_permissionOk; }
  QString permissionDetail() const { return m_permissionDetail; }
  int     screenShotVersion() const { return m_shot2Version; }

private:
  friend class TestScreenShot2;
  /// Lazily create the KGlobalAccel QAction without modifying existing
  /// bindings.
  void          ensureHotkeyAction();
  bool          probePermission(QString* detail);
  void          collectOutputs();
  static QImage cropToOpaqueBounds(const QImage& image);

  KWinBridge          m_bridge;
  ScreenShot2         m_shot2;
  ScreenMapper        m_mapper;
  QVector<OutputInfo> m_outputs;
  QAction*            m_hotkeyAction = nullptr;
  bool                m_permissionOk = false;
  QString             m_permissionDetail;
  int                 m_shot2Version = -1;
};

}  // namespace pinpix
