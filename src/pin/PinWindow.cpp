#include "pin/PinWindow.h"
#include "config/ShortcutMap.h"
#include "editor/AnnotationCanvas.h"
#include "i18n/I18n.h"
#include "pin/AnimatedPin.h"
#include "pin/LiveWindowFeed.h"
#include "pin/PinCard.h"
#include "pin/PinContent.h"
#include "pin/PinTools.h"

#include "ocr/PinText.h"
#include "util/Clipboard.h"
#include "util/Log.h"

#include <QCloseEvent>
#include <QCoreApplication>
#include <QDateTime>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QScopedValueRollback>
#include <QScreen>
#include <QTransform>
#include <QWheelEvent>
#include <QWindow>

#include "platform/FloatingSurface.h"

#include <atomic>
#include <cmath>

namespace pinpix {

namespace {
std::atomic<bool> g_pinAppExiting{false};
constexpr int     kBorder = 2;
const QColor      kMenuBg(26, 28, 33, 242);
const QColor      kMenuBorder(255, 255, 255, 34);
const QColor      kMenuText(232, 236, 242);
}  // namespace

PinWindow::PinWindow(const QImage& image,
                     const QPoint& globalTopLeft,
                     QWidget*      parent)
    : PinWindow(LayeredImage::flat(image), globalTopLeft, parent) {}

PinWindow::PinWindow(const LayeredImage& image,
                     const QPoint&       globalTopLeft,
                     QWidget*            parent)
    : QWidget(parent), m_content(image), m_image(image.render()) {
  setWindowFlags(Qt::FramelessWindowHint | Qt::Window
                 | Qt::WindowStaysOnTopHint);
  setAttribute(Qt::WA_TranslucentBackground, true);
  setAttribute(Qt::WA_NoSystemBackground, true);
  setFocusPolicy(Qt::StrongFocus);
  setMouseTracking(true);
  setCursor(Qt::OpenHandCursor);
  setWindowTitle(QStringLiteral("pinpix-pin"));

  m_createdAtMs = QDateTime::currentMSecsSinceEpoch();
  m_feedbackTimer.setSingleShot(true);
  connect(&m_feedbackTimer, &QTimer::timeout, this, [this] {
    updateInputMask();
    invalidateView();
  });
  resetTextLayer();

  // Select output by logical anchor; physical pixel center of large images may
  // land on another display.
  QScreen* screen = QGuiApplication::screenAt(globalTopLeft);
  if (!screen) { screen = QGuiApplication::primaryScreen(); }
  if (screen) { setScreen(screen); }
  m_hostScreen     = screen;
  m_hostScreenName = screen ? screen->name() : QString();
  m_surface        = screen ? screen->geometry() : QRect(0, 0, 1920, 1080);
  // ScreenShot2 native-resolution captures usually lack DPR metadata.
  // If clipboard preserves DPR, inherit source logical size without stacking
  // screen scale. For metadata-less images, track live surface DPR so
  // fractional Wayland scales (125%/150%) update once wp_fractional_scale_v1
  // reports the true ratio after show().
  m_autoPixelRatio
      = (m_content.scale <= 1.0 && m_image.devicePixelRatio() <= 1.0);
  m_pixelRatio = m_content.scale > 1.0              ? m_content.scale
                 : m_image.devicePixelRatio() > 1.0 ? m_image.devicePixelRatio()
                                                    : devicePixelRatioF();
  resize(m_surface.size());
  move(m_surface.topLeft());
  m_offset = globalTopLeft - m_surface.topLeft();
  placeInitially();

  if (qGuiApp) {
    connect(qGuiApp,
            &QGuiApplication::screenRemoved,
            this,
            [this](QScreen* removed) {
              if (m_closed || m_closingByUser || g_pinAppExiting.load()
                  || QCoreApplication::closingDown() || m_customSurfaceForTest
                  || m_migrating || !removed) {
                return;
              }
              const bool hostedHere
                  = (removed == m_hostScreen)
                    || (!m_hostScreenName.isEmpty()
                        && removed->name() == m_hostScreenName)
                    || (removed->geometry() == m_surface);
              if (!hostedHere) { return; }
              QScreen* fallback = nullptr;
              for (QScreen* s : QGuiApplication::screens()) {
                if (s && s != removed) {
                  fallback = s;
                  break;
                }
              }
              if (fallback) {
                migrateToScreen(fallback,
                                fallback->geometry().topLeft() + QPoint(40, 40),
                                /*forceShow=*/isVisible());
              }
            });
  }
}

void PinWindow::resetTextLayer() {
  // Word boxes and async tasks bind to the current image; destroying the old
  // layer cancels in-flight recognition.
  delete m_text;
  m_text        = new PinText(this);
  m_recognizing = false;
  m_selecting   = false;
  m_textMode    = false;
  m_textError.clear();
  refreshCursor();
  connect(m_text, &PinText::changed, this, [this] {
    if (m_recognizing && m_text->ready()) {
      m_recognizing = false;
      if (m_textMode) {
        showFeedback(
            i18n::tr("Drag to select text, press Ctrl+C to copy, T to exit"));
      }
    }
    if (m_textMode) { invalidateView(); }
  });
  connect(m_text, &PinText::failed, this, [this](const QString& error) {
    m_recognizing = false;
    m_textError   = error.simplified();
    if (m_textMode) {
      m_feedbackTimer.stop();
      updateInputMask();
      invalidateView();
    }
  });
}

QRect PinWindow::surfaceGeometry() const {
  if (m_surface.isValid()) { return m_surface; }
  QScreen* screen = QGuiApplication::primaryScreen();
  return screen ? screen->geometry() : QRect(0, 0, 1920, 1080);
}

QSize PinWindow::pinSize() const {
  const auto size = sourceRect().size();
  return QSize(qMax(1, qRound(size.width() * m_zoom / m_pixelRatio)),
               qMax(1, qRound(size.height() * m_zoom / m_pixelRatio)));
}

double PinWindow::fitZoom() const {
  if (m_image.isNull()) { return 1.0; }
  // Leave some desktop margin, especially for fullscreen and ultra-tall
  // scrolling captures.
  return qMin(1.0,
              0.8 * m_pixelRatio
                  * qMin(double(width()) / sourceRect().width(),
                         double(height()) / sourceRect().height()));
}

void PinWindow::placeInitially() {
  m_zoom = 1.0;
  if (pinSize().width() >= width() || pinSize().height() >= height()) {
    m_zoom = fitZoom();
  }
  const QSize size = pinSize();
  m_offset.setX(qBound(0, m_offset.x(), qMax(0, width() - size.width())));
  m_offset.setY(qBound(0, m_offset.y(), qMax(0, height() - size.height())));
  updateInputMask();
}

QRect PinWindow::pinRectLocal() const {
  return QRect(m_offset, pinSize());
}

QRect PinWindow::pinRect() const {
  return QRect(surfaceGeometry().topLeft() + m_offset, pinSize());
}

void PinWindow::setSurfaceForTest(const QRect& surface) {
  if (surface.isEmpty()) { return; }
  m_customSurfaceForTest = true;
  m_surface              = surface;
  setGeometry(surface);
  placeInitially();
}

void PinWindow::clampOffset() {
  const QSize size = pinSize();
  const QRect full(0, 0, width(), height());
  // Keep at least 24px inside the screen so dragging cannot fling the pin
  // off-screen
  const int keepX = qMin(24, qMin(size.width(), full.width()));
  const int keepY = qMin(24, qMin(size.height(), full.height()));
  m_offset.setX(
      qBound(-size.width() + keepX, m_offset.x(), full.width() - keepX));
  m_offset.setY(
      qBound(-size.height() + keepY, m_offset.y(), full.height() - keepY));
}

void PinWindow::clampOffsetForDrag() {
  const auto screens = QGuiApplication::screens();
  if (m_customSurfaceForTest || screens.size() <= 1) {
    clampOffset();
    return;
  }
  QRect virtualBounds;
  for (const QScreen* s : screens) {
    if (!s) { continue; }
    virtualBounds = virtualBounds.isNull()
                        ? s->geometry()
                        : virtualBounds.united(s->geometry());
  }
  if (virtualBounds.isEmpty()) {
    clampOffset();
    return;
  }
  const QRect localBounds = virtualBounds.translated(-m_surface.topLeft());
  const QSize size        = pinSize();
  const int   keepX       = qMin(24, qMin(size.width(), localBounds.width()));
  const int   keepY       = qMin(24, qMin(size.height(), localBounds.height()));
  m_offset.setX(qBound(localBounds.left() - size.width() + keepX,
                       m_offset.x(),
                       localBounds.right() - keepX));
  m_offset.setY(qBound(localBounds.top() - size.height() + keepY,
                       m_offset.y(),
                       localBounds.bottom() - keepY));
}

void PinWindow::setDisplayScaleOverride(double scale) {
  if (scale <= 0.0) { return; }
  m_displayScaleOverride = scale;
  if (!m_autoPixelRatio || qFuzzyCompare(m_pixelRatio, scale)) { return; }
  m_pixelRatio = scale;
  placeInitially();
  updateEditingGeometry();
  updateMediaGeometry();
  invalidateView();
}

void PinWindow::setOutputScaleResolver(OutputScaleResolver resolver) {
  m_outputScaleResolver = std::move(resolver);
  if (m_outputScaleResolver && m_hostScreen && m_autoPixelRatio
      && m_displayScaleOverride <= 0.0) {
    const double resolved = m_outputScaleResolver(m_hostScreen.data());
    if (resolved > 0.0) { setDisplayScaleOverride(resolved); }
  }
}

void PinWindow::attachWindowHandleFilter() {
  if (QWindow* handle = windowHandle()) {
    handle->removeEventFilter(this);
    handle->installEventFilter(this);
  }
}

QScreen* PinWindow::findFallbackScreen() const {
  QScreen* weakMatch = nullptr;
  for (QScreen* s : QGuiApplication::screens()) {
    if (!s) { continue; }
    const bool sameName
        = !m_hostScreenName.isEmpty() && s->name() == m_hostScreenName;
    if (s == m_hostScreen || sameName) { continue; }
    if (s->geometry() != m_surface) { return s; }
    if (!weakMatch) { weakMatch = s; }
  }
  return weakMatch;
}

void PinWindow::syncAutoPixelRatio() {
  if (!m_autoPixelRatio || m_displayScaleOverride > 0.0) { return; }
  const double dpr = devicePixelRatioF();
  if (dpr <= 0.0 || qFuzzyCompare(dpr, m_pixelRatio)) { return; }
  m_pixelRatio = dpr;
  if (pinSize().width() >= width() || pinSize().height() >= height()) {
    m_zoom = qMin(m_zoom, fitZoom());
  }
  clampOffset();
  updateEditingGeometry();
  updateMediaGeometry();
  updateInputMask();
  invalidateView();
}

void PinWindow::changeEvent(QEvent* event) {
  QWidget::changeEvent(event);
  if (event && event->type() == QEvent::DevicePixelRatioChange) {
    syncAutoPixelRatio();
  }
}

void PinWindow::migrateToScreen(QScreen*      targetScreen,
                                const QPoint& targetGlobalTopLeft,
                                bool          forceShow) {
  if (!targetScreen || m_closed) { return; }
  const QScopedValueRollback<bool> migrating(m_migrating, true);
  const QRect                      newSurface = targetScreen->geometry();
  const bool                       wasVisible = isVisible();
  m_hostScreen                                = targetScreen;
  m_hostScreenName                            = targetScreen->name();
  m_surface                                   = newSurface;

  double resolvedScale = 0.0;
  if (m_outputScaleResolver) {
    resolvedScale = m_outputScaleResolver(targetScreen);
  }
  if (resolvedScale > 0.0) {
    m_displayScaleOverride = resolvedScale;
    if (m_autoPixelRatio) { m_pixelRatio = resolvedScale; }
  } else {
    m_displayScaleOverride = 0.0;
  }

  if ((wasVisible || forceShow) && FloatingSurface::isLayerShellAvailable()) {
    // Recreating the layer-shell surface after hide() forces LayerShellQt to
    // bind a fresh zwlr_layer_surface_v1 to targetScreen's wl_output even when
    // Qt Wayland previously reported the old QScreen at (0,0).
    hide();
    m_layerShellApplied = false;
    setScreen(targetScreen);
    if (QWindow* handle = windowHandle()) { handle->setScreen(targetScreen); }
    setGeometry(m_surface);
    ensureLayerShell();
    syncAutoPixelRatio();
    if (m_autoPixelRatio
        && (pinSize().width() >= width() || pinSize().height() >= height())) {
      m_zoom = qMin(m_zoom, fitZoom());
    }
    m_offset = targetGlobalTopLeft - m_surface.topLeft();
    clampOffset();
    updateInputMask();
    show();
    attachWindowHandleFilter();
    if (m_topmost) {
      raise();
    } else {
      FloatingSurface::setTopmost(this, false, m_layerShellApplied);
    }
  } else {
    setScreen(targetScreen);
    if (QWindow* handle = windowHandle()) { handle->setScreen(targetScreen); }
    m_layerShellApplied = false;
    if (geometry() != m_surface) { setGeometry(m_surface); }
    syncAutoPixelRatio();
    m_offset = targetGlobalTopLeft - m_surface.topLeft();
    clampOffset();
    updateInputMask();
    if (forceShow && !isVisible()) { show(); }
    attachWindowHandleFilter();
  }
  updateMediaGeometry();
  updateEditingGeometry();
  invalidateView();
  SS_INFO() << "[pin] migrated pin to output" << targetScreen->name()
            << m_surface << "scale=" << m_pixelRatio << "rect=" << pinRect();
}

void PinWindow::finishCrossMonitorDrag(const QPoint& localPointerPos) {
  if (!m_customSurfaceForTest && QGuiApplication::screens().size() > 1) {
    const QPoint globalTopLeft = m_surface.topLeft() + m_offset;
    const QRect  globalPin(globalTopLeft, pinSize());
    QScreen*     target = QGuiApplication::screenAt(globalPin.center());
    if (!target) {
      target = QGuiApplication::screenAt(m_surface.topLeft() + localPointerPos);
    }
    // Compare against the tracked host output geometry/name rather than
    // QWidget::screen(), which Qt Wayland can revert to the (0,0) output after
    // layer-shell configure.
    const bool differentOutput
        = target
          && (target->geometry() != m_surface
              || (!m_hostScreenName.isEmpty()
                  && target->name() != m_hostScreenName));
    if (differentOutput) {
      migrateToScreen(target, globalTopLeft);
      return;
    }
  }
  clampOffset();
  updateInputMask();
  invalidateView();
}

void PinWindow::resizeEvent(QResizeEvent* event) {
  QWidget::resizeEvent(event);
  clampOffset();
  updateEditingGeometry();
  updateInputMask();
}

void PinWindow::ensureLayerShell() {
  if (m_layerShellApplied) { return; }
  m_layerShellApplied
      = FloatingSurface::apply(this,
                               {FloatingSurface::Role::FullscreenPin,
                                FloatingSurface::Keyboard::OnDemand,
                                QStringLiteral("on-screen-display"),
                                true});
  if (m_layerShellApplied) {
    SS_INFO() << "[pin] layer-shell role applied (LayerOverlay, anchored to "
                 "all edges)";
  } else {
    SS_INFO() << "[pin] Using standard always-on-top floating window "
                 "(non-layer-shell environment)";
  }
}

void PinWindow::showPin() {
  if (m_image.isNull()) {
    SS_WARN() << "[pin] Empty image, ignoring";
    return;
  }
  const QRect surface = surfaceGeometry();
  if (geometry() != surface) { setGeometry(surface); }
  // WARNING: Shell must be set before show() (ISSUE-007)
  ensureLayerShell();
  updateInputMask();
  show();
  attachWindowHandleFilter();
  if (m_topmost) {
    raise();
  } else {
    FloatingSurface::setTopmost(this, false, m_layerShellApplied);
  }
  if (m_preferences.autoOcr && !specialContent() && m_text && !m_text->ready()
      && !m_recognizing) {
    m_textError.clear();
    m_recognizing = true;
    m_text->recognize(m_image);
  }
  invalidateView();
  SS_INFO() << "[pin] Pinned image" << m_image.size() << "at"
            << pinRect().topLeft() << "layerShell=" << m_layerShellApplied;
}

void PinWindow::setTopmost(bool topmost) {
  if (m_topmost == topmost) { return; }
  m_topmost = topmost;
  FloatingSurface::setTopmost(this, m_topmost, m_layerShellApplied);
  updateInputMask();
  showFeedback(m_topmost ? i18n::tr("Always on Top enabled")
                         : i18n::tr("Always on Top disabled"));
}

void PinWindow::setApplicationExiting(bool exiting) {
  g_pinAppExiting.store(exiting);
}

void PinWindow::closePin() {
  if (m_closed) { return; }
  m_closingByUser = true;
  m_closed        = true;
  finishEditing(false);
  hide();
  releaseKeyboard();
  emit closed();
}

void PinWindow::closeEvent(QCloseEvent* event) {
  // LayerShellQt translates zwlr_layer_surface_v1.closed into window()->close()
  // (a non-spontaneous QCloseEvent), so we distinguish compositor output loss
  // from user/application shutdown via m_closingByUser, g_pinAppExiting, and
  // closingDown().
  if (!m_closingByUser && !m_closed && !g_pinAppExiting.load()
      && !QCoreApplication::closingDown() && !m_customSurfaceForTest
      && m_layerShellApplied) {
    // Wayland compositors (e.g. Sway) send zwlr_layer_surface_v1.closed when
    // the hosted output is disabled, often before wl_registry.global_remove.
    // Migrate the pin to a surviving output instead of closing it.
    if (QScreen* fallback = findFallbackScreen()) {
      event->ignore();
      const QPointer<PinWindow> self(this);
      const QPointer<QScreen>   target(fallback);
      QTimer::singleShot(0, this, [self, target]() {
        if (!self || self->m_closed || self->m_closingByUser
            || g_pinAppExiting.load() || QCoreApplication::closingDown()) {
          return;
        }
        QScreen* dest = target.data();
        if (!dest || !QGuiApplication::screens().contains(dest)) {
          dest = self->findFallbackScreen();
        }
        if (dest) {
          self->migrateToScreen(dest,
                                dest->geometry().topLeft() + QPoint(40, 40),
                                /*forceShow=*/true);
        } else {
          self->closePin();
        }
      });
      return;
    }
  }
  event->accept();
  closePin();
}

QString PinWindow::activeFeedbackMessage() const {
  QString message;
  if (m_feedbackTimer.isActive()) {
    message = m_feedback;
  } else if (m_textMode && !m_menuOpen && m_recognizing) {
    message = i18n::tr("Recognizing text…  T to exit");
  } else if (m_textMode && !m_menuOpen && !m_textError.isEmpty()) {
    message = i18n::tr("Recognition failed, T to exit · %1").arg(m_textError);
  }
  if (message.isEmpty() && !m_menuOpen) { message = mediaMessage(); }
  return message;
}

QRect PinWindow::feedbackBadgeRect(QString* elidedMessage) const {
  QString message = activeFeedbackMessage();
  if (message.isEmpty()) {
    if (elidedMessage) { elidedMessage->clear(); }
    return {};
  }
  const QRect visible = pinRectLocal().intersected(rect());
  if (visible.isEmpty()) {
    if (elidedMessage) { elidedMessage->clear(); }
    return {};
  }
  message = fontMetrics().elidedText(message,
                                     Qt::ElideRight,
                                     qMax(1, width() - 40));
  QRect badge(0,
              0,
              fontMetrics().horizontalAdvance(message) + 24,
              fontMetrics().height() + 12);
  badge.moveCenter(visible.center());
  if (visible.top() >= badge.height() + 10) {
    badge.moveBottom(visible.top() - 10);
  } else if (visible.bottom() + badge.height() + 10 < height()) {
    badge.moveTop(visible.bottom() + 10);
  } else {
    badge.moveTop(qMax(0, visible.bottom() - badge.height() - 8));
  }
  badge.moveLeft(qBound(0, badge.left(), qMax(0, width() - badge.width())));
  if (elidedMessage) { *elidedMessage = message; }
  return badge;
}

void PinWindow::updateInputMask() {
  QRegion region(
      (m_through ? recoveryRect() : pinRectLocal()).intersected(rect()));
  QRegion visual(pinRectLocal().intersected(rect()));
  if (m_through) { visual += recoveryRect().intersected(rect()); }
  if (m_tools && !m_tools->isHidden()) {
    const QRect toolsRect = m_tools->geometry().intersected(rect());
    region += toolsRect;
    visual += toolsRect;
  }
  const QRect textBar = textActionBarRect();
  if (!textBar.isEmpty()) {
    const QRect clipped = textBar.intersected(rect());
    region              = region.united(clipped);
    visual              = visual.united(clipped);
  }
  // Include the non-interactive feedback/media badge in visualRegion ONLY so
  // uncomposited X11 (XShape SK_BOUNDING) renders toast messages visibly while
  // pointer clicks still pass through the badge via SK_INPUT.
  const QRect badge = feedbackBadgeRect();
  if (!badge.isEmpty()) { visual = visual.united(badge.intersected(rect())); }
  if (m_menuOpen) {
    const QRect clipped = menuRectLocal().intersected(rect());
    region              = region.united(clipped);
    visual              = visual.united(clipped);
  }
  if (region.isEmpty()) { region = QRegion(QRect(-2, -2, 1, 1)); }
  if (visual.isEmpty()) { visual = region; }
  FloatingSurface::setInputRegion(this, region, visual);
}

void PinWindow::setZoomAnchored(double zoom, const QPoint& anchorLocal) {
  if (m_locked) {
    showFeedback(i18n::tr("Locked, press L to unlock"));
    return;
  }
  const double next = qBound(qMin(kMinZoom, fitZoom()), zoom, kMaxZoom);
  showFeedback(
      i18n::tr("Zoom %1%").arg(next * 100, 0, 'f', next < 0.1 ? 1 : 0));
  if (qFuzzyCompare(next, m_zoom)) { return; }
  // Keep the pixel under the cursor stationary: imagePt = (anchor - offset) /
  // zoom
  const QPointF imagePt((anchorLocal.x() - m_offset.x()) / m_zoom,
                        (anchorLocal.y() - m_offset.y()) / m_zoom);
  m_zoom   = next;
  m_offset = QPoint(qRound(anchorLocal.x() - imagePt.x() * m_zoom),
                    qRound(anchorLocal.y() - imagePt.y() * m_zoom));
  clampOffset();
  updateInputMask();
  invalidateView();
}

void PinWindow::changeOpacity(double steps) {
  m_opacity = qBound(kMinOpacity, m_opacity + steps * 0.1, 1.0);
  showFeedback(i18n::tr("Opacity %1%").arg(qRound(m_opacity * 100)));
}

void PinWindow::transformImage(MenuItem item) {
  if (m_locked) {
    showFeedback(i18n::tr("Locked, press L to unlock"));
    return;
  }
  QTransform operation;
  QString    message;
  switch (item) {
    case MenuItem::RotateLeft:
      operation.rotate(-90);
      message = i18n::tr("Rotate 90° Left");
      break;
    case MenuItem::RotateRight:
      operation.rotate(90);
      message = i18n::tr("Rotate 90° Right");
      break;
    case MenuItem::FlipHorizontal:
      operation = QTransform::fromScale(-1, 1);
      message   = i18n::tr("Flip Horizontal");
      break;
    case MenuItem::FlipVertical:
      operation = QTransform::fromScale(1, -1);
      message   = i18n::tr("Flip Vertically");
      break;
    case MenuItem::ResetOrientation:
      message = i18n::tr("Rotation and flip reset");
      break;
    default:
      return;
  }
  auto changed = m_content;
  if (item == MenuItem::ResetOrientation) {
    changed.orientation.reset();
  } else if (!changed.reorient(operation)) {
    return;
  }
  const auto next = item == MenuItem::ResetOrientation
                        ? changed.render()
                        : m_image.transformed(operation);
  if (next.isNull()) {
    showFeedback(i18n::tr("Image transformation failed"));
    return;
  }
  const QPoint center = pinRectLocal().center();
  m_content           = std::move(changed);
  m_thumbnail = m_savedThumb = {};
  m_showAnnotations          = true;
  m_unmarked                 = {};
  m_image                    = next;
  rebuildFilteredCache();
  m_offset += center - pinRectLocal().center();
  clampOffset();
  if (m_textMode) { message += i18n::tr(", press T to re-select text"); }
  resetTextLayer();
  updateInputMask();
  showFeedback(message);
}

void PinWindow::showFeedback(const QString& text) {
  m_feedback = text;
  m_feedbackTimer.start(1100);
  updateInputMask();
  invalidateView();
}

void PinWindow::refreshCursor() {
  if (m_menuOpen || m_through) {
    setCursor(Qt::ArrowCursor);
  } else if (m_textMode) {
    setCursor(Qt::IBeamCursor);
  } else {
    setCursor(m_locked ? Qt::ArrowCursor : Qt::OpenHandCursor);
  }
}

void PinWindow::toggleTextMode() {
  if (!m_textMode && !m_thumbnail.isEmpty()) { setThumbnail({}); }
  if (!m_textMode && !m_showAnnotations) {
    m_showAnnotations = true;
    m_unmarked        = {};
  }
  m_textMode  = !m_textMode;
  m_selecting = false;
  refreshCursor();
  if (!m_textMode) {
    m_text->clearSelection();
    updateInputMask();
    showFeedback(m_locked
                     ? i18n::tr("Exited text selection; pin is locked")
                     : i18n::tr("Exited text selection; pin is draggable"));
    return;
  }
  if (m_text->ready()) {
    showFeedback(
        i18n::tr("Drag to select text, press Ctrl+C to copy, T to exit"));
  } else if (!m_recognizing) {
    // Retain recognition task and results when hiding text-selection layer;
    // retry on re-entry only if last attempt failed.
    m_textError.clear();
    m_recognizing = true;
    m_text->recognize(m_image);
  }
  updateInputMask();
  invalidateView();
}

QPointF PinWindow::imagePoint(const QPointF& pos) const {
  // Exact same integer destination rect as drawImage, including DPR, zoom, and
  // rounding.
  const QRect   target   = pinRectLocal();
  const QPointF relative = pos - target.topLeft();
  return QPointF(relative.x() * m_image.width() / target.width(),
                 relative.y() * m_image.height() / target.height());
}

QRect PinWindow::textActionBarRect() const {
  if (!m_textMode || m_selecting || m_menuOpen || m_through || !m_text
      || !m_text->ready() || m_text->selectedText().isEmpty()) {
    return {};
  }
  const QRect visible = pinRectLocal().intersected(rect());
  if (visible.isEmpty()) { return {}; }
  const int w = qMin(width(), 210);
  const int h = 32;
  const int x
      = qBound(4, visible.center().x() - w / 2, qMax(4, width() - w - 4));
  const int y
      = visible.bottom() + h + 8 <= height()
            ? visible.bottom() + 6
            : (visible.top() >= h + 8 ? visible.top() - h - 6
                                      : qMax(4, visible.bottom() - h - 6));
  return QRect(x, y, w, h);
}

int PinWindow::textActionAt(const QPoint& localPos) const {
  const QRect bar = textActionBarRect();
  if (bar.isEmpty() || !bar.contains(localPos)) { return -1; }
  const int seg = qMax(1, bar.width() / 3);
  return qBound(0, (localPos.x() - bar.left()) / seg, 2);
}

void PinWindow::triggerTextAction(int actionIndex) {
  if (!m_text || !m_text->ready()) { return; }
  const QString sel = m_text->selectedText();
  if (sel.isEmpty()) { return; }
  if (actionIndex == 0) {
    copySelectedText();
  } else if (actionIndex == 1) {
    emit ocrRequested(m_image);
  } else if (actionIndex == 2) {
    emit translateRequested(sel);
  }
}

void PinWindow::copySelectedText() {
  if (!m_text->ready()) { return; }
  const QString text = m_text->selectedText();
  if (text.isEmpty()) {
    showFeedback(i18n::tr("Please drag to select text first"));
    return;
  }
  QString error;
  if (Clipboard::copyText(text, &error)) {
    showFeedback(i18n::tr("Copied selected text"));
  } else {
    showFeedback(i18n::tr("Copy failed: %1").arg(error));
  }
}

void PinWindow::paintEvent(QPaintEvent*) {
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, false);
  painter.setCompositionMode(QPainter::CompositionMode_Source);
  painter.fillRect(rect(), Qt::transparent);
  painter.setCompositionMode(QPainter::CompositionMode_SourceOver);

  const QRect pin = pinRectLocal();
  if (!pin.isEmpty() && !isEditing() && (!m_card || m_card->isHidden())) {
    painter.setOpacity(m_through ? qMin(m_opacity, 0.5) : m_opacity);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, m_zoom < 1.0);
    painter.drawImage(pin, displayImage(), sourceRect());
    painter.setOpacity(1.0);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, false);
    if (m_textMode && m_text->ready()) {
      painter.save();
      painter.setClipRect(pin);
      m_text->paint(painter, pin);
      painter.restore();
    }
  }
  if (m_border || m_locked || m_textMode || m_selected || isEditing()) {
    // Stroke: dark outer ring + light inner ring (visible against both light
    // and dark backgrounds)
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(QColor(0, 0, 0, 160), kBorder + 2));
    painter.drawRect(
        pin.adjusted(-kBorder - 1, -kBorder - 1, kBorder, kBorder));
    const QColor frame = m_selected ? QColor(0x3d, 0xae, 0xff)
                                    : (m_locked ? QColor(255, 184, 76)
                                                : QColor(255, 255, 255, 150));
    painter.setPen(QPen(m_textMode ? QColor(61, 174, 255) : frame, kBorder));
    painter.drawRect(pin.adjusted(-kBorder / 2,
                                  -kBorder / 2,
                                  kBorder / 2 - 1,
                                  kBorder / 2 - 1));
  }

  const QRect textBar = textActionBarRect();
  if (!textBar.isEmpty()) {
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(QPen(kMenuBorder, 1.0));
    painter.setBrush(kMenuBg);
    painter.drawRoundedRect(textBar, 8, 8);
    const QStringList labels{i18n::tr("Copy"),
                             QStringLiteral("OCR"),
                             i18n::tr("Translate")};
    const int         seg = textBar.width() / 3;
    painter.setPen(kMenuText);
    for (int i = 0; i < 3; ++i) {
      const QRect cell(textBar.left() + i * seg,
                       textBar.top(),
                       seg,
                       textBar.height());
      painter.drawText(cell, Qt::AlignCenter, labels.at(i));
      if (i > 0) {
        painter.setPen(QColor(255, 255, 255, 36));
        painter.drawLine(cell.left(),
                         textBar.top() + 6,
                         cell.left(),
                         textBar.bottom() - 6);
        painter.setPen(kMenuText);
      }
    }
    painter.restore();
  }

  if (m_through) {
    painter.setPen(Qt::NoPen);
    painter.setBrush(kMenuBg);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.drawRoundedRect(recoveryRect(), 7, 7);
    painter.setPen(kMenuText);
    painter.drawText(recoveryRect(),
                     Qt::AlignCenter,
                     i18n::tr("⠿  Exit Click-through"));
  }
  if (m_cropping && m_cropStart != m_cropEnd) {
    const auto area
        = QRect(m_cropStart, m_cropEnd).normalized().intersected(pin);
    painter.setClipRegion(QRegion(pin) - area);
    painter.fillRect(pin, QColor(0, 0, 0, 122));
    painter.setClipping(false);
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(QColor(60, 185, 255), 2));
    painter.drawRect(area);
  }
  QString     message;
  const QRect badge = feedbackBadgeRect(&message);
  if (!badge.isEmpty()) {
    // Excluded from input region (only added to visualRegion) so hints shown
    // beside small pins remain visible on uncomposited X11 without blocking
    // desktop clicks.
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(Qt::NoPen);
    painter.setBrush(kMenuBg);
    painter.drawRoundedRect(badge, 7, 7);
    painter.setPen(kMenuText);
    painter.drawText(badge, Qt::AlignCenter, message);
  }
  if (m_menuOpen) { paintMenu(painter); }
}

void PinWindow::mousePressEvent(QMouseEvent* event) {
  setFocus(Qt::MouseFocusReason);
  const QPoint pos = event->position().toPoint();

  if (isEditing()) { return; }
  if (m_through) {
    if (event->button() == Qt::LeftButton && recoveryRect().contains(pos)) {
      m_recoveryPressed = true;
      m_dragOrigin      = m_offset;
      m_dragStartPos    = pos;
    }
    return;
  }
  if (event->button() == Qt::MiddleButton && !m_menuOpen) {
    const QString action = m_preferences.middleClickAction;
    if (action == QLatin1String("none")) { return; }
    if (action == QLatin1String("close")) {
      if (m_locked) {
        showFeedback(i18n::tr("Locked, press L to unlock"));
      } else {
        closePin();
      }
      return;
    }
    if (action == QLatin1String("copy")) {
      activate(MenuItem::Copy);
      return;
    }
    if (action == QLatin1String("lock")) {
      activate(MenuItem::ToggleLock);
      return;
    }
    if (action == QLatin1String("through")) {
      activate(MenuItem::Through);
      return;
    }
    if (!m_locked) {
      m_opacity = 1.0;
      setZoomAnchored(1.0, pos);
    } else {
      showFeedback(i18n::tr("Locked, press L to unlock"));
    }
    return;
  }
  if (event->button() == Qt::RightButton) {
    if (m_menuOpen) {
      setMenuOpen(false);
      return;
    }
    m_cropping  = true;
    m_cropStart = m_cropEnd = pos;
    m_menuAnchor            = pos;
    return;
  }
  if (event->button() != Qt::LeftButton) { return; }

  if (m_menuOpen) {
    const MenuItem item = menuItemAt(pos);
    if (item != MenuItem::None) {
      m_pressedItem = item;
      invalidateView();
      return;
    }
    setMenuOpen(false);
    return;
  }
  if (m_textMode && !event->modifiers().testFlag(Qt::AltModifier)) {
    const int actionIdx = textActionAt(pos);
    if (actionIdx >= 0) {
      triggerTextAction(actionIdx);
      return;
    }
    if (m_text->ready()) {
      m_selecting = true;
      m_text->begin(imagePoint(event->position()));
      updateInputMask();
    }
    return;
  }
  if (event->modifiers() == Qt::ControlModifier
      && pinRectLocal().contains(pos)) {
    setSelected(!m_selected);
    showFeedback(m_selected ? i18n::tr("Selected (Ctrl+click for multi-select)")
                            : i18n::tr("Deselected"));
    return;
  }
  if (m_locked) {
    showFeedback(i18n::tr("Locked, press L to unlock"));
    return;
  }

  m_dragging     = true;
  m_panning      = !m_thumbnail.isEmpty()
                   && event->modifiers().testFlag(Qt::ShiftModifier);
  m_panStart     = m_thumbnail;
  m_dragOrigin   = m_offset;
  m_dragStartPos = pos;
  setCursor(Qt::ClosedHandCursor);
}

void PinWindow::mouseDoubleClickEvent(QMouseEvent* event) {
  if (event->button() == Qt::LeftButton && !m_menuOpen && !m_textMode
      && pinRectLocal().contains(event->position().toPoint())) {
    if (m_through || isEditing()) { return; }
    if (m_locked) {
      showFeedback(i18n::tr("Locked, press L to unlock"));
    } else if (event->modifiers().testFlag(Qt::ShiftModifier)) {
      cancelPointerAction();
      toggleThumbnail();
    } else {
      const QString action = m_preferences.leftDblClickAction;
      if (action == QLatin1String("none")) { return; }
      if (action == QLatin1String("thumbnail")) {
        cancelPointerAction();
        toggleThumbnail();
      } else if (action == QLatin1String("copy")) {
        activate(MenuItem::Copy);
      } else if (action == QLatin1String("edit")) {
        activate(MenuItem::Edit);
      } else {
        closePin();
      }
    }
    return;
  }
  QWidget::mouseDoubleClickEvent(event);
}

void PinWindow::mouseMoveEvent(QMouseEvent* event) {
  if (m_selecting) {
    m_text->extend(imagePoint(event->position()));
    return;
  }
  const QPoint pos = event->position().toPoint();
  if (m_cropping) {
    if (!m_locked) {
      m_cropEnd = pos;
      invalidateView();
    }
    return;
  }
  if (m_panning) {
    moveThumbnail(pos);
    return;
  }
  if (m_recoveryPressed && !m_locked
      && (pos - m_dragStartPos).manhattanLength() >= 5) {
    m_dragging = true;
  }
  if (m_dragging) {
    // On non-layer-shell desktops (X11), moving the window across outputs does
    // not break the pointer grab, so migrate live. On Wayland layer-shell, keep
    // tracking unclamped across the seam until mouse release so the implicit
    // pointer grab is preserved and release lands accurately on the target
    // output.
    if (!m_customSurfaceForTest && !m_layerShellApplied
        && QGuiApplication::screens().size() > 1) {
      const QPoint globalPt = m_surface.topLeft() + pos;
      if (QScreen* targetScreen = QGuiApplication::screenAt(globalPt);
          targetScreen
          && (targetScreen->geometry() != m_surface
              || (!m_hostScreenName.isEmpty()
                  && targetScreen->name() != m_hostScreenName))) {
        const QPoint grabInPin = m_dragStartPos - m_dragOrigin;
        m_hostScreen           = targetScreen;
        m_hostScreenName       = targetScreen->name();
        m_surface              = targetScreen->geometry();
        FloatingSurface::prepareScreen(this, targetScreen, m_layerShellApplied);
        if (geometry() != m_surface) { setGeometry(m_surface); }
        const QPoint localInNew = globalPt - m_surface.topLeft();
        m_dragStartPos          = localInNew;
        m_dragOrigin            = localInNew - grabInPin;
        m_offset                = m_dragOrigin;
        clampOffsetForDrag();
        updateInputMask();
        invalidateView();
        return;
      }
    }
    m_offset = m_dragOrigin + (pos - m_dragStartPos);
    clampOffsetForDrag();
    updateInputMask();
    invalidateView();
    return;
  }
  if (m_menuOpen) {
    const MenuItem item = menuItemAt(pos);
    if (item != m_hoverItem) {
      m_hoverItem = item;
      invalidateView();
    }
  }
}

void PinWindow::mouseReleaseEvent(QMouseEvent* event) {
  const auto pos = event->position().toPoint();
  if (event->button() == Qt::RightButton && m_cropping) {
    m_cropping = false;
    if ((pos - m_cropStart).manhattanLength() < 6) {
      setMenuOpen(true);
    } else {
      applyCrop(pos);
    }
    return;
  }
  if (event->button() == Qt::LeftButton && m_recoveryPressed) {
    const bool click = !m_dragging && recoveryRect().contains(pos);
    cancelPointerAction();
    if (click) { setClickThrough(false); }
    return;
  }
  if (event->button() != Qt::LeftButton) { return; }
  if (m_selecting) {
    m_selecting = false;
    m_text->extend(imagePoint(event->position()));
    updateInputMask();
    invalidateView();
    return;
  }
  if (m_pressedItem != MenuItem::None) {
    const MenuItem pressed = m_pressedItem;
    m_pressedItem          = MenuItem::None;
    if (menuItemAt(event->position().toPoint()) == pressed) {
      activate(pressed);
    } else {
      invalidateView();
    }
    return;
  }
  if (m_dragging) {
    if (m_panning) {
      moveThumbnail(pos);
    } else {
      m_offset = m_dragOrigin + (pos - m_dragStartPos);
      finishCrossMonitorDrag(pos);
    }
    cancelPointerAction();
    refreshCursor();
  }
}

void PinWindow::wheelEvent(QWheelEvent* event) {
  const double steps = event->angleDelta().y()
                           ? event->angleDelta().y() / 120.0
                           : event->pixelDelta().y() / 100.0;
  if (steps == 0.0 || m_menuOpen || m_dragging || m_selecting || m_cropping
      || isEditing() || m_through) {
    return;
  }
  scrollView(event->position().toPoint(), steps, event->modifiers());
  event->accept();
}

void PinWindow::scrollView(const QPoint&         pos,
                           double                steps,
                           Qt::KeyboardModifiers modifiers) {
  if (m_menuOpen || isEditing() || m_through || m_dragging
      || !std::isfinite(steps)) {
    return;
  }
  const bool    fine   = modifiers.testFlag(Qt::AltModifier);
  const QString action = modifiers.testFlag(Qt::ControlModifier)
                             ? m_preferences.ctrlWheelAction
                             : m_preferences.wheelAction;
  if (action == QLatin1String("none")) { return; }
  if (action == QLatin1String("opacity")) {
    changeOpacity(steps * (fine ? .1 : 1.));
  } else {
    const auto anchor = m_preferences.zoomAnchor == 1 ? pinRectLocal().topLeft()
                        : m_preferences.zoomAnchor == 2
                            ? pinRectLocal().center()
                            : pos;
    setZoomAnchored(m_zoom * std::pow(fine ? 1.01 : zoomStep(), steps), anchor);
  }
}

void PinWindow::keyPressEvent(QKeyEvent* event) {
  if (isEditing()) {
    editingKey(event);
    return;
  }
  if (m_through) {
    if ((event->key() == Qt::Key_P || event->key() == Qt::Key_Escape)
        && !event->isAutoRepeat() && !event->modifiers()) {
      setClickThrough(false);
    }
    return;
  }
  if (event->key() == Qt::Key_Escape && m_menuOpen) {
    setMenuOpen(m_menuPage != MenuItem::None);
    return;
  }
  if (event->key() == Qt::Key_Escape && (m_cropping || m_dragging)) {
    if (m_panning) {
      m_thumbnail = m_savedThumb = m_panStart;
    } else if (m_dragging) {
      m_offset = m_dragOrigin;
    }
    cancelPointerAction();
    refreshCursor();
    updateInputMask();
    invalidateView();
    return;
  }
  if (event->key() == Qt::Key_Escape && !m_textMode && m_locked) {
    showFeedback(i18n::tr("Locked, press L to unlock"));
    return;
  }
  if (specialContent() && mediaKey(event)) { return; }
  MenuItem      item      = MenuItem::None;
  const auto    modifiers = event->modifiers() & ~Qt::KeypadModifier;
  const QString mapped
      = ShortcutMap::matchAction(ShortcutMap::Context::Pin, event);
  if (mapped == QLatin1String("copy")) {
    item = MenuItem::Copy;
  } else if (mapped == QLatin1String("save")) {
    item = MenuItem::Save;
  } else if (mapped == QLatin1String("actual-size")) {
    item = MenuItem::ActualSize;
  } else if (mapped == QLatin1String("full-editor")) {
    item = MenuItem::FullEditor;
  } else if (mapped == QLatin1String("duplicate")) {
    item = MenuItem::Duplicate;
  } else if (mapped == QLatin1String("topmost")) {
    item = MenuItem::ToggleTopmost;
  } else if (mapped == QLatin1String("rotate-left")) {
    item = MenuItem::RotateLeft;
  } else if (mapped == QLatin1String("edit")) {
    item = MenuItem::Edit;
  } else if (mapped == QLatin1String("qr")) {
    item = MenuItem::Qr;
  } else if (mapped == QLatin1String("ocr")) {
    item = MenuItem::Ocr;
  } else if (mapped == QLatin1String("text-mode")) {
    item = MenuItem::ToggleText;
  } else if (mapped == QLatin1String("thumbnail")) {
    item = MenuItem::Thumbnail;
  } else if (mapped == QLatin1String("through")) {
    item = MenuItem::Through;
  } else if (mapped == QLatin1String("lock")) {
    item = MenuItem::ToggleLock;
  } else if (mapped == QLatin1String("rotate-right")) {
    item = MenuItem::RotateRight;
  } else if (mapped == QLatin1String("flip-h")) {
    item = MenuItem::FlipHorizontal;
  } else if (mapped == QLatin1String("flip-v")) {
    item = MenuItem::FlipVertical;
  } else if (mapped == QLatin1String("reset-orient")) {
    item = MenuItem::ResetOrientation;
  } else if (mapped == QLatin1String("fit")) {
    item = MenuItem::Fit;
  } else if (modifiers == Qt::NoModifier && event->key() == Qt::Key_Escape) {
    item = m_textMode ? MenuItem::ToggleText : MenuItem::Close;
  } else if (modifiers == Qt::NoModifier && event->key() == Qt::Key_1) {
    item = MenuItem::ActualSize;
  }
  if (item == MenuItem::None) {
    QWidget::keyPressEvent(event);
  } else if (!event->isAutoRepeat()) {
    activate(item);
  }
}

QString PinWindow::diagnostics() const {
  const QRect pin = pinRect();
  return i18n::tr("Pin %1x%2 zoom=%3 rect=%4,%5 %6x%7 layerShell=%8 menu=%9")
      .arg(m_image.width())
      .arg(m_image.height())
      .arg(m_zoom, 0, 'f', 3)
      .arg(pin.x())
      .arg(pin.y())
      .arg(pin.width())
      .arg(pin.height())
      .arg(m_layerShellApplied ? 1 : 0)
      .arg(m_menuOpen ? 1 : 0);
}

}  // namespace pinpix
