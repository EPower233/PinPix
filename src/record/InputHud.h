// Keystroke / mouse-click HUD overlay for screen recording (M32)
#pragma once

#include <QColor>
#include <QImage>
#include <QMutex>
#include <QObject>
#include <QPointF>
#include <QRectF>
#include <QSocketNotifier>
#include <QString>
#include <QVector>

#include <memory>
#include <vector>

namespace pinpix {

struct InputHudEvent {
  enum class Kind { MouseClick, KeyPress };
  Kind    kind        = Kind::MouseClick;
  qint64  timestampMs = 0;
  QPointF localPos;  ///< Coordinates relative to recording region (normalized
                     ///< or logical pixels)
  Qt::MouseButton button = Qt::LeftButton;
  QString         keyLabel;
};

class InputHudOverlay : public QObject {
  Q_OBJECT

public:
  explicit InputHudOverlay(QObject* parent = nullptr);
  ~InputHudOverlay() override;

  void setRegion(const QRectF& logicalRegion, double scale = 1.0);
  void setEnabled(bool enabled);
  bool isEnabled() const { return m_enabled; }

  void start();
  void stop();
  void clear();

  void recordClick(const QPointF&  localPos,
                   Qt::MouseButton button,
                   qint64          elapsedMs);
  void recordKey(const QString& keyLabel, qint64 elapsedMs);

  /// Paint active mouse ripples and key badges onto the current frame
  void compositeOnto(QImage& frame, qint64 elapsedMs) const;

  /// Optionally visualize the current global mouse pointer (when inside region)
  /// as a highlight ring
  void setHighlightCursor(bool highlight) { m_highlightCursor = highlight; }
  bool highlightCursor() const { return m_highlightCursor; }

  static QString formatKeyEvent(int                   key,
                                Qt::KeyboardModifiers mods,
                                const QString&        text = {});
  /// Probe Linux /dev/input/event* readability (supports cross-app Wayland key
  /// HUD when user is in input group)
  static bool    evdevAvailable();
  static QString evdevKeyName(unsigned short code);

protected:
  bool eventFilter(QObject* watched, QEvent* event) override;

private:
  void startEvdev();
  void stopEvdev();
  void onEvdevReadable(int fd);

  struct EvdevHandle {
    int                              fd = -1;
    std::unique_ptr<QSocketNotifier> notifier;
  };

  QRectF                   m_region;
  double                   m_scale           = 1.0;
  bool                     m_enabled         = false;
  bool                     m_active          = false;
  bool                     m_highlightCursor = true;
  bool                     m_evdevActive     = false;
  bool                     m_ctrlDown        = false;
  bool                     m_shiftDown       = false;
  bool                     m_altDown         = false;
  bool                     m_metaDown        = false;
  qint64                   m_lastElapsedMs   = 0;
  std::vector<EvdevHandle> m_evdevHandles;
  mutable QMutex           m_mutex;
  QVector<InputHudEvent>   m_events;
};

}  // namespace pinpix
