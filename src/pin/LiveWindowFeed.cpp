#include "pin/LiveWindowFeed.h"

#include "backend/CaptureBackend.h"
#include "i18n/I18n.h"

#include <algorithm>
#include <cmath>

namespace pinpix {
namespace {

constexpr int    maxFps    = 15;
constexpr int    timeoutMs = 5000;
constexpr qint64 maxBytes  = 64LL * 1024 * 1024;
constexpr int    maxSide   = 16384;

bool validRect(const QRectF& r) {
  return r.isValid() && std::isfinite(r.x()) && std::isfinite(r.y())
         && std::isfinite(r.right()) && std::isfinite(r.bottom())
         && r.right() > r.left() && r.bottom() > r.top();
}

bool selectable(const WindowInfo& w) {
  return !w.id.trimmed().isEmpty() && !w.id.contains(QChar::Null) && w.pid > 0
         && !w.appId.trimmed().isEmpty() && !w.appId.contains(QChar::Null)
         && w.normal && w.visible && !w.minimized && !w.excludedFromCapture
         && !w.captureOverlay && validRect(w.frameGeometry)
         && validRect(w.clientGeometry)
         && w.frameGeometry.contains(w.clientGeometry)
         && w.clientGeometry.width() <= maxSide
         && w.clientGeometry.height() <= maxSide
         && w.clientGeometry.width() * w.clientGeometry.height()
                <= maxBytes / 4;
}

bool sameLayout(const WindowInfo& a, const WindowInfo& b) {
  const QPointF offsetA
      = a.clientGeometry.topLeft() - a.frameGeometry.topLeft();
  const QPointF offsetB
      = b.clientGeometry.topLeft() - b.frameGeometry.topLeft();
  return a.frameGeometry.size() == b.frameGeometry.size()
         && a.clientGeometry.size() == b.clientGeometry.size()
         && std::abs(offsetA.x() - offsetB.x()) < 1e-6
         && std::abs(offsetA.y() - offsetB.y()) < 1e-6;
}

QImage cropClient(const CaptureImage& capture,
                  QSizeF              logical,
                  const QRectF&       relative) {
  const auto&  source = capture.image;
  const double scale  = capture.scale;
  if (!std::isfinite(scale) || scale < 0.5 || scale > 8.0
      || source.width() > maxSide || source.height() > maxSide
      || source.sizeInBytes() > maxBytes || source.depth() < 16
      || source.depth() > 32
      || std::abs(logical.width() * scale - source.width()) > 0.500001
      || std::abs(logical.height() * scale - source.height()) > 0.500001) {
    return {};
  }

  // Total size may round under fractional scaling; keep only pixels strictly
  // inside selection under both nominal and actual mappings.
  const double sx    = source.width() / logical.width(),
               sy    = source.height() / logical.height();
  const int    left  = int(std::ceil(relative.left() * std::max(sx, scale)));
  const int    top   = int(std::ceil(relative.top() * std::max(sy, scale)));
  const int    right = int(std::floor(relative.right() * std::min(sx, scale)));
  const int   bottom = int(std::floor(relative.bottom() * std::min(sy, scale)));
  const QRect pixels(left, top, right - left, bottom - top);
  // QImage::copy(QRect()) copies the entire image; guard against empty
  // selection before calling.
  if (!pixels.isValid() || !source.rect().contains(pixels)) { return {}; }
  QImage tile = source.copy(pixels);
  tile.setDevicePixelRatio(1.0);
  return tile;
}

}  // namespace

LiveWindowFeed::LiveWindowFeed(CaptureBackend* backend, QObject* parent)
    : QObject(parent), m_backend(backend), m_timer(this) {
  m_timer.setSingleShot(true);
  m_timer.setTimerType(Qt::PreciseTimer);
  connect(&m_timer, &QTimer::timeout, this, &LiveWindowFeed::request);
  if (backend) {
    connect(backend, &QObject::destroyed, this, [this] {
      m_pending = false;
      if (m_active) { fail(i18n::tr("Capture backend is closed")); }
    });
  }
}

bool LiveWindowFeed::start(const WindowInfo& window,
                           const QRectF&     globalRegion,
                           int               fps) {
  stop();
  if (fps <= 0 || !selectable(window)) {
    return fail(
        i18n::tr("Unable to verify window identity or state for live pin"));
  }
  if (!validRect(globalRegion)
      || !window.clientGeometry.contains(globalRegion)) {
    return fail(
        i18n::tr("Live pin selection must lie completely within the window "
                 "client area"));
  }
  m_target   = window;
  m_relative = globalRegion.translated(-window.clientGeometry.topLeft());
  WindowInfo current;
  if (!resolveTarget(current)) { return false; }
  fps          = std::min(fps, maxFps);
  m_intervalMs = (1000 + fps - 1) / fps;
  m_active     = true;
  schedule();
  return true;
}

void LiveWindowFeed::stop() {
  m_timer.stop();
  m_active = m_paused = false;
  m_target            = {};
  m_relative          = {};
  // Backend has no cancel API; wait for in-flight callback to release slot and
  // forbid concurrent grabs on restart or target switch.
  m_discard = m_pending;
}

void LiveWindowFeed::setPaused(bool paused) {
  if (!m_active || m_paused == paused) { return; }
  m_paused = paused;
  if (paused) {
    m_timer.stop();
    m_discard = m_pending;
  } else {
    schedule();
  }
}

bool LiveWindowFeed::fail(const QString& reason) {
  stop();
  emit stopped(reason);
  return false;
}

bool LiveWindowFeed::resolveTarget(WindowInfo& current) {
  if (!m_backend || m_backend->thread() != thread()
      || !m_backend->supportsIsolatedWindowCapture()) {
    return fail(
        i18n::tr("Current backend cannot isolate single-window capture"));
  }
  bool       found   = false;
  const auto windows = m_backend->windows();
  for (const auto& w : windows) {
    if (w.id != m_target.id) { continue; }
    if (found || !selectable(w) || w.pid != m_target.pid
        || w.appId != m_target.appId) {
      return fail(i18n::tr(
          "Target window identity, visibility, or capture permission changed"));
    }
    if (!sameLayout(w, m_target)) {
      return fail(
          i18n::tr("Target window or client area size changed; please select "
                   "the region again"));
    }
    current = w;
    found   = true;
  }
  if (!found) { return fail(i18n::tr("Original target window not found")); }
  return true;
}

void LiveWindowFeed::schedule() {
  // Single-shot timer only schedules next request or times out current one;
  // never backfills missed frames.
  const qint64 delay = m_pending ? timeoutMs : m_intervalMs;
  const qint64 elapsed
      = m_lastRequest.isValid() ? m_lastRequest.elapsed() : delay;
  m_timer.start(int(std::max<qint64>(0, delay - elapsed)));
}

void LiveWindowFeed::request() {
  if (!m_active || m_paused) { return; }
  if (m_pending) {
    fail(i18n::tr("Live window capture timed out"));
    return;
  }
  WindowInfo current;
  if (!resolveTarget(current)) { return; }
  m_pending = true;
  m_discard = false;
  m_lastRequest.start();
  schedule();
  m_backend->captureWindowClient(
      current,
      [self   = QPointer<LiveWindowFeed>(this),
       serial = ++m_serial](const CaptureImage& frame) {
        if (self) { self->complete(serial, frame); }
      });
}

void LiveWindowFeed::complete(quint64 serial, const CaptureImage& result) {
  if (serial != m_serial || !m_pending) { return; }
  m_timer.stop();
  m_pending = false;
  if (!m_active || m_paused) { return; }
  if (m_discard) {
    schedule();
    return;
  }
  if (m_lastRequest.elapsed() >= timeoutMs || !result.ok()) {
    fail(i18n::tr("Failed to capture target window or timed out"));
    return;
  }
  WindowInfo current;
  if (!resolveTarget(current)) { return; }
  const QImage tile
      = cropClient(result, current.clientGeometry.size(), m_relative);
  if (tile.isNull()) {
    fail(
        i18n::tr("Cannot reliably map window pixels or image is too large; "
                 "please reselect the region"));
    return;
  }
  schedule();
  emit frameReady(tile, result.scale);
}

}  // namespace pinpix
