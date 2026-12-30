// Capture workflow, frozen-frame annotation delivery, save/export, and
// standalone editor launch.
#include "app/Application.h"

#include "app/CaptureHistory.h"
#include "app/RecognitionCoordinator.h"
#include "app/RecordingController.h"
#include "app/Tray.h"
#include "backend/CaptureBackend.h"
#include "config/CapturePreset.h"
#include "config/Settings.h"
#include "editor/EditorWindow.h"
#include "editor/ImagePrint.h"
#include "i18n/I18n.h"
#include "overlay/Overlay.h"
#include "pin/PinManager.h"
#include "pin/PinWindow.h"
#include "ui/CapturePresetDialog.h"
#include "ui/RecordingIndicator.h"
#include "ui/SaveExportDialog.h"
#include "util/Clipboard.h"
#include "util/Log.h"

#include <QApplication>
#include <QCoreApplication>
#include <QCursor>
#include <QDialog>
#include <QEvent>
#include <QEventLoop>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMessageBox>
#include <QPainter>
#include <QPointer>
#include <QScopedValueRollback>
#include <QScreen>
#include <QTextStream>
#include <QTimer>

#include <cmath>
#include <memory>

namespace pinpix {

QRect Application::virtualGeometry() const {
  QRect geometry;
  if (m_backend) {
    for (const OutputInfo& output : m_backend->outputs()) {
      geometry = geometry.isNull() ? output.logicalGeometry
                                   : geometry.united(output.logicalGeometry);
    }
  }
  if (geometry.isNull() && QGuiApplication::primaryScreen()) {
    geometry = QGuiApplication::primaryScreen()->geometry();
  }
  return geometry;
}

QRect Application::interactiveGeometry() const {
  if (m_options.allScreens || (m_settings && m_settings->captureAllScreens())) {
    return virtualGeometry();
  }
  if (m_backend) {
    const QRect screen = m_backend->currentOutputGeometry();
    if (screen.isValid()) { return screen; }
  }
  return virtualGeometry();
}

bool Application::useMultiOutputOverlays() const {
  const bool wantAll
      = m_options.allScreens || (m_settings && m_settings->captureAllScreens());
  return wantAll && m_backend
         && m_backend->capabilities().testFlag(
             CaptureBackend::CapPerOutputOverlay)
         && m_backend->outputs().size() > 1;
}

QScreen* Application::screenForOutput(const OutputInfo& output) const {
  const auto screens = QGuiApplication::screens();
  if (!output.name.isEmpty()) {
    for (QScreen* s : screens) {
      if (s && s->name() == output.name) { return s; }
    }
  }
  for (QScreen* s : screens) {
    if (s && s->geometry() == output.logicalGeometry) { return s; }
  }
  return QGuiApplication::screenAt(output.logicalGeometry.center());
}

QScreen* Application::screenForGeometry(const QRect& geometry) const {
  if (m_backend) {
    for (const OutputInfo& out : m_backend->outputs()) {
      if (out.logicalGeometry == geometry) {
        if (QScreen* s = screenForOutput(out)) { return s; }
      }
    }
  }
  for (QScreen* s : QGuiApplication::screens()) {
    if (s && s->geometry() == geometry) { return s; }
  }
  return QGuiApplication::screenAt(geometry.center());
}

Overlay* Application::activeOverlay() const {
  return m_activeOverlay ? m_activeOverlay.data() : m_overlay.get();
}

void Application::setActiveOverlay(Overlay* overlay) {
  if (!overlay) { return; }
  const bool multi = !m_extraOverlays.empty();
  m_activeOverlay  = overlay;
  if (!multi) { return; }
  if (m_overlay && m_overlay.get() != overlay) {
    m_overlay->setKeyboardGrabActive(false);
  }
  for (const auto& extra : m_extraOverlays) {
    if (extra && extra.get() != overlay) {
      extra->setKeyboardGrabActive(false);
    }
  }
  overlay->setKeyboardGrabActive(true);
}

void Application::stopAllOverlays() {
  if (m_overlay) { m_overlay->stopSelection(); }
  for (const auto& extra : m_extraOverlays) {
    if (extra) { extra->stopSelection(); }
  }
  m_multiOutputFrames.clear();
  m_activeOverlay = m_overlay.get();
}

bool Application::isAnyOverlayVisible() const {
  if (m_overlay && m_overlay->isVisible()) { return true; }
  for (const auto& extra : m_extraOverlays) {
    if (extra && extra->isVisible()) { return true; }
  }
  return false;
}

bool Application::eventFilter(QObject* watched, QEvent* event) {
  if (!event || m_forwardingKey) {
    return QObject::eventFilter(watched, event);
  }
  auto* ov = qobject_cast<Overlay*>(watched);
  if (!ov) { return QObject::eventFilter(watched, event); }

  if (event->type() == QEvent::MouseButtonPress) {
    Overlay* current = activeOverlay();
    if (!current || !current->isAnnotating()) { setActiveOverlay(ov); }
  } else if (event->type() == QEvent::KeyPress
             || event->type() == QEvent::KeyRelease) {
    Overlay* target = activeOverlay();
    if (target && target != ov && target->isVisible()) {
      QScopedValueRollback<bool> guard(m_forwardingKey, true);
      QCoreApplication::sendEvent(target, event);
      return true;
    }
  }
  return QObject::eventFilter(watched, event);
}

void Application::wireOverlay(Overlay* overlay) {
  if (!overlay) { return; }
  overlay->installEventFilter(this);

  connect(overlay, &Overlay::pointerEntered, this, [this, overlay]() {
    Overlay* current = activeOverlay();
    if (overlay->isVisible() && (!current || !current->isAnnotating())) {
      setActiveOverlay(overlay);
    }
  });
  connect(overlay,
          &Overlay::dragRectChanged,
          this,
          [this, overlay](const QRectF& logicalRect) {
            if (m_overlay && m_overlay.get() != overlay) {
              m_overlay->setPeerSelectionRect(logicalRect);
            }
            for (const auto& extra : m_extraOverlays) {
              if (extra && extra.get() != overlay) {
                extra->setPeerSelectionRect(logicalRect);
              }
            }
          });
  connect(overlay,
          &Overlay::selectionChanged,
          this,
          [this, overlay](const QRectF& logicalRect) {
            if (overlay != activeOverlay()) { return; }
            if (m_overlay && m_overlay.get() != overlay) {
              m_overlay->setPeerSelectionRect(logicalRect);
            }
            for (const auto& extra : m_extraOverlays) {
              if (extra && extra.get() != overlay) {
                extra->setPeerSelectionRect(logicalRect);
              }
            }
          });
  connect(overlay,
          &Overlay::selectionFinished,
          this,
          [this, overlay](const SelectionResult& result) {
            setActiveOverlay(overlay);
            handleSelection(result);
          });
  connect(overlay, &Overlay::selectionCancelled, this, [this]() {
    ++m_captureGeneration;
    ++m_refreshGeneration;
    m_capturePreparing = false;
    m_refreshInFlight  = false;
    if (m_recording) { m_recording->clearRecordIntent(); }
    stopAllOverlays();
    SS_INFO() << "[app] capture cancelled";
    if (isOneShot()) { QCoreApplication::exit(0); }
  });
  connect(
      overlay,
      &Overlay::annotationConfirmed,
      this,
      [this, overlay](SelectionResult result, Overlay::ConfirmAction action) {
        setActiveOverlay(overlay);
        SS_INFO()
            << "[app] in-place annotation confirmed, proceeding to capture"
            << result.logicalRect << "action="
            << (action == Overlay::ConfirmAction::Copy   ? "copy"
                : action == Overlay::ConfirmAction::Save ? "save"
                                                         : "configured");
        m_pendingSelection = result;
        m_pendingAction    = action;
        if (action == Overlay::ConfirmAction::LivePin) {
          const auto target = overlay->liveTarget();
          const auto region = overlay->liveRegion();
          stopAllOverlays();
          m_pendingAction = Overlay::ConfirmAction::Plain;
          m_pinManager->startLivePin(target, region);
          return;
        }
        if (action == Overlay::ConfirmAction::Record) {
          m_pendingAction = Overlay::ConfirmAction::Plain;
          RecordingRequest request;
          request.rect             = result.logicalRect;
          request.hasRect          = true;
          request.quitWhenFinished = isOneShot();
          QString rejectError;
          if (!m_recording->canAcceptRecordingRequest(
                  &rejectError,
                  /*allowActiveOverlay=*/true)) {
            if (m_recording->hasPendingExport()) { openSaveExport(true); }
            reportError(rejectError);
            return;
          }
          const quint64 transitionGen
              = m_recording->beginRecordTransition(request);
          dismissOverlayForLiveCapture(
              [this, result, transitionGen]() {
                const auto status
                    = m_recording->beginTransitionedRecording(transitionGen,
                                                              result);
                if (status == RecordingController::TransitionResult::Failed
                    && !m_recording->hasPendingExport()) {
                  const QString& err = m_recording->lastRecordError();
                  reportError(
                      err.isEmpty()
                          ? i18n::tr("Recording failed to start; check the "
                                     "selection, FFmpeg, and recording state.")
                          : i18n::tr("Recording failed to start: %1").arg(err));
                  if (isOneShot()) { QCoreApplication::exit(3); }
                }
              },
              /*immediateOnOffscreen=*/false,
              [this]() { m_recording->cancelRecordTransition(); });
          return;
        }
        if (action == Overlay::ConfirmAction::Ocr
            || action == Overlay::ConfirmAction::Qr
            || action == Overlay::ConfirmAction::CopyOcr) {
          const QImage selection = overlay->annotatedCapture().image;
          stopAllOverlays();
          m_pendingAction = Overlay::ConfirmAction::Plain;
          if (action == Overlay::ConfirmAction::Qr) {
            m_recognition->startQr(selection);
          } else if (action == Overlay::ConfirmAction::CopyOcr) {
            m_recognition->copyOcr(selection);
          } else {
            m_recognition->startOcr(selection, true);
          }
          return;
        }
        if (action == Overlay::ConfirmAction::Print) {
          const QImage selection = overlay->annotatedCapture().image;
          stopAllOverlays();
          m_pendingAction = Overlay::ConfirmAction::Plain;
          showPrintPreviewDialog(selection, nullptr);
          return;
        }
        if (action == Overlay::ConfirmAction::Scroll) {
          m_pendingAction = Overlay::ConfirmAction::Plain;
          dismissOverlayForLiveCapture(
              [this, result]() { m_recording->startScrollCapture(result); });
          return;
        }
        ++m_refreshGeneration;
        m_refreshInFlight = false;
        finishSelectionPhase();
      });
  connect(overlay, &Overlay::annotationCancelled, this, [this]() {
    ++m_captureGeneration;
    ++m_refreshGeneration;
    m_capturePreparing    = false;
    m_refreshInFlight     = false;
    m_quickCopyMode       = false;
    m_pendingPresetSize   = {};
    m_presetConfirmAction = Overlay::ConfirmAction::Plain;
    stopAllOverlays();
    SS_INFO() << "[app] capture cancelled (annotation phase)";
    if (isOneShot()) { QCoreApplication::exit(0); }
  });
  connect(overlay,
          &Overlay::refreshFrameRequested,
          this,
          &Application::refreshOverlayFrame);
  connect(overlay,
          &Overlay::refreshCancelRequested,
          this,
          &Application::cancelPendingRefresh);
  connect(overlay, &Overlay::includeCursorToggled, this, [this](bool include) {
    m_settings->setCaptureIncludeCursor(include);
    if (m_backend) { m_backend->setIncludeCursor(include); }
    if (m_overlay) { m_overlay->setIncludeCursor(include); }
    for (const auto& extra : m_extraOverlays) {
      if (extra) { extra->setIncludeCursor(include); }
    }
    refreshOverlayFrame();
  });
  connect(overlay,
          &Overlay::toggleAllScreensRequested,
          this,
          &Application::toggleAllScreensCapture);
}

CaptureImage Application::composeMultiOutputRect(
    const QRectF& logicalRect) const {
  CaptureImage result;
  if (logicalRect.width() <= 0.0 || logicalRect.height() <= 0.0
      || m_multiOutputFrames.isEmpty()) {
    result.error = i18n::tr("Frozen selection image is empty");
    return result;
  }

  double targetScale = 1.0;
  bool   anyHit      = false;
  for (const OutputFrame& frame : m_multiOutputFrames) {
    if (!frame.capture.ok()) { continue; }
    const QRectF inter
        = logicalRect.intersected(QRectF(frame.output.logicalGeometry));
    if (inter.width() > 0.0 && inter.height() > 0.0) {
      anyHit         = true;
      const double s = frame.capture.scale > 0.0 ? frame.capture.scale
                                                 : frame.output.scale;
      if (s > targetScale) { targetScale = s; }
    }
  }
  if (!anyHit) {
    result.error
        = i18n::tr("Requested rectangle is empty or completely off-screen");
    return result;
  }

  const int physW = qMax(1, qRound(logicalRect.width() * targetScale));
  const int physH = qMax(1, qRound(logicalRect.height() * targetScale));
  QImage    canvas(physW, physH, QImage::Format_ARGB32_Premultiplied);
  canvas.fill(Qt::transparent);

  QPainter painter(&canvas);
  painter.setCompositionMode(QPainter::CompositionMode_Source);
  for (const OutputFrame& frame : m_multiOutputFrames) {
    if (!frame.capture.ok()) { continue; }
    const QRectF outRect(frame.output.logicalGeometry);
    const QRectF inter = logicalRect.intersected(outRect);
    if (inter.width() <= 0.0 || inter.height() <= 0.0) { continue; }
    const double srcScale
        = frame.capture.scale > 0.0 ? frame.capture.scale : 1.0;
    const QRectF relSrc  = inter.translated(-outRect.topLeft());
    const int    sx1     = qRound(relSrc.left() * srcScale);
    const int    sy1     = qRound(relSrc.top() * srcScale);
    const int    sx2     = qMax(sx1 + 1, qRound(relSrc.right() * srcScale));
    const int    sy2     = qMax(sy1 + 1, qRound(relSrc.bottom() * srcScale));
    const QRect  srcRect = QRect(sx1, sy1, sx2 - sx1, sy2 - sy1)
                               .intersected(frame.capture.image.rect());
    if (srcRect.isEmpty()) { continue; }

    const QRectF relDst = inter.translated(-logicalRect.topLeft());
    const int    dx1    = qRound(relDst.left() * targetScale);
    const int    dy1    = qRound(relDst.top() * targetScale);
    const int    dx2    = qMax(dx1 + 1, qRound(relDst.right() * targetScale));
    const int    dy2    = qMax(dy1 + 1, qRound(relDst.bottom() * targetScale));
    const QRect  dstRect(dx1, dy1, dx2 - dx1, dy2 - dy1);
    painter.setRenderHint(QPainter::SmoothPixmapTransform,
                          !qFuzzyCompare(srcScale, targetScale));
    painter.drawImage(dstRect, frame.capture.image, srcRect);
  }
  painter.end();

  result.image = canvas;
  result.scale = targetScale;
  return result;
}

void Application::positionOverlay(const QRect&        geometry,
                                  QVector<WindowInfo> windows) {
  for (const auto& extra : m_extraOverlays) {
    if (extra) { extra->stopSelection(); }
  }
  m_multiOutputFrames.clear();
  m_activeOverlay = m_overlay.get();
  m_overlay->setExternalCaptureProvider(nullptr);
  m_overlay->setPassiveSibling(false);
  m_overlay->setPeerSelectionRect({});

  const bool singleOutput = !(
      m_options.allScreens || (m_settings && m_settings->captureAllScreens()));
  if (singleOutput && m_backend
      && m_backend->capabilities().testFlag(
          CaptureBackend::CapPerOutputOverlay)) {
    if (QScreen* s = screenForGeometry(geometry)) {
      m_overlay->setTargetScreen(s);
    }
    for (auto& w : windows) {
      w.frameGeometry = w.frameGeometry.intersected(QRectF(geometry));
    }
    windows.removeIf(
        [](const WindowInfo& w) { return w.frameGeometry.isEmpty(); });
  }
  m_overlay->setVirtualGeometry(geometry);
  m_overlay->setWindows(windows);
}

void Application::startRecordOverlay(const QVector<WindowInfo>& windows) {
  if (!useMultiOutputOverlays()) {
    m_overlay->setIntent(Overlay::Intent::Record);
    m_overlay->setAnnotationEnabled(false);
    positionOverlay(interactiveGeometry(), windows);
    m_overlay->startSelection();
    return;
  }

  const QVector<OutputInfo> outputs = m_backend->outputs();
  while (int(m_extraOverlays.size()) < outputs.size() - 1) {
    auto extra = std::make_unique<Overlay>();
    wireOverlay(extra.get());
    m_extraOverlays.push_back(std::move(extra));
  }
  for (int i = outputs.size() - 1; i < int(m_extraOverlays.size()); ++i) {
    m_extraOverlays[size_t(i)]->stopSelection();
  }
  m_multiOutputFrames.clear();
  const QRect currentGeo = m_backend->currentOutputGeometry();
  Overlay*    initial    = m_overlay.get();
  for (int i = 0; i < outputs.size(); ++i) {
    Overlay* ov
        = (i == 0) ? m_overlay.get() : m_extraOverlays[size_t(i - 1)].get();
    ov->setIntent(Overlay::Intent::Record);
    ov->setAnnotationEnabled(false);
    ov->setExternalCaptureProvider(nullptr);
    if (QScreen* s = screenForOutput(outputs[i])) { ov->setTargetScreen(s); }
    QVector<WindowInfo> outWindows = windows;
    for (auto& w : outWindows) {
      w.frameGeometry
          = w.frameGeometry.intersected(QRectF(outputs[i].logicalGeometry));
    }
    outWindows.removeIf(
        [](const WindowInfo& w) { return w.frameGeometry.isEmpty(); });
    ov->setVirtualGeometry(outputs[i].logicalGeometry);
    ov->setWindows(outWindows);
    if (outputs[i].logicalGeometry == currentGeo) { initial = ov; }
  }
  for (int i = 0; i < outputs.size(); ++i) {
    Overlay* ov
        = (i == 0) ? m_overlay.get() : m_extraOverlays[size_t(i - 1)].get();
    ov->startSelection({}, ov == initial);
  }
  setActiveOverlay(initial);
}

void Application::startMultiOutputCapture(quint64                    generation,
                                          const QVector<OutputInfo>& outputs,
                                          const QVector<WindowInfo>& windows,
                                          bool synthCursor) {
  struct PendingState {
    QVector<OutputFrame> frames;
    int                  remaining = 0;
    bool                 failed    = false;
    QString              error;
  };
  auto state       = std::make_shared<PendingState>();
  state->remaining = outputs.size();
  state->frames.resize(outputs.size());
  for (int i = 0; i < outputs.size(); ++i) {
    state->frames[i].output = outputs[i];
  }

  const QPoint                globalCursor = QCursor::pos();
  const QPointer<Application> guard(this);
  for (int i = 0; i < outputs.size(); ++i) {
    const OutputInfo out = outputs[i];
    m_backend->captureRect(
        QRectF(out.logicalGeometry),
        [guard, generation, state, i, windows, globalCursor, synthCursor](
            const CaptureImage& image) {
          if (!guard || guard->m_captureGeneration != generation) { return; }
          if (!image.ok() && !state->failed) {
            state->failed = true;
            state->error  = image.error;
          }
          state->frames[i].capture = image;
          if (--state->remaining > 0) { return; }

          guard->m_capturePreparing = false;
          if (state->failed) {
            guard->finishCapture({{}, 1.0, state->error});
            return;
          }

          guard->m_multiOutputFrames = state->frames;
          const int count            = guard->m_multiOutputFrames.size();
          while (int(guard->m_extraOverlays.size()) < count - 1) {
            auto extra = std::make_unique<Overlay>();
            guard->wireOverlay(extra.get());
            guard->m_extraOverlays.push_back(std::move(extra));
          }
          for (int k = count - 1; k < int(guard->m_extraOverlays.size()); ++k) {
            guard->m_extraOverlays[size_t(k)]->stopSelection();
          }

          const bool inplaceAnnotate
              = qEnvironmentVariable("PINPIX_INPLACE_ANNOTATE")
                != QLatin1String("0");
          const bool includeCursor
              = guard->m_options.includeCursor
                || guard->m_settings->captureIncludeCursor();
          const bool liveAvail
              = guard->m_backend->supportsIsolatedWindowCapture();
          const QRect currentGeo = guard->m_backend->currentOutputGeometry();
          Overlay*    initial    = guard->m_overlay.get();

          auto provider = [guard](const QRectF& logicalRect) -> CaptureImage {
            return guard ? guard->composeMultiOutputRect(logicalRect)
                         : CaptureImage{};
          };

          for (int k = 0; k < count; ++k) {
            const OutputFrame& frame = guard->m_multiOutputFrames[k];
            Overlay* ov = (k == 0)
                              ? guard->m_overlay.get()
                              : guard->m_extraOverlays[size_t(k - 1)].get();
            ov->setIntent(Overlay::Intent::Screenshot);
            ov->setAnnotationEnabled(inplaceAnnotate);
            ov->setDetection({guard->m_settings->detectionMode(),
                              guard->m_settings->detectionMargin(),
                              guard->m_settings->accessibleDetection()});
            ov->setAlignmentGuidesEnabled(
                guard->m_settings->showAlignmentGuides());
            ov->setRuleOfThirdsEnabled(guard->m_settings->showRuleOfThirds());
            ov->setColorFormatTemplate(
                guard->m_settings->colorFormatTemplate());
            ov->setIncludeCursor(includeCursor);
            ov->setCaptureStyle(guard->m_settings->defaultCaptureStyle());
            ov->setPresetSize(guard->m_pendingPresetSize);
            ov->setLivePinAvailable(liveAvail);
            ov->setExternalCaptureProvider(provider);
            if (QScreen* s = guard->screenForOutput(frame.output)) {
              ov->setTargetScreen(s);
            }
            QVector<WindowInfo> outWindows = windows;
            for (auto& w : outWindows) {
              w.frameGeometry = w.frameGeometry.intersected(
                  QRectF(frame.output.logicalGeometry));
            }
            outWindows.removeIf(
                [](const WindowInfo& w) { return w.frameGeometry.isEmpty(); });
            ov->setVirtualGeometry(frame.output.logicalGeometry);
            ov->setWindows(outWindows);
            ov->setSyntheticCursorPos(
                synthCursor ? QPointF(globalCursor
                                      - frame.output.logicalGeometry.topLeft())
                            : QPointF(-1.0, -1.0));
            if (frame.output.logicalGeometry == currentGeo) { initial = ov; }
          }
          guard->m_pendingPresetSize = {};

          for (int k = 0; k < count; ++k) {
            Overlay* ov = (k == 0)
                              ? guard->m_overlay.get()
                              : guard->m_extraOverlays[size_t(k - 1)].get();
            ov->startSelection(guard->m_multiOutputFrames[k].capture,
                               ov == initial);
          }
          guard->setActiveOverlay(initial);
          QString excludeError;
          guard->m_selfExclusion
              = guard->m_backend->excludeOwnWindows(true, &excludeError);
          SS_INFO() << "[app] multi-output frozen frames captured for" << count
                    << "outputs; active=" << initial->diagnostics();
        });
  }
}

void Application::startDelayedCapture(int seconds) {
  startDelayedAction(seconds, [this]() { startCapture(); });
}

void Application::startDelayedAction(int                   seconds,
                                     std::function<void()> action) {
  // The countdown and the scroll controls share one surface. Never replace
  // an active capture's only Done button with a delayed capture countdown.
  if (seconds > 0 && m_recording && m_recording->isScrolling()) {
    SS_INFO() << "[app] ignoring delayed capture during scrolling capture";
    return;
  }
  cancelDelayedCapture();
  const int sec = qBound(0, seconds, 60);
  if (sec <= 0) {
    if (action) { action(); }
    return;
  }
  m_captureDelayRemaining = sec;
  m_captureDelayAction    = std::move(action);
  // Use the built-in cancellable countdown bar instead of desktop notifications
  // (Plasma notifications linger in 3s delayed shots).
  if (m_recordingIndicator) { m_recordingIndicator->showCaptureCountdown(sec); }
  if (sec == 1) {
    m_captureDelayHideTimer.start(680);
    m_captureDelayFireTimer.start(1000);
  } else {
    m_captureDelayTimer.start();
  }
}

void Application::cancelDelayedCapture() {
  const bool active
      = m_captureDelayTimer.isActive() || m_captureDelayHideTimer.isActive()
        || m_captureDelayFireTimer.isActive() || m_captureDelayRemaining > 0;
  m_captureDelayTimer.stop();
  m_captureDelayHideTimer.stop();
  m_captureDelayFireTimer.stop();
  m_captureDelayRemaining = 0;
  m_captureDelayAction    = nullptr;
  if (active) {
    if (m_recordingIndicator) { m_recordingIndicator->hideIndicator(); }
    SS_INFO() << "[app] delayed capture cancelled";
    QTextStream(stdout) << "CAPTURE_DELAY_CANCELLED\n";
    QTextStream(stdout).flush();
  }
}

void Application::openCustomCaptureDialog() {
  auto* dialog = new CapturePresetDialog(nullptr);
  dialog->setAttribute(Qt::WA_DeleteOnClose, true);
  connect(dialog,
          &CapturePresetDialog::captureRequested,
          this,
          &Application::runCapturePreset);
  dialog->show();
  dialog->raise();
  dialog->activateWindow();
}

void Application::runCapturePreset(const CapturePreset& preset) {
  auto actionFromName = [](const QString& name) {
    if (name == QLatin1String("copy")) { return Overlay::ConfirmAction::Copy; }
    if (name == QLatin1String("pin")) { return Overlay::ConfirmAction::Pin; }
    if (name == QLatin1String("save")) { return Overlay::ConfirmAction::Save; }
    if (name == QLatin1String("quickSave")) {
      return Overlay::ConfirmAction::QuickSave;
    }
    return Overlay::ConfirmAction::Plain;
  };
  m_presetConfirmAction = actionFromName(preset.action);

  auto launch = [this, preset]() {
    if (preset.usePosition) {
      if (!m_backend) { return; }
      SelectionResult sel;
      sel.mode              = SelectionMode::Rect;
      sel.logicalRect       = QRectF(preset.position, preset.size);
      sel.style             = m_settings->defaultCaptureStyle();
      m_pendingSelection    = sel;
      m_pendingAction       = m_presetConfirmAction;
      m_presetConfirmAction = Overlay::ConfirmAction::Plain;
      if (m_pendingAction == Overlay::ConfirmAction::Plain) {
        m_overlay->setAnnotationEnabled(true);
        m_overlay->setCaptureStyle(sel.style);
        const QRect geometry = interactiveGeometry();
        m_backend->refresh();
        const auto                  windows = m_backend->windows();
        const QPointer<Application> guard(this);
        m_backend->captureRect(
            geometry,
            [guard, sel, windows, geometry](const CaptureImage& img) {
              if (!guard || !img.ok()) { return; }
              guard->positionOverlay(geometry, windows);
              guard->m_overlay->beginAnnotating(sel, img.image, img.scale);
            });
      } else {
        performCapture();
      }
      return;
    }
    m_pendingPresetSize = preset.lockSizeDrag ? preset.size : QSize();
    startCapture();
  };

  if (preset.delaySeconds > 0) {
    startDelayedAction(preset.delaySeconds, launch);
  } else {
    launch();
  }
}

void Application::cancelPendingRefresh() {
  ++m_refreshGeneration;
  m_refreshInFlight = false;
  if (m_overlay && m_overlay->isBlanked()) { m_overlay->restoreFromBlank(); }
  for (const auto& extra : m_extraOverlays) {
    if (extra && extra->isBlanked()) { extra->restoreFromBlank(); }
  }
}

void Application::dismissOverlayForLiveCapture(std::function<void()> next,
                                               bool immediateOnOffscreen,
                                               std::function<void()> onCancel) {
  ++m_refreshGeneration;
  m_refreshInFlight        = false;
  const quint64 generation = m_captureGeneration;
  const bool    offscreen
      = QGuiApplication::platformName() == QLatin1String("offscreen");
  if (offscreen) {
    stopAllOverlays();
    if (immediateOnOffscreen) {
      if (next) { next(); }
    } else {
      const QPointer<Application> guard(this);
      QTimer::singleShot(0,
                         this,
                         [guard,
                          generation,
                          next     = std::move(next),
                          onCancel = std::move(onCancel)]() {
                           if (!guard) { return; }
                           if (guard->m_captureGeneration == generation) {
                             if (next) { next(); }
                           } else if (onCancel) {
                             onCancel();
                           }
                         });
    }
    return;
  }
  // Commit a fully transparent frame before stopSelection() so KWin
  // fadingpopups fades transparent pixels instead of the selection box,
  // avoiding first-frame ghosts in Ctrl+L,
  // --scroll-capture, and interactive recording.
  if (m_overlay && m_overlay->isVisible()) { m_overlay->blankSurfaceForHide(); }
  for (const auto& extra : m_extraOverlays) {
    if (extra && extra->isVisible()) { extra->blankSurfaceForHide(); }
  }
  const QPointer<Application> guard(this);
  QTimer::singleShot(120,
                     this,
                     [guard,
                      generation,
                      next     = std::move(next),
                      onCancel = std::move(onCancel)]() mutable {
                       if (!guard) { return; }
                       if (guard->m_captureGeneration != generation) {
                         if (onCancel) { onCancel(); }
                         return;
                       }
                       guard->stopAllOverlays();
                       QTimer::singleShot(
                           280,
                           guard.data(),
                           [guard,
                            generation,
                            next     = std::move(next),
                            onCancel = std::move(onCancel)]() {
                             if (!guard) { return; }
                             if (guard->m_captureGeneration == generation) {
                               if (next) { next(); }
                             } else if (onCancel) {
                               onCancel();
                             }
                           });
                     });
}

void Application::refreshOverlayFrame() {
  Overlay* active = activeOverlay();
  if (!m_backend || !active || !isAnyOverlayVisible() || m_refreshInFlight) {
    return;
  }
  m_refreshInFlight = true;
  const bool offscreen
      = QGuiApplication::platformName() == QLatin1String("offscreen");
  const quint64               captureGen = m_captureGeneration;
  const quint64               refreshGen = ++m_refreshGeneration;
  const QPointer<Application> guard(this);

  if (!m_multiOutputFrames.isEmpty()) {
    const bool stayMapped = !offscreen && active->layerShellApplied();
    auto       doMulti    = [guard, captureGen, refreshGen, stayMapped]() {
      if (!guard || guard->m_captureGeneration != captureGen
          || guard->m_refreshGeneration != refreshGen || !guard->m_backend) {
        return;
      }
      const int count = guard->m_multiOutputFrames.size();
      auto      rem   = std::make_shared<int>(count);
      for (int i = 0; i < count; ++i) {
        const QRect outRect
            = guard->m_multiOutputFrames[i].output.logicalGeometry;
        guard->m_backend->captureRect(
            QRectF(outRect),
            [guard, captureGen, refreshGen, stayMapped, i, rem](
                const CaptureImage& img) {
              if (!guard || guard->m_captureGeneration != captureGen
                  || guard->m_refreshGeneration != refreshGen) {
                return;
              }
              if (i < guard->m_multiOutputFrames.size() && img.ok()) {
                guard->m_multiOutputFrames[i].capture = img;
                Overlay* ov = (i == 0) ? guard->m_overlay.get()
                                       : guard->m_extraOverlays[i - 1].get();
                if (ov) { ov->updateFrozenFrameInPlace(img.image, img.scale); }
              }
              if (--(*rem) > 0) { return; }
              guard->m_refreshInFlight = false;
              for (int k = 0; k < guard->m_multiOutputFrames.size(); ++k) {
                Overlay* ov = (k == 0) ? guard->m_overlay.get()
                                       : guard->m_extraOverlays[k - 1].get();
                if (!ov) { continue; }
                if (stayMapped) {
                  ov->restoreFromBlank();
                } else {
                  ov->restoreVisibility();
                }
              }
              guard->setActiveOverlay(guard->activeOverlay());
            });
      }
    };
    if (offscreen) {
      for (int k = 0; k < m_multiOutputFrames.size(); ++k) {
        Overlay* ov = (k == 0) ? m_overlay.get() : m_extraOverlays[k - 1].get();
        if (ov) { ov->temporarilyHide(); }
      }
      QTimer::singleShot(0, this, doMulti);
    } else if (stayMapped) {
      for (int k = 0; k < m_multiOutputFrames.size(); ++k) {
        Overlay* ov = (k == 0) ? m_overlay.get() : m_extraOverlays[k - 1].get();
        if (ov) { ov->blankSurfaceForRefresh(); }
      }
      QTimer::singleShot(120, this, doMulti);
    } else {
      for (int k = 0; k < m_multiOutputFrames.size(); ++k) {
        Overlay* ov = (k == 0) ? m_overlay.get() : m_extraOverlays[k - 1].get();
        if (ov) { ov->blankSurfaceForHide(); }
      }
      QTimer::singleShot(120, this, [guard, captureGen, refreshGen, doMulti]() {
        if (!guard || guard->m_captureGeneration != captureGen
            || guard->m_refreshGeneration != refreshGen) {
          return;
        }
        for (int k = 0; k < guard->m_multiOutputFrames.size(); ++k) {
          Overlay* ov = (k == 0) ? guard->m_overlay.get()
                                 : guard->m_extraOverlays[k - 1].get();
          if (ov) { ov->temporarilyHide(); }
        }
        QTimer::singleShot(260, guard.data(), doMulti);
      });
    }
    return;
  }

  const QRect geometry   = active->geometry();
  const bool  stayMapped = !offscreen && active->layerShellApplied();
  auto doCapture = [guard, captureGen, refreshGen, geometry, stayMapped]() {
    if (!guard) { return; }
    if (guard->m_captureGeneration != captureGen
        || guard->m_refreshGeneration != refreshGen || !guard->m_backend) {
      return;
    }
    guard->m_backend->captureRect(
        QRectF(geometry),
        [guard, captureGen, refreshGen, stayMapped](const CaptureImage& img) {
          if (!guard) { return; }
          if (guard->m_captureGeneration != captureGen
              || guard->m_refreshGeneration != refreshGen) {
            return;
          }
          guard->m_refreshInFlight = false;
          if (img.ok()) {
            guard->m_overlay->updateFrozenFrameInPlace(img.image, img.scale);
          }
          if (stayMapped) {
            guard->m_overlay->restoreFromBlank();
          } else {
            guard->m_overlay->restoreVisibility();
          }
        });
  };
  if (offscreen) {
    m_overlay->temporarilyHide();
    QTimer::singleShot(0, this, doCapture);
  } else if (stayMapped) {
    // Keep the wlr-layer-shell overlay mapped with exclusive keyboard focus and
    // commit a transparent frame: avoids KWin fadingpopups fade-out and
    // prevents stop keys (e.g. Shift+F5) from leaking to underlying windows
    // during recapture.
    m_overlay->blankSurfaceForRefresh();
    QTimer::singleShot(120, this, doCapture);
  } else {
    // Non-layer-shell environments (X11, GNOME xdg_toplevel fullscreen) commit
    // a transparent frame before hiding.
    m_overlay->blankSurfaceForHide();
    QTimer::singleShot(120, this, [guard, captureGen, refreshGen, doCapture]() {
      if (!guard || guard->m_captureGeneration != captureGen
          || guard->m_refreshGeneration != refreshGen) {
        return;
      }
      guard->m_overlay->temporarilyHide();
      QTimer::singleShot(260, guard.data(), doCapture);
    });
  }
}

void Application::toggleAllScreensCapture() {
  const bool next = !m_settings->captureAllScreens();
  m_settings->setCaptureAllScreens(next);
  m_options.allScreens = next;
  if (!isAnyOverlayVisible() || !m_backend || m_refreshInFlight) { return; }
  dismissOverlayForLiveCapture(
      [this, next]() {
        SS_INFO() << "[app] capture scope switched:"
                  << (next ? "all screens" : "current screen");
        startCapture();
      },
      /*immediateOnOffscreen=*/true);
}

void Application::startCapture() {
  // Hotkey, forwarded --capture, tray and floating ball all enter here.
  if (m_recording->isScrolling()) {
    m_quickCopyMode       = false;
    m_pendingPresetSize   = {};
    m_presetConfirmAction = Overlay::ConfirmAction::Plain;
    m_recording->handleIndicatorStop();
    return;
  }
  if (!m_backend || !m_backendError.isEmpty()) {
    SS_WARN() << "[app] cannot start capture:" << m_backendError;
    if (m_tray) { reportError(m_backendError); }
    QTextStream(stdout) << "CAPTURE_ERROR " << m_backendError << "\n";
    return;
  }
  if (m_capturePreparing || isAnyOverlayVisible()) { return; }
  m_capturePreparing       = true;
  const quint64 generation = ++m_captureGeneration;
  m_recording->clearRecordIntent();
  m_pendingAction = Overlay::ConfirmAction::Plain;
  m_overlay->setIntent(Overlay::Intent::Screenshot);
  const bool inplaceAnnotate
      = qEnvironmentVariable("PINPIX_INPLACE_ANNOTATE") != QLatin1String("0");
  m_overlay->setAnnotationEnabled(inplaceAnnotate);
  m_overlay->setDetection({m_settings->detectionMode(),
                           m_settings->detectionMargin(),
                           m_settings->accessibleDetection()});
  m_overlay->setAlignmentGuidesEnabled(m_settings->showAlignmentGuides());
  m_overlay->setRuleOfThirdsEnabled(m_settings->showRuleOfThirds());
  m_overlay->setColorFormatTemplate(m_settings->colorFormatTemplate());
  const bool includeCursor
      = m_options.includeCursor || m_settings->captureIncludeCursor();
  m_overlay->setIncludeCursor(includeCursor);
  m_overlay->setCaptureStyle(m_settings->defaultCaptureStyle());
  const bool synthCursor
      = includeCursor
        && !m_backend->capabilities().testFlag(CaptureBackend::CapCursorOption);
  m_backend->setIncludeCursor(includeCursor);
  m_backend->refresh();
  if (generation != m_captureGeneration) { return; }
  const QVector<WindowInfo> windows = m_backend->windows();
  if (useMultiOutputOverlays()) {
    startMultiOutputCapture(generation,
                            m_backend->outputs(),
                            windows,
                            synthCursor);
    return;
  }
  m_overlay->setPresetSize(m_pendingPresetSize);
  m_pendingPresetSize                     = {};
  const QRect                 geometry    = interactiveGeometry();
  const QPointF               cursorLocal = QCursor::pos() - geometry.topLeft();
  const QPointer<Application> guard(this);
  // Capture before showing or focusing the overlay. Popups can disappear as
  // soon as it takes keyboard focus; selection and export must use this frame.
  m_backend->captureRect(
      geometry,
      [guard, generation, windows, geometry, cursorLocal, synthCursor](
          const CaptureImage& image) {
        if (!guard || guard->m_captureGeneration != generation) { return; }
        guard->m_capturePreparing = false;
        if (!image.ok()) {
          guard->finishCapture(image);
          return;
        }
        guard->positionOverlay(geometry, windows);
        guard->m_overlay->setSyntheticCursorPos(
            synthCursor ? cursorLocal : QPointF(-1.0, -1.0));
        guard->m_overlay->setLivePinAvailable(
            guard->m_backend->supportsIsolatedWindowCapture());
        guard->m_overlay->startSelection(image);
        QString excludeError;
        guard->m_selfExclusion
            = guard->m_backend->excludeOwnWindows(true, &excludeError);
        SS_INFO() << "[app] frozen frame captured; selection started with"
                  << windows.size() << "windows;"
                  << guard->m_overlay->diagnostics();
      });
}

void Application::handleSelection(const SelectionResult& result) {
  if (m_recording->isRecordIntent()) {
    const quint64 transitionGen = m_recording->beginRecordTransition();
    dismissOverlayForLiveCapture(
        [this, result, transitionGen]() {
          const auto status
              = m_recording->beginTransitionedRecording(transitionGen, result);
          if (status == RecordingController::TransitionResult::Failed) {
            if (isOneShot()) {
              QCoreApplication::exit(3);
            } else {
              const QString& err = m_recording->lastRecordError();
              reportError(
                  err.isEmpty()
                      ? i18n::tr("Recording failed to start; check the "
                                 "selection and FFmpeg.")
                      : i18n::tr("Recording failed to start: %1").arg(err));
            }
          }
        },
        /*immediateOnOffscreen=*/true,
        [this]() { m_recording->cancelRecordTransition(); });
    return;
  }
  if (m_options.scrollCapture) {
    dismissOverlayForLiveCapture(
        [this, result]() { m_recording->startScrollCapture(result); });
    return;
  }
  m_pendingSelection = result;
  Overlay* ov        = activeOverlay();

  if (ov->hasFrozenFrame()) {
    if (m_overlay && m_overlay.get() != ov) {
      m_overlay->setPassiveSibling(true);
      m_overlay->setPeerSelectionRect(result.logicalRect);
    }
    for (const auto& extra : m_extraOverlays) {
      if (extra && extra.get() != ov) {
        extra->setPassiveSibling(true);
        extra->setPeerSelectionRect(result.logicalRect);
      }
    }
    ov->setPassiveSibling(false);
    ov->setPeerSelectionRect({});
    ov->beginAnnotating(result);
    setActiveOverlay(ov);
    if (m_quickCopyMode) {
      m_quickCopyMode = false;
      m_pendingAction = Overlay::ConfirmAction::Copy;
      finishSelectionPhase();
      return;
    }
    if (m_presetConfirmAction != Overlay::ConfirmAction::Plain) {
      m_pendingAction       = m_presetConfirmAction;
      m_presetConfirmAction = Overlay::ConfirmAction::Plain;
      finishSelectionPhase();
      return;
    }
    if (!ov->annotationEnabled()) { finishSelectionPhase(); }
    return;
  }

  if (ov->annotationEnabled()) {
    enterAnnotationPhase();
    return;
  }
  finishSelectionPhase();
}

void Application::enterAnnotationPhase() {
  Overlay* ov = activeOverlay();
  if (ov->hasFrozenFrame()) {
    ov->beginAnnotating(m_pendingSelection);
    return;
  }
  const bool selfExcluded = m_selfExclusion;
  if (!selfExcluded) { ov->hide(); }

  const int     delayMs    = selfExcluded ? 0 : 250;
  const quint64 generation = m_captureGeneration;
  QTimer::singleShot(delayMs, this, [this, generation]() {
    if (generation != m_captureGeneration) { return; }
    if (!m_backend) {
      finishSelectionPhase();
      return;
    }
    const QRect geometry = interactiveGeometry();
    SS_INFO() << "[app] capturing frozen frame" << geometry
              << "selfExclusion=" << m_selfExclusion;
    const QPointer<Application> guard(this);
    m_backend->captureRect(
        QRectF(geometry),
        [guard, generation](const CaptureImage& image) {
          if (!guard || guard->m_captureGeneration != generation) { return; }
          if (!image.ok()) {
            SS_WARN() << "[app] frozen frame capture failed; falling back to "
                         "direct capture:"
                      << image.error;
            guard->finishSelectionPhase();
            return;
          }
          guard->activeOverlay()->beginAnnotating(guard->m_pendingSelection,
                                                  image.image,
                                                  image.scale);
        });
  });
}

void Application::finishSelectionPhase() {
  Overlay* ov = activeOverlay();
  if (ov->isAnnotating()) {
    const auto         content = ov->layeredCapture();
    const CaptureImage image   = ov->annotatedCapture();
    m_lastAnchorRect           = m_pendingSelection.logicalRect.toAlignedRect();
    const int count            = ov->document().count();
    stopAllOverlays();
    if (count > 0) {
      QTextStream(stdout) << "ANNOTATED count=" << count
                          << " size=" << image.image.width() << "x"
                          << image.image.height() << "\n";
    }
    finishCapture(image, content);
    return;
  }
  dismissOverlayForLiveCapture([this]() { performCapture(); });
}

void Application::performCapture() {
  if (!m_backend) { return; }
  const SelectionResult result = m_pendingSelection;
  if (result.mode == SelectionMode::Window) {
    m_lastAnchorRect = result.window.frameGeometry.toAlignedRect();
    SS_INFO() << "[app] capturing window" << result.window.id
              << result.window.title;
    m_backend->captureWindow(result.window, [this](const CaptureImage& image) {
      finishCapture(image);
    });
  } else {
    m_lastAnchorRect = result.logicalRect.toAlignedRect();
    SS_INFO() << "[app] capturing region" << result.logicalRect;
    m_backend->captureRect(
        result.logicalRect,
        [this](const CaptureImage& image) { finishCapture(image); });
  }
}

void Application::finishCapture(const CaptureImage& image,
                                const LayeredImage& content) {
  QTextStream out(stdout);
  if (!image.ok()) {
    SS_WARN() << "[app] capture failed:" << image.error;
    out << "CAPTURE_ERROR " << image.error << "\n";
    out.flush();
    if (isOneShot()) { QCoreApplication::exit(3); }
    return;
  }

  m_lastImage   = image.image;
  m_lastContent = content.isNull() ? LayeredImage::flat(m_lastImage) : content;
  if (content.isNull() && image.scale > 0.) {
    m_lastContent.scale = image.scale;
  }
  if (!isOneShot()) { m_history->addLayered(m_lastContent, m_lastImage); }

  const QImage& result = m_lastImage;

  const Overlay::ConfirmAction action = m_pendingAction;
  m_pendingAction                     = Overlay::ConfirmAction::Plain;

  const bool wantsCopy = !m_options.noCopy
                         && (action == Overlay::ConfirmAction::Copy
                             || (action == Overlay::ConfirmAction::Plain
                                 && m_settings->copyAfterCapture()));
  // In one-shot CLI mode on a real display session, writing to QClipboard
  // would clobber existing clipboard contents and vanish upon process exit;
  // require a persistent clipboard tool instead.
  const bool requirePersistentCopy
      = isOneShot()
        && QGuiApplication::platformName() != QLatin1String("offscreen");
  QString copyError;
  bool    copied = false;
  if (wantsCopy) {
    copied = Clipboard::copyImage(result, &copyError, requirePersistentCopy);
    if (copied) { copyError.clear(); }
  }
  m_lastCopyRequested = wantsCopy;
  m_lastCopySucceeded = copied;

  QString savedPath = m_options.saveTo;
  QString saveError;
  if (savedPath.isEmpty()
      && (action == Overlay::ConfirmAction::QuickSave
          || (action != Overlay::ConfirmAction::Save
              && action != Overlay::ConfirmAction::Pin
              && m_settings->autoSaveAfterCapture()))) {
    savedPath = m_settings->defaultSavePath();
  }
  if (!savedPath.isEmpty()
      && !Settings::saveImage(savedPath,
                              result,
                              &saveError,
                              m_settings->exportQuality())) {
    SS_WARN() << "[app] save failed:" << saveError;
    savedPath.clear();
  }
  if (!isOneShot() && m_settings->autoBackupEnabled()) {
    const QString trigger
        = action == Overlay::ConfirmAction::Copy   ? QStringLiteral("copy")
          : action == Overlay::ConfirmAction::Save ? QStringLiteral("save")
          : action == Overlay::ConfirmAction::Pin  ? QStringLiteral("pin")
          : action == Overlay::ConfirmAction::QuickSave
              ? QStringLiteral("quickSave")
              : QStringLiteral("plain");
    m_settings->performAutoBackup(result, trigger);
  }
  m_lastSavedPath = savedPath;
  if (m_saveExport) {
    m_saveExport->setScreenshot(m_lastImage, m_lastSavedPath);
  }
  if (!saveError.isEmpty()) {
    out << "SAVE_ERROR " << saveError << "\n";
    out.flush();
    if (!m_options.saveTo.isEmpty()) {
      if (m_options.capture || m_options.scrollCapture) {
        QCoreApplication::exit(4);
      }
      return;
    }
    if (m_tray) { reportError(saveError); }
  }

  const bool wantsEditor
      = action == Overlay::ConfirmAction::Editor || m_options.openEditor
        || (m_options.saveTo.isEmpty() && m_settings->openEditorAfterCapture());
  const bool scripted = !m_options.saveTo.isEmpty();

  if (action == Overlay::ConfirmAction::Save && !scripted) {
    saveAs();
  } else if (action == Overlay::ConfirmAction::Pin) {
    m_pinManager->pinLayered(m_lastContent,
                             m_lastAnchorRect.topLeft()
                                 + QPoint(12 * m_pinManager->pins().size(),
                                          12 * m_pinManager->pins().size()));
  } else if (wantsEditor) {
    openEditor(m_lastContent, savedPath);
  } else if (!scripted && action != Overlay::ConfirmAction::Copy) {
    QTextStream(stdout)
        << "UI_SILENT capture complete (no popup): "
        << (copied ? i18n::tr("Copied to clipboard") : i18n::tr("Not copied"))
        << (savedPath.isEmpty() ? QString() : i18n::tr(", saved ") + savedPath)
        << "\n";
    QTextStream(stdout).flush();
  }

  out << "CAPTURE ok size=" << image.image.width() << "x"
      << image.image.height() << " scale=" << image.scale << "\n";
  if (copied) {
    out << "COPIED image/png\n";
  } else if (!copyError.isEmpty()) {
    out << "COPY_ERROR " << copyError << "\n";
  }
  if (!savedPath.isEmpty()) { out << "SAVED " << savedPath << "\n"; }
  out.flush();

  const bool copyOnlyFailed = wantsCopy && !copied && m_options.saveTo.isEmpty()
                              && savedPath.isEmpty() && !wantsEditor
                              && action != Overlay::ConfirmAction::Pin
                              && action != Overlay::ConfirmAction::Save;

  if (m_options.capture && isOneShot() && !m_editorOpened) {
    if (action == Overlay::ConfirmAction::Pin) {
      m_pinManager->setQuitWhenPinsClosed(true);
    } else if (copyOnlyFailed) {
      QTimer::singleShot(0, qApp, []() { QCoreApplication::exit(3); });
    } else {
      QTimer::singleShot(0, qApp, &QCoreApplication::quit);
    }
  }
}

int Application::runNonInteractiveCapture() {
  QTextStream out(stdout);
  if (!m_backend || !m_backendError.isEmpty()) {
    out << "CAPTURE_ERROR " << m_backendError << "\n";
    return 2;
  }

  int        exitCode = 4;
  bool       finished = false;
  QEventLoop loop;
  auto       callback
      = [&, alive = QPointer<QEventLoop>(&loop)](const CaptureImage& image) {
          if (!alive) { return; }
          finished = true;
          if (!image.ok()) {
            out << "CAPTURE_ERROR " << image.error << "\n";
            out.flush();
            exitCode = 3;
          } else {
            finishCapture(image);
            if (!m_options.saveTo.isEmpty() && m_lastSavedPath.isEmpty()) {
              exitCode = 4;
            } else if (m_options.saveTo.isEmpty() && m_lastSavedPath.isEmpty()
                       && !m_editorOpened && m_lastCopyRequested
                       && !m_lastCopySucceeded) {
              exitCode = 3;
            } else {
              exitCode = 0;
            }
          }
          loop.quit();
        };

  if (!m_options.windowHandle.isEmpty()) {
    m_backend->refresh();
    WindowInfo info;
    bool       matched = false;
    for (const WindowInfo& w : m_backend->windows()) {
      if (w.id == m_options.windowHandle) {
        info    = w;
        matched = true;
        break;
      }
    }
    if (!matched) {
      out << "CAPTURE_ERROR "
          << i18n::tr("Target window not found: %1").arg(m_options.windowHandle)
          << "\n";
      out.flush();
      return 3;
    }
    if (!m_backend->capabilities().testFlag(CaptureBackend::CapIsolatedWindow)
        && info.frameGeometry.isEmpty()) {
      out << "CAPTURE_ERROR "
          << i18n::tr("Target window geometry is invalid or hidden: %1")
                 .arg(m_options.windowHandle)
          << "\n";
      out.flush();
      return 3;
    }
    m_lastAnchorRect = info.frameGeometry.toAlignedRect();
    m_backend->captureWindow(info, callback);
  } else if (m_options.hasRect) {
    if (m_options.rect.toAlignedRect().isEmpty()) {
      out << "CAPTURE_ERROR " << i18n::tr("Invalid capture rectangle") << "\n";
      out.flush();
      return 3;
    }
    m_lastAnchorRect = m_options.rect.toAlignedRect();
    m_backend->captureRect(m_options.rect, callback);
  } else {
    m_lastAnchorRect = virtualGeometry();
    m_backend->captureRect(virtualGeometry(), callback);
  }

  QTimer timeout;
  timeout.setSingleShot(true);
  connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
  timeout.start(30000);
  if (!finished) { loop.exec(); }

  if (!finished) {
    out << "CAPTURE_ERROR timeout (30s)\n";
    out.flush();
    return 4;
  }
  return exitCode;
}

void Application::openEditor(const QImage& image, const QString& sourcePath) {
  openEditor(LayeredImage::flat(image), sourcePath);
}

void Application::openEditor(const LayeredImage& image,
                             const QString&      sourcePath,
                             PinWindow*          source) {
  QTextStream out(stdout);
  if (image.isNull()) {
    out << "EDITOR_ERROR empty image\n";
    out.flush();
    return;
  }
  auto* editor = new EditorWindow(image, sourcePath);
  m_openEditors.append(editor);
  editor->setApplyEnabled(source);
  const QPointer<PinWindow> origin(source);
  if (origin) {
    origin->setProperty("editingExternally", true);
    origin->hide();
    connect(editor,
            &EditorWindow::applied,
            origin,
            &PinWindow::setLayeredImage);
    connect(origin, &PinWindow::closed, editor, [editor] {
      editor->setApplyEnabled(false);
    });
  }
  connect(editor,
          &EditorWindow::pinRequested,
          this,
          [this](const LayeredImage& snapshot) {
            m_pinManager->pinLayered(snapshot, m_pinManager->pinAnchor());
          });
  connect(editor, &QObject::destroyed, this, [this, origin, editor] {
    // QWidget can still have a non-null QPointer during destroyed().
    m_openEditors.removeIf(
        [editor](const auto& entry) { return !entry || entry == editor; });
    m_pinManager->onPinExternalEditFinished(origin);
    quitWhenWindowsClose();
  });
  if (!qEnvironmentVariable("PINPIX_EDITOR_GRAB").isEmpty()) {
    editor->show();
    QTimer::singleShot(400, editor, [editor]() {
      const QString path = qEnvironmentVariable("PINPIX_EDITOR_GRAB");
      editor->grab().save(path);
      QTextStream(stdout) << "UI_GRAB " << path << " size=" << editor->width()
                          << "x" << editor->height() << "\n";
      QTextStream(stdout).flush();
      QCoreApplication::quit();
    });
    return;
  }
  editor->show();
  editor->raise();
  editor->activateWindow();
  m_editorOpened = true;
  out << "EDITOR_OPEN size=" << image.displaySize().width() << "x"
      << image.displaySize().height() << " source="
      << (sourcePath.isEmpty() ? QStringLiteral("(none)") : sourcePath) << "\n";
  out.flush();
  connect(editor, &EditorWindow::savedTo, this, [](const QString& path) {
    SS_INFO() << "[editor] saved" << path;
  });
}

void Application::openSaveExport(bool recordingPage) {
  if (!m_saveExport) {
    m_saveExport = std::make_unique<SaveExportDialog>();
    connect(m_saveExport.get(),
            &SaveExportDialog::copyScreenshotRequested,
            this,
            &Application::copyLast);
    connect(m_saveExport.get(),
            &SaveExportDialog::saveScreenshotRequested,
            this,
            &Application::saveToDefault);
    connect(m_saveExport.get(),
            &SaveExportDialog::saveScreenshotAsRequested,
            this,
            &Application::saveAs);
    connect(
        m_saveExport.get(),
        &SaveExportDialog::exportConfiguredRequested,
        this,
        [this](const QString& format, int quality, const QImage& scaledImage) {
          const QString suggested = m_settings->defaultSavePath(format);
          QString       path      = QFileDialog::getSaveFileName(
              m_saveExport.get(),
              i18n::tr("Export with Settings"),
              suggested,
              QStringLiteral(
                  "PNG (*.png);;JPEG (*.jpg *.jpeg);;WebP (*.webp);;BMP "
                  "(*.bmp);;TIFF (*.tif *.tiff);;AVIF (*.avif)"));
          if (path.isEmpty()) { return; }
          if (QFileInfo(path).suffix().isEmpty()) {
            path += QLatin1Char('.') + format;
          }
          QString error;
          if (!Settings::saveImage(path, scaledImage, &error, quality)) {
            reportError(error);
          } else {
            m_lastSavedPath = path;
            m_saveExport->setScreenshot(m_lastImage, path);
          }
        });
    connect(m_saveExport.get(),
            &SaveExportDialog::editScreenshotRequested,
            this,
            [this]() { openEditor(m_lastContent, m_lastSavedPath); });
    connect(m_saveExport.get(),
            &SaveExportDialog::exportGifRequested,
            this,
            [this]() {
              m_recording->exportRecording(RecordingController::Format::Gif);
            });
    connect(m_saveExport.get(),
            &SaveExportDialog::exportMp4Requested,
            this,
            [this]() {
              m_recording->exportRecording(RecordingController::Format::Mp4);
            });
    connect(m_saveExport.get(),
            &SaveExportDialog::exportWebpRequested,
            this,
            [this]() {
              m_recording->exportRecording(RecordingController::Format::Webp);
            });
    connect(m_saveExport.get(),
            &SaveExportDialog::copyGifRequested,
            this,
            [this]() {
              m_recording->exportRecording(RecordingController::Format::Gif,
                                           true);
            });
    connect(m_saveExport.get(),
            &SaveExportDialog::copyMp4Requested,
            this,
            [this]() {
              m_recording->exportRecording(RecordingController::Format::Mp4,
                                           true);
            });
    connect(m_saveExport.get(),
            &SaveExportDialog::rerecordRequested,
            m_recording.get(),
            &RecordingController::rerecordLastRegion);
    connect(m_saveExport.get(),
            &SaveExportDialog::recoverRecordingRequested,
            m_recording.get(),
            &RecordingController::recoverInterruptedRecording);
    connect(m_saveExport.get(),
            &SaveExportDialog::discardRecordingRequested,
            this,
            [this]() {
              if (m_recording->discardPendingRecording()) {
                m_saveExport->setRecording(0,
                                           0,
                                           i18n::tr("Recording discarded"),
                                           false);
              }
            });
    connect(m_saveExport.get(), &QDialog::finished, this, [this]() {
      if (!isOneShot() || !m_recording->quitWhenFinished()) { return; }
      if (m_recording->discardPendingRecording()) {
        QCoreApplication::quit();
      } else {
        openSaveExport(true);
      }
    });
  }
  m_saveExport->setScreenshot(m_lastImage, m_lastSavedPath);
  m_recording->syncSaveExportDialog(m_saveExport.get());
  m_saveExport->showPage(recordingPage ? SaveExportDialog::Page::Recording
                                       : SaveExportDialog::Page::Screenshot);
  m_saveExport->show();
  m_saveExport->raise();
  m_saveExport->activateWindow();
}

void Application::saveAs() {
  if (m_lastImage.isNull()) { return; }

  const QString suggested = m_lastSavedPath.isEmpty()
                                ? m_settings->defaultSavePath()
                                : m_lastSavedPath;
  savePictureAs(m_lastImage, suggested, true);
}

void Application::savePictureAs(const QImage&  image,
                                const QString& suggested,
                                bool           updateLast) {
  const QImage  snapshot = image;
  QTextStream   out(stdout);
  QString       filter;
  const QString rawPath = QFileDialog::getSaveFileName(
      QApplication::activeWindow(),
      i18n::tr("Save As"),
      suggested,
      QStringLiteral("PNG (*.png);;JPEG (*.jpg *.jpeg);;WebP (*.webp);;BMP "
                     "(*.bmp);;TIFF (*.tif *.tiff);;AVIF (*.avif)"),
      &filter);
  QString path = rawPath;
  if (!path.isEmpty() && QFileInfo(path).suffix().isEmpty()) {
    path += filter.startsWith("JPEG")   ? ".jpg"
            : filter.startsWith("WebP") ? ".webp"
            : filter.startsWith("BMP")  ? ".bmp"
            : filter.startsWith("TIFF") ? ".tiff"
            : filter.startsWith("AVIF") ? ".avif"
                                        : ".png";
    // Native file dialogs only check overwrite for the raw user input;
    // re-confirm if appending an extension matches an existing file.
    if (path != rawPath && QFileInfo::exists(path)) {
      const auto ans = QMessageBox::question(
          QApplication::activeWindow(),
          i18n::tr("Overwrite Existing File"),
          i18n::tr("File \"%1\" already exists. Replace it?")
              .arg(QFileInfo(path).fileName()),
          QMessageBox::Yes | QMessageBox::No,
          QMessageBox::No);
      if (ans != QMessageBox::Yes) { path.clear(); }
    }
  }
  out << "SAVE_AS_DIALOG suggested=" << suggested
      << " chosen=" << (path.isEmpty() ? QStringLiteral("(cancelled)") : path)
      << "\n";
  out.flush();
  if (path.isEmpty()) { return; }

  QString error;
  if (Settings::saveImage(path,
                          snapshot,
                          &error,
                          m_settings->exportQuality())) {
    if (updateLast && snapshot.cacheKey() == m_lastImage.cacheKey()) {
      m_lastSavedPath = path;
      if (m_saveExport) { m_saveExport->setScreenshot(snapshot, path); }
    }
    out << "SAVED " << path << "\n";
  } else {
    reportError(error);
  }
  out.flush();
}

void Application::saveToDefault() {
  QTextStream out(stdout);
  if (m_lastImage.isNull()) { return; }

  const QString path = m_settings->defaultSavePath();
  QString       error;
  if (Settings::saveImage(path, m_lastImage, &error)) {
    m_lastSavedPath = path;
    if (m_saveExport) { m_saveExport->setScreenshot(m_lastImage, path); }
    out << "SAVED " << path << "\n";
  } else {
    out << "SAVE_ERROR " << error << "\n";
  }
  out.flush();
}

void Application::copyLast() {
  if (m_lastImage.isNull()) { return; }
  QString    error;
  const bool ok = Clipboard::copyImage(m_lastImage, &error);
  if (ok && m_saveExport) {
    m_saveExport->setScreenshot(m_lastImage, m_lastSavedPath);
  }
  QTextStream(stdout) << (ok ? "COPIED image/png\n"
                             : "COPY_ERROR " + error + "\n");
}

}  // namespace pinpix
