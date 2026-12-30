#include "ui/RecordingIndicator.h"

#include "i18n/I18n.h"
#include "ui/Theme.h"
#include "util/Log.h"

#include <QApplication>
#include <QCloseEvent>
#include <QCursor>
#include <QFileInfo>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPalette>
#include <QScreen>
#include <QTimer>
#include <QToolButton>

#ifdef Q_OS_WIN
#include <QtCore/qt_windows.h>
#include <QOperatingSystemVersion>
#endif

#include "platform/FloatingSurface.h"

namespace pinpix {

namespace {
constexpr int kHeight          = 40;
constexpr int kMinWidth        = 300;
constexpr int kPadding         = 10;
constexpr int kStopWidth       = 60;
constexpr int kResetWidth      = 72;
constexpr int kPreviewWidth    = 76;
constexpr int kGap             = 6;
constexpr int kCompactHeight   = 30;
constexpr int kCompactMinWidth = 2 * kPadding + 18 + kStopWidth;
constexpr int kBorderWidth     = 3;
constexpr int kBorderGap       = 1;

bool isWayland() {
  return QGuiApplication::platformName().startsWith(QLatin1String("wayland"));
}

#ifdef Q_OS_WIN
bool excludeFromCapture(QWidget* widget) {
  // Before Windows 10 2004 this value can produce a black rectangle instead
  // of revealing the page underneath. Check the actual mapped HWND, after
  // Qt has chosen its final screen, flags and per-monitor scale.
  const auto os = QOperatingSystemVersion::current();
  if (os.majorVersion() < 10
      || (os.majorVersion() == 10 && os.microVersion() < 19041)) {
    return false;
  }
  constexpr DWORD exclude  = 0x00000011;  // WDA_EXCLUDEFROMCAPTURE
  const HWND      hwnd     = reinterpret_cast<HWND>(widget->winId());
  DWORD           affinity = 0;
  if (SetWindowDisplayAffinity(hwnd, exclude)
      && GetWindowDisplayAffinity(hwnd, &affinity) && affinity == exclude) {
    return true;
  }
  SetWindowDisplayAffinity(hwnd, WDA_NONE);
  return false;
}
#endif

class ScrollBorder final : public QWidget {
public:
  ScrollBorder()
      : QWidget(nullptr,
                Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint
                    | Qt::NoDropShadowWindowHint | Qt::WindowTransparentForInput
                    | Qt::WindowDoesNotAcceptFocus) {
    setWindowTitle(QStringLiteral("pinpix-scroll-border"));
    setAttribute(Qt::WA_ShowWithoutActivating);
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setAttribute(Qt::WA_TranslucentBackground);
    if (QGuiApplication::platformName() == QLatin1String("xcb")) {
      setWindowFlag(Qt::X11BypassWindowManagerHint);
    }
  }

protected:
  void paintEvent(QPaintEvent*) override {
    QPainter painter(this);
    painter.fillRect(rect(), QColor(0, 214, 174));
    // A dark keyline keeps the edge legible on bright and low-contrast pages.
    const bool horizontal = width() > height();
    painter.fillRect(
        QRect(0, 0, horizontal ? width() : 1, horizontal ? 1 : height()),
        QColor(0, 68, 68));
  }
};

QString scrollRecoveryHint(bool previewVisible) {
  return previewVisible
             ? i18n::tr("Scroll back to the view shown in the preview")
             : i18n::tr("Scroll back to the last match, then scroll slowly");
}

QString resetHint() {
  return i18n::tr("Discard progress and restart here? Press R again");
}

QString formatElapsed(qint64 ms) {
  const qint64 totalSeconds = ms / 1000;
  return QStringLiteral("%1:%2")
      .arg(totalSeconds / 60, 2, 10, QLatin1Char('0'))
      .arg(totalSeconds % 60, 2, 10, QLatin1Char('0'));
}
}  // namespace

RecordingIndicator::RecordingIndicator(QWidget* parent) : QWidget(parent) {
  setWindowFlags(Qt::FramelessWindowHint | Qt::Window);
  setAttribute(Qt::WA_TranslucentBackground, true);
  setFocusPolicy(Qt::StrongFocus);
  setWindowTitle(QStringLiteral("pinpix-recording"));

  // Red dot blink: visual only, 1s interval
  m_blink = new QTimer(this);
  m_blink->setInterval(500);
  connect(m_blink, &QTimer::timeout, this, [this]() {
    m_dotOn = !m_dotOn;
    invalidateCache();
  });
  for (auto* timer : {&m_resetConfirmation, &m_matchRestored}) {
    timer->setSingleShot(true);
    connect(timer,
            &QTimer::timeout,
            this,
            &RecordingIndicator::invalidateCache);
  }
  hide();
}

RecordingIndicator::~RecordingIndicator() {
  clearScrollSurfaces();
  if (m_previewPopup) { delete m_previewPopup; }
}

QVector<QRect> RecordingIndicator::computeScrollBorderRects(const QRect& region,
                                                            const QRect& screen,
                                                            bool allowInside) {
  QVector<QRect> result;
  if (region.isEmpty() || !region.intersects(screen)) { return result; }
  // Use the original edges, not the intersection's edges: a selection
  // spanning two monitors must not acquire a seam at the monitor boundary.
  constexpr int offset = kBorderWidth + kBorderGap;
  auto          add    = [&](QRect outer, QRect inner, bool horizontal) {
    QRect piece = outer.intersected(screen);
    // Keep even a thin outer sliver when capture exclusion isn't available.
    if (allowInside
        && (horizontal ? piece.height() : piece.width()) < kBorderWidth) {
      piece = inner.intersected(screen);
    }
    if (!piece.isEmpty()) { result.append(piece); }
  };
  const int left = region.left(), top = region.top();
  const int right = region.right() + 1, bottom = region.bottom() + 1;
  add({left - offset, top - offset, region.width() + 2 * offset, kBorderWidth},
      {left, top, region.width(), kBorderWidth},
      true);
  add({left - offset,
       bottom + kBorderGap,
       region.width() + 2 * offset,
       kBorderWidth},
      {left, bottom - kBorderWidth, region.width(), kBorderWidth},
      true);
  add({left - offset,
       top - kBorderGap,
       kBorderWidth,
       region.height() + 2 * kBorderGap},
      {left, top, kBorderWidth, region.height()},
      false);
  add({right + kBorderGap,
       top - kBorderGap,
       kBorderWidth,
       region.height() + 2 * kBorderGap},
      {right - kBorderWidth, top, kBorderWidth, region.height()},
      false);
  return result;
}

void RecordingIndicator::showScrollBorder() {
  if (isWayland() && !FloatingSurface::isLayerShellAvailable()) { return; }
  const QRect region = m_region.toAlignedRect();
#ifdef Q_OS_WIN
  constexpr bool allowInside = true;
#else
  constexpr bool allowInside = false;
#endif
  for (QScreen* output : QGuiApplication::screens()) {
    const QRect screen = output->geometry();
    const auto  pieces = computeScrollBorderRects(region, screen, allowInside);
    for (const QRect& piece : pieces) {
      auto* edge = new ScrollBorder;
      edge->setScreen(output);
      edge->setFixedSize(piece.size());
      const bool anchored
          = FloatingSurface::apply(edge,
                                   {FloatingSurface::Role::AnchoredPanel,
                                    FloatingSurface::Keyboard::None,
                                    QStringLiteral("on-screen-display"),
                                    true});
      if (isWayland() && !anchored) {
        delete edge;
        continue;
      }
      const QPoint local = piece.topLeft() - screen.topLeft();
      FloatingSurface::setMargins(edge,
                                  QMargins(local.x(), local.y(), 0, 0),
                                  anchored);
      edge->move(piece.topLeft());
      edge->show();
#ifdef Q_OS_WIN
      if ((piece.intersects(region) || edge->frameGeometry().intersects(region))
          && !excludeFromCapture(edge)) {
        delete edge;
        continue;
      }
#else
      if (!anchored && edge->frameGeometry().intersects(region)) {
        delete edge;
        continue;
      }
      FloatingSurface::setInputRegion(edge,
                                      QRegion(QRect(-2, -2, 1, 1)),
                                      QRegion(edge->rect()));
#endif
      m_scrollBorder.append(edge);
    }
  }
}

void RecordingIndicator::clearScrollSurfaces() {
  m_dragOffset.reset();
  setMouseTracking(false);
  unsetCursor();
  m_resetConfirmation.stop();
  m_matchRestored.stop();
  m_previewHidden = false;
  if (m_previewPopup) { m_previewPopup->hide(); }
  qDeleteAll(m_scrollBorder);
  m_scrollBorder.clear();
#ifdef Q_OS_WIN
  if (m_indicatorExcluded) {
    SetWindowDisplayAffinity(reinterpret_cast<HWND>(winId()), WDA_NONE);
    m_indicatorExcluded = false;
  }
#endif
}

std::optional<QPoint> RecordingIndicator::computeIndicatorPosition(
    const QRect&          region,
    const QSize&          barSize,
    const QVector<QRect>& screenAvailableRects,
    int                   gap) {
  if (barSize.isEmpty() || screenAvailableRects.isEmpty()) {
    return std::nullopt;
  }

  auto tryScreen = [&](const QRect& avail) -> std::optional<QPoint> {
    if (avail.width() < barSize.width() || avail.height() < barSize.height()) {
      return std::nullopt;
    }
    const int minX = avail.left() + gap;
    const int maxX = qMax(minX, avail.right() - barSize.width() - gap + 1);
    const int minY = avail.top() + gap;
    const int maxY = qMax(minY, avail.bottom() - barSize.height() - gap + 1);

    auto fits = [&](const QPoint& pt) -> bool {
      const QRect cand(pt, barSize);
      return avail.contains(cand) && !cand.intersects(region);
    };

    const int             clampedX = qBound(minX, region.left(), maxX);
    const int             clampedY = qBound(minY, region.top(), maxY);
    const QVector<QPoint> candidates{
        QPoint(clampedX,
               region.top() - barSize.height() - gap),  // Above selection
        QPoint(clampedX, region.bottom() + gap + 1),    // Below selection
        QPoint(region.right() + gap + 1, clampedY),     // Right of selection
        QPoint(region.left() - barSize.width() - gap,
               clampedY),    // Left of selection
        QPoint(minX, minY),  // Top-left of another screen
        QPoint(minX, maxY),  // Bottom-left of another screen
    };
    for (const QPoint& pt : candidates) {
      if (fits(pt)) { return pt; }
    }
    return std::nullopt;
  };

  // Try the primary screen containing the selection center first, then other
  // monitors
  int          primaryIdx = 0;
  const QPoint center     = region.center();
  for (int i = 0; i < screenAvailableRects.size(); ++i) {
    if (screenAvailableRects.at(i).contains(center)) {
      primaryIdx = i;
      break;
    }
  }
  if (auto pos = tryScreen(screenAvailableRects.at(primaryIdx))) { return pos; }
  for (int i = 0; i < screenAvailableRects.size(); ++i) {
    if (i == primaryIdx) { continue; }
    if (auto pos = tryScreen(screenAvailableRects.at(i))) { return pos; }
  }
  return std::nullopt;
}

std::optional<QPoint> RecordingIndicator::computePreviewPosition(
    const QRect& region,
    const QRect& indicatorRect,
    const QSize& popupSize,
    const QRect& availableBounds,
    int          gap) {
  if (popupSize.isEmpty() || availableBounds.isEmpty()) { return std::nullopt; }

  const auto fits = [&](const QPoint& pt) -> bool {
    const QRect candidate(pt, popupSize);
    return availableBounds.contains(candidate) && !candidate.intersects(region)
           && (indicatorRect.isEmpty() || !candidate.intersects(indicatorRect));
  };

  const int minX = availableBounds.left();
  const int maxX = availableBounds.right() - popupSize.width() + 1;
  const int minY = availableBounds.top();
  const int maxY = availableBounds.bottom() - popupSize.height() + 1;
  if (maxX < minX || maxY < minY) { return std::nullopt; }

  const int clampedRegionY    = qBound(minY, region.top(), maxY);
  const int clampedIndicatorY = indicatorRect.isEmpty()
                                    ? clampedRegionY
                                    : qBound(minY, indicatorRect.top(), maxY);

  // Priority: right of selection -> left of selection -> right/left of
  // indicator -> above/below selection. Candidates must never overlap the
  // selection or indicator bar so the preview never leaks into the stitched
  // image.
  const QVector<QPoint> candidates{
      QPoint(region.right() + gap + 1, clampedRegionY),
      QPoint(region.left() - popupSize.width() - gap, clampedRegionY),
      QPoint(indicatorRect.right() + gap + 1, clampedIndicatorY),
      QPoint(indicatorRect.left() - popupSize.width() - gap, clampedIndicatorY),
      QPoint(qBound(minX, region.right() - popupSize.width() + 1, maxX),
             region.top() - popupSize.height() - gap),
      QPoint(qBound(minX, region.right() - popupSize.width() + 1, maxX),
             region.bottom() + gap + 1),
  };
  for (const QPoint& pt : candidates) {
    if (fits(pt)) { return pt; }
  }
  return std::nullopt;
}

void RecordingIndicator::showFor(const QRectF&  region,
                                 int            fps,
                                 const QString& outputPath) {
  clearScrollSurfaces();
  // GifRecorder FPS is at least 1; showForScroll uses 0 as a sentinel for
  // scroll capture.
  m_scrollMode       = fps == 0;
  m_paused           = false;
  m_captureCountdown = false;
  m_countdownSeconds = 0;
  FloatingSurface::setKeyboardInteractivity(this,
                                            FloatingSurface::Keyboard::OnDemand,
                                            m_layerShellApplied);
  if (!m_scrollMode) { m_scrollHint.clear(); }
  resetScrollProgress();
  m_dotOn      = true;
  m_region     = region;
  m_fps        = fps;
  m_outputPath = outputPath;
  m_captured   = 0;
  m_dropped    = 0;
  m_elapsedMs  = 0;
  m_lastStatPaint.invalidate();

  adjustWidthForText();
  if (m_scrollMode) {
    setMouseTracking(true);
    showScrollBorder();
  }
  bool placed = reposition(region);
  if (placed) {
    invalidateCache();
    show();
    // ScrollCapturer takes its first frame immediately after this slot
    // returns. Never leave an overlapping, unprotected HWND mapped.
#ifdef Q_OS_WIN
    if (m_scrollMode
        && (QRect(m_indicatorPos, size()).intersects(region.toAlignedRect())
            || frameGeometry().intersects(region.toAlignedRect()))) {
      placed = m_indicatorExcluded = excludeFromCapture(this);
    }
#endif
  }
  if (placed) {
    raise();
    activateWindow();
    if (m_scrollMode) {
      m_blink->stop();
    } else {
      m_blink->start();
    }
  } else {
    // For full-screen single-monitor capture with no safe margin outside the
    // region, hide the floating bar so REC/Pause/Stop buttons are not recorded
    // into the video (still stoppable via tray or global shortcut).
    m_blink->stop();
    if (m_previewPopup) { m_previewPopup->hide(); }
    hide();
    QTextStream(stdout)
        << "RECORDING_INDICATOR_HIDDEN reason=no_outside_space region="
        << region.x() << "," << region.y() << " " << region.width() << "x"
        << region.height() << "\n";
    QTextStream(stdout).flush();
  }

  QTextStream(stdout) << "RECORDING_INDICATOR region=" << region.x() << ","
                      << region.y() << " " << region.width() << "x"
                      << region.height() << " fps=" << fps
                      << " output=" << outputPath << "\n";
  QTextStream(stdout).flush();
  if (m_scrollMode && !isVisible()) { emit scrollControlsUnavailable(); }
}

void RecordingIndicator::showForScroll(const QRectF&  region,
                                       const QString& hint) {
  m_scrollHint = hint;
  // Reuse the recording placement logic (outside region, layer-shell) with
  // scroll-specific labels
  showFor(region, 0, QString());
}

void RecordingIndicator::resetScrollProgress() {
  m_resetConfirmation.stop();
  m_matchRestored.stop();
  m_scrollHeight     = 0;
  m_scrollMatchState = 0;
  m_previewImage     = {};
  if (m_previewPopup) {
    m_previewPopup->hide();
    m_previewPopup->setIcon(QIcon());
  }
}

void RecordingIndicator::updateScrollStats(int heightPx, int frames) {
  if (!m_scrollMode) { return; }
  // A reset in place sends progress(0, 0) without another started signal.
  if (heightPx == 0 && frames == 0) {
    resetScrollProgress();
  } else if (heightPx == m_scrollHeight) {
    return;
  }
  m_scrollHeight = heightPx;
  // Keep the safe dock size throughout capture, even when a counter grows.
  invalidateCache();
}

void RecordingIndicator::setScrollStatusText(const QString& hint) {
  if (!m_scrollMode) { return; }
  m_scrollHint = hint;
  invalidateCache();
}

void RecordingIndicator::updateScrollPreview(const QImage& thumbnail,
                                             int           matchState) {
  if (!m_scrollMode || !isVisible()) { return; }
  if (m_scrollMatchState != matchState) {
    if (matchState == 2) {
      m_matchRestored.stop();
    } else if (m_scrollMatchState == 2) {
      // A single recovered frame is quickly followed by idle samples.
      m_matchRestored.start(3000);
    }
    m_scrollMatchState = matchState;
    invalidateCache();
  }
  // The capturer reuses thumbnails between renders. A new match state
  // still updates the bar above without uploading the same pixels again.
  if (thumbnail.cacheKey() == m_previewImage.cacheKey()) { return; }
  m_previewImage = thumbnail;
  placeScrollPreview();
}

void RecordingIndicator::toggleScrollPreview() {
  m_previewHidden = !m_previewHidden;
  placeScrollPreview();
}

void RecordingIndicator::placeScrollPreview() {
  invalidateCache();
  if (!m_scrollMode || !isVisible() || m_previewHidden || m_dragOffset
      || m_previewImage.isNull()) {
    if (m_previewPopup) { m_previewPopup->hide(); }
    return;
  }
  if (!m_previewPopup) {
    // A real input surface consumes the entire click, including the release.
    // Never mask it like the passive, click-through selection border.
    auto* popup = new QToolButton;
    popup->setWindowFlags(
        Qt::FramelessWindowHint | Qt::Tool | Qt::WindowStaysOnTopHint
        | Qt::NoDropShadowWindowHint | Qt::WindowDoesNotAcceptFocus);
    if (QGuiApplication::platformName() == QLatin1String("xcb")) {
      popup->setWindowFlag(Qt::X11BypassWindowManagerHint);
    }
    popup->setWindowTitle(QStringLiteral("pinpix-scroll-preview"));
    popup->setAttribute(Qt::WA_ShowWithoutActivating, true);
    popup->setFocusPolicy(Qt::NoFocus);
    popup->setCursor(Qt::PointingHandCursor);
    popup->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
    popup->setText(i18n::tr("Click to hide"));
    connect(popup,
            &QToolButton::clicked,
            this,
            &RecordingIndicator::toggleScrollPreview);
    m_previewPopup = popup;
  }
  m_previewPopup->setIconSize(m_previewImage.size());
  m_previewPopup->setIcon(QIcon(QPixmap::fromImage(m_previewImage)));
  const QSize popupSize = m_previewPopup->sizeHint();

  QScreen* targetScreen
      = QGuiApplication::screenAt(m_region.center().toPoint());
  if (!targetScreen) {
    targetScreen = screen() ? screen() : QGuiApplication::primaryScreen();
  }
  const QRect available = targetScreen ? targetScreen->availableGeometry()
                                       : QRect(0, 0, 1920, 1080);
  const QRect output    = targetScreen ? targetScreen->geometry() : available;
  const QRect indicatorRect(m_indicatorPos, size());
  const auto  pos = computePreviewPosition(m_region.toAlignedRect(),
                                           indicatorRect,
                                           popupSize,
                                           available,
                                           8);
  if (!pos) {
    m_previewPopup->hide();
    return;
  }
  // Resizing a visible preview in its old position can cross into the
  // selection, especially when the thumbnail grows on the left or above.
  if (m_previewPopup->size() != popupSize) {
    if (m_previewPopup->pos() != *pos) { m_previewPopup->hide(); }
    m_previewPopup->resize(popupSize);
  }
  FloatingSurface::prepareScreen(m_previewPopup,
                                 targetScreen,
                                 m_previewLayerShellApplied);
  // Changing outputs can recreate the native window and drop its layer
  // role. Bind only after choosing the output, just like the indicator.
  if (!m_previewPopup->windowHandle()
      || (isWayland() && !m_previewLayerShellApplied)) {
    m_previewLayerShellApplied
        = FloatingSurface::apply(m_previewPopup,
                                 {FloatingSurface::Role::AnchoredPanel,
                                  FloatingSurface::Keyboard::None,
                                  QStringLiteral("on-screen-display"),
                                  true});
  }
  if (isWayland() && !m_previewLayerShellApplied) {
    m_previewPopup->hide();
    return;
  }
  if (m_previewLayerShellApplied) {
    FloatingSurface::setMargins(
        m_previewPopup,
        QMargins(pos->x() - output.x(), pos->y() - output.y(), 0, 0),
        m_previewLayerShellApplied);
  }
  m_previewPopup->move(*pos);
  if (!m_previewPopup->isVisible()) { m_previewPopup->show(); }
  // A window manager can adjust the requested screen coordinates.
  if (!m_previewLayerShellApplied
      && (m_previewPopup->frameGeometry().intersects(m_region.toAlignedRect())
          || m_previewPopup->frameGeometry().intersects(indicatorRect))) {
    m_previewPopup->hide();
  }
}

void RecordingIndicator::setPaused(bool paused) {
  m_paused = paused;
  invalidateCache();
}

void RecordingIndicator::showCountdown(const QRectF& region,
                                       int           secondsRemaining) {
  clearScrollSurfaces();
  m_scrollMode       = false;
  m_paused           = false;
  m_captureCountdown = false;
  m_countdownSeconds = qMax(0, secondsRemaining);
  m_region           = region;
  FloatingSurface::setKeyboardInteractivity(this,
                                            FloatingSurface::Keyboard::OnDemand,
                                            m_layerShellApplied);
  adjustWidthForText();
  if (reposition(region)) {
    invalidateCache();
    show();
    raise();
  } else {
    hide();
  }
}

void RecordingIndicator::showCaptureCountdown(int secondsRemaining) {
  clearScrollSurfaces();
  m_scrollMode          = false;
  m_paused              = false;
  m_captureCountdown    = true;
  m_countdownSeconds    = qMax(1, secondsRemaining);
  QScreen* targetScreen = QGuiApplication::screenAt(QCursor::pos());
  if (!targetScreen) { targetScreen = QGuiApplication::primaryScreen(); }
  const QRect avail = targetScreen ? targetScreen->availableGeometry()
                                   : QRect(0, 0, 1920, 1080);
  m_region          = avail;
  adjustWidthForText();
  FloatingSurface::prepareScreen(this, targetScreen, m_layerShellApplied);
  const QPoint topCenter(avail.center().x() - width() / 2, avail.top() + 20);
  ensureLayerShell();
  applyPosition(topCenter);
  FloatingSurface::setKeyboardInteractivity(
      this,
      FloatingSurface::Keyboard::Exclusive,
      m_layerShellApplied);
  invalidateCache();
  show();
  raise();
  activateWindow();
  setFocus(Qt::ActiveWindowFocusReason);
}

void RecordingIndicator::updateStats(int    captured,
                                     int    dropped,
                                     qint64 elapsedMs) {
  const bool secChanged = (elapsedMs / 1000) != (m_elapsedMs / 1000);
  const bool firstDrop  = (dropped > 0 && m_dropped == 0);
  const bool changed
      = captured != m_captured || dropped != m_dropped || secChanged;
  m_captured  = captured;
  m_dropped   = dropped;
  m_elapsedMs = elapsedMs;
  if (!changed) { return; }
  // Throttle recording indicator repaints to 4 Hz (immediate on second change
  // or first dropped frame) to avoid committing LayerOverlay surfaces every
  // frame at 60 fps and forcing full-screen compositor passes.
  if (secChanged || firstDrop || captured <= 1 || !m_lastStatPaint.isValid()
      || m_lastStatPaint.elapsed() >= 250) {
    m_lastStatPaint.restart();
    invalidateCache();
  }
}

void RecordingIndicator::hideIndicator() {
  m_blink->stop();
  m_countdownSeconds = 0;
  m_captureCountdown = false;
  m_paused           = false;
  FloatingSurface::setKeyboardInteractivity(this,
                                            FloatingSurface::Keyboard::OnDemand,
                                            m_layerShellApplied);
  m_scrollMode = false;
  m_scrollHint.clear();
  resetScrollProgress();
  hide();
  clearScrollSurfaces();
}

void RecordingIndicator::invalidateCache() {
  m_cacheDirty = true;
  update();
}

void RecordingIndicator::ensureLayerShell() {
  if (m_layerShellApplied) { return; }
  m_layerShellApplied
      = FloatingSurface::apply(this,
                               {FloatingSurface::Role::AnchoredPanel,
                                FloatingSurface::Keyboard::OnDemand,
                                QStringLiteral("on-screen-display"),
                                true});
  if (m_layerShellApplied) {
    SS_INFO() << "[record] indicator attached to layer-shell";
  }
}

void RecordingIndicator::applyPosition(const QPoint& globalTopLeft) {
  m_indicatorPos = globalTopLeft;
  if (m_layerShellApplied) {
    const QRect output
        = screen() ? screen()->geometry() : QRect(0, 0, 1920, 1080);
    FloatingSurface::setMargins(this,
                                QMargins(globalTopLeft.x() - output.x(),
                                         globalTopLeft.y() - output.y(),
                                         0,
                                         0),
                                m_layerShellApplied);
  }
  move(globalTopLeft);
}

bool RecordingIndicator::reposition(const QRectF& region) {
  QVector<QRect> screenRects;
  const auto     screens = QGuiApplication::screens();
  for (const QScreen* s : screens) {
    if (s) { screenRects.append(s->availableGeometry()); }
  }
  if (screenRects.isEmpty()) { screenRects.append(QRect(0, 0, 1920, 1080)); }

  const QRect selection = region.toAlignedRect();
  auto pos = computeIndicatorPosition(selection, size(), screenRects, kGap);
  if (!pos && m_scrollMode) {
    // A shallow strip above the taskbar or a narrow side margin may still
    // fit Done. Try progressively narrower bars before falling back to tray.
    for (int w = width();; w = qMax(kCompactMinWidth, w - 24)) {
      const QSize compact(w, kCompactHeight);
      pos = computeIndicatorPosition(selection, compact, screenRects, 2);
      if (pos) {
        resize(compact);
        break;
      }
      if (w == kCompactMinWidth) { break; }
    }
  }
#ifdef Q_OS_WIN
  if (!pos && m_scrollMode) {
    // A maximized window fills availableGeometry(), but often leaves a
    // taskbar strip outside the capture. Prefer this to covering the page.
    QVector<QRect> outputs;
    for (const QScreen* s : screens) {
      if (s) { outputs.append(s->geometry()); }
    }
    pos = computeIndicatorPosition(selection, size(), outputs, kGap);
    if (!pos) {
      const QSize compact(width(), kCompactHeight);
      pos = computeIndicatorPosition(selection, compact, outputs, 2);
      if (pos) { resize(compact); }
    }
    if (!pos) {
      QScreen* output = QGuiApplication::screenAt(selection.center());
      if (!output) { output = QGuiApplication::primaryScreen(); }
      if (!output) { return false; }
      const QRect avail = output->availableGeometry();
      if (avail.width() < width() + 2 * kGap) {
        resize(qMax(kCompactMinWidth, avail.width() - 2 * kGap),
               kCompactHeight);
      }
      if (avail.width() < width() || avail.height() < height()) {
        return false;
      }
      pos = QPoint(avail.left() + (avail.width() - width()) / 2,
                   avail.top() + qMin(kGap, avail.height() - height()));
    }
  }
#endif
  if (!pos) { return false; }

  QScreen* targetScreen = QGuiApplication::screenAt(*pos);
  if (!targetScreen) {
    targetScreen = QGuiApplication::screenAt(region.center().toPoint());
  }
  if (!targetScreen) { targetScreen = QGuiApplication::primaryScreen(); }
  FloatingSurface::prepareScreen(this, targetScreen, m_layerShellApplied);
  ensureLayerShell();
  applyPosition(*pos);
  // Plain Wayland top-levels cannot choose a global position. A compositor
  // could otherwise center the bar (and its preview) over the captured page.
  if (m_scrollMode && isWayland() && !m_layerShellApplied) { return false; }

  // Windows validates any overlapping native window in showFor().
  QTextStream(stdout) << "RECORDING_INDICATOR_GEOMETRY x=" << pos->x()
                      << " y=" << pos->y() << " w=" << width()
                      << " h=" << height() << " regionTop=" << int(region.top())
                      << " regionBottom=" << int(region.bottom()) << "\n";
  QTextStream(stdout).flush();
  return true;
}

QString RecordingIndicator::statusText() const {
  if (m_captureCountdown && m_countdownSeconds > 0) {
    return i18n::tr("Capturing in %1s · Press Esc to cancel")
        .arg(m_countdownSeconds);
  }
  if (m_countdownSeconds > 0) {
    return i18n::tr("Preparing to record · starting in %1 s…")
        .arg(m_countdownSeconds);
  }
  if (m_scrollMode) {
    if (m_resetConfirmation.isActive()) { return resetHint(); }
    if (m_scrollMatchState == 2) {
      return scrollRecoveryHint(m_previewPopup && m_previewPopup->isVisible());
    }
    if (m_matchRestored.isActive()) {
      return i18n::tr("Match restored · %1 px").arg(m_scrollHeight);
    }
    // One stationary viewport may be sampled hundreds of times. Keep the
    // stitched extent visible instead of switching to an idle frame count.
    const QString progress = i18n::tr("Stitched %1 px").arg(m_scrollHeight);
    return m_scrollHint.isEmpty()
               ? progress
               : progress + QStringLiteral(" · ") + m_scrollHint;
  }
  return i18n::tr("%1 %2 · %3 frames%4")
      .arg(m_paused ? i18n::tr("Pause") : QStringLiteral("REC"))
      .arg(formatElapsed(m_elapsedMs))
      .arg(m_captured)
      .arg(m_dropped > 0 ? i18n::tr("(dropped %1)").arg(m_dropped) : QString());
}

void RecordingIndicator::adjustWidthForText() {
  const QScreen* s = QGuiApplication::screenAt(m_region.center().toPoint());
  if (!s) { s = QGuiApplication::primaryScreen(); }
  const int maxW
      = s ? qMin(640,
                 qMax(kMinWidth, s->availableGeometry().width() - 2 * kGap))
          : 640;
  int textW = fontMetrics().horizontalAdvance(statusText());
  if (m_scrollMode) {
    // Reserve once so the bar cannot grow into the selection.
    textW += fontMetrics().horizontalAdvance(QStringLiteral("88888"));
    for (const auto& hint :
         {scrollRecoveryHint(true), scrollRecoveryHint(false), resetHint()}) {
      textW = qMax(textW, fontMetrics().horizontalAdvance(hint));
    }
  }
  const int secondaryW = m_scrollMode
                             ? kResetWidth + kPreviewWidth + 2 * kGap
                             : (m_countdownSeconds == 0 ? (50 + 6) : 0);
  const int buttonsW   = secondaryW + kStopWidth;
  const int needed     = kPadding + 18 + textW + 18 + buttonsW + kPadding;
  const int targetW    = qBound(kMinWidth, needed, maxW);
  if (width() != targetW || height() != kHeight) { resize(targetW, kHeight); }
}

QRect RecordingIndicator::stopButtonRect() const {
  return QRect(width() - kPadding - kStopWidth,
               (height() - 24) / 2,
               kStopWidth,
               24);
}

QRect RecordingIndicator::secondaryButtonRect() const {
  if (m_scrollMode && width() < kMinWidth) { return {}; }
  const int w = m_scrollMode ? kResetWidth : 50;
  return QRect(stopButtonRect().left() - kGap - w, (height() - 24) / 2, w, 24);
}

QRect RecordingIndicator::previewButtonRect() const {
  if (!m_scrollMode || !m_previewHidden || m_resetConfirmation.isActive()) {
    return {};
  }
  const QRect reset = secondaryButtonRect();
  const int   right = reset.isEmpty() ? stopButtonRect().left() : reset.left();
  if (right < kPreviewWidth + 2 * kPadding + 18) { return {}; }
  return QRect(right - kGap - kPreviewWidth,
               (height() - 24) / 2,
               kPreviewWidth,
               24);
}

void RecordingIndicator::rebuildCache() {
  const qreal dpr = devicePixelRatioF();
  m_cache         = QPixmap(size() * dpr);
  m_cache.setDevicePixelRatio(dpr);
  m_cache.fill(Qt::transparent);

  QPainter painter(&m_cache);
  painter.setFont(font());
  painter.setRenderHint(QPainter::Antialiasing, true);
  const ui::CardColors colors          = ui::cardColors(palette());
  const QColor         text            = colors.cardText;
  const QColor         highlight       = colors.primary;
  const QColor         highlightedText = colors.primaryText;
  QColor               card            = colors.card;
  card.setAlpha(240);
  painter.setPen(QPen(colors.frameOuter, ui::spec::frameOuterWidth));
  painter.setBrush(card);
  painter.drawRoundedRect(QRectF(rect()).adjusted(1.0, 1.0, -1.0, -1.0),
                          ui::spec::cardRadius,
                          ui::spec::cardRadius);
  painter.setPen(QPen(colors.frameInner, ui::spec::frameInnerWidth));
  painter.setBrush(Qt::NoBrush);
  painter.drawRoundedRect(QRectF(rect()).adjusted(3.0, 3.0, -3.0, -3.0),
                          ui::spec::cardRadius - 2,
                          ui::spec::cardRadius - 2);

  // Status dot: scroll capture colors by match state (green/amber/red);
  // recording shows blinking red or paused yellow
  painter.setPen(Qt::NoPen);
  QColor dotColor = m_dotOn ? QColor(230, 60, 60) : QColor(230, 60, 60, 90);
  if (m_scrollMode) {
    dotColor = m_scrollMatchState == 0 || m_matchRestored.isActive()
                   ? QColor(52, 199, 89)
                   : (m_scrollMatchState == 1 ? QColor(255, 184, 76)
                                              : QColor(255, 69, 58));
  } else if (m_paused) {
    dotColor = QColor(255, 184, 76);
  }
  painter.setBrush(dotColor);
  painter.drawEllipse(QPointF(kPadding + 6, height() / 2.0), 6, 6);

  // Elapsed time + frame count (or stitched height in scroll mode; countdown in
  // timed mode)
  painter.setPen(text);
  const QRect   secRect       = secondaryButtonRect();
  const QRect   previewRect   = previewButtonRect();
  const bool    showSecondary = m_countdownSeconds == 0 && !secRect.isEmpty();
  const int     buttonsLeft   = !previewRect.isEmpty() ? previewRect.left()
                                : showSecondary ? secRect.left()
                                                : stopButtonRect().left();
  const int     textAreaW     = qMax(0, buttonsLeft - kPadding - 22);
  const QString info          = painter.fontMetrics().elidedText(statusText(),
                                                                 Qt::ElideRight,
                                                                 textAreaW);
  painter.drawText(QRect(kPadding + 18, 0, textAreaW, height()),
                   Qt::AlignVCenter | Qt::AlignLeft,
                   info);

  auto drawButton = [&](const QRect& button, const QString& label) {
    painter.setPen(QPen(colors.border, 1));
    painter.setBrush(colors.button);
    painter.drawRoundedRect(QRectF(button).adjusted(0.5, 0.5, -0.5, -0.5),
                            ui::spec::buttonRadius,
                            ui::spec::buttonRadius);
    painter.setPen(colors.buttonText);
    painter.drawText(button, Qt::AlignCenter, label);
  };
  if (!previewRect.isEmpty()) { drawButton(previewRect, i18n::tr("Preview")); }
  if (showSecondary) {
    if (m_scrollMode) {
      drawButton(secRect,
                 m_resetConfirmation.isActive() ? i18n::tr("Confirm")
                                                : i18n::tr("Reset"));
    } else {
      drawButton(secRect, m_paused ? i18n::tr("Continue") : i18n::tr("Pause"));
    }
  }

  // Stop button
  const QRect stopRect = stopButtonRect();
  painter.setPen(QPen(highlight.darker(110), 1));
  painter.setBrush(highlight);
  painter.drawRoundedRect(QRectF(stopRect).adjusted(0.5, 0.5, -0.5, -0.5),
                          ui::spec::buttonRadius,
                          ui::spec::buttonRadius);
  const QIcon   stopIcon = ui::iconStop();
  const QString stopLabel
      = m_countdownSeconds > 0
            ? i18n::tr("Cancel")
            : (m_scrollMode ? i18n::tr("Done") : i18n::tr("Stop"));
  const int stopTextWidth = painter.fontMetrics().horizontalAdvance(stopLabel);
  const int stopIconPart
      = stopIcon.isNull() ? 0 : ui::spec::iconSize + ui::spec::gap / 2;
  const int stopStartX
      = stopRect.left() + (stopRect.width() - stopTextWidth - stopIconPart) / 2;
  if (!stopIcon.isNull()) {
    stopIcon.paint(
        &painter,
        QRect(stopStartX,
              stopRect.top() + (stopRect.height() - ui::spec::iconSize) / 2,
              ui::spec::iconSize,
              ui::spec::iconSize),
        Qt::AlignCenter,
        QIcon::Normal,
        QIcon::Off);
  }
  painter.setPen(highlightedText);
  painter.drawText(QRect(stopStartX + stopIconPart,
                         stopRect.top(),
                         stopTextWidth + 2,
                         stopRect.height()),
                   Qt::AlignVCenter | Qt::AlignLeft,
                   stopLabel);
  painter.end();
  m_cacheDirty = false;
}

void RecordingIndicator::closeEvent(QCloseEvent* event) {
  if (!m_scrollMode) {
    QWidget::closeEvent(event);
    return;
  }
  // Alt+F4 follows Done. Only the capturer's stopped signal should hide
  // the bar and its separate surfaces, since a partial save can be declined.
  event->ignore();
  emit stopRequested();
}

void RecordingIndicator::paintEvent(QPaintEvent*) {
  if (m_cacheDirty || m_cache.size() != size() * devicePixelRatioF()) {
    rebuildCache();
  }
  QPainter painter(this);
  painter.drawPixmap(0, 0, m_cache);
}

void RecordingIndicator::resizeEvent(QResizeEvent* event) {
  QWidget::resizeEvent(event);
  invalidateCache();
}

void RecordingIndicator::confirmReset() {
  // Keep confirmation inside the safe bar. A modal dialog could itself
  // become part of the next capture. Tiny Done-only bars cannot show a prompt.
  if (secondaryButtonRect().isEmpty()) { return; }
  if (!m_resetConfirmation.isActive()) {
    m_resetConfirmation.start(5000);
    invalidateCache();
    return;
  }
  m_resetConfirmation.stop();
  invalidateCache();
  emit resetRequested();
}

void RecordingIndicator::moveScrollBar(const QPoint& desired) {
  if (!screen()) { return; }
  // Stay on the original output so moving never recreates a native surface
  // or loses its exclusion. Preserve a taskbar dock if we started there.
  QRect bounds = screen()->availableGeometry();
  if (!bounds.contains(QRect(m_indicatorPos, size()))) {
    bounds = screen()->geometry();
  }
  if (bounds.width() < width() || bounds.height() < height()) { return; }
  const QPoint target(
      qBound(bounds.left(), desired.x(), bounds.right() - width() + 1),
      qBound(bounds.top(), desired.y(), bounds.bottom() - height() + 1));
  const QRect selection = m_region.toAlignedRect();
  const int   gap       = height() == kCompactHeight ? 2 : kGap;
  const QRect avoid     = selection.adjusted(-gap, -gap, gap, gap);
  QPoint      next      = target;
  // A fullscreen Windows capture may have no outside position at all.
  // Only a bar already excluded from capture can move over that selection.
  bool outsideOnly = true;
#ifdef Q_OS_WIN
  outsideOnly = !m_indicatorExcluded;
#endif
  if (outsideOnly && avoid.intersects(QRect(target, size()))) {
    // Slide along the nearest edge instead of freezing the drag when the
    // pointer crosses the selection. Never drag an outside bar into it.
    std::optional<QPoint> nearest;
    for (const QPoint& candidate : {QPoint(target.x(), avoid.top() - height()),
                                    QPoint(target.x(), avoid.bottom() + 1),
                                    QPoint(avoid.left() - width(), target.y()),
                                    QPoint(avoid.right() + 1, target.y())}) {
      if (bounds.contains(QRect(candidate, size()))
          && (!nearest
              || (candidate - target).manhattanLength()
                     < (*nearest - target).manhattanLength())) {
        nearest = candidate;
      }
    }
    if (!nearest) { return; }
    next = *nearest;
  }
  if (next == m_indicatorPos) { return; }
  if (m_previewPopup && m_previewPopup->isVisible()) {
    m_previewPopup->hide();
    invalidateCache();
  }
  applyPosition(next);
  if (outsideOnly && !m_layerShellApplied
      && frameGeometry().intersects(selection)) {
    // Don't rely on a window manager honouring the requested coordinates.
    hide();
    m_dragOffset.reset();
    emit scrollControlsUnavailable();
  }
}

void RecordingIndicator::mousePressEvent(QMouseEvent* event) {
  if (event->button() != Qt::LeftButton) { return; }
  const QPoint pt = event->position().toPoint();
  if (stopButtonRect().contains(pt)) {
    emit stopRequested();
  } else if (previewButtonRect().contains(pt)) {
    toggleScrollPreview();
  } else if (m_countdownSeconds == 0 && secondaryButtonRect().contains(pt)) {
    if (m_scrollMode) {
      if (event->type() != QEvent::MouseButtonDblClick) { confirmReset(); }
    } else {
      emit pauseToggleRequested();
    }
  } else if (m_scrollMode) {
    setFocus(Qt::MouseFocusReason);
    m_dragOffset = pt;
  }
}

void RecordingIndicator::mouseMoveEvent(QMouseEvent* event) {
  if (!m_scrollMode) { return; }
  if (m_dragOffset && event->buttons().testFlag(Qt::LeftButton)) {
    const QPoint pointer = m_layerShellApplied
                               ? m_indicatorPos + event->position().toPoint()
                               : event->globalPosition().toPoint();
    moveScrollBar(pointer - *m_dragOffset);
    return;
  }
  const QPoint pt     = event->position().toPoint();
  const bool   button = stopButtonRect().contains(pt)
                        || secondaryButtonRect().contains(pt)
                        || previewButtonRect().contains(pt);
  setCursor(button ? Qt::PointingHandCursor : Qt::SizeAllCursor);
}

void RecordingIndicator::mouseReleaseEvent(QMouseEvent* event) {
  if (event->button() == Qt::LeftButton && m_dragOffset) {
    m_dragOffset.reset();
    placeScrollPreview();
  }
}

void RecordingIndicator::focusOutEvent(QFocusEvent* event) {
  if (m_resetConfirmation.isActive()) {
    m_resetConfirmation.stop();
    invalidateCache();
  }
  QWidget::focusOutEvent(event);
}

void RecordingIndicator::keyPressEvent(QKeyEvent* event) {
  if (event->key() == Qt::Key_Escape || event->key() == Qt::Key_Return
      || event->key() == Qt::Key_Enter) {
    emit stopRequested();
    event->accept();
    return;
  }
  if (m_scrollMode && event->key() == Qt::Key_R
      && event->modifiers() == Qt::NoModifier) {
    if (!event->isAutoRepeat()) { confirmReset(); }
    event->accept();
    return;
  }
  if (m_scrollMode && event->key() == Qt::Key_A) {
    emit autoScrollToggled();
    event->accept();
    return;
  }
  if (!m_scrollMode && event->key() == Qt::Key_Space) {
    emit pauseToggleRequested();
    event->accept();
    return;
  }
  QWidget::keyPressEvent(event);
}

void RecordingIndicator::changeEvent(QEvent* event) {
  if (event->type() == QEvent::PaletteChange
      || event->type() == QEvent::ApplicationPaletteChange) {
    invalidateCache();
  }
  QWidget::changeEvent(event);
}

}  // namespace pinpix
