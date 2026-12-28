#include "overlay/Overlay.h"
#include "config/ShortcutMap.h"
#include "i18n/I18n.h"
#include "overlay/OverlayStyle.h"

#include "config/Settings.h"
#include "core/SelectionModel.h"
#include "platform/FloatingSurface.h"
#include "util/Log.h"

#include <QClipboard>
#include <QCursor>
#include <QEnterEvent>
#include <QFontMetrics>
#include <QFutureWatcher>
#include <QGuiApplication>
#include <QInputMethod>
#include <QKeyEvent>
#include <QKeySequence>
#include <QMouseEvent>
#include <QScreen>
#include <QSettings>
#include <QTextBoundaryFinder>
#include <QWheelEvent>
#include <QWindow>
#include <QtConcurrent/QtConcurrentRun>

namespace pinpix {

using namespace overlay_style;

Overlay::Overlay(QWidget* parent) : QWidget(parent) {
  setWindowFlags(Qt::FramelessWindowHint | Qt::Window
                 | Qt::WindowStaysOnTopHint);
  setAttribute(Qt::WA_TranslucentBackground, true);
  setAttribute(Qt::WA_NoSystemBackground, true);
  setCursor(Qt::CrossCursor);
  setFocusPolicy(Qt::StrongFocus);
  // Track hover without button press for toolbar highlights.
  setMouseTracking(true);
  setWindowTitle(QStringLiteral("pinpix-overlay"));
  m_noticeTimer.setSingleShot(true);
  connect(&m_noticeTimer, &QTimer::timeout, this, [this] {
    m_notice.clear();
    update();
  });
  m_autoRefreshTimer.setInterval(500);
  connect(&m_autoRefreshTimer, &QTimer::timeout, this, [this] {
    if (isVisible() && m_blankMode == BlankMode::None && !m_textDraftActive
        && !m_dragging && !m_selectionDrag && !m_drawing && !m_annotDragActive
        && !m_toolbar.isWidthDragging()) {
      emit refreshFrameRequested();
    }
  });
  connect(&m_smart, &SmartSelection::changed, this, [this] {
    const QRect old  = m_highlight;
    const int   oldY = m_infoY;
    m_hover          = m_smart.window();
    m_highlight      = m_smart.current().rect;
    m_hasHover       = !m_highlight.isEmpty();
    // Use the same anchor until the candidate changes. The title must
    // never jump across the display on an unrelated small repaint.
    const int h = QFontMetrics(font()).height() * 2 + 24;
    m_infoY = !m_hasHover              ? 28
              : m_highlight.top() >= h ? m_highlight.top() - h
              : m_highlight.bottom() + h < height()
                  ? m_highlight.bottom() + 6
                  : (m_loupe.samplePixel().y() / m_frozenScale < height() / 2
                         ? height() - h
                         : 4);
    if (m_dragging || m_stage != Stage::Selecting) { return; }
    QRegion damage;
    if (!old.isEmpty()) { damage += old.adjusted(-3, -3, 3, 3); }
    if (m_hasHover) { damage += m_highlight.adjusted(-3, -3, 3, 3); }
    damage += QRect(0, oldY - 6, width(), h + 14);
    damage += QRect(0, m_infoY - 6, width(), h + 14);
    update(damage);
  });
  hide();
}

void Overlay::applyLayerShell() {
  m_layerShellApplied
      = FloatingSurface::apply(this,
                               {FloatingSurface::Role::FullscreenOverlay,
                                FloatingSurface::Keyboard::Exclusive,
                                QStringLiteral("on-screen-display"),
                                true});
  if (m_layerShellApplied) {
    SS_INFO() << "[overlay] layer-shell role applied (LayerOverlay, anchored "
                 "to all edges)";
  } else {
    SS_INFO() << "[overlay] using standard fullscreen overlay window "
                 "(non-layer-shell)";
  }
}

void Overlay::setIntent(Intent intent) {
  m_intent = intent;
  if (isVisible()) { update(); }
}

void Overlay::setWindows(const QVector<WindowInfo>& windows) {
  m_windows = windows;
  if (isVisible()) { update(); }
}

void Overlay::setVirtualGeometry(const QRect& logicalGeometry) {
  m_virtualGeometry = logicalGeometry;
  setGeometry(logicalGeometry);
}

void Overlay::setTargetScreen(QScreen* screen) {
  FloatingSurface::prepareScreen(this, screen, m_layerShellApplied);
}

void Overlay::setExternalCaptureProvider(ExternalCaptureProvider provider) {
  m_externalCaptureProvider = std::move(provider);
}

void Overlay::setPeerSelectionRect(const QRectF& logicalRect) {
  if (m_peerSelectionRect == logicalRect) { return; }
  m_peerSelectionRect = logicalRect;
  if (isVisible()) { update(); }
}

void Overlay::setPassiveSibling(bool passive) {
  if (m_passiveSibling == passive) { return; }
  m_passiveSibling = passive;
  if (passive) {
    m_dragging = false;
    m_hasHover = false;
    m_smart.stop();
  }
  if (isVisible()) { update(); }
}

void Overlay::setKeyboardGrabActive(bool active) {
  if (active) {
    if (isVisible()) {
      raise();
      activateWindow();
      setFocus(Qt::OtherFocusReason);
      grabKeyboard();
    }
  } else {
    releaseKeyboard();
  }
}

OverlayToolbar::Context Overlay::toolbarContext() const {
  return OverlayToolbar::Context{
      size(),
      localSelectionRect(),
      m_selection.logicalRect,
      font(),
      devicePixelRatioF(),
      m_currentTool,
      m_annotationColor,
      m_annotationWidth,
      m_aspectRatioLocked,
      m_liveAvailable,
      liveTarget().isValid(),
      &m_detectedBarcodes,
  };
}

void Overlay::selectTool(ToolKind tool) {
  commitTextDraft();
  m_currentTool = tool;
  syncSelectedStyle();
  m_toolbar.closePanel();
  setCursor(tool == ToolKind::Select ? Qt::ArrowCursor : Qt::CrossCursor);
  update();
}

void Overlay::activateToolbarCell(int index) {
  const auto cells = m_toolbar.barCells(toolbarContext());
  if (index < 0 || index >= cells.size()) {
    update();
    return;
  }
  const auto& cell = cells.at(index);
  using Kind       = OverlayToolbar::BarCell::Kind;
  switch (cell.kind) {
    case Kind::Tool:
      selectTool(cell.tool);
      break;
    case Kind::LivePin:
      confirm(ConfirmAction::LivePin);
      break;
    case Kind::Editor:
      confirm(ConfirmAction::Editor);
      break;
    case Kind::Qr:
      confirm(ConfirmAction::Qr);
      break;
    case Kind::Ocr:
      confirm(ConfirmAction::Ocr);
      break;
    case Kind::Scroll:
      confirm(ConfirmAction::Scroll);
      break;
    case Kind::Record:
      confirm(ConfirmAction::Record);
      break;
    case Kind::Pin:
      confirm(ConfirmAction::Pin);
      break;
    case Kind::Save:
      confirm(ConfirmAction::Save);
      break;
    case Kind::Confirm:
      confirm(ConfirmAction::Plain);
      break;
    case Kind::Cancel:
      emit annotationCancelled();
      break;
    case Kind::SizeText:
      openGeometryDialog();
      break;
    case Kind::MoreTools:
      m_toolbar.togglePanel(Panel::MoreTools);
      update();
      break;
    case Kind::ColorSwatch:
      m_toolbar.togglePanel(Panel::Color);
      update();
      break;
    case Kind::WidthPicker:
      m_toolbar.togglePanel(Panel::Width);
      update();
      break;
  }
}

void Overlay::startSelection(const CaptureImage& frozen, bool grabKeys) {
  m_dragging          = false;
  m_selectionDrag     = false;
  m_grip              = Grip::None;
  m_hasPointerSample  = false;
  m_passiveSibling    = false;
  m_peerSelectionRect = {};
  m_toolbar.reset();
  m_loupe.reset();
  m_historyIndex   = -1;
  m_hasHover       = false;
  m_hover          = WindowInfo();
  m_stage          = Stage::Selecting;
  m_selectionShape = SelectionShape::Rect;
  m_freehandLocal.clear();
  m_polygonLocal.clear();
  m_multiAddLocal.clear();
  m_multiSubLocal.clear();
  m_multiSubtracting  = false;
  m_aspectRatioLocked = false;
  m_autoRefreshTimer.stop();
  setFrozenFrame(frozen.image, frozen.scale);
  m_highlight        = {};
  m_infoY            = 28;
  m_wheelDelta       = 0;
  const auto options = m_intent == Intent::Screenshot && hasFrozenFrame()
                           ? m_detection
                           : SmartSelection::Options{1, 0, false};
  m_smart.begin(m_frozenFrame,
                m_virtualGeometry.isEmpty() ? geometry() : m_virtualGeometry,
                m_windows,
                options);
  m_selection   = SelectionResult();
  m_currentTool = ToolKind::Select;
  m_detectedBarcodes.clear();
  ++m_barcodeScanSeq;
  m_livePrompt = ConfirmAction::Plain;
  m_document.reset({});
  m_frozenSelection   = QImage();
  m_composedSelection = QImage();
  m_draft             = Annotation();
  m_drawing           = false;
  m_polylineActive    = false;
  m_blankMode         = BlankMode::None;
  m_annotDragActive   = false;
  m_selectedIndex     = -1;
  m_handleIndex       = -1;
  clearTextDraft();
  setCursor(Qt::CrossCursor);
  applyLayerShell();
  if (!m_virtualGeometry.isEmpty()) { setGeometry(m_virtualGeometry); }
  // On tiling Wayland compositors without layer-shell (e.g. Sway, Hyprland, or
  // Niri when LayerShellQt is disabled), setGeometry is ignored and the overlay
  // tiles to half the screen; requesting xdg_toplevel fullscreen covers the
  // entire output.
  const bool waylandNoLayerShell
      = !m_layerShellApplied
        && QGuiApplication::platformName().startsWith(QLatin1String("wayland"));
  if (waylandNoLayerShell) {
    if (QScreen* targetScreen
        = screen()
              ? screen()
              : (m_virtualGeometry.isEmpty()
                     ? QGuiApplication::primaryScreen()
                     : QGuiApplication::screenAt(m_virtualGeometry.center()))) {
      if (QWindow* wh = windowHandle()) { wh->setScreen(targetScreen); }
    }
    showFullScreen();
  } else {
    show();
  }
  if (grabKeys) {
    raise();
    activateWindow();
    setFocus(Qt::OtherFocusReason);
    grabKeyboard();
  }
  // On Wayland, QCursor::pos() is unavailable (0,0) until the compositor sends
  // wl_pointer::enter; seeding from it would sample pixel (0,0) before the real
  // enterEvent arrives. On X11/offscreen, QCursor::pos() is authoritative.
  if (!QGuiApplication::platformName().startsWith(QLatin1String("wayland"))) {
    const QPointF local = mapFromGlobal(QCursor::pos());
    m_pointerLocal      = local;
    if (rect().contains(local.toPoint())) {
      m_hasPointerSample = true;
      trackSample(local);
      updateHover(local);
    }
  }
}

void Overlay::stopSelection() {
  m_smart.stop();
  m_noticeTimer.stop();
  m_autoRefreshTimer.stop();
  m_notice.clear();
  m_presetSize     = {};
  m_selectionShape = SelectionShape::Rect;
  m_freehandLocal.clear();
  m_polygonLocal.clear();
  m_multiAddLocal.clear();
  m_multiSubLocal.clear();
  m_multiSubtracting  = false;
  m_aspectRatioLocked = false;
  m_dragging = m_selectionDrag = false;
  m_toolbar.reset();
  m_drawing = m_polylineActive = m_annotDragActive = m_duplicateDrag = false;
  m_blankMode     = BlankMode::None;
  m_selectedIndex = -1;
  m_draft = m_dragOriginal  = {};
  m_selection               = {};
  m_hasHover                = false;
  m_hover                   = {};
  m_hasPointerSample        = false;
  m_passiveSibling          = false;
  m_peerSelectionRect       = {};
  m_externalCaptureProvider = nullptr;
  clearTextDraft();
  releaseKeyboard();
  hide();
  if (windowState().testFlag(Qt::WindowFullScreen)) {
    setWindowState(windowState() & ~Qt::WindowFullScreen);
  }
  m_stage               = Stage::Selecting;
  m_frozenFrame         = QImage();
  m_frozenPhysicalFrame = QImage();
  m_frozenSelection     = QImage();
  m_composedSelection   = QImage();
  m_loupe.hide();
  m_historyIndex = -1;
  m_detectedBarcodes.clear();
  ++m_barcodeScanSeq;
}

void Overlay::setFrozenFrame(const QImage& physical, double scale) {
  if (m_frozenPhysicalFrame.cacheKey() == physical.cacheKey()
      && qFuzzyCompare(m_frozenScale, scale) && !physical.isNull()) {
    return;  // Reuse the current frozen frame when confirming selection to
             // avoid re-scaling.
  }
  m_frozenScale         = scale > 0.0 ? scale : 1.0;
  m_frozenPhysicalFrame = physical;
  m_frozenPhysicalFrame.setDevicePixelRatio(1);
  if (physical.isNull()) {
    m_frozenFrame = QImage();
  } else if (qFuzzyCompare(m_frozenScale, 1.0)) {
    m_frozenFrame = physical;
  } else {
    const QSize logicalSize(qMax(1, qRound(physical.width() / m_frozenScale)),
                            qMax(1, qRound(physical.height() / m_frozenScale)));
    m_frozenFrame = physical.scaled(logicalSize,
                                    Qt::IgnoreAspectRatio,
                                    Qt::SmoothTransformation);
  }
  m_frozenFrame.setDevicePixelRatio(1);
  if (m_hasPointerSample) {
    trackSample(m_pointerLocal);
  } else if (!QGuiApplication::platformName().startsWith(
                 QLatin1String("wayland"))) {
    const QPointF local = mapFromGlobal(QCursor::pos());
    if (rect().contains(local.toPoint())) { trackSample(local); }
  }
}

void Overlay::beginAnnotating(const SelectionResult& selection) {
  beginAnnotating(selection, m_frozenPhysicalFrame, m_frozenScale);
}

void Overlay::beginAnnotating(const SelectionResult& selection,
                              const QImage&          frozenPhysical,
                              double                 frozenScale) {
  m_dragging = false;
  m_hasHover = false;
  m_hover    = WindowInfo();
  m_smart.stop();
  m_selection = selection;
  if (m_selection.style.isEmpty() && !m_defaultStyle.isEmpty()) {
    m_selection.style = m_defaultStyle;
  }
  m_stage = Stage::Annotating;
  m_toolbar.reset();
  m_detectedBarcodes.clear();
  ++m_barcodeScanSeq;
  m_livePrompt = ConfirmAction::Plain;
  m_document.reset({});
  m_selectedIndex   = -1;
  m_draft           = Annotation();
  m_drawing         = false;
  m_polylineActive  = false;
  m_blankMode       = BlankMode::None;
  m_annotDragActive = false;
  m_handleIndex     = -1;
  clearTextDraft();
  m_protectedDrag = m_duplicateDrag = false;

  // Keep the original physical pixels for export and a logical-size preview.
  setFrozenFrame(frozenPhysical, frozenScale);

  // Keep the existing layer-shell surface instead of opening a new window.
  if (!isVisible()) {
    show();
    raise();
    activateWindow();
    setFocus(Qt::OtherFocusReason);
    grabKeyboard();
  }
  setCursor(Qt::CrossCursor);

  // Crop the unannotated selection source in export coordinates.
  m_frozenSelection = {};
  m_detectedBarcodes.clear();
  ++m_barcodeScanSeq;
  refreshComposed();
  update();
  scheduleAutoBarcodeScan();

  SS_INFO() << "[overlay] entered in-place annotation: selection="
            << m_selection.logicalRect << " frozen=" << m_frozenFrame.width()
            << "x" << m_frozenFrame.height() << " (scale=" << m_frozenScale
            << ") surface=" << width() << "x" << height();
}

void Overlay::scheduleAutoBarcodeScan() {
  if (m_stage != Stage::Annotating || m_intent != Intent::Screenshot) {
    return;
  }
  QImage sample = frozenSelection();
  if (sample.isNull() || sample.width() < 24 || sample.height() < 24) {
    return;
  }
  if (sample.width() > 1400 || sample.height() > 1400) {
    sample = sample.scaled(1400,
                           1400,
                           Qt::KeepAspectRatio,
                           Qt::SmoothTransformation);
  }
  const quint64 seq     = ++m_barcodeScanSeq;
  auto*         watcher = new QFutureWatcher<QrResult>(this);
  connect(watcher,
          &QFutureWatcher<QrResult>::finished,
          this,
          [this, watcher, seq]() {
            const QrResult result = watcher->result();
            watcher->deleteLater();
            if (seq != m_barcodeScanSeq || m_stage != Stage::Annotating) {
              return;
            }
            if (result.items.isEmpty()) { return; }
            m_detectedBarcodes = result.items;
            update(toolbarRect().toAlignedRect().adjusted(-2, -2, 2, 2));
          });
  watcher->setFuture(
      QtConcurrent::run([sample]() { return decodeQr(sample); }));
}

void Overlay::updateFrozenFrameInPlace(const QImage& physical, double scale) {
  if (physical.isNull()) { return; }
  setFrozenFrame(physical, scale);
  m_frozenSelection = {};
  if (m_stage == Stage::Annotating) { refreshComposed(); }
  update();
}

void Overlay::blankSurfaceForHide() {
  m_autoRefreshTimer.stop();
  m_blankMode = BlankMode::Dismiss;
  repaint();
}

void Overlay::blankSurfaceForRefresh() {
  m_blankMode = BlankMode::Refresh;
  repaint();
}

void Overlay::restoreFromBlank() {
  m_blankMode = BlankMode::None;
  if (!isVisible()) {
    restoreVisibility();
    return;
  }
  update();
}

void Overlay::temporarilyHide() {
  m_blankMode = BlankMode::Refresh;
  releaseKeyboard();
  hide();
}

void Overlay::restoreVisibility() {
  m_blankMode = BlankMode::None;
  applyLayerShell();
  if (!m_virtualGeometry.isEmpty()) { setGeometry(m_virtualGeometry); }
  const bool waylandNoLayerShell
      = !m_layerShellApplied
        && QGuiApplication::platformName().startsWith(QLatin1String("wayland"));
  if (waylandNoLayerShell) {
    if (QScreen* targetScreen
        = m_virtualGeometry.isEmpty()
              ? QGuiApplication::primaryScreen()
              : QGuiApplication::screenAt(m_virtualGeometry.center())) {
      if (QWindow* wh = windowHandle()) { wh->setScreen(targetScreen); }
    }
    showFullScreen();
  } else {
    show();
  }
  raise();
  activateWindow();
  setFocus(Qt::OtherFocusReason);
  grabKeyboard();
  update();
}

void Overlay::setAutoRefreshEnabled(bool enabled) {
  if (enabled) {
    if (!m_autoRefreshTimer.isActive()) {
      m_autoRefreshTimer.start();
      SS_INFO() << "[overlay] continuous refresh enabled";
      showNotice(i18n::tr("Continuous refresh enabled (Shift+F5 to stop)"));
    }
  } else if (m_autoRefreshTimer.isActive()) {
    m_autoRefreshTimer.stop();
    SS_INFO() << "[overlay] continuous refresh stopped";
    showNotice(i18n::tr("Continuous refresh stopped"));
    emit refreshCancelRequested();
  }
}

WindowInfo Overlay::liveTarget() const {
  if (!m_liveAvailable || !isAnnotating() || m_intent != Intent::Screenshot) {
    return {};
  }
  const auto& box    = m_selection.logicalRect;
  const auto  window = m_selection.mode == SelectionMode::Window
                           ? m_selection.window
                           : pickWindowAt(m_windows, box.center());
  if (!window.isValid() || window.pid <= 0 || window.appId.trimmed().isEmpty()
      || window.clientGeometry.isEmpty() || !window.normal || !window.visible
      || window.minimized || window.excludedFromCapture
      || window.captureOverlay) {
    return {};
  }
  if (m_selection.mode != SelectionMode::Window
      && !window.clientGeometry.contains(box)) {
    return {};
  }
  return window;
}

QRectF Overlay::liveRegion() const {
  const auto target = liveTarget();
  if (!target.isValid()) { return {}; }
  return m_selection.mode == SelectionMode::Window ? target.clientGeometry
                                                   : m_selection.logicalRect;
}

void Overlay::answerLiveCapture(bool approved) {
  const auto action = m_livePrompt;
  m_livePrompt      = ConfirmAction::Plain;
  update();
  if (approved) { confirm(action, true); }
}

void Overlay::confirm(ConfirmAction action, bool approved) {
  if (m_drawing || m_annotDragActive || m_toolbar.isWidthDragging()
      || m_selectionDrag) {
    showNotice(
        i18n::tr("Release the mouse button to finish the current operation"));
    return;
  }
  m_autoRefreshTimer.stop();
  // Single exit point for toolbar, keyboard, and mouse; record confirmed
  // geometry in history (not cancels or color picks).
  commitTextDraft();
  if (action == ConfirmAction::LivePin && !liveTarget().isValid()) { return; }
  if (!approved
      && (action == ConfirmAction::LivePin
          || (m_document.count() > 0
              && (action == ConfirmAction::Record
                  || action == ConfirmAction::Scroll)))) {
    m_livePrompt = action;
    m_loupe.setMagnifier(false);
    update();
    return;
  }
  if (m_annotationEnabled && m_intent == Intent::Screenshot
      && m_selection.logicalRect.isValid()) {
    Settings cfg;
    if (cfg.selectionHistoryEnabled()) {
      QSettings      settings;
      QVariantList   history = settings.value(kSelectionHistory).toList();
      const QVariant geometry(m_selection.logicalRect);
      history.removeAll(geometry);
      history.prepend(geometry);
      const int limit = qMax(1, cfg.selectionHistoryMaxCount());
      if (history.size() > limit) { history.resize(limit); }
      settings.setValue(kSelectionHistory, history);
    }
  }
  // A direct slot can stop the overlay before another slot has consumed
  // this signal. Keep the confirmed rectangle alive for the entire delivery.
  const auto confirmed = m_selection;
  emit       annotationConfirmed(confirmed, action);
}

bool Overlay::event(QEvent* event) {
  // QWidget normally consumes Tab as focus traversal before keyPressEvent.
  if (event->type() == QEvent::KeyPress && m_blankMode == BlankMode::None
      && m_stage == Stage::Selecting && !m_dragging && hasFrozenFrame()
      && m_intent == Intent::Screenshot) {
    const auto* key = static_cast<QKeyEvent*>(event);
    if (key->key() == Qt::Key_Tab && key->modifiers() == Qt::NoModifier) {
      if (!key->isAutoRepeat()) {
        m_wheelDelta = 0;
        m_smart.toggleMode();
      }
      event->accept();
      return true;
    }
  }
  return QWidget::event(event);
}

void Overlay::wheelEvent(QWheelEvent* event) {
  if (m_blankMode != BlankMode::None) {
    event->accept();
    return;
  }
  if (m_stage == Stage::Selecting && !m_dragging
      && m_intent == Intent::Screenshot && hasFrozenFrame()
      && m_smart.mode() == 2 && !event->modifiers()) {
    updateHover(event->position());
    const int delta = event->angleDelta().y() ? event->angleDelta().y()
                                              : event->pixelDelta().y() * 3;
    if ((delta < 0 && m_wheelDelta > 0) || (delta > 0 && m_wheelDelta < 0)) {
      m_wheelDelta = 0;
    }
    m_wheelDelta += qBound(-1200, delta, 1200);
    while (qAbs(m_wheelDelta) >= 120) {
      const int direction = m_wheelDelta > 0 ? 1 : -1;
      m_smart.step(direction);
      m_wheelDelta -= direction * 120;
    }
    if (event->phase() == Qt::ScrollEnd) { m_wheelDelta = 0; }
    event->accept();
    return;
  }
  QWidget::wheelEvent(event);
}

void Overlay::enterEvent(QEnterEvent* event) {
  if (m_blankMode == BlankMode::None) {
    m_pointerLocal     = event->position();
    m_hasPointerSample = true;
    trackSample(m_pointerLocal);
    if (m_stage == Stage::Selecting && !m_dragging && !m_passiveSibling) {
      updateHover(m_pointerLocal);
    }
    emit pointerEntered();
  }
  QWidget::enterEvent(event);
}

void Overlay::mousePressEvent(QMouseEvent* event) {
  if (m_blankMode != BlankMode::None || m_passiveSibling) {
    event->accept();
    return;
  }
  if (m_livePrompt != ConfirmAction::Plain) {
    answerLiveCapture(event->button() == Qt::LeftButton
                      && liveProceed().contains(event->position().toPoint()));
    return;
  }
  m_pointerLocal     = event->position();
  m_hasPointerSample = true;
  trackSample(event->position());
  if (m_stage == Stage::Annotating) {
    const QPointF pos = event->position();
    const auto    ctx = toolbarContext();
    if (event->button() == Qt::MiddleButton) {
      if (localSelectionRect().contains(pos) && !m_toolbar.contains(ctx, pos)
          && m_toolbar.openPanel() == Panel::None && !m_drawing
          && !m_annotDragActive && !m_selectionDrag) {
        confirm(ConfirmAction::Pin);
      }
      return;
    }
    if (event->button() == Qt::RightButton) {
      annotationPress(pos, Qt::RightButton);
      return;
    }
    if (event->button() != Qt::LeftButton) { return; }

    // 0) Popup panels take priority: swatch/slider hits, panel background, and
    // outside clicks differ.
    if (m_toolbar.openPanel() != Panel::None) {
      if (m_toolbar.openPanel() == Panel::Color) {
        const int swatch = m_toolbar.colorIndexAt(ctx, pos);
        if (swatch >= 0) {
          setAnnotationColor(OverlayToolbar::palette().at(swatch));
          m_toolbar.closePanel();
          update();
          return;
        }
      } else if (m_toolbar.openPanel() == Panel::MoreTools) {
        const int idx = m_toolbar.extraToolIndexAt(ctx, pos);
        if (idx >= 0) {
          selectTool(OverlayToolbar::extraTools().at(idx));
          return;
        }
      } else if (m_toolbar.openPanel() == Panel::Width
                 && m_toolbar.widthTrackRect(ctx)
                        .adjusted(-8, -8, 8, 8)
                        .contains(pos)) {
        m_toolbar.beginWidthDrag(m_annotationWidth);
        setAnnotationWidth(m_toolbar.widthFromPosition(ctx, pos));
        return;
      }
      if (m_toolbar.panelRect(ctx).contains(pos)) { return; }
      if (!m_toolbar.contains(ctx, pos)) {
        m_toolbar.closePanel();
        update();
        return;
      }
    }

    // Toolbar has priority over annotation hit testing.
    const int cell = m_toolbar.cellIndexAt(ctx, pos);
    if (cell >= 0) {
      m_toolbar.setPressedCell(cell);
      update();
      return;
    }
    if (m_toolbar.contains(ctx, pos)) { return; }

    // 1) Selection handles/edges take priority under every tool.
    const Grip grip = gripAt(pos);
    if (grip != Grip::None) {
      if (grip != Grip::Inside) {
        selectionPress(pos, grip);
        update();
        return;
      }
      // Inside the selection under Select tool: hit annotations first,
      // and move the whole selection only if nothing else was hit.
      if (m_currentTool == ToolKind::Select
          && hitHandle(m_selectedIndex, toImage(pos)) < 0
          && hitAnnotation(toImage(pos)) < 0
          && !(event->modifiers().testFlag(Qt::AltModifier)
               && copyHit(toImage(pos)) >= 0)) {
        selectionPress(pos, Grip::Inside);
        update();
        return;
      }
    }
    m_copyGesture = event->modifiers().testFlag(Qt::AltModifier);
    if (m_copyGesture) { m_loupe.setMagnifier(false); }
    annotationPress(pos, Qt::LeftButton);
    m_copyGesture = false;
    return;
  }
  if (event->button() == Qt::RightButton) {
    if (m_selectionShape == SelectionShape::Polygon
        && !m_polygonLocal.isEmpty()) {
      m_polygonLocal.removeLast();
      update();
      return;
    }
    if (m_selectionShape == SelectionShape::MultiRegion
        && (!m_multiAddLocal.isEmpty() || !m_multiSubLocal.isEmpty())) {
      if (!m_multiSubLocal.isEmpty()) {
        m_multiSubLocal.removeLast();
      } else {
        m_multiAddLocal.removeLast();
      }
      update();
      return;
    }
    emit selectionCancelled();
    return;
  }
  if (event->button() != Qt::LeftButton) { return; }
  m_pointerLocal = event->position();
  if (!m_presetSize.isEmpty()) {
    const double pw = qMin<double>(m_presetSize.width(), width());
    const double ph = qMin<double>(m_presetSize.height(), height());
    const double px
        = qBound(0.0, m_pointerLocal.x() - pw * 0.5, qMax(0.0, width() - pw));
    const double py
        = qBound(0.0, m_pointerLocal.y() - ph * 0.5, qMax(0.0, height() - ph));
    m_presetSize = {};
    finishRectSelection(QRectF(toLogical(QPointF(px, py)), QSizeF(pw, ph)));
    return;
  }
  if (m_selectionShape == SelectionShape::Freehand) {
    m_dragging = true;
    m_freehandLocal.clear();
    m_freehandLocal.append(event->position());
    update();
    return;
  }
  if (m_selectionShape == SelectionShape::Polygon) {
    const QPointF pt = event->position();
    if (m_polygonLocal.size() >= 3
        && QLineF(m_polygonLocal.first(), pt).length() <= 10.0) {
      finishIrregularSelection(SelectionShape::Polygon,
                               {m_polygonLocal},
                               {},
                               m_curvedPolygon);
      return;
    }
    m_polygonLocal.append(pt);
    update();
    return;
  }
  if (m_selectionShape == SelectionShape::MultiRegion) {
    m_dragging         = true;
    m_multiSubtracting = event->modifiers().testFlag(Qt::AltModifier);
    m_dragStart        = event->position();
    m_dragCurrent      = m_dragStart;
    update();
    return;
  }
  updateHover(event->position());
  // Commit exactly the highlight seen at press time, even if the cursor
  // slips across an edge or a late worker finishes before release.
  m_smart.freeze();
  m_dragging    = true;
  m_dragStart   = event->position();
  m_dragCurrent = m_dragStart;
  update();
}

void Overlay::mouseMoveEvent(QMouseEvent* event) {
  if (m_blankMode != BlankMode::None || m_passiveSibling) {
    event->accept();
    return;
  }
  m_pointerLocal     = event->position();
  m_hasPointerSample = true;
  trackSample(event->position());
  if (m_stage == Stage::Annotating) {
    const QPointF pos = event->position();
    if (m_selectionDrag) {
      selectionMoveTo(pos, event->modifiers());
      return;
    }
    const auto ctx = toolbarContext();
    if (m_toolbar.isWidthDragging()) {
      setAnnotationWidth(m_toolbar.widthFromPosition(ctx, pos));
      return;
    }
    if (m_toolbar.updateHover(ctx, pos)) { update(); }
    if (!m_duplicateDrag) { updateCursorFor(pos); }
    m_lockAxis = event->modifiers().testFlag(Qt::ShiftModifier);
    annotationMove(pos);
    return;
  }
  if (!m_presetSize.isEmpty()) {
    update();
    return;
  }
  if (m_selectionShape == SelectionShape::Freehand && m_dragging) {
    if (m_freehandLocal.isEmpty()
        || QLineF(m_freehandLocal.last(), event->position()).length() >= 2.0) {
      m_freehandLocal.append(event->position());
    }
    update();
    return;
  }
  if (m_selectionShape == SelectionShape::Polygon) {
    update();
    return;
  }
  if (m_selectionShape == SelectionShape::MultiRegion) {
    if (m_dragging) {
      m_dragCurrent = event->position();
      update();
    } else {
      updateHover(event->position());
      update();
    }
    return;
  }
  if (m_dragging) {
    const auto old  = currentDragRect().toAlignedRect();
    m_dragCurrent   = event->position();
    const auto next = currentDragRect().toAlignedRect();
    emit       dragRectChanged(
        normalizeDragRect(toLogical(m_dragStart), toLogical(m_dragCurrent)));
    if (m_alignmentGuides || m_ruleOfThirds) {
      update();
      return;
    }
    QRegion damage = QRegion(old).xored(QRegion(next));
    for (const QRect& r : {old, next}) {
      QRegion edges(r.adjusted(-4, -4, 4, 4));
      if (r.width() > 8 && r.height() > 8) {
        edges -= r.adjusted(4, 4, -4, -4);
      }
      damage += edges;
      const int h = QFontMetrics(font()).height() * 2 + 24;
      damage += QRect(0, qMin(r.bottom(), height() - h) - 4, width(), h + 18);
    }
    update(damage);
    return;
  }
  updateHover(event->position());
}

void Overlay::mouseReleaseEvent(QMouseEvent* event) {
  if (m_blankMode != BlankMode::None) {
    event->accept();
    return;
  }
  trackSample(event->position());
  if (m_stage == Stage::Annotating) {
    if (event->button() != Qt::LeftButton) { return; }
    const auto ctx = toolbarContext();
    if (m_toolbar.isWidthDragging()) {
      m_toolbar.endWidthDrag();
      setAnnotationWidth(m_toolbar.widthFromPosition(ctx, event->position()));
      update();
      return;
    }
    if (m_selectionDrag) {
      selectionMoveTo(event->position(), event->modifiers());
      m_selectionDrag = false;
      m_grip          = Grip::None;
      update();
      return;
    }
    const QPointF pos     = event->position();
    const int     pressed = m_toolbar.takePressedCell();
    if (pressed >= 0) {
      // Trigger only when pressed and released on the same cell.
      if (pressed == m_toolbar.cellIndexAt(ctx, pos)) {
        activateToolbarCell(pressed);
      } else {
        update();
      }
      return;
    }
    m_lockAxis = event->modifiers().testFlag(Qt::ShiftModifier);
    annotationRelease(pos, Qt::LeftButton);
    return;
  }
  if (event->button() != Qt::LeftButton || !m_dragging) { return; }
  m_dragging    = false;
  m_dragCurrent = event->position();
  emit dragRectChanged({});
  if (m_selectionShape == SelectionShape::Freehand) {
    if (m_freehandLocal.size() >= 3) {
      finishIrregularSelection(SelectionShape::Freehand,
                               {m_freehandLocal},
                               {},
                               false);
    } else {
      m_freehandLocal.clear();
      update();
    }
    return;
  }
  if (m_selectionShape == SelectionShape::MultiRegion) {
    QRectF localRect;
    if (dragExceedsClickThreshold(m_dragStart, m_dragCurrent)) {
      localRect = currentDragRect();
    } else if (!m_smart.current().rect.isEmpty()) {
      localRect = QRectF(m_smart.current().rect);
    }
    if (localRect.width() >= 2.0 && localRect.height() >= 2.0) {
      QPolygonF poly(localRect);
      if (m_multiSubtracting) {
        m_multiSubLocal.append(poly);
      } else {
        m_multiAddLocal.append(poly);
      }
    }
    m_multiSubtracting = false;
    update();
    return;
  }

  SelectionResult result;

  if (dragExceedsClickThreshold(m_dragStart, m_dragCurrent)) {
    result.mode = SelectionMode::Rect;
    result.logicalRect
        = normalizeDragRect(toLogical(m_dragStart), toLogical(m_dragCurrent));
    if (result.logicalRect.width() < 2 || result.logicalRect.height() < 2) {
      m_dragging = false;
      m_smart.resume(event->position().toPoint());
      update();
      return;
    }
  } else {
    if (m_smart.current().rect.isEmpty()) {
      // A press on empty space may have cancelled a pending analysis.
      m_smart.resume(event->position().toPoint());
      update();
      return;
    }
    const auto hit     = m_smart.current();
    result.logicalRect = QRectF(toLogical(hit.rect.topLeft()), hit.rect.size());
    const bool wholeWindow = hit.kind == SmartSelection::Kind::Window
                             && m_hover.frameGeometry.toAlignedRect()
                                    == result.logicalRect.toAlignedRect();
    result.mode = wholeWindow ? SelectionMode::Window : SelectionMode::Rect;
    if (wholeWindow) {
      result.window      = m_hover;
      result.logicalRect = m_hover.frameGeometry;
    }
  }
  const QScreen* hitScreen
      = QGuiApplication::screenAt(result.logicalRect.center().toPoint());
  if (!hitScreen) { hitScreen = screen(); }
  result.outputName = hitScreen ? hitScreen->name() : QString();

  update();
  emit selectionFinished(result);
}

void Overlay::mouseDoubleClickEvent(QMouseEvent* event) {
  if (m_blankMode != BlankMode::None) {
    event->accept();
    return;
  }
  if (m_livePrompt != ConfirmAction::Plain) { return; }
  if (m_stage == Stage::Annotating) {
    if (event->button() != Qt::LeftButton) { return; }
    const QPointF pos = event->position();
    const auto    ctx = toolbarContext();
    if (m_toolbar.contains(ctx, pos) || m_toolbar.openPanel() != Panel::None
        || !localSelectionRect().contains(pos)) {
      return;
    }
    if (m_polylineActive && m_draft.points.size() >= 2) {
      m_polylineActive = false;
      m_drawing        = false;
      commitDraft();
      return;
    }
    // Under Select tool, double-clicking a text annotation edits it; elsewhere
    // it copies.
    if (m_currentTool == ToolKind::Select) {
      const int index = hitAnnotation(toImage(pos));
      if (index >= 0 && m_document.at(index).kind == ToolKind::Text) {
        m_selectedIndex = index;
        beginTextDraft(m_document.at(index).points.value(0), index);
        return;
      }
    }
    confirm(ConfirmAction::Copy);
    return;
  }
  if (m_stage == Stage::Selecting && event->button() == Qt::LeftButton
      && m_selectionShape == SelectionShape::Polygon
      && m_polygonLocal.size() >= 3) {
    finishIrregularSelection(SelectionShape::Polygon,
                             {m_polygonLocal},
                             {},
                             m_curvedPolygon);
    return;
  }
  QWidget::mouseDoubleClickEvent(event);
}

void Overlay::keyPressEvent(QKeyEvent* event) {
  const int                   key       = event->key();
  const Qt::KeyboardModifiers modifiers = event->modifiers();
  if (m_blankMode != BlankMode::None) {
    if (m_blankMode == BlankMode::Refresh && !event->isAutoRepeat()) {
      if (key == Qt::Key_F5 && modifiers == Qt::ShiftModifier) {
        setAutoRefreshEnabled(!autoRefreshEnabled());
        event->accept();
        return;
      }
      if (key == Qt::Key_Escape) {
        if (autoRefreshEnabled()) {
          setAutoRefreshEnabled(false);
        } else {
          emit refreshCancelRequested();
        }
        // Overlay is visible again; fall through to standard Esc dismissal
        // below.
      } else {
        event->accept();
        return;
      }
    } else {
      event->accept();
      return;
    }
  }
  if (m_livePrompt != ConfirmAction::Plain) {
    if (!event->isAutoRepeat()) {
      if (event->key() == Qt::Key_Escape) {
        answerLiveCapture(false);
      } else if ((event->key() == Qt::Key_Return
                  || event->key() == Qt::Key_Enter)
                 && event->modifiers() == Qt::NoModifier) {
        answerLiveCapture(true);
      }
    }
    return;
  }
  if (isAnnotating()
      && (m_toolbar.isWidthDragging() || m_selectionDrag || m_drawing
          || m_annotDragActive)) {
    if (m_polylineActive) {
      if (key == Qt::Key_Escape) {
        cancelTransient();
        return;
      }
      if (key == Qt::Key_Return || key == Qt::Key_Enter) {
        m_polylineActive = false;
        m_drawing        = false;
        if (m_draft.points.size() >= 2) {
          commitDraft();
        } else {
          m_draft = Annotation();
          update();
        }
        return;
      }
      if (key == Qt::Key_Backspace) {
        if (m_draft.points.size() > 1) {
          m_draft.points.removeLast();
          update();
        } else {
          cancelTransient();
        }
        return;
      }
    }
    if (key == Qt::Key_Escape) {
      cancelTransient();
    } else if (key != Qt::Key_Alt && key != Qt::Key_Shift
               && key != Qt::Key_Control && key != Qt::Key_Meta) {
      showNotice(
          i18n::tr("Release the mouse button to finish the current operation"));
    }
    return;
  }
  if (m_intent == Intent::Screenshot && hasFrozenFrame()
      && !m_textDraftActive) {
    const QString mapped
        = ShortcutMap::matchAction(ShortcutMap::Context::Overlay, event);
    // In-place frozen-frame refresh (default F5; Shift+F5 toggles continuous
    // refresh).
    if (mapped == QLatin1String("refresh")) {
      emit refreshFrameRequested();
      return;
    }
    if (key == Qt::Key_F5 && modifiers == Qt::ShiftModifier) {
      if (!event->isAutoRepeat()) {
        setAutoRefreshEnabled(!autoRefreshEnabled());
      }
      return;
    }
    // Toggle cursor compositing in screenshots (default P).
    if (mapped == QLatin1String("include-cursor")) {
      setIncludeCursor(!m_includeCursor);
      emit includeCursorToggled(m_includeCursor);
      showNotice(m_includeCursor
                     ? i18n::tr("Include cursor in screenshot: On")
                     : i18n::tr("Include cursor in screenshot: Off"));
      return;
    }
    // Toggle single-screen vs. full virtual-desktop selection (default M).
    if (mapped == QLatin1String("all-screens")) {
      emit toggleAllScreensRequested();
      return;
    }
    // Cycle alignment guides and rule-of-thirds grid (default G).
    if (mapped == QLatin1String("guides")) {
      if (!m_alignmentGuides && !m_ruleOfThirds) {
        m_alignmentGuides = true;
        m_ruleOfThirds    = true;
        showNotice(i18n::tr("Alignment guides + Rule of Thirds grid: On"));
      } else if (m_alignmentGuides && m_ruleOfThirds) {
        m_alignmentGuides = false;
        showNotice(i18n::tr("Rule of Thirds Only"));
      } else if (m_ruleOfThirds) {
        m_ruleOfThirds    = false;
        m_alignmentGuides = true;
        showNotice(i18n::tr("Alignment Guides Only"));
      } else {
        m_alignmentGuides = false;
        showNotice(i18n::tr("Alignment guides and grid: Off"));
      }
      update();
      return;
    }
    // Check ShortcutMap bindings before sampler/magnifier keys so custom combos
    // (e.g. Alt+S) are not swallowed.
    if (m_stage == Stage::Annotating) {
      if (mapped == QLatin1String("lock-aspect")) {
        setAspectRatioLocked(!m_aspectRatioLocked);
        return;
      }
      if (mapped == QLatin1String("copy")) {
        confirm(ConfirmAction::Copy);
        return;
      }
      if (mapped == QLatin1String("save")) {
        confirm(ConfirmAction::Save);
        return;
      }
      if (mapped == QLatin1String("pin")) {
        confirm(ConfirmAction::Pin);
        return;
      }
      if (mapped == QLatin1String("print")) {
        confirm(ConfirmAction::Print);
        return;
      }
    }
    if (!isAnnotating() && !m_dragging && m_smart.mode() == 2
        && (modifiers == Qt::NoModifier || modifiers == Qt::ShiftModifier)
        && (key == Qt::Key_Equal || key == Qt::Key_Plus
            || key == Qt::Key_Minus)) {
      m_smart.step(key == Qt::Key_Minus ? -1 : 1);
      return;
    }
    // Switch irregular / multi-region selection modes during Selecting.
    if (!isAnnotating() && !m_dragging && m_presetSize.isEmpty()) {
      if (mapped == QLatin1String("freehand")) {
        setSelectionShape(m_selectionShape == SelectionShape::Freehand
                              ? SelectionShape::Rect
                              : SelectionShape::Freehand);
        return;
      }
      if (mapped == QLatin1String("polygon")) {
        setSelectionShape(m_selectionShape == SelectionShape::Polygon
                              ? SelectionShape::Rect
                              : SelectionShape::Polygon);
        return;
      }
      if (mapped == QLatin1String("multi-region")) {
        setSelectionShape(m_selectionShape == SelectionShape::MultiRegion
                              ? SelectionShape::Rect
                              : SelectionShape::MultiRegion);
        return;
      }
      if (modifiers == Qt::NoModifier && key == Qt::Key_B
          && m_selectionShape == SelectionShape::Polygon) {
        setCurvedPolygon(!m_curvedPolygon);
        return;
      }
      if (key == Qt::Key_Backspace
          && m_selectionShape == SelectionShape::Polygon
          && !m_polygonLocal.isEmpty()) {
        m_polygonLocal.removeLast();
        update();
        return;
      }
      if ((key == Qt::Key_Return || key == Qt::Key_Enter)
          && m_selectionShape == SelectionShape::Polygon
          && m_polygonLocal.size() >= 3) {
        finishIrregularSelection(SelectionShape::Polygon,
                                 {m_polygonLocal},
                                 {},
                                 m_curvedPolygon);
        return;
      }
      if ((key == Qt::Key_Return || key == Qt::Key_Enter)
          && m_selectionShape == SelectionShape::MultiRegion
          && !m_multiAddLocal.isEmpty()) {
        finishIrregularSelection(SelectionShape::MultiRegion,
                                 m_multiAddLocal,
                                 m_multiSubLocal,
                                 false);
        return;
      }
    }
    if (handleSampleKey(event)) { return; }
    if (m_annotationEnabled && !m_dragging && !m_selectionDrag && !m_drawing
        && !m_annotDragActive && !m_toolbar.isWidthDragging()
        && m_toolbar.openPanel() == Panel::None) {
      if (key == Qt::Key_R
          && (modifiers == Qt::NoModifier || modifiers == Qt::ShiftModifier)) {
        recallSelection(modifiers == Qt::ShiftModifier);
        return;
      }
      if (!isAnnotating() && key == Qt::Key_A
          && modifiers == Qt::ControlModifier) {
        const QRectF local
            = QRectF(rect()).intersected(QRectF(m_frozenFrame.rect()));
        finishRectSelection(QRectF(toLogical(local.topLeft()), local.size()));
        return;
      }
    }
  }

  if (m_stage == Stage::Annotating) {
    // Text draft consumes typing, editing, Enter, and Esc.
    if (m_textDraftActive) {
      if (!m_preedit.isEmpty()) {
        // IME composition in progress: do not treat digits, Space, or Enter as
        // annotation commands.
        if (key == Qt::Key_Escape) {
          QGuiApplication::inputMethod()->reset();
          m_preedit.clear();
          m_preeditCursor        = 0;
          m_preeditCursorVisible = true;
          updateTextDraft();
        }
        return;
      }
      if (key == Qt::Key_Escape) {
        cancelTransient();
        return;
      }
      if (key == Qt::Key_Return || key == Qt::Key_Enter) {
        commitTextDraft();
        return;
      }
      if (event->matches(QKeySequence::Paste)) {
        replaceDraftText(QGuiApplication::clipboard()->text());
      } else if (modifiers & (Qt::ControlModifier | Qt::MetaModifier)) {
        return;
      } else if (key == Qt::Key_Home || key == Qt::Key_End) {
        m_textCursor = key == Qt::Key_Home ? 0 : m_textDraft.size();
      } else if (key == Qt::Key_Left || key == Qt::Key_Right
                 || key == Qt::Key_Backspace || key == Qt::Key_Delete) {
        QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, m_textDraft);
        finder.setPosition(m_textCursor);
        const bool left = key == Qt::Key_Left || key == Qt::Key_Backspace;
        const int  next
            = left ? finder.toPreviousBoundary() : finder.toNextBoundary();
        if (next < 0) { return; }
        if (key == Qt::Key_Backspace || key == Qt::Key_Delete) {
          replaceDraftText({},
                           qMin(next - m_textCursor, 0),
                           qAbs(next - m_textCursor));
        } else {
          m_textCursor = next;
        }
      } else if (!event->text().isEmpty() && event->text().at(0).isPrint()) {
        replaceDraftText(event->text());
      } else {
        return;
      }
      updateTextDraft();
      return;
    }

    if ((modifiers == Qt::ControlModifier && key == Qt::Key_D)
        || (!modifiers
            && (key == Qt::Key_BracketLeft || key == Qt::Key_BracketRight))) {
      applyLayerKey(key);
      return;
    }
    if (modifiers == Qt::ControlModifier && key == Qt::Key_Z) {
      undoAnnotation();
      return;
    }
    if ((modifiers == (Qt::ControlModifier | Qt::ShiftModifier)
         && key == Qt::Key_Z)
        || (modifiers == Qt::ControlModifier && key == Qt::Key_Y)) {
      redoAnnotation();
      return;
    }
    if (key == Qt::Key_Escape) {
      // Dismiss open popup panels before transient drafts or exiting.
      if (m_toolbar.openPanel() != Panel::None) {
        m_toolbar.closePanel();
        update();
        return;
      }
      // Clear active drafts/selection first; exit only when nothing transient
      // remains.
      if (!cancelTransient()) { emit annotationCancelled(); }
      return;
    }
    // Arrow keys adjust selection (Shift: 10 px step; Ctrl: expand; Ctrl+Alt:
    // shrink).
    if (key == Qt::Key_Left || key == Qt::Key_Right || key == Qt::Key_Up
        || key == Qt::Key_Down) {
      const double step = (modifiers & Qt::ShiftModifier) ? 10.0 : 1.0;
      if ((modifiers & Qt::ControlModifier) && (modifiers & Qt::AltModifier)) {
        QRectF shrunk = localSelectionRect();
        if (key == Qt::Key_Left) {
          shrunk.setLeft(
              qMin(shrunk.right() - kMinSelection, shrunk.left() + step));
        } else if (key == Qt::Key_Right) {
          shrunk.setRight(
              qMax(shrunk.left() + kMinSelection, shrunk.right() - step));
        } else if (key == Qt::Key_Up) {
          shrunk.setTop(
              qMin(shrunk.bottom() - kMinSelection, shrunk.top() + step));
        } else {
          shrunk.setBottom(
              qMax(shrunk.top() + kMinSelection, shrunk.bottom() - step));
        }
        applySelectionLocal(shrunk);
        return;
      }
      if (modifiers & Qt::ControlModifier) {
        const QRectF expanded
            = localSelectionRect().adjusted(key == Qt::Key_Left ? -step : 0,
                                            key == Qt::Key_Up ? -step : 0,
                                            key == Qt::Key_Right ? step : 0,
                                            key == Qt::Key_Down ? step : 0);
        replaceSelectionLocal(expanded.intersected(QRectF(rect())));
        return;
      }
      if (key == Qt::Key_Left) {
        nudgeSelection(-step, 0);
      } else if (key == Qt::Key_Right) {
        nudgeSelection(step, 0);
      } else if (key == Qt::Key_Up) {
        nudgeSelection(0, -step);
      } else {
        nudgeSelection(0, step);
      }
      return;
    }
    const QString mapped
        = ShortcutMap::matchAction(ShortcutMap::Context::Overlay, event);
    if (mapped == QLatin1String("lock-aspect")) {
      setAspectRatioLocked(!m_aspectRatioLocked);
      return;
    }
    if (mapped == QLatin1String("copy")) {
      confirm(ConfirmAction::Copy);
      return;
    }
    if (mapped == QLatin1String("save")) {
      confirm(ConfirmAction::Save);
      return;
    }
    if (mapped == QLatin1String("pin")) {
      confirm(ConfirmAction::Pin);
      return;
    }
    if (mapped == QLatin1String("print")) {
      confirm(ConfirmAction::Print);
      return;
    }
    if (modifiers == Qt::NoModifier && key == Qt::Key_F2) {
      openGeometryDialog();
      return;
    }
    if (modifiers == Qt::ControlModifier && key == Qt::Key_B) {
      CaptureStyle s = m_selection.style;
      if (s.isEmpty()) {
        s.cornerRadius = 12;
        s.shadowRadius = 14;
        s.borderWidth  = 1;
        s.borderColor  = QColor(255, 255, 255, 90);
      } else {
        s = {};
      }
      setCaptureStyle(s);
      return;
    }
    if (modifiers & (Qt::ControlModifier | Qt::MetaModifier)) {
      if (key == Qt::Key_A) {
        selectAllSurface();  // Select entire surface.
        return;
      }
      if (key == Qt::Key_C && (modifiers & Qt::ShiftModifier)) {
        confirm(ConfirmAction::CopyOcr);
        return;
      }
      if (key == Qt::Key_S && (modifiers & Qt::ShiftModifier)) {
        confirm(ConfirmAction::QuickSave);
        return;
      }
      if (key == Qt::Key_T && (modifiers & Qt::ShiftModifier)) {
        confirm(ConfirmAction::LivePin);
        return;
      }
      if (key == Qt::Key_L) {
        confirm(ConfirmAction::Scroll);
        return;
      }
      if (key == Qt::Key_G) {
        confirm(ConfirmAction::Record);
        return;
      }
      if (key == Qt::Key_O) {
        confirm(ConfirmAction::Ocr);
        return;
      }
    }
    if (key == Qt::Key_Return || key == Qt::Key_Enter) {
      confirm(ConfirmAction::Plain);
      return;
    }
    if (key == Qt::Key_Delete) {
      deleteSelectedAnnotation();
      return;
    }
    if (modifiers == Qt::ShiftModifier) {
      // Platforms may report either the base digit key or the shifted symbol.
      switch (key) {
        case Qt::Key_C:
          confirm(ConfirmAction::Ocr);
          break;
        case Qt::Key_1:
        case Qt::Key_Exclam:
          selectTool(ToolKind::Rectangle);
          break;
        case Qt::Key_3:
        case Qt::Key_NumberSign:
          selectTool(ToolKind::Arrow);
          break;
        case Qt::Key_4:
        case Qt::Key_Dollar:
          selectTool(ToolKind::Number);
          break;
        case Qt::Key_5:
        case Qt::Key_Percent:
          selectTool(ToolKind::Pen);
          break;
        case Qt::Key_6:
        case Qt::Key_AsciiCircum:
          selectTool(ToolKind::Highlight);
          break;
        case Qt::Key_7:
        case Qt::Key_Ampersand:
          selectTool(ToolKind::Mosaic);
          break;
        case Qt::Key_8:
        case Qt::Key_Asterisk:
          selectTool(ToolKind::Text);
          break;
      }
      return;
    }
    if (modifiers == Qt::NoModifier && key == Qt::Key_E) {
      confirm(ConfirmAction::Editor);
      return;
    }
    if (modifiers == Qt::NoModifier && key == Qt::Key_0) {
      selectTool(ToolKind::Blur);
      return;
    }
    if (modifiers == Qt::NoModifier && key == Qt::Key_Q) {
      confirm(ConfirmAction::Qr);
      return;
    }
    // Keep 1-9 tool shortcuts unmodified so Ctrl+<digit> bindings remain
    // unaffected.
    if (modifiers == Qt::NoModifier && key >= Qt::Key_1 && key <= Qt::Key_9) {
      const QVector<ToolKind> tools = OverlayToolbar::toolOrder();
      const int               index = key - Qt::Key_1;
      if (index < tools.size()) { selectTool(tools.at(index)); }
      return;
    }
    return;
  }
  if (event->key() == Qt::Key_Escape) {
    if (m_selectionShape != SelectionShape::Rect
        && (!m_polygonLocal.isEmpty() || !m_multiAddLocal.isEmpty()
            || !m_multiSubLocal.isEmpty())) {
      m_polygonLocal.clear();
      m_multiAddLocal.clear();
      m_multiSubLocal.clear();
      update();
      return;
    }
    emit selectionCancelled();
    return;
  }
  QWidget::keyPressEvent(event);
}

void Overlay::keyReleaseEvent(QKeyEvent* event) {
  if (m_loupe.handleKeyRelease(event)) {
    update();
    return;
  }
  QWidget::keyReleaseEvent(event);
}

QString Overlay::diagnostics() const {
  return i18n::tr(
             "Overlay: layer-shell=%1, snapshotWindows=%2, "
             "virtualGeometry=%3x%4+%5+%6")
      .arg(m_layerShellApplied ? i18n::tr("Applied") : i18n::tr("Not applied"))
      .arg(m_windows.size())
      .arg(m_virtualGeometry.width())
      .arg(m_virtualGeometry.height())
      .arg(m_virtualGeometry.x())
      .arg(m_virtualGeometry.y());
}

QString Overlay::annotationDiagnostics() const {
  const QRectF local = toLocal(m_selection.logicalRect);
  const QRectF bar   = toolbarRect();
  return i18n::tr(
             "annotating=%1 stage=%2 frozen=%3x%4 surface=%5x%6 "
             "sel_local=%7,%8 %9x%10 sel_logical=%11,%12 %13x%14 "
             "toolbar=%15,%16 %17x%18 tool=%19 %20")
      .arg(m_stage == Stage::Annotating ? 1 : 0)
      .arg(m_stage == Stage::Annotating ? QStringLiteral("Annotating")
                                        : QStringLiteral("Selecting"))
      .arg(m_frozenFrame.width())
      .arg(m_frozenFrame.height())
      .arg(width())
      .arg(height())
      .arg(qRound(local.x()))
      .arg(qRound(local.y()))
      .arg(qRound(local.width()))
      .arg(qRound(local.height()))
      .arg(m_selection.logicalRect.x())
      .arg(m_selection.logicalRect.y())
      .arg(m_selection.logicalRect.width())
      .arg(m_selection.logicalRect.height())
      .arg(qRound(bar.x()))
      .arg(qRound(bar.y()))
      .arg(qRound(bar.width()))
      .arg(qRound(bar.height()))
      .arg(toolName(m_currentTool))
      .arg(annotationStatus());
}

}  // namespace pinpix
