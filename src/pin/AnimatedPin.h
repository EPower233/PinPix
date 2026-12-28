#pragma once

#include <QElapsedTimer>
#include <QImage>
#include <QObject>
#include <QThread>
#include <QTimer>

namespace pinpix {

class PinDecoder;

/// Plays GIF and animated WebP via Qt's animation decoder, and composites APNG
/// frames with the static PNG decoder. Decodes solely from a caller-owned
/// memory copy (0-based frame index; first frame synchronous, subsequent frames
/// via frameChanged). Hiding suspends the clock while preserving the user's
/// play/pause state.
class AnimatedPin final : public QObject {
  Q_OBJECT

public:
  explicit AnimatedPin(QObject* parent = nullptr);
  ~AnimatedPin() override;

  bool   open(const QByteArray& bytes, QString* error = nullptr);
  QImage frame() const { return m_frame; }
  int    frameIndex() const { return m_index; }
  int    frameCount() const { return m_count; }
  bool   paused() const { return m_paused; }
  void   setPaused(bool paused);
  void   setVisible(bool visible);
  void   step(int direction);
  int    speed() const { return m_speed; }
  void   setSpeed(int percent);
  void   stop();

signals:
  void frameChanged(const QImage& frame);
  void failed(const QString& message);

private:
  void request(int index);
  void present();
  void suspendClock();
  void resumeClock();

  QThread       m_thread;
  PinDecoder*   m_decoder = nullptr;
  quint64       m_ticket  = 0;
  QTimer        m_timer;
  QElapsedTimer m_elapsed;
  qint64 m_remaining = 0;  // Remaining 1x duration in ms * 100; preserved
                           // across speed changes and pause.
  QImage m_frame;
  QImage m_ready;
  int    m_readyDelay = 0;
  int    m_index      = -1;
  int    m_target     = -1;
  int    m_count      = 0;
  int    m_speed      = 100;
  bool   m_visible    = true;
  bool   m_paused     = true;
  bool   m_stepping   = false;
};

}  // namespace pinpix
