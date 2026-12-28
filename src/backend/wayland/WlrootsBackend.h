// wlroots / Smithay Wayland backend (Hyprland, Sway, Niri, River, Wayfire):
// - Window tree and active output via compositor JSON IPC (hyprctl / swaymsg /
// niri msg).
// - Pixel capture via grim (zwlr_screencopy / ext-image-copy-capture), falling
// back to XDG Screenshot portal.
#pragma once

#include "backend/CaptureBackend.h"

#include <QPoint>
#include <QString>

#include <memory>
#include <optional>

namespace pinpix {

class PortalWaylandBackend;

class WlrootsBackend : public CaptureBackend {
  Q_OBJECT

public:
  enum class Compositor { Generic, Hyprland, Sway, Niri };

  explicit WlrootsBackend(QObject* parent = nullptr);
  ~WlrootsBackend() override;

  QString name() const override { return QStringLiteral("wayland-wlroots"); }
  Capabilities        capabilities() const override;
  bool                initialize(QString* error) override;
  QVector<OutputInfo> outputs() const override { return m_outputs; }
  QVector<WindowInfo> windows() const override { return m_windows; }
  void                refresh() override;
  void captureWindow(const WindowInfo& window, ImageCallback callback) override;
  void captureRect(const QRectF& logicalRect, ImageCallback callback) override;
  QRect   currentOutputGeometry() const override;
  QString limitations() const override;
  QString diagnostics() const override;

  static Compositor detectCompositor(const QString& currentDesktop,
                                     const QString& hyprlandSig,
                                     const QString& swaySock,
                                     const QString& niriSock);

  // Pure JSON parsers exposed for unit testing compositor protocol mapping.
  static QVector<OutputInfo>   parseHyprlandMonitors(const QByteArray& json);
  static QVector<WindowInfo>   parseHyprlandClients(const QByteArray& json);
  static std::optional<QPoint> parseHyprlandCursor(const QByteArray& json);
  static QVector<OutputInfo>   parseSwayOutputs(const QByteArray& json);
  static QVector<WindowInfo>   parseSwayTree(const QByteArray& json);
  static QVector<OutputInfo>   parseNiriOutputs(const QByteArray& json);
  static QVector<WindowInfo>   parseNiriWindows(const QByteArray& json);

private:
  void collectOutputsFallback();
  void refreshHyprland();
  void refreshSway();
  void refreshNiri();
  bool runGrimCapture(const QRect& logicalRect, ImageCallback callback);

  Compositor                            m_compositor = Compositor::Generic;
  QString                               m_grimPath;
  QVector<OutputInfo>                   m_outputs;
  QVector<WindowInfo>                   m_windows;
  std::optional<QPoint>                 m_cursor;
  std::unique_ptr<PortalWaylandBackend> m_portalFallback;
};

}  // namespace pinpix
