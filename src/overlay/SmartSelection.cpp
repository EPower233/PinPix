#include "overlay/SmartSelection.h"
#include "backend/AccessibleRegions.h"
#include "core/SelectionModel.h"
#include "core/VisualRegions.h"

#include <QtConcurrent/QtConcurrentRun>
#include <algorithm>

namespace pinpix {
namespace {
qint64 area(const QRect& r) {
  return qint64(r.width()) * r.height();
}
bool similar(const QRect& a, const QRect& b) {
  if (a == b) { return true; }
  return (a.topLeft() - b.topLeft()).manhattanLength() <= 3
         && (a.bottomRight() - b.bottomRight()).manhattanLength() <= 3;
}
}  // namespace

SmartSelection::SmartSelection(QObject* parent, Detect visual, Inspect inspect)
    : QObject(parent),
      m_detect(visual ? std::move(visual) : Detect(visualRegionsAt)),
      m_inspect(inspect ? std::move(inspect) : Inspect(accessibleRegionsAt)) {
  m_visualTimer.setSingleShot(true);
  m_visualTimer.setTimerType(Qt::PreciseTimer);
  m_inspectTimer.setSingleShot(true);
  connect(&m_visualTimer, &QTimer::timeout, this, &SmartSelection::runVisual);
  connect(&m_inspectTimer, &QTimer::timeout, this, &SmartSelection::runInspect);
  connect(&m_visualJob, &QFutureWatcherBase::finished, this, [this] {
    m_visualBusy = false;
    if (accept(m_activeVisual)) {
      m_visual = m_visualJob.result();
      rebuild();
    }
    if (m_wantVisual && !m_visualTimer.isActive()) { m_visualTimer.start(0); }
  });
  connect(&m_inspectJob, &QFutureWatcherBase::finished, this, [this] {
    m_inspectBusy = false;
    if (accept(m_activeInspect)) {
      m_accessible.clear();
      for (const auto& box : m_inspectJob.result()) {
        const QRect local = box.translated(-m_output.topLeft()).toAlignedRect();
        if (m_client.contains(local) && local.contains(m_point)) {
          m_accessible << local;
        }
      }
      rebuild();
    }
    if (m_wantInspect && !m_inspectTimer.isActive()) {
      m_inspectTimer.start(0);
    }
  });
}

void SmartSelection::begin(const QImage&              frame,
                           const QRect&               output,
                           const QVector<WindowInfo>& windows,
                           const Options&             options) {
  stop();
  m_frame   = frame;
  m_output  = output;
  m_windows = windows;
  m_options = options;
  m_mode    = qBound(0, options.mode, 2);
  m_running = !output.isEmpty();
}

void SmartSelection::freeze() {
  ++m_epoch;
  m_wantVisual = m_wantInspect = false;
  m_visualTimer.stop();
  m_inspectTimer.stop();
}

void SmartSelection::reset() {
  freeze();
  m_pickedLevel = false;
  m_visual.clear();
  m_accessible.clear();
  m_candidates.clear();
  m_index        = 0;
  m_window       = {};
  m_windowBounds = m_client = {};
  m_point                   = {-1, -1};
}

void SmartSelection::stop() {
  m_running = false;
  reset();
  m_frame  = {};
  m_output = {};
  m_windows.clear();
}

void SmartSelection::toggleMode() {
  if (!m_running || m_frame.isNull()) { return; }
  const auto pos = m_point;
  reset();
  m_mode = m_mode == 2 ? 1 : 2;
  move(pos);
  emit changed();
}

void SmartSelection::resume(QPoint position) {
  if (!m_running) { return; }
  reset();
  move(position);
  if (!count()) { emit changed(); }
}

void SmartSelection::step(int direction) {
  if (!m_running || !direction || !count()) { return; }
  const int next = qBound(0, m_index + direction, count() - 1);
  if (next == m_index) {
    if (direction < 0 && m_pickedLevel && !m_index) {
      // After moving across a manual parent, a previous child may no
      // longer contain the pointer. Ask for the new child at this point.
      const auto pos = m_point;
      reset();
      move(pos);
    }
    return;
  }
  freeze();
  m_pickedLevel = true;
  m_index       = next;
  emit changed();
}

void SmartSelection::publish(const QVector<Candidate>& candidates,
                             int                       selected) {
  if (m_index == selected && m_candidates == candidates) { return; }
  m_index      = selected;
  m_candidates = candidates;
  emit changed();
}

bool SmartSelection::mayInspect() const {
  if (!m_options.accessibility || m_window.pid <= 0 || !m_window.isValid()
      || !m_window.clientGeometry.contains(
          QPointF(m_output.topLeft() + m_point))) {
    return false;
  }
  // Several top-level windows may share a PID. Only trust unambiguous mappings.
  for (const auto& w : m_windows) {
    if (w.pid == m_window.pid && w.id != m_window.id && w.isValid() && w.normal
        && !w.captureOverlay && !w.excludedFromCapture) {
      return false;
    }
  }
  return true;
}

void SmartSelection::move(QPoint position) {
  if (!m_running || m_point == position) { return; }
  m_point = position;
  const QRect full(QPoint(), m_output.size());
  if (!full.contains(position) || !m_mode) {
    freeze();
    m_window = {};
    m_visual.clear();
    m_accessible.clear();
    m_pickedLevel = false;
    publish({}, 0);
    return;
  }
  const WindowInfo window
      = pickWindowAt(m_windows, m_output.topLeft() + position);
  const bool crossed    = window.id != m_window.id;
  const bool keepParent = m_pickedLevel && current().rect.contains(position)
                          && (!crossed || current().kind == Kind::Screen);
  if (keepParent) {
    if (crossed) {
      // The screen still contains the pointer, but an overlapping window
      // now covers every candidate below it from the old window.
      const auto screen = current();
      m_window          = window;
      m_visual.clear();
      m_accessible.clear();
      publish({screen}, 0);
      return;
    }
    // Hold a user-selected parent while moving over its children. Stale child
    // rectangles must never be selectable at a different point.
    const auto oldIndex = m_index;
    while (m_index > 0 && !m_candidates.first().rect.contains(position)) {
      m_candidates.removeFirst();
      --m_index;
    }
    if (m_index != oldIndex) { emit changed(); }
    return;
  }

  const bool manual    = m_pickedLevel;
  const auto oldBounds = m_client;
  m_pickedLevel        = false;
  m_window             = window;
  m_windowBounds       = window.frameGeometry.translated(-m_output.topLeft())
                             .toAlignedRect()
                             .intersected(full);
  m_client             = window.clientGeometry.translated(-m_output.topLeft())
                             .toAlignedRect()
                             .intersected(m_windowBounds);
  if (m_client.isEmpty() || !m_client.contains(position)) {
    m_client = window.isValid() ? m_windowBounds : full;
  }
  const bool changedTarget = manual || crossed || oldBounds != m_client;
  const bool canDetect
      = m_mode == 2 && !m_frame.isNull() && m_client.contains(position);
  if (changedTarget || !canDetect) {
    freeze();
    m_visual.clear();
    m_accessible.clear();
  } else {
    m_visual.removeIf([&](const QRect& r) { return !r.contains(position); });
    m_accessible.removeIf(
        [&](const QRect& r) { return !r.contains(position); });
  }
  rebuild();
  if (!canDetect) { return; }
  // Keep at most the last unevaluated point for each worker. A timer is not
  // restarted on every motion, so continuous pointer movement still gets
  // results.
  m_wantVisual = true;
  if (!m_visualTimer.isActive() && !m_visualBusy) {
    const int delay
        = !changedTarget && m_lastVisual.isValid()
              ? qBound(0,
                       5 - int(qMin<qint64>(m_lastVisual.elapsed(), qint64(5))),
                       5)
              : 0;
    if (delay) {
      m_visualTimer.start(delay);
    } else {
      runVisual();
    }
  }
  m_wantInspect = mayInspect();
  if (m_wantInspect) {
    m_inspectTimer.start(60);
  } else {
    m_inspectTimer.stop();
  }
}

void SmartSelection::runVisual() {
  if (m_visualBusy || !m_wantVisual) { return; }
  m_lastVisual.start();
  m_visualBusy   = true;
  m_wantVisual   = false;
  m_activeVisual = {m_epoch, m_point, m_window.id, m_client};
  m_visualJob.setFuture(QtConcurrent::run(
      [detect = m_detect, image = m_frame, point = m_point, bounds = m_client] {
        return detect(image, point, bounds);
      }));
}

void SmartSelection::runInspect() {
  if (m_inspectBusy || !m_wantInspect) { return; }
  m_inspectBusy   = true;
  m_wantInspect   = false;
  m_activeInspect = {m_epoch, m_point, m_window.id, m_client};
  m_inspectJob.setFuture(
      QtConcurrent::run([inspect = m_inspect,
                         target  = m_window,
                         global  = m_point + m_output.topLeft()] {
        return inspect(target, global, 140);
      }));
}

bool SmartSelection::accept(const Request& request) const {
  return m_running && m_mode == 2 && !m_pickedLevel && request.epoch == m_epoch
         && request.windowId == m_window.id && request.bounds == m_client
         && (request.position - m_point).manhattanLength() <= 3;
}

void SmartSelection::rebuild() {
  const QRect        full(QPoint(), m_output.size());
  QVector<Candidate> candidates;
  const auto         append = [&](const QRect& region, Kind kind) {
    if (region.isEmpty() || !region.contains(m_point)
        || !full.contains(region)) {
      return;
    }
    if (!candidates.isEmpty()) {
      auto& previous = candidates.last();
      if (similar(previous.rect, region)) {
        if (kind == Kind::Window) { previous = {region, kind}; }
        return;
      }
      if (!region.contains(previous.rect)) { return; }
    }
    candidates.append({region, kind});
  };
  if (m_mode == 2 && !m_frame.isNull()) {
    const int      pad     = qBound(-24, m_options.margin, 48);
    QVector<QRect> regions = m_accessible;
    for (const auto& v : m_visual) {
      if (std::none_of(m_accessible.cbegin(),
                       m_accessible.cend(),
                       [&](const QRect& a) { return similar(v, a); })) {
        regions.append(v);
      }
    }
    std::stable_sort(
        regions.begin(),
        regions.end(),
        [](const QRect& a, const QRect& b) { return area(a) < area(b); });
    for (const QRect& region : regions) {
      if (!region.contains(m_point) || !m_client.contains(region)) { continue; }
      const QRect padded = region.adjusted(-pad, -pad, pad, pad);
      if (padded.width() < 6 || padded.height() < 6) { continue; }
      const QRect box = padded.intersected(m_client);
      if (box.width() >= 6 && box.height() >= 6 && !similar(box, m_client)) {
        append(box, Kind::Element);
      }
    }
    if (m_window.isValid() && !candidates.isEmpty()
        && !similar(m_client, m_windowBounds)) {
      append(m_client, Kind::Client);
    }
  }
  if (m_window.isValid()) { append(m_windowBounds, Kind::Window); }
  if (m_mode == 2 && !m_frame.isNull() && !candidates.isEmpty()) {
    append(full, Kind::Screen);
  }
  publish(candidates, 0);
}

}  // namespace pinpix
