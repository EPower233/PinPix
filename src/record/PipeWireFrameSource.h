// Capture screen frames from portal PipeWire fd (direct libpipewire connection
// without GStreamer).
//
// Why "latest frame + pull" instead of callback push:
//   GifRecorder already pulls frames at its own cadence to feed the encoder,
//   owning timing and drop stats. This class only holds the **latest cropped
//   frame** for the recorder to pull at 15fps — No timing logic on the
//   recording side needs to change, while per-frame cost drops from "KWin
//   renders a screenshot" to "read an already buffered frame".
//
// Threading model: libpipewire's main loop runs on a dedicated thread; received
// frames are deep-copied into m_latest under a lock, without emitting
// cross-thread signals, avoiding event-queue buildup.
//
// Dependency is **optional**: without libpipewire-0.3 this class still
// compiles, and start() fails explicitly with a reason, allowing upper layers
// to fall back to ScreenShot2 polling.
#pragma once

#include <QElapsedTimer>
#include <QImage>
#include <QMutex>
#include <QObject>
#include <QRectF>
#include <QString>

#include <atomic>
#include <memory>
#include <thread>

namespace pinpix {

// Contiguous QImage view over 4-byte pixels. Accepts only forward,
// pixel-aligned complete rows, including trailing-row padding. Ring-buffer
// chunks wrapping past the end cannot be mapped as a single view.
constexpr bool validPackedFrameLayout(quint32 width,
                                      quint32 height,
                                      qint32  stride,
                                      quint32 offset,
                                      quint32 size,
                                      quint32 maxSize) {
  return width > 0 && height > 0 && stride > 0 && stride % 4 == 0
         && offset % 4 == 0 && quint64(width) * 4 <= quint64(stride)
         && quint64(stride) * height <= size
         && quint64(offset) + size <= maxSize;
}

class PipeWireFrameSource : public QObject {
  Q_OBJECT

public:
  explicit PipeWireFrameSource(QObject* parent = nullptr);
  ~PipeWireFrameSource() override;

  /// fd comes from PortalScreencast::openPipeWireRemote() and remains
  /// owned/closed by the caller. nodeId comes from the portal response streams.
  /// monitorLogicalRect = output rectangle in **logical coordinates** (used to
  /// crop full-screen frames to region). region is also in logical coordinates;
  /// cropped output uses the stream's resolution (matching the ScreenShot2
  /// path).
  bool start(int           fd,
             uint          nodeId,
             const QRectF& monitorLogicalRect,
             const QRectF& region,
             QString*      error);
  void stop();

  /// Target frame rate: the stream pushes frames at monitor refresh rate
  /// (measured ~116 fps); without throttling, every frame would be cropped and
  /// converted (~230 MB/s copy at 960x540). When set, excess frames are
  /// **dropped before conversion** (zero cost), while the recorder still pulls
  /// the latest frame at its own cadence. 0 = unlimited (for diagnostics).
  void setTargetFps(int fps) { m_targetFps = qMax(0, fps); }

  /// Whether frame capture is currently active
  bool isRunning() const { return m_running; }
  /// Most recent frame (cropped to region), or a null image if none received
  /// yet.
  QImage latestFrame() const;
  /// Total frames stored (including frames overwritten before being pulled)
  quint64 receivedFrames() const { return m_received.load(); }
  /// Summary of the negotiated stream format (for diagnostics)
  QString negotiatedFormat() const;
  /// Error message (stream error, unsupported format, etc.)
  QString error() const;

  /// Whether libpipewire support was compiled in ("usable" vs "dependency
  /// present" are distinct).
  static bool isAvailable();

private:
  friend struct PipeWireFrameSourceAccess;
  void handleProcess();
  void handleFormat(void* param);
  void handleState(int state, const char* message);
  void storeFrame(const QImage& frame);
  void setError(const QString& message);

  struct Impl;  ///< Hides libpipewire types so this header avoids including
                ///< PipeWire headers
  std::unique_ptr<Impl> m_impl;

  mutable QMutex       m_mutex;
  QImage               m_latest;
  std::atomic<quint64> m_received{0};
  std::thread          m_thread;
  QString              m_error;
  QString              m_format;
  QRectF               m_monitor;
  QRectF               m_region;
  bool                 m_running = false;
  std::atomic<int>     m_targetFps{0};
  qint64               m_lastStoredMs = -1;
  QElapsedTimer        m_clock;
};

}  // namespace pinpix
