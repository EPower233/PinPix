#include "app/RecordingController.h"

#include "app/Application.h"
#include "backend/CaptureBackend.h"
#include "config/Settings.h"
#include "i18n/I18n.h"
#include "overlay/Overlay.h"
#include "record/AudioCapturer.h"
#include "record/GifRecorder.h"
#include "record/InputHud.h"
#include "record/PipeWireFrameSource.h"
#include "record/PortalScreencast.h"
#include "record/WebcamOverlay.h"
#include "scroll/ScrollCapturer.h"
#include "ui/RecordingIndicator.h"
#include "ui/SaveExportDialog.h"
#include "util/Clipboard.h"
#include "util/Log.h"

#include <QCoreApplication>
#include <QEventLoop>
#include <QFile>
#include <QGuiApplication>
#include <QMessageBox>
#include <QPixmap>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QTextStream>
#include <QTimer>

#ifndef Q_OS_WIN
#include <unistd.h>
#endif

namespace pinpix {

RecordingController::RecordingController(RecordingHost host, QObject* parent)
    : QObject(parent), m_host(std::move(host)) {
  m_recoverableRecordings = GifEncoder::findRecoverableRecordings();
  if (m_recoverableRecordings.isEmpty()) {
    const int cleaned = GifEncoder::cleanStaleIntermediates();
    if (cleaned > 0) {
      SS_INFO() << "[record] startup cleanup removed" << cleaned
                << "stale intermediate files";
    }
  } else {
    SS_INFO() << "[record] detected" << m_recoverableRecordings.size()
              << "recoverable interrupted recordings";
  }

  m_scrollCapturer = std::make_unique<ScrollCapturer>(m_host.backend);
  connect(m_scrollCapturer.get(),
          &ScrollCapturer::finished,
          this,
          &RecordingController::onScrollFinished);
  connect(m_scrollCapturer.get(),
          &ScrollCapturer::failed,
          this,
          &RecordingController::onScrollFailed);
  connect(
      m_scrollCapturer.get(),
      &ScrollCapturer::partialStopRequested,
      this,
      [this]() {
        auto* scroll = m_scrollCapturer.get();
        auto* bar    = m_host.indicator;
        if (!bar) {
          scroll->resolvePartialStop(true);
          return;
        }
        auto* box = new QMessageBox(bar);
        box->setAttribute(Qt::WA_DeleteOnClose);
        box->setWindowFlag(Qt::WindowStaysOnTopHint);
        box->setWindowTitle(QStringLiteral("PinPix"));
        box->setTextFormat(Qt::PlainText);
        box->setText(
            i18n::tr("The current view is missing from the screenshot."));
        const auto& stitcher = scroll->stitcher();
        const QSize size     = stitcher.outputSize();
        box->setInformativeText(
            i18n::tr("The matched part is %1 × %2 px. Scroll back to the last "
                     "matched view to continue, or keep only this part.")
                .arg(size.width())
                .arg(size.height()));
        box->setIconPixmap(QPixmap::fromImage(
            stitcher.trustedViewport().scaled(280,
                                              200,
                                              Qt::KeepAspectRatio,
                                              Qt::SmoothTransformation)));
        auto* resume = box->addButton(i18n::tr("Continue capture"),
                                      QMessageBox::RejectRole);
        auto* keep   = box->addButton(i18n::tr("Keep partial image"),
                                      QMessageBox::AcceptRole);
        box->setDefaultButton(resume);
        box->setEscapeButton(resume);
        connect(box, &QDialog::finished, scroll, [box, scroll, keep]() {
          scroll->resolvePartialStop(box->clickedButton() == keep);
        });
        // Timeout remains authoritative. Never run a nested event loop.
        connect(scroll, &ScrollCapturer::stopped, box, [box]() {
          box->hide();
          box->deleteLater();
        });
        box->open();
      });

  m_recorder      = std::make_unique<GifRecorder>();
  m_audioCapturer = std::make_unique<AudioCapturer>(this);
  m_inputHud      = std::make_unique<InputHudOverlay>(this);
  m_webcamOverlay = std::make_unique<WebcamOverlay>(this);

  m_recordStopTimer.setSingleShot(true);
  connect(&m_recordStopTimer,
          &QTimer::timeout,
          this,
          &RecordingController::stopRecording);

  m_recordCountdownTimer.setInterval(1000);
  connect(&m_recordCountdownTimer, &QTimer::timeout, this, [this]() {
    --m_recordCountdownRemaining;
    if (m_recordCountdownRemaining > 0) {
      if (m_host.indicator) {
        m_host.indicator->showCountdown(m_recordCountdownRegion,
                                        m_recordCountdownRemaining);
      }
      return;
    }
    m_recordCountdownTimer.stop();
    m_recordingRequest = m_countdownRequest;
    m_countdownRequest = {};
    if (!beginRecordingNow(m_recordCountdownRegion)) {
      if (m_host.indicator) { m_host.indicator->hideIndicator(); }
      emit errorOccurred(
          m_lastRecordError.isEmpty()
              ? i18n::tr("Recording failed to start; check the selection, "
                         "FFmpeg, and recording state.")
              : i18n::tr("Recording failed to start: %1")
                    .arg(m_lastRecordError));
      if (m_recordingRequest.quitWhenFinished) { QCoreApplication::exit(3); }
    }
  });

  connect(
      m_recorder.get(),
      &GifRecorder::stoppedForSpace,
      this,
      [this](qint64 available) {
        const qint64 availMiB = available / 1048576;
        SS_WARN() << "[record] recording stopped early due to low temporary "
                     "disk space:"
                  << availMiB << "MB remaining";
        m_recordStopTimer.stop();
        // Finalize audio capture and release peripheral streams synchronously
        // BEFORE GifRecorder::stop() launches background muxing/transcoding.
        releaseAuxiliaryCapture(false);
        if (m_host.indicator) { m_host.indicator->hideIndicator(); }
        emit recordingStateChanged(false);
        emit notificationRequested(
            i18n::tr("Recording stopped early due to low temporary disk space "
                     "(%1 MB remaining).")
                .arg(availMiB));
      });
  connect(m_recorder.get(),
          &GifRecorder::pausedChanged,
          this,
          [this](bool paused) {
            if (m_host.indicator) { m_host.indicator->setPaused(paused); }
          });
  connect(m_recorder.get(), &GifRecorder::progress, this, [this]() {
    if (!m_host.indicator || !m_recorder) { return; }
    const GifRecorder::Stats stats = m_recorder->stats();
    m_host.indicator->updateStats(stats.captured,
                                  stats.dropped,
                                  stats.elapsedMs);
  });
  connect(m_recorder.get(),
          &GifRecorder::finished,
          this,
          [this](const QString&            path,
                 const GifRecorder::Stats& stats,
                 const QString&            error) {
            onRecordingFinished(path,
                                stats.captured,
                                stats.dropped,
                                stats.failed,
                                stats.elapsedMs,
                                error);
          });
}

RecordingController::~RecordingController() {
  m_recordStopTimer.stop();
  m_recordCountdownTimer.stop();
  releaseAuxiliaryCapture(true);
  if (m_recorder && m_recorder->hasPendingExport()) {
    m_recorder->releasePendingForRecovery();
  }
}

bool RecordingController::isRecording() const {
  return m_recorder && m_recorder->isRecording();
}

bool RecordingController::isFinishing() const {
  return m_recorder && m_recorder->isFinishing();
}

bool RecordingController::hasPendingExport() const {
  return m_recorder && m_recorder->hasPendingExport();
}

bool RecordingController::isScrolling() const {
  return m_scrollCapturer && m_scrollCapturer->isRunning();
}

bool RecordingController::handleQuitGuard() {
  if (m_recordStarting || isFinishing()) { return true; }
  if (m_recordTransitionPending || m_recordIntent) {
    m_recordIntent = false;
    cancelRecordTransition();
    if (m_host.cancelRecordOverlay) { m_host.cancelRecordOverlay(); }
    return true;
  }
  if (m_recordCountdownTimer.isActive()) {
    cancelRecordingCountdown(/*allowQuitOneShot=*/false);
    return true;
  }
  if (isRecording()) {
    stopRecording();
    return true;
  }
  if (hasPendingExport()) {
    emit openSaveExportRequested(true);
    return true;
  }
  if (isScrolling()) {
    m_scrollCapturer->stop();
    return true;
  }
  return false;
}

void RecordingController::handleIndicatorStop() {
  if (m_recordCountdownTimer.isActive()) {
    cancelRecordingCountdown();
    return;
  }
  if (isScrolling()) {
    m_scrollCapturer->stop();
  } else {
    stopRecording();
  }
}

void RecordingController::syncSaveExportDialog(SaveExportDialog* dialog) const {
  if (!dialog) { return; }
  const bool hasRecording = hasPendingExport();
  dialog->setRecoverableCount(m_recoverableRecordings.size());
  dialog->setCanRerecord(m_lastRecordRegion.isValid()
                         && m_lastRecordRegion.width() >= 2
                         && m_lastRecordRegion.height() >= 2);
  if (m_recorder) {
    const GifRecorder::Stats stats = m_recorder->stats();
    dialog->setRecording(stats.captured,
                         stats.elapsedMs,
                         m_recorder->isFinishing()
                             ? i18n::tr("Processing recording in background…")
                             : QString(),
                         hasRecording);
    if (hasRecording) {
      dialog->setRecordingMedia(m_recorder->intermediatePath(),
                                m_recorder->frameSize(),
                                stats.elapsedMs,
                                m_recorder->lastFrame());
    }
  } else {
    dialog->setRecording(0, 0, QString(), false);
  }
}

void RecordingController::startRecordFlow() {
  if (m_recordCountdownTimer.isActive()) {
    cancelRecordingCountdown();
    return;
  }
  if (isRecording()) {
    stopRecording();
    return;
  }
  startRecordingRequest(RecordingRequest());
}

bool RecordingController::canAcceptRecordingRequest(
    QString* error,
    bool     allowActiveOverlay) const {
  const bool overlayBusy
      = m_host.isOverlayVisible
            ? m_host.isOverlayVisible()
            : (m_host.overlay && m_host.overlay->isVisible());
  if ((m_host.isCaptureBusy && m_host.isCaptureBusy())
      || (!allowActiveOverlay && overlayBusy && !m_recordIntent)) {
    if (error) {
      *error = i18n::tr(
          "A capture is in progress; please finish or cancel it first");
    }
    return false;
  }
  const QString backendError
      = m_host.backendError ? *m_host.backendError : QString();
  if (!m_host.backend || !backendError.isEmpty()) {
    if (error) {
      *error = backendError.isEmpty() ? i18n::tr("No available capture backend")
                                      : backendError;
    }
    return false;
  }
  if (m_recordStarting || m_recordTransitionPending || m_recordIpcReserved
      || isRecording() || isFinishing() || m_recordIntent
      || m_recordCountdownTimer.isActive()) {
    if (error) {
      *error
          = i18n::tr("Another recording is already in progress or finishing");
    }
    return false;
  }
  if (isScrolling()) {
    if (error) { *error = i18n::tr("Please finish scrolling capture first"); }
    return false;
  }
  if (hasPendingExport()) {
    if (error) {
      *error
          = i18n::tr("Please export or discard the previous recording first");
    }
    return false;
  }
  return true;
}

bool RecordingController::reserveRecordingRequest(QString* error) {
  if (!canAcceptRecordingRequest(error)) {
    if (hasPendingExport()) { emit openSaveExportRequested(true); }
    return false;
  }
  m_recordIpcReserved = true;
  return true;
}

bool RecordingController::startRecordingRequest(
    const RecordingRequest& request) {
  m_recordIpcReserved = false;
  m_lastRecordError.clear();
  QString rejectError;
  if (!canAcceptRecordingRequest(&rejectError)) {
    m_lastRecordError = rejectError;
    SS_WARN() << "[record] Failed to start recording:" << rejectError;
    QTextStream(stdout) << "RECORD_ERROR " << rejectError << "\n";
    QTextStream(stdout).flush();
    if (hasPendingExport()) { emit openSaveExportRequested(true); }
    return false;
  }
  m_recordingRequest = request;
  if (request.hasRect) {
    SelectionResult selection;
    selection.mode        = SelectionMode::Rect;
    selection.logicalRect = request.rect;
    return beginRecording(selection);
  }
  m_recordIntent = true;
  m_host.backend->refresh();
  if (m_host.startRecordOverlay) {
    m_host.startRecordOverlay(m_host.backend->windows());
  } else {
    m_host.overlay->setIntent(Overlay::Intent::Record);
    m_host.overlay->setAnnotationEnabled(false);
    m_host.positionOverlay(m_host.interactiveGeometry(),
                           m_host.backend->windows());
    m_host.overlay->startSelection();
  }
  QString excludeError;
  if (m_host.setSelfExclusion) {
    m_host.setSelfExclusion(
        m_host.backend->excludeOwnWindows(true, &excludeError));
  }
  SS_INFO() << "[record] Recording region selection started";
  return true;
}

quint64 RecordingController::beginRecordTransition() {
  m_recordIntent            = false;
  m_recordTransitionPending = true;
  m_pendingRecordRequest    = m_recordingRequest;
  return ++m_recordTransitionGen;
}

quint64 RecordingController::beginRecordTransition(
    const RecordingRequest& request) {
  m_recordIntent            = false;
  m_recordTransitionPending = true;
  m_pendingRecordRequest    = request;
  return ++m_recordTransitionGen;
}

void RecordingController::cancelRecordTransition() {
  ++m_recordTransitionGen;
  m_recordTransitionPending = false;
  m_pendingRecordRequest    = {};
}

RecordingController::TransitionResult
RecordingController::beginTransitionedRecording(
    quint64                generation,
    const SelectionResult& selection) {
  if (!m_recordTransitionPending || generation != m_recordTransitionGen) {
    SS_INFO() << "[record] Ignoring stale/canceled post-overlay recording "
                 "transition";
    return TransitionResult::Cancelled;
  }
  return beginRecording(selection) ? TransitionResult::Started
                                   : TransitionResult::Failed;
}

QString RecordingController::defaultGifPath() const {
  return m_host.settings->defaultSavePath(QStringLiteral("gif"));
}

bool RecordingController::beginRecording(const SelectionResult& selection) {
  const bool fromTransition = m_recordTransitionPending;
  m_recordTransitionPending = false;
  if (m_recordStarting || isRecording() || isFinishing()
      || m_recordCountdownTimer.isActive()) {
    m_pendingRecordRequest = {};
    return false;
  }
  m_recordIntent = false;
  if (fromTransition) {
    m_recordingRequest     = m_pendingRecordRequest;
    m_pendingRecordRequest = {};
  }
  if (!m_host.backend) { return false; }

  const QRectF wanted = selection.mode == SelectionMode::Window
                            ? selection.window.frameGeometry
                            : selection.logicalRect;
  const QRectF region = wanted.intersected(QRectF(m_host.virtualGeometry()));
  if (region.width() < 2 || region.height() < 2) {
    m_lastRecordError = i18n::tr("Invalid recording region");
    QTextStream(stdout) << "RECORD_ERROR " << m_lastRecordError << "\n";
    return false;
  }
  m_lastRecordRegion = region;

  // Optional countdown for interactive recording (default 0s; starts
  // immediately when rect or saveTo is set via script/CLI).
  const int countdown
      = (m_recordingRequest.saveTo.isEmpty() && !m_recordingRequest.hasRect)
            ? m_host.settings->recordCountdownSeconds()
            : 0;
  if (countdown > 0 && m_host.indicator) {
    m_countdownRequest         = m_recordingRequest;
    m_recordCountdownRegion    = region;
    m_recordCountdownRemaining = countdown;
    m_host.indicator->showCountdown(region, countdown);
    m_recordCountdownTimer.start();
    return true;
  }
  return beginRecordingNow(region);
}

void RecordingController::cancelRecordingCountdown(bool allowQuitOneShot) {
  if (!m_recordCountdownTimer.isActive()) { return; }
  const bool quitAfter = m_countdownRequest.quitWhenFinished
                         || m_recordingRequest.quitWhenFinished;
  m_recordCountdownTimer.stop();
  m_recordCountdownRemaining = 0;
  m_recordCountdownRegion    = {};
  m_countdownRequest         = {};
  m_recordingRequest         = {};
  if (m_host.indicator) { m_host.indicator->hideIndicator(); }
  SS_INFO() << "[record] Countdown canceled";
  if (allowQuitOneShot && quitAfter) {
    QTimer::singleShot(0, qApp, &QCoreApplication::quit);
  }
}

void RecordingController::togglePause() {
  if (!isRecording()) { return; }
  m_recorder->togglePause();
  if (m_audioCapturer) {
    if (m_recorder->isPaused()) {
      m_audioCapturer->pause();
    } else {
      m_audioCapturer->resume();
    }
  }
  SS_INFO() << "[record] Recording state toggled:"
            << (m_recorder->isPaused() ? "paused" : "resumed");
}

void RecordingController::rerecordLastRegion() {
  if (!m_lastRecordRegion.isValid() || m_lastRecordRegion.width() < 2
      || m_lastRecordRegion.height() < 2) {
    return;
  }
  if (hasPendingExport() && !discardPendingRecording()) { return; }
  emit             hideSaveExportRequested();
  RecordingRequest req;
  req.hasRect = true;
  req.rect    = m_lastRecordRegion;
  startRecordingRequest(req);
}

void RecordingController::recoverInterruptedRecording() {
  if (m_recoverableRecordings.isEmpty() || !m_recorder) { return; }
  if (hasPendingExport() && !discardPendingRecording()) { return; }
  const RecoverableRecording rec = m_recoverableRecordings.takeFirst();
  SaveExportDialog*          dlg
      = m_host.saveExportDialog ? m_host.saveExportDialog() : nullptr;

  QString    damageReason = rec.damageReason;
  const bool readable
      = rec.readable
        && GifEncoder::probeRecoverableMedia(rec.path, nullptr, &damageReason);
  if (!readable || !m_recorder->adoptRecoverableRecording(rec)) {
    const QString detail
        = damageReason.isEmpty()
              ? i18n::tr(
                    "The recording cache appears damaged or incomplete "
                    "and cannot be decoded.")
              : damageReason;
    if (dlg && dlg->isVisible()) {
      QMessageBox box(dlg);
      box.setIcon(QMessageBox::Warning);
      box.setWindowTitle(i18n::tr("Damaged Recording Cache"));
      box.setText(i18n::tr("Interrupted recording cannot be recovered: %1\n%2")
                      .arg(rec.path, detail));
      box.setInformativeText(
          i18n::tr("You can keep the file on disk and skip it, or delete the "
                   "damaged cache file now. New recordings are not blocked."));
      QPushButton* keepBtn   = box.addButton(i18n::tr("Keep File & Skip"),
                                             QMessageBox::RejectRole);
      QPushButton* deleteBtn = box.addButton(i18n::tr("Delete Damaged Cache"),
                                             QMessageBox::DestructiveRole);
      box.setDefaultButton(keepBtn);
      box.exec();
      if (box.clickedButton() == deleteBtn) {
        GifEncoder::removeRecoverySidecar(rec.path);
        QFile::remove(rec.path);
        if (GifEncoder::isManagedAudioFile(rec.audioPath)) {
          QFile::remove(rec.audioPath);
        }
      }
      syncSaveExportDialog(dlg);
    } else {
      emit errorOccurred(
          i18n::tr("Interrupted recording cache is damaged and was skipped "
                   "(file kept at %1): %2")
              .arg(rec.path, detail));
    }
    return;
  }
  emit openSaveExportRequested(true);
}

bool RecordingController::beginRecordingNow(const QRectF& region) {
  if (m_recordStarting || isRecording() || isFinishing()) { return false; }
  const QScopedValueRollback<bool> starting(m_recordStarting, true);
  m_stopRequestedWhileStarting = false;
  if (!m_host.backend) { return false; }

  const QString path = m_recordingRequest.saveTo.isEmpty()
                           ? defaultGifPath()
                           : m_recordingRequest.saveTo;
  m_recorder->setOutputPath(path);
  m_recorder->setDeferExport(m_recordingRequest.saveTo.isEmpty());
  m_recorder->setLossless(m_host.settings->recordLossless());

#ifdef Q_OS_WIN
  if (!GifEncoder::ffmpegAvailable()) {
    m_lastRecordError = i18n::currentLanguage().startsWith(QLatin1String("zh"))
        ? QStringLiteral("录屏需要 FFmpeg。请将 ffmpeg.exe 放在 PinPix 程序旁，或将其目录加入 PATH。")
        : QStringLiteral("Recording requires FFmpeg. Place ffmpeg.exe beside PinPix or add it to PATH.");
    QTextStream(stderr) << "RECORD_ERROR " << m_lastRecordError << "\n";
    return false;
  }
  m_recorder->setFramePostProcessor({});
  m_recorder->setAudioPath({});
  QString error;
  if (!m_recorder->start(m_host.backend, region, m_host.settings->gifFps(), &error)) {
    m_lastRecordError = error;
    QTextStream(stderr) << "RECORD_ERROR " << error << "\n";
    return false;
  }
  if (m_host.settings->recordInputHud() || m_host.settings->recordWebcamEnabled()
      || m_host.settings->recordSystemAudio() || m_host.settings->recordMicrophone()) {
    emit notificationRequested(i18n::currentLanguage().startsWith(QLatin1String("zh"))
        ? QStringLiteral("此 Windows 版仅录制屏幕画面，暂不支持音频、摄像头和键鼠提示。")
        : QStringLiteral("This Windows build records screen video only. Audio, webcam and input overlays are unavailable."));
  }
  QTextStream(stdout) << "RECORD_SOURCE polling (Windows)\n";
#else
  // Key/click HUD and webcam PiP frame post-processing.
  const bool hudOn = m_host.settings->recordInputHud();
  const bool camOn = m_host.settings->recordWebcamEnabled();
  if (m_inputHud) {
    m_inputHud->setEnabled(hudOn);
    m_inputHud->setRegion(region, 1.0);
    if (hudOn) { m_inputHud->start(); }
  }
  bool camActive = false;
  if (m_webcamOverlay) {
    m_webcamOverlay->stop();
    m_webcamOverlay->setEnabled(camOn);
    m_webcamOverlay->setDevicePath(m_host.settings->recordWebcamDevice());
    m_webcamOverlay->setCorner(
        WebcamOverlay::Corner(m_host.settings->recordWebcamCorner()));
    if (camOn) {
      QString camErr;
      if (m_webcamOverlay->start(&camErr)) {
        camActive = true;
      } else {
        m_webcamOverlay->setEnabled(false);
        SS_WARN() << "[webcam] Webcam PiP failed to start (falling back to no "
                     "webcam):"
                  << camErr;
      }
    }
  }
  if (hudOn || camActive) {
    InputHudOverlay* hud = m_inputHud.get();
    WebcamOverlay*   cam = camActive ? m_webcamOverlay.get() : nullptr;
    m_recorder->setFramePostProcessor(
        [hud, cam](QImage& frame, qint64 elapsedMs) {
          if (cam && cam->isEnabled()) { cam->compositeOnto(frame); }
          if (hud && hud->isEnabled()) { hud->compositeOnto(frame, elapsedMs); }
        });
  } else {
    m_recorder->setFramePostProcessor({});
  }

  // Optional dual-track system audio / microphone recording.
  m_recorder->setAudioPath({});
  if (m_audioCapturer
      && (m_host.settings->recordSystemAudio()
          || m_host.settings->recordMicrophone())) {
    AudioCaptureConfig ac;
    ac.captureSystem       = m_host.settings->recordSystemAudio();
    ac.captureMic          = m_host.settings->recordMicrophone();
    ac.systemSource        = m_host.settings->recordSystemSource();
    ac.micSource           = m_host.settings->recordMicSource();
    ac.systemVolume        = m_host.settings->recordSystemVolume() / 100.0;
    ac.micVolume           = m_host.settings->recordMicVolume() / 100.0;
    const QString audioOut = GifEncoder::intermediateDirectory()
                             + QStringLiteral("/pinpix-audio-%1.wav")
                                   .arg(QCoreApplication::applicationPid());
    QString       audioErr;
    if (m_audioCapturer->start(ac, audioOut, &audioErr)) {
      m_recorder->setAudioPath(audioOut);
    } else {
      SS_WARN() << "[audio] Audio capture failed to start (video only):"
                << audioErr;
    }
  }

  QString           error;
  const StreamStart start
      = startPipeWireRecording(region, m_host.settings->gifFps(), &error);
  if (start == StreamStart::Stopped) {
    if (m_audioCapturer) { m_audioCapturer->abort(); }
    if (m_inputHud) { m_inputHud->stop(); }
    if (m_webcamOverlay) { m_webcamOverlay->stop(); }
    m_lastRecordError = error;
    QTextStream(stderr) << "RECORD_ERROR " << error << "\n";
    return false;
  }
  if (start == StreamStart::Unavailable) {
    SS_INFO() << "[record] PipeWire frame source unavailable, falling back to "
                 "polling:"
              << error;
    QTextStream(stdout) << "RECORD_SOURCE polling (" << error << ")\n";
    QTextStream(stdout).flush();
    if (!m_recorder->start(m_host.backend,
                           region,
                           m_host.settings->gifFps(),
                           &error)) {
      if (m_audioCapturer) { m_audioCapturer->abort(); }
      if (m_inputHud) { m_inputHud->stop(); }
      if (m_webcamOverlay) { m_webcamOverlay->stop(); }
      m_lastRecordError = error;
      SS_WARN() << "[record] Failed to start recording:" << error;
      QTextStream(stdout) << "RECORD_ERROR " << error << "\n";
      return false;
    }
  }
#endif
  if (m_stopRequestedWhileStarting) {
    m_stopRequestedWhileStarting = false;
    const bool quitAfter         = m_recordingRequest.quitWhenFinished;
    m_recordingRequest           = {};
    releaseAuxiliaryCapture(true);
    if (m_recorder) { m_recorder->abort(); }
    if (m_host.indicator) { m_host.indicator->hideIndicator(); }
    SS_INFO() << "[record] Recording canceled during startup";
    if (quitAfter) { QTimer::singleShot(0, qApp, &QCoreApplication::quit); }
    return true;
  }
  if (m_host.indicator) {
    m_host.indicator->showFor(region, m_recorder->fps(), path);
  }
  emit recordingStateChanged(true);
  m_keepAliveForRecording = true;

  m_recordStopTimer.stop();
  if (m_recordingRequest.seconds > 0) {
    SS_INFO() << "[record] Auto-stopping recording after"
              << m_recordingRequest.seconds << "seconds";
    m_recordStopTimer.start(m_recordingRequest.seconds * 1000);
  }
  return true;
}

#ifdef Q_OS_WIN
RecordingController::StreamStart RecordingController::startPipeWireRecording(
    const QRectF&, int, QString* error) {
  if (error) { *error = QStringLiteral("PipeWire is unavailable on Windows."); }
  return StreamStart::Unavailable;
}

void RecordingController::stopPipeWireRecording() {}

#else
RecordingController::StreamStart RecordingController::startPipeWireRecording(
    const QRectF& region,
    int           fps,
    QString*      error) {
  if (!m_host.backend) {
    *error = i18n::tr("No available capture backend");
    return StreamStart::Unavailable;
  }
  if (m_host.backend->name() == QLatin1String("x11")) {
    *error
        = i18n::tr("X11 backend captures frames directly via native MIT-SHM");
    return StreamStart::Unavailable;
  }
  if (!PipeWireFrameSource::isAvailable()) {
    *error = i18n::tr("Built without libpipewire-0.3");
    return StreamStart::Unavailable;
  }
  if (qEnvironmentVariableIsSet("PINPIX_RECORD_POLLING")) {
    *error = i18n::tr("PINPIX_RECORD_POLLING is set");
    return StreamStart::Unavailable;
  }

  QString token;
  if (m_host.options && !m_host.options->portalTokenFile.isEmpty()) {
    QFile file(m_host.options->portalTokenFile);
    if (file.open(QIODevice::ReadOnly)) {
      token = QString::fromUtf8(file.readAll()).trimmed();
    }
  }
  if (token.isEmpty()) {
    *error = i18n::tr(
        "No restore token (run --probe-portal-screencast first to authorize)");
    return StreamStart::Unavailable;
  }

  const QVector<OutputInfo> outputs = m_host.backend->outputs();
  if (outputs.isEmpty()) {
    *error = i18n::tr("Unable to retrieve output information");
    return StreamStart::Unavailable;
  }
  if (outputs.size() != 1
      || !QRectF(outputs.first().logicalGeometry).contains(region)) {
    *error = i18n::tr(
        "Could not verify authorized screen matches selection; falling back to "
        "region capture");
    return StreamStart::Unavailable;
  }
  const OutputInfo& monitor = outputs.first();
  const double      scale   = monitor.scale > 0 ? monitor.scale : 1.0;
  const QSize       frameSize(qMax(2, qRound(region.width() * scale)),
                              qMax(2, qRound(region.height() * scale)));

  m_recordingPortal = std::make_unique<PortalScreencast>();
  PortalScreencast::Result result;
  bool                     answered = false;
  {
    QEventLoop loop;
    QTimer::singleShot(20000, &loop, &QEventLoop::quit);
    m_recordingPortal->start(token,
                             /*persistMode=*/2,
                             [&](const PortalScreencast::Result& r) {
                               result   = r;
                               answered = true;
                               loop.quit();
                             });
    if (!answered) { loop.exec(); }
  }
  if (!result.ok || result.streams.isEmpty()) {
    *error = !answered ? i18n::tr(
                             "Timed out waiting for screen permission; "
                             "recording stopped")
             : result.error.isEmpty()
                 ? i18n::tr("Screen sharing authorization not granted")
                 : result.error;
    stopPipeWireRecording();
    return StreamStart::Stopped;
  }
  m_recordingPipeWireFd = m_recordingPortal->openPipeWireRemote(error);
  if (m_recordingPipeWireFd < 0) {
    stopPipeWireRecording();
    return StreamStart::Stopped;
  }

  m_pipeWireSource = std::make_shared<PipeWireFrameSource>();
  m_pipeWireSource->setTargetFps(fps);
  if (!m_pipeWireSource->start(m_recordingPipeWireFd,
                               result.streams.first().nodeId,
                               QRectF(monitor.logicalGeometry),
                               region,
                               error)) {
    stopPipeWireRecording();
    return StreamStart::Stopped;
  }

  const auto source = m_pipeWireSource;
  if (!m_recorder->startFromProvider([source] { return source->latestFrame(); },
                                     frameSize,
                                     region,
                                     fps,
                                     error)) {
    stopPipeWireRecording();
    return StreamStart::Stopped;
  }
  QTextStream(stdout) << "RECORD_SOURCE pipewire node="
                      << result.streams.first().nodeId << " format=\""
                      << m_pipeWireSource->negotiatedFormat()
                      << "\" frameSize=" << frameSize.width() << "x"
                      << frameSize.height() << "\n";
  QTextStream(stdout).flush();
  SS_INFO() << "[record] Recording frame source = PipeWire"
            << m_pipeWireSource->negotiatedFormat();
  return StreamStart::Started;
}

void RecordingController::stopPipeWireRecording() {
  if (m_pipeWireSource) {
    m_pipeWireSource->stop();
    m_pipeWireSource.reset();
  }
  if (m_recordingPortal) {
    m_recordingPortal->closeSession();
    m_recordingPortal.reset();
  }
  if (m_recordingPipeWireFd >= 0) {
    ::close(m_recordingPipeWireFd);
    m_recordingPipeWireFd = -1;
  }
}

#endif
void RecordingController::releaseAuxiliaryCapture(bool abortAudio) {
  if (m_audioCapturer) {
    if (abortAudio) {
      m_audioCapturer->abort();
    } else {
      m_audioCapturer->stop();
    }
  }
  if (m_inputHud) { m_inputHud->stop(); }
  if (m_webcamOverlay) { m_webcamOverlay->stop(); }
  stopPipeWireRecording();
}

void RecordingController::stopRecording() {
  m_recordStopTimer.stop();
  if (m_recordCountdownTimer.isActive()) {
    QTextStream(stdout) << "RECORD_STOP cancelled\n";
    QTextStream(stdout).flush();
    cancelRecordingCountdown(/*allowQuitOneShot=*/true);
    return;
  }
  if (m_recordTransitionPending || m_recordIntent || m_recordIpcReserved) {
    const bool quitAfter = m_pendingRecordRequest.quitWhenFinished
                           || m_recordingRequest.quitWhenFinished;
    m_recordIpcReserved  = false;
    m_recordIntent       = false;
    cancelRecordTransition();
    m_recordingRequest = {};
    if (m_host.cancelRecordOverlay) { m_host.cancelRecordOverlay(); }
    releaseAuxiliaryCapture(true);
    SS_INFO() << "[record] Pending recording canceled before capture started";
    QTextStream(stdout) << "RECORD_STOP cancelled\n";
    QTextStream(stdout).flush();
    if (quitAfter) { QTimer::singleShot(0, qApp, &QCoreApplication::quit); }
    return;
  }
  if (m_recordStarting) {
    m_stopRequestedWhileStarting = true;
    SS_INFO() << "[record] Stop requested while recording startup is in flight";
    QTextStream(stdout) << "RECORD_STOP cancelled\n";
    QTextStream(stdout).flush();
    return;
  }
  releaseAuxiliaryCapture(false);
  if (!isRecording()) {
    SS_INFO() << "[record] No active recording";
    return;
  }
  QTextStream(stdout) << "RECORD_STOP requested\n";
  QTextStream(stdout).flush();
  m_recorder->stop();
  if (m_host.indicator) { m_host.indicator->hideIndicator(); }
  emit recordingStateChanged(false);
}

bool RecordingController::discardPendingRecording() {
  if (isFinishing()) { return false; }
  if (!hasPendingExport()) { return true; }
  SaveExportDialog* dlg
      = m_host.saveExportDialog ? m_host.saveExportDialog() : nullptr;
  if (QMessageBox::question(dlg,
                            i18n::tr("Discard Recording"),
                            i18n::tr("This recording has not been exported "
                                     "yet. Delete the recording cache?"),
                            QMessageBox::Yes | QMessageBox::No,
                            QMessageBox::No)
      != QMessageBox::Yes) {
    return false;
  }
  m_recorder->abort();
  return true;
}

void RecordingController::exportRecording(Format format,
                                          bool   copyToClipboard,
                                          bool   quitOnComplete) {
  if (!hasPendingExport()) {
    if (quitOnComplete) { QCoreApplication::exit(3); }
    return;
  }
  const QString suffix = format == Format::Mp4    ? QStringLiteral("mp4")
                         : format == Format::Webp ? QStringLiteral("webp")
                                                  : QStringLiteral("gif");
  const QString mime   = format == Format::Mp4    ? QStringLiteral("video/mp4")
                         : format == Format::Webp ? QStringLiteral("image/webp")
                                                  : QStringLiteral("image/gif");
  const QString path   = m_host.settings->defaultSavePath(suffix);
  SaveExportDialog* dlg
      = m_host.saveExportDialog ? m_host.saveExportDialog() : nullptr;
  RecordingExportOptions opts
      = dlg ? dlg->recordingExportOptions() : RecordingExportOptions{};
  const bool started = m_recorder->exportAsync(
      path,
      opts,
      [this, path, suffix, mime, copyToClipboard, quitOnComplete](
          const QString& error) {
        SaveExportDialog* dialog
            = m_host.saveExportDialog ? m_host.saveExportDialog() : nullptr;
        if (!error.isEmpty()) {
          QTextStream errOut(stderr);
          errOut << "RECORD_EXPORT_ERROR " << error << "\n";
          errOut.flush();
          if (dialog) {
            dialog->setRecording(
                m_recorder->stats().captured,
                m_recorder->stats().elapsedMs,
                i18n::tr("Export failed; recording cache was preserved. %1")
                    .arg(error),
                m_recorder->hasPendingExport());
          }
          if (!dialog || !dialog->isVisible()) { emit errorOccurred(error); }
          if (quitOnComplete) {
            if (m_recorder && m_recorder->hasPendingExport()) {
              m_recorder->releasePendingForRecovery();
            }
            QCoreApplication::exit(3);
          }
          return;
        }
        QString     message = i18n::tr("Saved to %1").arg(path);
        QTextStream out(stdout);
        if (copyToClipboard) {
          QString    why;
          const bool ok = Clipboard::copyFile(path, mime, &why);
          message       = ok ? i18n::tr("Copied and saved to %1").arg(path)
                             : i18n::tr("Copy failed; saved to %1").arg(path);
          out << (ok ? "RECORD_COPY ok mime=" : "RECORD_COPY_ERROR ")
              << (ok ? (mime + QStringLiteral(" path=") + path) : why) << "\n";
        } else {
          out << "RECORD_EXPORT ok format=" << suffix << " path=" << path
              << "\n";
        }
        out.flush();
        if (dialog) { dialog->setRecording(0, 0, message, false); }
        if (!dialog || !dialog->isVisible()) {
          emit notificationRequested(message);
        }
        if (quitOnComplete) {
          QTimer::singleShot(0, qApp, &QCoreApplication::quit);
        }
      });
  if (!started) {
    if (quitOnComplete) { QCoreApplication::exit(3); }
    return;
  }
  if (dlg) {
    dlg->setRecording(
        0,
        0,
        i18n::tr("Exporting %1 in background…").arg(suffix.toUpper()),
        false);
  }
}

void RecordingController::onRecordingFinished(const QString& gifPath,
                                              int            captured,
                                              int            dropped,
                                              int            failed,
                                              qint64         elapsedMs,
                                              const QString& error) {
  m_recordStopTimer.stop();
  releaseAuxiliaryCapture(false);
  QTextStream out(stdout);
  if (m_host.indicator) { m_host.indicator->hideIndicator(); }
  emit recordingStateChanged(false);

  if (!error.isEmpty()) {
    out << "RECORD_ERROR " << error << "\n";
    out.flush();
#ifdef Q_OS_WIN
    if (!m_recordingRequest.quitWhenFinished) { emit errorOccurred(error); }
#endif
    if (m_recordingRequest.quitWhenFinished) { QCoreApplication::exit(3); }
    return;
  }

  const double seconds      = elapsedMs > 0 ? double(elapsedMs) / 1000.0 : 0.0;
  const double effectiveFps = seconds > 0 ? double(captured) / seconds : 0.0;
  out << "RECORD ok path=" << gifPath << " frames=" << captured
      << " dropped=" << dropped << " failed=" << failed
      << " elapsedMs=" << elapsedMs
      << " fps=" << QString::number(effectiveFps, 'f', 2) << "\n";
  out.flush();

  const bool scripted  = !m_recordingRequest.saveTo.isEmpty();
  const bool quitAfter = m_recordingRequest.quitWhenFinished;
  if (!scripted) {
    if (m_host.settings->quickRecordAutoMp4() && hasPendingExport()) {
      exportRecording(Format::Mp4, true, quitAfter);
    } else {
      emit openSaveExportRequested(true);
    }
  }
  if (scripted && quitAfter) {
    QTimer::singleShot(0, qApp, &QCoreApplication::quit);
  }
}

void RecordingController::startScrollCapture(const SelectionResult& selection) {
  if (m_recordStarting || m_recordTransitionPending || m_recordIntent
      || m_recordCountdownTimer.isActive() || isRecording() || isFinishing()
      || isScrolling()) {
    onScrollFailed(
        i18n::tr("Please finish the active screen recording or scrolling "
                 "capture first."));
    return;
  }
  const QString backendError
      = m_host.backendError ? *m_host.backendError : QString();
  if (!m_host.backend || !backendError.isEmpty()) {
    onScrollFailed(i18n::tr("No available capture backend:") + backendError);
    return;
  }
  ScrollCapturer::Config config;
  config.confirmPartialStop
      = m_host.indicator
        && QGuiApplication::platformName() != QLatin1String("offscreen")
        && QGuiApplication::platformName() != QLatin1String("minimal");
  config.region = selection.mode == SelectionMode::Window
                      ? selection.window.frameGeometry
                      : selection.logicalRect;
  if (m_host.options && m_host.options->scrollMs > 0) {
    config.maxDurationMs = m_host.options->scrollMs;
  }
  if (m_host.indicator) {
    disconnect(m_host.indicator,
               &RecordingIndicator::resetRequested,
               m_scrollCapturer.get(),
               nullptr);
    disconnect(m_host.indicator,
               &RecordingIndicator::autoScrollToggled,
               m_scrollCapturer.get(),
               nullptr);
    disconnect(m_scrollCapturer.get(),
               &ScrollCapturer::started,
               m_host.indicator,
               nullptr);
    disconnect(m_scrollCapturer.get(),
               &ScrollCapturer::progress,
               m_host.indicator,
               nullptr);
    disconnect(m_scrollCapturer.get(),
               &ScrollCapturer::previewUpdated,
               m_host.indicator,
               nullptr);
    disconnect(m_scrollCapturer.get(),
               &ScrollCapturer::stopped,
               m_host.indicator,
               nullptr);
    connect(m_host.indicator,
            &RecordingIndicator::resetRequested,
            m_scrollCapturer.get(),
            &ScrollCapturer::reset);
    connect(m_host.indicator,
            &RecordingIndicator::autoScrollToggled,
            m_scrollCapturer.get(),
            [this]() {
              QString err;
              m_scrollCapturer->setAutoScrollEnabled(
                  !m_scrollCapturer->autoScrollEnabled(),
                  &err);
              if (m_host.indicator && !err.isEmpty()) {
                m_host.indicator->setScrollStatusText(err);
              }
            });
    connect(m_scrollCapturer.get(),
            &ScrollCapturer::started,
            m_host.indicator,
            &RecordingIndicator::showForScroll);
    connect(m_scrollCapturer.get(),
            &ScrollCapturer::progress,
            m_host.indicator,
            &RecordingIndicator::updateScrollStats);
    connect(m_scrollCapturer.get(),
            &ScrollCapturer::previewUpdated,
            m_host.indicator,
            &RecordingIndicator::updateScrollPreview);
    connect(m_scrollCapturer.get(),
            &ScrollCapturer::stopped,
            m_host.indicator,
            &RecordingIndicator::hideIndicator);
  }
  m_scrollCapturer->start(config);
}

void RecordingController::onScrollFinished(const QImage&  image,
                                           const QString& report) {
  QTextStream           out(stdout);
  const ScrollStitcher& stitcher = m_scrollCapturer->stitcher();
  const QSize           fullSize
      = stitcher.outputSize().isValid() ? stitcher.outputSize() : image.size();
  const bool ultraLong = stitcher.exceedsQImageLimit();
  if (fullSize.isEmpty() || (image.isNull() && !ultraLong)) {
    onScrollFailed(i18n::tr("Nothing was stitched.") + report);
    return;
  }

  const QString optSaveTo = m_host.options ? m_host.options->saveTo : QString();
  const bool    optNoCopy = m_host.options && m_host.options->noCopy;
  QString       savedPath = optSaveTo;
  QString       saveError;
  if (savedPath.isEmpty() && m_host.settings->autoSaveAfterCapture()) {
    savedPath = m_host.settings->defaultSavePath();
  }
  if (!savedPath.isEmpty()) {
    const bool ok = stitcher.frameCount() > 0
                        ? stitcher.saveLongImage(savedPath, &saveError)
                        : Settings::saveImage(savedPath, image, &saveError);
    if (!ok) {
      if (saveError.isEmpty()) {
        saveError = i18n::tr(
                        "Failed to save file. Please check the path and "
                        "write permissions: %1")
                        .arg(savedPath);
      }
      SS_WARN() << "[record] Failed to save scrolling capture:" << saveError;
      savedPath.clear();
    }
  }
  if (!saveError.isEmpty()) {
    out << "SAVE_ERROR " << saveError << "\n";
    out.flush();
    if (!optSaveTo.isEmpty()) {
      emit scrollCaptured(image, savedPath);
      if (m_host.options
          && (m_host.options->capture || m_host.options->scrollCapture)) {
        QCoreApplication::exit(4);
      }
      return;
    }
    emit errorOccurred(saveError);
  }

  const bool scripted = !optSaveTo.isEmpty();
  if (!scripted) {
    QString copyError;
    bool    copied = false;
    if (!optNoCopy && m_host.settings->copyAfterCapture()) {
      if (ultraLong) {
        QByteArray fullPng;
        if (stitcher.encodeLongPng(&fullPng, &copyError)
            && Clipboard::copyPngBytes(fullPng, &copyError)) {
          copied = true;
          copyError.clear();
        } else {
          // Never silently truncate >32767px tall images that exceed clipboard
          // limits; auto-save full image and notify user.
          if (savedPath.isEmpty()) {
            const QString fallbackPath = m_host.settings->defaultSavePath();
            QString       fbErr;
            if (stitcher.saveLongImage(fallbackPath, &fbErr)) {
              savedPath = fallbackPath;
            }
          }
          const QString warn
              = savedPath.isEmpty()
                    ? i18n::tr(
                          "Ultra-long image (%1x%2) exceeds clipboard limits "
                          "and could not be copied (%3)")
                          .arg(fullSize.width())
                          .arg(fullSize.height())
                          .arg(copyError)
                    : i18n::tr(
                          "Ultra-long image (%1x%2) exceeds clipboard limits; "
                          "full image saved to: %3")
                          .arg(fullSize.width())
                          .arg(fullSize.height())
                          .arg(savedPath);
          copyError = warn;
          out << "SCROLL_WARN " << warn << "\n";
        }
      } else {
        copied = Clipboard::copyImage(image, &copyError);
      }
    }
    if (!copyError.isEmpty()) { emit errorOccurred(copyError); }
    QTextStream(stdout) << "UI_SILENT scrolling capture finished (no popup): "
                        << (copied ? i18n::tr("Copied to clipboard")
                                   : i18n::tr("Not copied"))
                        << "\n";
    QTextStream(stdout).flush();
  }

  // A single still is still useful, but it is not a completed stitch.
  const bool extended = stitcher.totalDy() > 0;
  const bool partial  = m_scrollCapturer->isPartial();
  emit       scrollCaptured(image, savedPath);

  if (partial) {
    const QString warning = i18n::tr(
        "Only part of the page was captured. Check both ends of the image.");
    out << "SCROLL_WARN " << warning << "\n";
    emit notificationRequested(warning);
  }
  out << (partial    ? "SCROLL partial size="
          : extended ? "SCROLL ok size="
                     : "SCROLL single-frame size=")
      << fullSize.width() << "x" << fullSize.height() << "\n";
  out << "SCROLL_REPORT " << report << "\n";
  if (!savedPath.isEmpty()) { out << "SAVED " << savedPath << "\n"; }
  out.flush();

  if (m_host.isOneShot && m_host.isOneShot() && m_host.options
      && (m_host.options->scrollCapture
          || m_host.options->overlayHoldMs == 0)) {
    const int status = !saveError.isEmpty() ? 4 : partial ? 5 : 0;
    QTimer::singleShot(0, qApp, [status]() { QCoreApplication::exit(status); });
  }
}

void RecordingController::onScrollFailed(const QString& error) {
  QTextStream out(stdout);
  out << "SCROLL_ERROR " << error << "\n";
  out.flush();
  if (m_host.isOneShot && m_host.isOneShot()) {
    QCoreApplication::exit(4);
  } else {
    emit errorOccurred(error);
  }
}

int RecordingController::runScrollCaptureCli() {
  QTextStream   out(stdout);
  const QString backendError
      = m_host.backendError ? *m_host.backendError : QString();
  if (!m_host.backend || !backendError.isEmpty()) {
    out << "SCROLL_ERROR no capture backend available: " << backendError
        << "\n";
    return 2;
  }
  SelectionResult selection;
  if (m_host.options && m_host.options->hasRect) {
    selection.mode        = SelectionMode::Rect;
    selection.logicalRect = m_host.options->rect;
  } else {
    QTimer::singleShot(0, this, [this]() {
      if (m_host.startCapture) { m_host.startCapture(); }
    });
    return QCoreApplication::exec();
  }
  QTimer::singleShot(0, this, [this, selection]() {
    startScrollCapture(selection);
  });
  return QCoreApplication::exec();
}

}  // namespace pinpix
