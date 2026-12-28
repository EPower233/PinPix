// Generic Wayland portal backend (org.freedesktop.portal.Screenshot).
// Targets GNOME (Mutter), COSMIC, and any Wayland desktop implementing XDG
// Desktop Portal.
#pragma once

#include "backend/CaptureBackend.h"

#include <QDBusConnection>
#include <QObject>
#include <QString>
#include <QVariantMap>

#include <functional>

namespace pinpix {

class PortalWaylandBackend : public CaptureBackend {
  Q_OBJECT

public:
  explicit PortalWaylandBackend(QObject* parent = nullptr);
  explicit PortalWaylandBackend(const QDBusConnection& bus,
                                QObject*               parent = nullptr);
  ~PortalWaylandBackend() override = default;

  QString name() const override { return QStringLiteral("wayland-portal"); }
  Capabilities        capabilities() const override { return CapCurrentOutput; }
  bool                initialize(QString* error) override;
  QVector<OutputInfo> outputs() const override { return m_outputs; }
  QVector<WindowInfo> windows() const override { return m_windows; }
  void                refresh() override;
  void captureWindow(const WindowInfo& window, ImageCallback callback) override;
  void captureRect(const QRectF& logicalRect, ImageCallback callback) override;
  QRect   currentOutputGeometry() const override;
  QString limitations() const override;
  QString diagnostics() const override;

  static bool serviceAvailable(const QDBusConnection& bus
                               = QDBusConnection::sessionBus());

private:
  void collectOutputs();
  void requestPortalScreenshot(const QRectF& cropLogicalRect,
                               ImageCallback callback);

  QDBusConnection     m_bus;
  QVector<OutputInfo> m_outputs;
  QVector<WindowInfo> m_windows;
  bool                m_serviceReady = false;
};

}  // namespace pinpix
