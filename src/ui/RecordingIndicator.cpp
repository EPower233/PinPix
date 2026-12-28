#include "ui/RecordingIndicator.h"

#include "i18n/I18n.h"
#include "ui/Theme.h"
#include "util/Log.h"

#include <QApplication>
#include <QCursor>
#include <QFileInfo>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPalette>
#include <QScreen>
#include <QTimer>
#include <QVBoxLayout>

#include "platform/FloatingSurface.h"

namespace pinpix {

namespace {
constexpr int kHeight    = 40;
constexpr int kMinWidth  = 300;
constexpr int kPadding   = 10;
constexpr int kStopWidth = 60;
constexpr int kGap       = 6;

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
  hide();
}

RecordingIndicator::~RecordingIndicator() {
  if (m_previewPopup) { delete m_previewPopup; }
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
  m_scrollHeight = 0;
  m_scrollFrames = 0;
  m_dotOn        = true;
  m_region       = region;
  m_fps          = fps;
  m_outputPath   = outputPath;
  m_captured     = 0;
  m_dropped      = 0;
  m_elapsedMs    = 0;
  m_lastStatPaint.invalidate();

  adjustWidthForText();
  if (reposition(region)) {
    invalidateCache();
    show();
    raise();
    activateWindow();
    m_blink->start();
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
}

void RecordingIndicator::showForScroll(const QRectF&  region,
                                       const QString& hint) {
  m_scrollHint = hint;
  // Reuse the recording placement logic (outside region, layer-shell) with
  // scroll-specific labels
  showFor(region, 0, QString());
}

void RecordingIndicator::updateScrollStats(int heightPx, int frames) {
  m_scrollHeight = heightPx;
  m_scrollFrames = frames;
  adjustWidthForText();
  invalidateCache();
}

void RecordingIndicator::setScrollStatusText(const QString& hint) {
  m_scrollHint = hint;
  setToolTip(hint);
  const int oldW = width();
  adjustWidthForText();
  if (width() != oldW && isVisible()) { reposition(m_region); }
  invalidateCache();
}

void RecordingIndicator::updateScrollPreview(const QImage& thumbnail,
                                             int           matchState) {
  m_scrollMatchState = matchState;
  m_previewImage     = thumbnail;
  invalidateCache();
  if (!m_scrollMode || !isVisible() || thumbnail.isNull()) { return; }
  if (!m_previewPopup) {
    auto* popup = new QWidget(nullptr,
                              Qt::FramelessWindowHint | Qt::Window
                                  | Qt::WindowStaysOnTopHint | Qt::Tool
                                  | Qt::WindowTransparentForInput);
    popup->setWindowTitle(QStringLiteral("pinpix-scroll-preview"));
    popup->setAttribute(Qt::WA_ShowWithoutActivating, true);
    popup->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    auto* lay = new QVBoxLayout(popup);
    lay->setContentsMargins(6, 6, 6, 6);
    auto* lbl = new QLabel(popup);
    lbl->setObjectName(QStringLiteral("scrollPreviewLabel"));
    lbl->setAlignment(Qt::AlignCenter);
    lay->addWidget(lbl);
    m_previewPopup = popup;
    m_previewLayerShellApplied
        = FloatingSurface::apply(popup,
                                 {FloatingSurface::Role::AnchoredPanel,
                                  FloatingSurface::Keyboard::None,
                                  QStringLiteral("on-screen-display"),
                                  true});
  }
  if (auto* lbl = m_previewPopup->findChild<QLabel*>(
          QStringLiteral("scrollPreviewLabel"))) {
    lbl->setPixmap(QPixmap::fromImage(thumbnail));
    m_previewPopup->adjustSize();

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
                                             m_previewPopup->size(),
                                             available,
                                             8);
    if (!pos) {
      m_previewPopup->hide();
      return;
    }
    FloatingSurface::prepareScreen(m_previewPopup,
                                   targetScreen,
                                   m_previewLayerShellApplied);
    if (m_previewLayerShellApplied) {
      FloatingSurface::setMargins(
          m_previewPopup,
          QMargins(pos->x() - output.x(), pos->y() - output.y(), 0, 0),
          m_previewLayerShellApplied);
    }
    m_previewPopup->move(*pos);
    if (!m_previewPopup->isVisible()) { m_previewPopup->show(); }
    // Note: on Qt Wayland, setMask(QRegion()) clears the mask (intercepting
    // input across the whole window); an off-canvas 1x1 mask combined with
    // Qt::WindowTransparentForInput is required for true mouse/wheel
    // passthrough.
    FloatingSurface::setInputRegion(m_previewPopup,
                                    QRegion(QRect(-2, -2, 1, 1)),
                                    QRegion(m_previewPopup->rect()));
  }
}

void RecordingIndicator::setPaused(bool paused) {
  m_paused = paused;
  invalidateCache();
}

void RecordingIndicator::showCountdown(const QRectF& region,
                                       int           secondsRemaining) {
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
  if (m_previewPopup) { m_previewPopup->hide(); }
  hide();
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
  ensureLayerShell();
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

  const auto pos = computeIndicatorPosition(region.toAlignedRect(),
                                            size(),
                                            screenRects,
                                            kGap);
  if (!pos) { return false; }

  QScreen* targetScreen = QGuiApplication::screenAt(*pos);
  if (!targetScreen) {
    targetScreen = QGuiApplication::screenAt(region.center().toPoint());
  }
  if (!targetScreen) { targetScreen = QGuiApplication::primaryScreen(); }
  FloatingSurface::prepareScreen(this, targetScreen, m_layerShellApplied);
  applyPosition(*pos);

  // Invariant: indicator must lie strictly **outside** the capture region (zero
  // overlap) so no backend records it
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
    return i18n::tr("Tall %1px · %2 frames%3")
        .arg(m_scrollHeight)
        .arg(m_scrollFrames)
        .arg(m_scrollHint.isEmpty() ? QString()
                                    : QStringLiteral(" %1").arg(m_scrollHint));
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
  const int textW    = fontMetrics().horizontalAdvance(statusText());
  const int buttonsW = (m_countdownSeconds == 0 ? (50 + 6) : 0) + kStopWidth;
  const int needed   = kPadding + 18 + textW + 18 + buttonsW + kPadding;
  const int targetW  = qBound(kMinWidth, needed, maxW);
  if (width() != targetW || height() != kHeight) { resize(targetW, kHeight); }
}

QRect RecordingIndicator::stopButtonRect() const {
  return QRect(width() - kPadding - kStopWidth,
               (height() - 24) / 2,
               kStopWidth,
               24);
}

QRect RecordingIndicator::secondaryButtonRect() const {
  return QRect(stopButtonRect().left() - 6 - 50, (height() - 24) / 2, 50, 24);
}

void RecordingIndicator::rebuildCache() {
  const qreal dpr = devicePixelRatioF();
  m_cache         = QPixmap(size() * dpr);
  m_cache.setDevicePixelRatio(dpr);
  m_cache.fill(Qt::transparent);

  QPainter painter(&m_cache);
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
    dotColor = m_scrollMatchState == 0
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
  const QRect secRect   = secondaryButtonRect();
  const int   textAreaW = qMax(
      16,
      (m_countdownSeconds == 0 ? secRect.left() : stopButtonRect().left())
          - kPadding - 22);
  const QString info = painter.fontMetrics().elidedText(statusText(),
                                                        Qt::ElideRight,
                                                        textAreaW);
  painter.drawText(QRect(kPadding + 18, 0, textAreaW, height()),
                   Qt::AlignVCenter | Qt::AlignLeft,
                   info);

  // Secondary button (scroll: Reset; recording: Pause/Resume)
  if (m_countdownSeconds == 0) {
    painter.setPen(QPen(colors.border, 1));
    painter.setBrush(colors.button);
    painter.drawRoundedRect(QRectF(secRect).adjusted(0.5, 0.5, -0.5, -0.5),
                            ui::spec::buttonRadius,
                            ui::spec::buttonRadius);
    painter.setPen(colors.buttonText);
    const QString secLabel
        = m_scrollMode ? i18n::tr("Reset")
                       : (m_paused ? i18n::tr("Continue") : i18n::tr("Pause"));
    painter.drawText(secRect, Qt::AlignCenter, secLabel);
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

void RecordingIndicator::mousePressEvent(QMouseEvent* event) {
  if (event->button() != Qt::LeftButton) { return; }
  const QPoint pt = event->position().toPoint();
  if (stopButtonRect().contains(pt)) {
    emit stopRequested();
  } else if (m_countdownSeconds == 0 && secondaryButtonRect().contains(pt)) {
    if (m_scrollMode) {
      emit resetRequested();
    } else {
      emit pauseToggleRequested();
    }
  }
}

void RecordingIndicator::keyPressEvent(QKeyEvent* event) {
  if (event->key() == Qt::Key_Escape || event->key() == Qt::Key_Return
      || event->key() == Qt::Key_Enter) {
    emit stopRequested();
    event->accept();
    return;
  }
  if (m_scrollMode && event->key() == Qt::Key_R) {
    emit resetRequested();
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
