#pragma once

#include "core/Types.h"

#include <QElapsedTimer>
#include <QObject>
#include <QPointer>
#include <QTimer>

namespace pinpix {

class CaptureBackend;

/// Only for user-specified window client areas. Backend lives on the same
/// thread and invokes callbacks on it. Backend must ensure reliable client-area
/// pixel origin, handle-isolated capture, and revocation when snapshot goes
/// stale.
class LiveWindowFeed final : public QObject {
  Q_OBJECT

public:
  explicit LiveWindowFeed(CaptureBackend* backend, QObject* parent = nullptr);

  /// globalRegion uses global logical coordinates from selection time. Capped
  /// at 15 FPS; first frame requested in event loop. Returns false on startup
  /// failure and emits stopped synchronously. Explicit stop or session
  /// replacement emits no error.
  bool start(const WindowInfo& window, const QRectF& globalRegion, int fps = 8);
  void setPaused(bool paused);
  void stop();
  bool isPaused() const { return m_paused; }

signals:
  /// Emits only independently cropped pixels. Image DPR is 1; logical scale is
  /// passed separately.
  void frameReady(const QImage& frame, double scale);
  void stopped(const QString& reason);

private:
  bool resolveTarget(WindowInfo& current);
  bool fail(const QString& reason);
  void schedule();
  void request();
  void complete(quint64 serial, const CaptureImage& result);

  QPointer<CaptureBackend> m_backend;
  WindowInfo               m_target;
  QRectF                   m_relative;
  QTimer                   m_timer;
  QElapsedTimer            m_lastRequest;
  int                      m_intervalMs = 125;
  quint64                  m_serial     = 0;
  bool                     m_active     = false;
  bool                     m_paused     = false;
  bool                     m_pending    = false;
  bool                     m_discard    = false;
};

}  // namespace pinpix
