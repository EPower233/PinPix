#pragma once

#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QObject>
#include <QTimer>
#include <functional>
#include "core/Types.h"

namespace pinpix {

// One screenshot, in output-local logical pixels. The compositor snapshot and
// accessible regions use global logical coordinates only at the boundary.
class SmartSelection final : public QObject {
  Q_OBJECT
public:
  enum class Kind { Element, Client, Window, Screen };
  struct Candidate {
    QRect rect;
    Kind  kind                               = Kind::Element;
    bool  operator==(const Candidate&) const = default;
  };
  struct Options {
    int  mode          = 2;  // manual, window, element
    int  margin        = 0;
    bool accessibility = false;
  };
  using Detect
      = std::function<QVector<QRect>(const QImage&, QPoint, const QRect&)>;
  using Inspect
      = std::function<QVector<QRectF>(const WindowInfo&, QPointF, int)>;
  explicit SmartSelection(QObject* parent  = nullptr,
                          Detect   visual  = {},
                          Inspect  inspect = {});
  void               begin(const QImage&              frame,
                           const QRect&               output,
                           const QVector<WindowInfo>& windows,
                           const Options&             options);
  void               stop();
  void               move(QPoint position);
  void               toggleMode();
  void               step(int direction);
  void               freeze();
  void               resume(QPoint position);
  int                mode() const { return m_mode; }
  int                index() const { return m_index; }
  int                count() const { return int(m_candidates.size()); }
  Candidate          current() const { return m_candidates.value(m_index); }
  const WindowInfo&  window() const { return m_window; }
  QVector<Candidate> candidates() const { return m_candidates; }

signals:
  void changed();

private:
  struct Request {
    quint64 epoch;
    QPoint  position;
    QString windowId;
    QRect   bounds;
  };
  void   runVisual();
  void   runInspect();
  bool   accept(const Request& request) const;
  void   rebuild();
  void   reset();
  void   publish(const QVector<Candidate>& candidates, int selected);
  bool   mayInspect() const;
  QImage m_frame;
  QRect  m_output;
  QVector<WindowInfo>             m_windows;
  WindowInfo                      m_window;
  QRect                           m_windowBounds;
  QRect                           m_client;
  Options                         m_options;
  int                             m_mode        = 2;
  bool                            m_running     = false;
  int                             m_index       = 0;
  bool                            m_pickedLevel = false;
  QPoint                          m_point{-1, -1};
  quint64                         m_epoch = 0;
  QVector<QRect>                  m_visual;
  QVector<QRect>                  m_accessible;
  QVector<Candidate>              m_candidates;
  Detect                          m_detect;
  Inspect                         m_inspect;
  QElapsedTimer                   m_lastVisual;
  QTimer                          m_visualTimer;
  QTimer                          m_inspectTimer;
  QFutureWatcher<QVector<QRect>>  m_visualJob;
  QFutureWatcher<QVector<QRectF>> m_inspectJob;
  Request                         m_activeVisual{};
  Request                         m_activeInspect{};
  bool                            m_visualBusy  = false;
  bool                            m_inspectBusy = false;
  bool                            m_wantVisual  = false;
  bool                            m_wantInspect = false;
};

}  // namespace pinpix
