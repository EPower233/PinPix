#include "app/Application.h"

#include "app/ActionRouter.h"
#include "app/CaptureHistory.h"
#include "app/DiagnosticsRunner.h"
#include "app/HotkeyController.h"
#include "app/RecognitionCoordinator.h"
#include "app/RecordingController.h"
#include "app/Tray.h"
#include "backend/CaptureBackend.h"
#include "config/CapturePreset.h"
#include "config/Settings.h"
#include "editor/EditorWindow.h"
#include "editor/ImagePrint.h"
#include "editor/ProjectFile.h"
#include "i18n/I18n.h"
#include "ocr/OcrEngine.h"
#include "ocr/QrReader.h"
#include "overlay/Overlay.h"
#include "pin/PinContent.h"
#include "pin/PinManager.h"
#include "pin/PinWindow.h"
#include "script/ScriptEngine.h"
#include "scroll/ScrollCapturer.h"
#include "stitch/StitchWindow.h"
#include "ui/FloatingBall.h"
#include "ui/RecordingIndicator.h"
#include "ui/SaveExportDialog.h"
#include "ui/ScriptManagerDialog.h"
#include "ui/SettingsDialog.h"
#include "ui/Theme.h"
#include "util/Clipboard.h"
#include "util/DesktopServices.h"
#include "util/Log.h"
#ifdef PINPIX_WITH_X11
#include "backend/x11/X11Backend.h"
#endif

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QCoreApplication>
#include <QDir>
#include <QEvent>
#include <QEventLoop>
#include <QFileInfo>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QScopedValueRollback>
#include <QSessionManager>
#include <QSocketNotifier>
#include <QTextStream>
#include <QTimer>

#include <unistd.h>
#include <csignal>

namespace {
// Self-pipe for SIGTERM/SIGINT so the event loop shuts down cleanly (including
// KWin helper unload).
int         g_signalFds[2] = {-1, -1};
QEventLoop* g_nestedLoop   = nullptr;

void pinpixSignalHandler(int) {
  if (g_signalFds[1] >= 0) {
    const char    token   = 1;
    const ssize_t written = ::write(g_signalFds[1], &token, 1);
    Q_UNUSED(written)
  }
}
}  // namespace

namespace pinpix {

namespace {
BackendKind parseBackendKind(const QString& value) {
  if (value.compare(QLatin1String("wayland"), Qt::CaseInsensitive) == 0) {
    return BackendKind::Wayland;
  }
  if (value.compare(QLatin1String("kwin"), Qt::CaseInsensitive) == 0
      || value.compare(QLatin1String("wayland-kwin"), Qt::CaseInsensitive)
             == 0) {
    return BackendKind::WaylandKWin;
  }
  if (value.compare(QLatin1String("wlroots"), Qt::CaseInsensitive) == 0
      || value.compare(QLatin1String("wayland-wlroots"), Qt::CaseInsensitive)
             == 0) {
    return BackendKind::WaylandWlroots;
  }
  if (value.compare(QLatin1String("portal"), Qt::CaseInsensitive) == 0
      || value.compare(QLatin1String("wayland-portal"), Qt::CaseInsensitive)
             == 0) {
    return BackendKind::WaylandPortal;
  }
  if (value.compare(QLatin1String("x11"), Qt::CaseInsensitive) == 0) {
    return BackendKind::X11;
  }
  return BackendKind::Auto;
}
}  // namespace

void Application::setNestedEventLoop(QEventLoop* loop) {
  g_nestedLoop = loop;
}

LayeredImage Application::loadEditableFile(const QString& path) {
  const QString suffix = QFileInfo(path).suffix();
  if (suffix.compare(QStringLiteral("pinpix"), Qt::CaseInsensitive) != 0
      && suffix.compare(QStringLiteral("pinkde"), Qt::CaseInsensitive) != 0) {
    return LayeredImage::flat(QImage(path));
  }
  LayeredImage image;
  QString      error;
  if (!loadProject(path, &image, &error)) { SS_WARN() << error; }
  return image;
}

Application::Application(const Options& options, QObject* parent)
    : Application(options, std::unique_ptr<CaptureBackend>(), parent) {}

Application::Application(const Options&                  options,
                         std::unique_ptr<CaptureBackend> backend,
                         QObject*                        parent)
    : QObject(parent), m_options(options), m_backend(std::move(backend)) {
  PinWindow::setApplicationExiting(false);
  m_settings = std::make_unique<Settings>(this);
  m_history  = new CaptureHistory(this);
  connect(m_history,
          &CaptureHistory::pinRequested,
          this,
          [this](const QImage& im) {
            m_pinManager->pinImage(im, m_pinManager->pinAnchor());
          });
  connect(m_history,
          &CaptureHistory::editRequested,
          this,
          [this](const QImage& im) { openEditor(im, {}); });
  connect(m_history,
          &CaptureHistory::pinLayersRequested,
          this,
          [this](const LayeredImage& content) {
            m_pinManager->pinLayered(content, m_pinManager->pinAnchor());
          });
  connect(m_history,
          &CaptureHistory::editLayersRequested,
          this,
          [this](const LayeredImage& content) { openEditor(content, {}); });
  connect(m_history,
          &CaptureHistory::copyRequested,
          this,
          [this](const QImage& im) {
            QString error;
            if (!Clipboard::copyImage(im, &error)) { reportError(error); }
          });
  connect(m_history,
          &CaptureHistory::saveRequested,
          this,
          [this](const QImage& im) {
            savePictureAs(im, m_settings->defaultSavePath(), false);
          });

  const BackendKind requestedBackend = parseBackendKind(m_options.backend);
  const bool inFlatpak = qEnvironmentVariableIsSet("FLATPAK_ID")
                         || QFileInfo::exists(QStringLiteral("/.flatpak-info"));
  m_choice             = BackendFactory::resolve(
      requestedBackend,
      qEnvironmentVariable("XDG_SESSION_TYPE"),
      qEnvironmentVariable("WAYLAND_DISPLAY"),
      qEnvironmentVariable("XDG_CURRENT_DESKTOP"),
      qEnvironmentVariable("HYPRLAND_INSTANCE_SIGNATURE"),
      qEnvironmentVariable("SWAYSOCK"),
      qEnvironmentVariable("NIRI_SOCKET"),
      inFlatpak);
  m_backendReason = m_choice.reason;

  QString error;
  if (!m_backend) { m_backend.reset(BackendFactory::create(m_choice, &error)); }
  if (m_backend) {
    m_backend->setKeepShadowMargin(m_settings->keepShadowMargin());
    m_backend->setIncludeCursor(m_options.includeCursor
                                || m_settings->captureIncludeCursor());
#ifdef PINPIX_WITH_X11
    if (auto* x11 = dynamic_cast<X11Backend*>(m_backend.get())) {
      qApp->installNativeEventFilter(x11);
    }
#endif
    if (!m_backend->initialize(&error)) {
      const bool canFallbackToPortal
          = (requestedBackend == BackendKind::Auto
             || requestedBackend == BackendKind::Wayland)
            && (m_choice.kind == BackendKind::WaylandKWin
                || m_choice.kind == BackendKind::WaylandWlroots);
      if (canFallbackToPortal) {
        BackendChoice portalChoice{
            BackendKind::WaylandPortal,
            i18n::tr("Primary Wayland backend unavailable (%1); fell back to "
                     "XDG Screenshot portal backend")
                .arg(error)};
        QString                         portalError;
        std::unique_ptr<CaptureBackend> portalBackend(
            BackendFactory::create(portalChoice, &portalError));
        if (portalBackend && portalBackend->initialize(&portalError)) {
          portalBackend->setKeepShadowMargin(m_settings->keepShadowMargin());
          portalBackend->setIncludeCursor(
              m_options.includeCursor || m_settings->captureIncludeCursor());
          m_backend       = std::move(portalBackend);
          m_choice        = portalChoice;
          m_backendReason = m_choice.reason;
          error.clear();
          SS_INFO() << "[app]" << m_backendReason;
        }
      }
    }
    if (!error.isEmpty()) {
      m_backendError = error;
      SS_WARN() << "[app] backend initialization failed:" << error;
    } else if (qEnvironmentVariableIsSet("PINPIX_DISABLE_SELF_EXCLUSION")) {
      m_selfExclusion = false;
      SS_WARN() << "[app] PINPIX_DISABLE_SELF_EXCLUSION is set; own windows "
                   "will not be excluded";
    } else {
      QString excludeError;
      m_selfExclusion = m_backend->excludeOwnWindows(true, &excludeError);
      if (!m_selfExclusion) {
        SS_INFO() << "[app] backend lacks self-exclusion; overlay will hide "
                     "before capture:"
                  << excludeError;
      }
    }
  } else {
    m_backendError = error;
  }

  m_pinManager = std::make_unique<PinManager>(
      PinHost{
          m_settings.get(),
          m_backend.get(),
          [this]() { return virtualGeometry(); },
          [this]() { return interactiveGeometry(); },
          [this]() { return isOneShot(); },
          [](const QString& path) { return loadEditableFile(path); },
      },
      this);
  connect(m_pinManager.get(),
          &PinManager::editPinRequested,
          this,
          [this](const LayeredImage& content, PinWindow* source) {
            openEditor(content, QString(), source);
          });
  connect(m_pinManager.get(),
          &PinManager::qrRequested,
          this,
          [this](const QImage& img) { m_recognition->startQr(img); });
  connect(m_pinManager.get(),
          &PinManager::ocrRequested,
          this,
          [this](const QImage& img) { m_recognition->startOcr(img, true); });
  connect(m_pinManager.get(),
          &PinManager::translateRequested,
          this,
          [this](const QString& text) { m_recognition->openTranslator(text); });
  connect(m_pinManager.get(),
          &PinManager::groupsChanged,
          this,
          [this](const QStringList& groups, const QString& active) {
            if (m_tray) { m_tray->setPinGroups(groups, active); }
          });
  connect(m_pinManager.get(),
          &PinManager::notificationRequested,
          this,
          [this](const QString& msg) {
            if (m_tray) { m_tray->notify(msg); }
          });
  connect(m_pinManager.get(),
          &PinManager::errorOccurred,
          this,
          &Application::reportError);
  connect(m_pinManager.get(),
          &PinManager::pinsEmptied,
          this,
          &Application::quitWhenWindowsClose);
  connect(m_pinManager.get(), &PinManager::livePinFailedInOneShot, this, []() {
    QCoreApplication::exit(3);
  });

  m_recognition = std::make_unique<RecognitionCoordinator>(
      RecognitionHost{
          m_settings.get(),
          m_options.ocrLangs,
          m_options.formulaEngine,
          m_options.formulaModelDir,
          [this]() { return isOneShot(); },
      },
      this);
  connect(m_recognition.get(),
          &RecognitionCoordinator::pinClipboardRequested,
          m_pinManager.get(),
          &PinManager::pinClipboard);
  connect(m_recognition.get(),
          &RecognitionCoordinator::pinImageRequested,
          this,
          [this](const QImage& img) {
            m_pinManager->pinImage(img, m_pinManager->pinAnchor());
          });
  connect(m_recognition.get(),
          &RecognitionCoordinator::saveImageRequested,
          this,
          [this](const QImage& img) {
            savePictureAs(img, m_settings->defaultSavePath(), false);
          });
  connect(m_recognition.get(),
          &RecognitionCoordinator::notificationRequested,
          this,
          [this](const QString& msg) {
            if (m_tray) { m_tray->notify(msg); }
          });
  connect(m_recognition.get(),
          &RecognitionCoordinator::errorOccurred,
          this,
          &Application::reportError);

  m_router = std::make_unique<ActionRouter>(this);
  m_router->setRecordValidator(
      [this](const RecordingRequest&, QString* rejectError) {
        return m_recording && m_recording->reserveRecordingRequest(rejectError);
      });
  connect(m_router.get(),
          &ActionRouter::actionTriggered,
          this,
          &Application::handleAction);
  connect(m_router.get(),
          &ActionRouter::recordRequested,
          this,
          [this](const RecordingRequest& request) {
            m_recording->startRecordingRequest(request);
          });

  m_hotkeys = std::make_unique<HotkeyController>(m_settings.get(),
                                                 m_backend.get(),
                                                 this);
  m_hotkeys->setPortalOptions({m_options.hotkeyPortalId,
                               m_options.hotkeyPortalTrigger,
                               m_options.hotkeyPortalMs,
                               m_options.hotkeyPortalListenMs,
                               m_options.hotkeyPortalConfigure});
  connect(m_hotkeys.get(),
          &HotkeyController::actionTriggered,
          this,
          [this](const QString& actionId) {
            // Changing focus to an ignored window must not strand a scroll
            // capture when there is no room for its floating controls.
            if (actionId == QLatin1String("capture") && m_recording
                && m_recording->isScrolling()) {
              startCapture();
              return;
            }
            if (isForegroundAppIgnored(actionId)) {
              SS_INFO() << "[app] foreground app is in ignore list; skipping "
                           "hotkey action:"
                        << actionId;
              return;
            }
            if (actionId == QLatin1String("capture")) {
              if (m_recording && m_recording->isRecording()) {
                SS_INFO() << "[app] global hotkey: stopping recording";
                m_recording->stopRecording();
                return;
              }
              SS_INFO() << "[app] global hotkey triggered capture";
              startCapture();
              return;
            }
            handleAction(actionId);
          });

  m_overlay       = std::make_unique<Overlay>();
  m_activeOverlay = m_overlay.get();
  wireOverlay(m_overlay.get());

  m_recordingIndicator = std::make_unique<RecordingIndicator>();
  m_recording          = std::make_unique<RecordingController>(
      RecordingHost{
          &m_options,
          m_settings.get(),
          m_backend.get(),
          &m_backendError,
          m_overlay.get(),
          m_recordingIndicator.get(),
          [this]() { return m_saveExport.get(); },
          [this]() { return m_capturePreparing; },
          [this]() { return isAnyOverlayVisible(); },
          [this]() { return isOneShot(); },
          [this]() { return virtualGeometry(); },
          [this]() { return interactiveGeometry(); },
          [this](const QRect& geometry, QVector<WindowInfo> windows) {
            positionOverlay(geometry, std::move(windows));
          },
          [this](const QVector<WindowInfo>& windows) {
            startRecordOverlay(windows);
          },
          [this]() {
            ++m_captureGeneration;
            ++m_refreshGeneration;
            m_capturePreparing = false;
            m_refreshInFlight  = false;
            stopAllOverlays();
          },
          [this](bool excluded) { m_selfExclusion = excluded; },
          [this]() { startCapture(); },
      },
      this);
  connect(m_recordingIndicator.get(),
          &RecordingIndicator::scrollControlsUnavailable,
          this,
          &Application::ensureScrollStopAction);
  connect(m_recording.get(),
          &RecordingController::recordingStateChanged,
          this,
          [this](bool active) {
            if (m_tray) { m_tray->setRecording(active); }
          });
  connect(m_recording.get(),
          &RecordingController::openSaveExportRequested,
          this,
          &Application::openSaveExport);
  connect(m_recording.get(),
          &RecordingController::hideSaveExportRequested,
          this,
          [this]() {
            if (m_saveExport) { m_saveExport->hide(); }
          });
  connect(m_recording.get(),
          &RecordingController::scrollCaptured,
          this,
          [this](const QImage& image, const QString& savedPath) {
            if (m_tray && !m_recording->scrollCapturer()->isPartial()
                && m_recording->scrollCapturer()->stitcher().totalDy() == 0) {
              m_tray->notify(i18n::tr(
                  "No new rows matched. Only the first frame was captured."));
            }
            m_lastImage   = image;
            m_lastContent = LayeredImage::flat(image);
            if (!isOneShot() && !image.isNull()) { m_history->add(image); }
            m_lastAnchorRect = virtualGeometry();
            m_lastSavedPath  = savedPath;
            if (m_saveExport) {
              m_saveExport->setScreenshot(m_lastImage, m_lastSavedPath);
            }
          });
  connect(m_recording.get(),
          &RecordingController::notificationRequested,
          this,
          [this](const QString& msg) {
            if (m_tray) { m_tray->notify(msg); }
          });
  connect(m_recording.get(),
          &RecordingController::errorOccurred,
          this,
          [this](const QString& msg) {
            if (m_tray || !isOneShot()) { reportError(msg); }
          });
  initScriptEngine();

  m_captureDelayTimer.setInterval(1000);
  connect(&m_captureDelayTimer, &QTimer::timeout, this, [this]() {
    --m_captureDelayRemaining;
    if (m_captureDelayRemaining > 1) {
      if (m_recordingIndicator) {
        m_recordingIndicator->showCaptureCountdown(m_captureDelayRemaining);
      }
      return;
    }
    m_captureDelayTimer.stop();
    if (m_recordingIndicator) { m_recordingIndicator->showCaptureCountdown(1); }
    // Hide the countdown badge 320 ms before capture so compositor fade-out
    // does not leak into the shot.
    m_captureDelayHideTimer.start(680);
    m_captureDelayFireTimer.start(1000);
  });
  m_captureDelayHideTimer.setSingleShot(true);
  connect(&m_captureDelayHideTimer, &QTimer::timeout, this, [this]() {
    if (m_recordingIndicator) { m_recordingIndicator->hideIndicator(); }
  });
  m_captureDelayFireTimer.setSingleShot(true);
  connect(&m_captureDelayFireTimer, &QTimer::timeout, this, [this]() {
    m_captureDelayRemaining = 0;
    if (m_recordingIndicator) { m_recordingIndicator->hideIndicator(); }
    auto action          = std::move(m_captureDelayAction);
    m_captureDelayAction = nullptr;
    if (action) { action(); }
  });
  connect(m_recordingIndicator.get(),
          &RecordingIndicator::stopRequested,
          this,
          [this]() {
            if (m_captureDelayTimer.isActive()
                || m_captureDelayHideTimer.isActive()
                || m_captureDelayFireTimer.isActive()) {
              cancelDelayedCapture();
              return;
            }
            m_recording->handleIndicatorStop();
          });
  connect(m_recordingIndicator.get(),
          &RecordingIndicator::pauseToggleRequested,
          m_recording.get(),
          &RecordingController::togglePause);

  connect(m_settings.get(),
          &Settings::changed,
          this,
          &Application::applySettings);

  if (::pipe(g_signalFds) == 0) {
    auto* notifier
        = new QSocketNotifier(g_signalFds[0], QSocketNotifier::Read, this);
    connect(notifier, &QSocketNotifier::activated, this, [this]() {
      char          token = 0;
      const ssize_t read  = ::read(g_signalFds[0], &token, 1);
      Q_UNUSED(read)
      SS_INFO() << "[app] received termination signal; shutting down and "
                   "unloading KWin helper script";
      m_pinManager->saveSession();
      m_pinManager->markSessionSavedOnQuit(true);
      m_pinManager->prepareForQuit();
      if (g_nestedLoop) { g_nestedLoop->quit(); }
      QCoreApplication::quit();
    });
    std::signal(SIGTERM, pinpixSignalHandler);
    std::signal(SIGINT, pinpixSignalHandler);
  }
}

Application::~Application() {
  stopAllOverlays();
  for (const auto& editor : std::as_const(m_openEditors)) {
    if (!editor) { continue; }
    disconnect(editor, nullptr, this, nullptr);
    delete editor.data();
  }
  if (m_pinManager) { m_pinManager->destroyAllWindows(); }
  if (m_backend) { m_backend->shutdown(); }
  if (m_router) { m_router->stopServer(); }
}

QString Application::socketPath() {
  return ActionRouter::socketPath();
}

bool Application::forwardAction(const QString& command) {
  return ActionRouter::forwardAction(command);
}

bool Application::sendToExistingInstance(const QString& command) {
  return ActionRouter::sendToExistingInstance(command);
}

bool Application::startServer() {
  return m_router && m_router->startServer();
}

void Application::handleInstanceCommand(const QString& command) {
  if (m_router) { m_router->dispatch(command); }
}

void Application::handleAction(const QString& action) {
  if (action == QLatin1String("settings")) {
    openSettings();
  } else if (action == QLatin1String("history")) {
    m_history->showBrowser();
  } else if (action == QLatin1String("pin-clipboard")) {
    m_pinManager->pinClipboard();
  } else if (action == QLatin1String("restore-pin")) {
    m_pinManager->restorePin();
  } else if (action == QLatin1String("recover-pins")) {
    m_pinManager->recoverPins();
  } else if (action == QLatin1String("toggle-pins")) {
    m_pinManager->togglePins();
  } else if (action == QLatin1String("close-pins")) {
    m_pinManager->closeAllPins();
  } else if (action == QLatin1String("clear-pin-history")) {
    m_pinManager->clearPinHistory();
  } else if (action == QLatin1String("hide-selected-pins")) {
    m_pinManager->hideSelectedPins();
  } else if (action == QLatin1String("create-pin-group")) {
    bool          ok   = false;
    const QString name = QInputDialog::getText(nullptr,
                                               i18n::tr("New Pin Group"),
                                               i18n::tr("Enter group name:"),
                                               QLineEdit::Normal,
                                               QString(),
                                               &ok)
                             .trimmed();
    if (ok && !name.isEmpty()) {
      m_pinManager->createPinGroup(name);
      m_pinManager->switchPinGroup(name);
    }
  } else if (action.startsWith(QLatin1String("switch-pin-group:"))) {
    m_pinManager->switchPinGroup(action.mid(17));
  } else if (action == QLatin1String("capture-delay")) {
    startDelayedCapture(m_settings->captureDelaySeconds());
  } else if (action.startsWith(QLatin1String("capture-delay:"))) {
    const int sec = action.mid(14).toInt();
    startDelayedCapture(qBound(0, sec, 60));
  } else if (action == QLatin1String("capture-quick-copy")) {
    m_quickCopyMode = true;
    startCapture();
  } else if (action == QLatin1String("custom-capture")) {
    openCustomCaptureDialog();
  } else if (action == QLatin1String("toggle-floating-ball")) {
    m_settings->setFloatingBallEnabled(!m_settings->floatingBallEnabled());
  } else if (action == QLatin1String("open-script-manager")) {
    openScriptManager();
  } else if (action == QLatin1String("open-stitch")) {
    openStitchWindow();
  } else if (action.startsWith(QLatin1String("run-script-id:"))) {
    const QString id = action.mid(14);
    for (const auto& item : ScriptActionStore::loadAll()) {
      if (item.id == id && item.enabled && m_scriptEngine) {
        const auto res
            = m_scriptEngine->evaluate(item.script,
                                       item.id + QStringLiteral(".js"));
        if (!res.ok) {
          reportError(i18n::tr("Script \"%1\" execution error: %2")
                          .arg(item.title, res.error));
        }
        break;
      }
    }
  } else if (action.startsWith(QLatin1String("run-script:"))) {
    if (m_scriptEngine) {
      const auto res = m_scriptEngine->evaluate(action.mid(11));
      if (!res.ok) {
        reportError(i18n::tr("Script execution error: %1").arg(res.error));
      }
    }
  } else if (action == QLatin1String("capture")) {
    startCapture();
  } else if (action == QLatin1String("record")) {
    m_recording->startRecordFlow();
  } else if (action == QLatin1String("stop-record")) {
    m_recording->stopRecording();
  } else if (action == QLatin1String("quit")) {
    requestQuit();
  }
}

void Application::requestQuit() {
  if (m_recording && m_recording->handleQuitGuard()) { return; }
  cancelDelayedCapture();
  const auto editors = m_openEditors;
  for (const auto& editor : editors) {
    if (editor && !editor->close()) { return; }
  }
  // Persist the pin session before QApplication::quit() closes top-level
  // windows and empties pins; otherwise aboutToQuit sees an empty list and
  // overwrites the session.
  m_pinManager->saveSession();
  m_pinManager->markSessionSavedOnQuit(true);
  m_pinManager->prepareForQuit();
  QCoreApplication::quit();
}

void Application::quitWhenWindowsClose() {
  if (!m_resident && (isOneShot() || m_pinManager->quitWhenPinsClosed())
      && m_pinManager->pins().isEmpty() && m_openEditors.isEmpty()) {
    QCoreApplication::quit();
  }
}

bool Application::isOneShot() const {
  return m_options.selftest || m_options.listWindows || m_options.captureScreen
         || (m_options.capture
             && (!m_options.saveTo.isEmpty() || m_options.noCopy
                 || m_options.openEditor))
         || m_options.hasRect || !m_options.windowHandle.isEmpty()
         || m_options.overlayHoldMs > 0 || !m_options.editPath.isEmpty()
         || !m_options.annotateOut.isEmpty() || m_options.hotkeyStatus
         || m_options.printConfig || m_options.record || m_options.scrollCapture
         || !m_options.ocrPath.isEmpty() || !m_options.qrPath.isEmpty()
         || !m_options.formulaPath.isEmpty() || m_options.hotkeyPortalStatus
         || m_options.hotkeyPortalRequest;
}

void Application::onCommitDataRequest(QSessionManager&) {
  m_pinManager->saveSession();
  m_pinManager->markSessionSavedOnQuit(true);
}

void Application::startResident() {
  m_resident = true;
  m_pinManager->setResident(true);
  m_pinManager->markSessionSavedOnQuit(false);
  connect(qApp,
          &QCoreApplication::aboutToQuit,
          m_pinManager.get(),
          &PinManager::saveSession,
          Qt::UniqueConnection);
  if (auto* guiApp = qobject_cast<QGuiApplication*>(qApp)) {
    connect(guiApp,
            &QGuiApplication::commitDataRequest,
            this,
            &Application::onCommitDataRequest,
            Qt::UniqueConnection);
  }
  qApp->setQuitOnLastWindowClosed(false);
  m_hotkeys->startResident();
  applySettings();
  m_pinManager->restoreSession();
}

void Application::ensureScrollStopAction() {
  if (!m_recording->isScrolling() || m_recordingIndicator->isVisible()) {
    return;
  }
  auto* scroll = m_recording->scrollCapturer();
  if (!m_tray) {
    // A one-shot process has no resident global shortcut. Never start
    // a hidden half-hour capture without a way to finish it.
    if (isOneShot() && m_options.scrollMs <= 0) {
      scroll->stopWithoutControls();
    }
    return;
  }
  // Do not pop up a notification inside the next captured frame.
  auto* menu = m_tray->contextMenu();
  if (!menu) { return; }
  const auto name = QStringLiteral("pinpix-finish-scroll");
  for (const auto* item : menu->actions()) {
    if (item->objectName() == name) { return; }
  }
  auto       label = i18n::tr("Finish Scrolling Capture");
  const auto key   = m_settings->hotkey();
  if (!key.isEmpty()) { label += QLatin1Char('\t') + key; }
  auto* finish = new QAction(label, menu);
  finish->setObjectName(name);
  menu->insertAction(menu->actions().value(0), finish);
  connect(finish, &QAction::triggered, scroll, &ScrollCapturer::stop);
  connect(scroll, &ScrollCapturer::stopped, finish, [menu, finish]() {
    menu->removeAction(finish);
    finish->deleteLater();
  });
}

void Application::applySettings() {
  const QString targetLang  = i18n::resolveLanguage(m_settings->uiLanguage());
  const bool    langChanged = targetLang != i18n::currentLanguage();
  if (langChanged) { i18n::installLanguage(m_settings->uiLanguage()); }

  m_pinManager->applySettings();
  for (const auto& editor : std::as_const(m_openEditors)) {
    if (editor) { editor->reloadShortcuts(); }
  }

  if (m_settings->themeMode() != QLatin1String("system")
      || !m_settings->uiFontFamily().isEmpty()
      || m_settings->uiFontSize() > 0) {
    ui::applyAppearance(m_settings->themeMode(),
                        m_settings->uiFontFamily(),
                        m_settings->uiFontSize());
  }

  if (m_backend) {
    m_backend->setKeepShadowMargin(m_settings->keepShadowMargin());
    m_backend->setIncludeCursor(m_options.includeCursor
                                || m_settings->captureIncludeCursor());
  }
  if (m_history) {
    m_history->setLimits(
        m_settings->captureHistoryEnabled(),
        m_settings->captureHistoryMaxCount(),
        qsizetype(m_settings->captureHistoryMaxMiB()) * 1024 * 1024);
  }
  if (m_resident) {
    if (m_settings->floatingBallEnabled() && !m_floatingBall) {
      m_floatingBall = std::make_unique<FloatingBall>();
      connect(m_floatingBall.get(),
              &FloatingBall::captureRequested,
              this,
              &Application::startCapture);
      connect(m_floatingBall.get(),
              &FloatingBall::actionRequested,
              this,
              &Application::handleInstanceCommand);
      connect(m_floatingBall.get(),
              &FloatingBall::hideRequested,
              this,
              [this]() { m_settings->setFloatingBallEnabled(false); });
      connect(
          m_floatingBall.get(),
          &FloatingBall::positionChanged,
          this,
          [this](const QPoint& pos) { m_settings->setFloatingBallPos(pos); });
      m_floatingBall->showAt(m_settings->floatingBallPos());
    } else if (!m_settings->floatingBallEnabled() && m_floatingBall) {
      m_floatingBall->hide();
      m_floatingBall.reset();
    }
  }

  if (m_settings->trayPersistent() && !m_tray) {
    m_tray = std::make_unique<Tray>();
    m_hotkeys->setTray(m_tray.get());
    const auto runTrayAction = [this](const QString& act) {
      if (act.isEmpty() || act == QLatin1String("none")) { return; }
      if (act == QLatin1String("capture")) {
        startCapture();
      } else {
        handleAction(act);
      }
    };
    connect(m_tray.get(),
            &Tray::captureRequested,
            this,
            [this, runTrayAction]() {
              runTrayAction(m_settings->trayLeftClickAction());
            });
    connect(m_tray.get(),
            &Tray::doubleClickRequested,
            this,
            [this, runTrayAction]() {
              runTrayAction(m_settings->trayDoubleClickAction());
            });
    connect(m_tray.get(),
            &Tray::middleClickRequested,
            this,
            [this, runTrayAction]() {
              runTrayAction(m_settings->trayMiddleClickAction());
            });
    connect(m_tray.get(),
            &Tray::actionRequested,
            this,
            &Application::handleInstanceCommand);
    connect(m_tray.get(), &Tray::recordToggleRequested, this, [this]() {
      if (m_recording && m_recording->isRecording()) {
        m_recording->stopRecording();
      } else {
        m_recording->startRecordFlow();
      }
    });
    connect(m_tray.get(),
            &Tray::settingsRequested,
            this,
            &Application::openSettings);
    connect(m_tray.get(), &Tray::shortcutSettingsRequested, this, []() {
      QString error;
      if (!openKdeShortcutSettings(&error)) { SS_WARN() << "[app]" << error; }
    });
    connect(m_tray.get(),
            &Tray::portalHotkeyRequested,
            m_hotkeys.get(),
            &HotkeyController::requestPortal);
    connect(m_tray.get(), &Tray::saveExportRequested, this, [this]() {
      openSaveExport(false);
    });
    connect(m_tray.get(),
            &Tray::quitRequested,
            this,
            &Application::requestQuit);
    m_tray->setPinGroups(m_pinManager->pinGroups(),
                         m_pinManager->activePinGroup());
    refreshTrayScripts();
    SS_INFO() << "[app] tray created";
  } else if (!m_settings->trayPersistent() && m_tray) {
    m_hotkeys->setTray(nullptr);
    m_tray.reset();
    SS_INFO() << "[app] tray removed (persistent tray disabled in settings)";
  } else if (langChanged && m_tray) {
    m_tray->retranslateUi();
    m_tray->setPinGroups(m_pinManager->pinGroups(),
                         m_pinManager->activePinGroup());
    refreshTrayScripts();
  }

  // Rebuilding or enabling the tray mid-capture recreates its menu.
  if (m_tray) { ensureScrollStopAction(); }

  // Rebuild an open SettingsDialog on the next event-loop turn so switching
  // languages updates its title, navigation sidebar, and page controls
  // immediately without deleting the sender combo box mid-signal.
  if (langChanged && m_settingsDialog) {
    auto*       oldDialog = qobject_cast<SettingsDialog*>(m_settingsDialog);
    const int   page      = oldDialog ? oldDialog->currentPageIndex() : 0;
    const QRect geo       = m_settingsDialog->geometry();
    const bool  visible   = m_settingsDialog->isVisible();
    const QPointer<QWidget> oldGuard(m_settingsDialog);
    QTimer::singleShot(0, this, [this, oldGuard, page, geo, visible]() {
      if (!oldGuard || m_settingsDialog != oldGuard) { return; }
      oldGuard->hide();
      oldGuard->deleteLater();
      m_settingsDialog = nullptr;
      if (!visible) { return; }
      openSettings();
      if (auto* refreshed = qobject_cast<SettingsDialog*>(m_settingsDialog)) {
        if (geo.isValid()) { refreshed->setGeometry(geo); }
        refreshed->setCurrentPageIndex(page);
      }
    });
  }

  m_hotkeys->apply(m_settings->hotkey());
}

void Application::openSettings() {
  if (m_settingsDialog) {
    m_settingsDialog->show();
    m_settingsDialog->raise();
    m_settingsDialog->activateWindow();
    return;
  }
  auto* dialog = new SettingsDialog(m_settings.get(), m_backend.get(), nullptr);
  dialog->setAttribute(Qt::WA_DeleteOnClose, true);
  if (!qEnvironmentVariable("PINPIX_UI_GRAB").isEmpty()) {
    dialog->show();
    QTimer::singleShot(200, this, [dialog]() {
      const QString path = qEnvironmentVariable("PINPIX_UI_GRAB");
      dialog->grab().save(path);
      QTextStream(stdout) << "UI_GRAB " << path
                          << " size=" << dialog->size().width() << "x"
                          << dialog->size().height() << "\n";
      QTextStream(stdout).flush();
      QCoreApplication::quit();
    });
    return;
  }
  m_settingsDialog = dialog;
  connect(dialog, &QObject::destroyed, this, [this, dialog]() {
    if (m_settingsDialog == dialog) { m_settingsDialog = nullptr; }
  });
  connect(dialog,
          &SettingsDialog::hotkeyPortalRequested,
          m_hotkeys.get(),
          &HotkeyController::requestPortal);
  connect(dialog,
          &SettingsDialog::hotkeyPortalConfigureRequested,
          m_hotkeys.get(),
          &HotkeyController::configurePortal);
  connect(dialog,
          &SettingsDialog::hotkeyChanged,
          m_hotkeys.get(),
          &HotkeyController::apply);
  connect(dialog,
          &SettingsDialog::scriptManagerRequested,
          this,
          &Application::openScriptManager);
  dialog->show();
  dialog->raise();
  dialog->activateWindow();
  QTextStream(stdout) << "SETTINGS_OPENED file=" << m_settings->configFilePath()
                      << "\n";
  QTextStream(stdout).flush();
}

bool Application::isForegroundAppIgnored(const QString& actionId) const {
  if (!m_settings || !m_backend || m_settings->ignoredApps().isEmpty()) {
    return false;
  }
  m_backend->refresh();
  const auto wins = m_backend->windows();
  if (wins.isEmpty()) { return false; }
  // 1) Prefer the compositor-flagged active window (KWin, wlroots, and X11 EWMH
  // set active=true).
  const WindowInfo* top = nullptr;
  for (const auto& w : wins) {
    if (w.minimized || !w.visible || w.appId.isEmpty() || w.captureOverlay) {
      continue;
    }
    if (w.active) {
      top = &w;
      break;
    }
  }
  // 2) Fallback when backend or test stub omits active: lowest stackIndex
  // normal non-self window.
  if (!top) {
    for (const auto& w : wins) {
      if (w.minimized || !w.visible || !w.normal || w.appId.isEmpty()
          || w.captureOverlay) {
        continue;
      }
      if (w.appId.compare(QLatin1String(kOwnAppId), Qt::CaseInsensitive) == 0) {
        continue;
      }
      if (!top || w.stackIndex < top->stackIndex) { top = &w; }
    }
  }
  return top && m_settings->isAppIgnored(top->appId, actionId);
}

void Application::initScriptEngine() {
  ScriptHostBridge bridge;
  bridge.screenShot = [this](int shotAction) {
    if (shotAction == PixPinScriptApi::Copy) {
      m_quickCopyMode       = true;
      m_presetConfirmAction = Overlay::ConfirmAction::Copy;
    } else if (shotAction == PixPinScriptApi::Pin) {
      m_presetConfirmAction = Overlay::ConfirmAction::Pin;
    } else if (shotAction == PixPinScriptApi::CopyOcrText) {
      m_presetConfirmAction = Overlay::ConfirmAction::CopyOcr;
    } else if (shotAction == PixPinScriptApi::Save
               || shotAction == PixPinScriptApi::QuickSave) {
      m_presetConfirmAction = Overlay::ConfirmAction::Save;
    } else if (shotAction == PixPinScriptApi::Print) {
      m_presetConfirmAction = Overlay::ConfirmAction::Print;
    } else if (shotAction == PixPinScriptApi::LongShot) {
      m_presetConfirmAction = Overlay::ConfirmAction::Scroll;
    } else if (shotAction == PixPinScriptApi::GifShot) {
      m_presetConfirmAction = Overlay::ConfirmAction::Record;
    } else {
      m_presetConfirmAction = Overlay::ConfirmAction::Plain;
    }
    startCapture();
  };
  bridge.delayScreenShot = [this](int delaySec, const QRect& rect) {
    if (!rect.isEmpty()) {
      CapturePreset p;
      p.name         = QStringLiteral("script");
      p.usePosition  = true;
      p.position     = rect.topLeft();
      p.size         = rect.size();
      p.delaySeconds = delaySec;
      runCapturePreset(p);
    } else {
      startDelayedCapture(delaySec);
    }
  };
  bridge.directScreenShot
      = [this](const QRect& rect, int shotAction, const QString& savePath) {
          if (!m_backend) { return; }
          const QRect target = rect.isEmpty() ? interactiveGeometry() : rect;
          m_backend->captureRect(
              QRectF(target),
              [this, shotAction, savePath, target](const CaptureImage& cap) {
                if (!cap.ok()) {
                  reportError(cap.error);
                  return;
                }
                if (!savePath.isEmpty()) {
                  QString err;
                  if (!Settings::saveImage(savePath,
                                           cap.image,
                                           &err,
                                           m_settings->exportQuality())) {
                    reportError(err);
                  }
                  return;
                }
                if (shotAction == PixPinScriptApi::Pin) {
                  m_pinManager->pinImage(cap.image, target.topLeft());
                } else if (shotAction == PixPinScriptApi::Copy) {
                  Clipboard::copyImage(cap.image);
                } else if (shotAction == PixPinScriptApi::CopyOcrText) {
                  m_recognition->copyOcr(cap.image);
                } else if (shotAction == PixPinScriptApi::OcrTable) {
                  m_recognition->openTableOcr(cap.image);
                } else if (shotAction == PixPinScriptApi::OcrDocument) {
                  m_recognition->openDocumentOcr(cap.image);
                } else if (shotAction == PixPinScriptApi::LatexRecognition) {
                  m_recognition->openFormulaOcr(cap.image);
                } else if (shotAction == PixPinScriptApi::Translate) {
                  const auto ocr = OcrEngine::recognizeTsv(cap.image);
                  m_recognition->openTranslator(ocr.text, cap.image, ocr.boxes);
                } else if (shotAction == PixPinScriptApi::Print) {
                  showPrintPreviewDialog(cap.image, nullptr);
                } else if (shotAction == PixPinScriptApi::QuickSave) {
                  QString err;
                  Settings::saveImage(m_settings->defaultSavePath(),
                                      cap.image,
                                      &err,
                                      m_settings->exportQuality());
                } else {
                  finishCapture(cap);
                }
              });
        };
  bridge.getSpecialRect = [this](int type) -> QRect {
    if (type == PixPinScriptApi::SpRectAllScreen) { return virtualGeometry(); }
    if (type == PixPinScriptApi::SpRectLastShotRect
        && m_lastAnchorRect.isValid()) {
      return m_lastAnchorRect;
    }
    if ((type == PixPinScriptApi::SpRectActiveWindow
         || type == PixPinScriptApi::SpRectWindowUnderMouse)
        && m_backend) {
      const auto wins = m_backend->windows();
      if (!wins.isEmpty()) { return wins.first().frameGeometry.toRect(); }
    }
    return interactiveGeometry();
  };
  bridge.openCustomScreenShot = [this]() { openCustomCaptureDialog(); };
  bridge.pinFromClipboard     = [this]() { m_pinManager->pinClipboard(); };
  bridge.pinFromFiles         = [this](const QStringList& files) {
    for (const QString& f : files) {
      QString err;
      auto    payload = std::make_shared<PinPayload>(localPinPayload(f, &err));
      if (!payload->isNull()) {
        m_pinManager->pinLayered(LayeredImage::flat(payload->preview),
                                 m_pinManager->pinAnchor(),
                                 nullptr,
                                 payload);
      }
    }
  };
  bridge.restoreLastClosedPin = [this]() { m_pinManager->restorePin(); };
  bridge.closeAllPins         = [this]() { m_pinManager->closeAllPins(); };
  bridge.hideOrShowAllPins    = [this]() { m_pinManager->togglePins(); };
  bridge.hideOrShowPinsExceptSelected
      = [this]() { m_pinManager->hideSelectedPins(); };
  bridge.isAllPinHidden = [this]() { return m_pinManager->pinsHidden(); };
  bridge.switchPinGroup = [this](const QString& group) {
    m_pinManager->cycleOrSwitchPinGroup(group);
  };
  bridge.toggleMousePenetration
      = [this]() { m_pinManager->toggleMousePenetration(); };
  bridge.setDisableShortcuts = [this](bool disabled) {
    if (m_hotkeys) { m_hotkeys->setShortcutsDisabled(disabled); }
  };
  bridge.isDisableShortcuts = [this]() {
    return m_hotkeys ? m_hotkeys->isShortcutsDisabled() : false;
  };
  bridge.openConfigurationWindow = [this]() { openSettings(); };
  bridge.openStitching
      = [this]() { handleAction(QStringLiteral("open-stitch")); };
  bridge.translateClipboard = [this]() {
    const QString text = QGuiApplication::clipboard()
                             ? QGuiApplication::clipboard()->text()
                             : QString();
    m_recognition->openTranslator(text);
  };
  bridge.openLongScreenShot = [this](const QRect& rect) {
    SelectionResult sel;
    sel.logicalRect
        = rect.isEmpty() ? QRectF(interactiveGeometry()) : QRectF(rect);
    m_recording->startScrollCapture(sel);
  };
  bridge.openGifScreenShot = [this](const QRect& rect) {
    RecordingRequest req;
    req.hasRect = !rect.isEmpty();
    req.rect    = QRectF(rect);
    m_recording->startRecordingRequest(req);
  };
  bridge.gifShotPause       = [this]() { m_recording->togglePause(); };
  bridge.saveAllPinImagesTo = [this](const QString& dirPath) {
    return m_pinManager->saveAllPinImagesTo(dirPath);
  };
  bridge.logMessage = [this](const QString& msg) {
    if (m_tray) { m_tray->notify(msg); }
  };
  m_scriptEngine = std::make_unique<ScriptEngine>(bridge, this);
}

void Application::openScriptManager() {
  if (!m_scriptEngine) { initScriptEngine(); }
  auto* dlg = new ScriptManagerDialog(m_scriptEngine.get(), nullptr);
  dlg->setAttribute(Qt::WA_DeleteOnClose, true);
  connect(dlg,
          &ScriptManagerDialog::scriptsChanged,
          this,
          &Application::refreshTrayScripts);
  dlg->show();
  dlg->raise();
  dlg->activateWindow();
}

void Application::openStitchWindow() {
  if (m_stitchWindow) {
    m_stitchWindow->show();
    m_stitchWindow->raise();
    m_stitchWindow->activateWindow();
    return;
  }
  auto* win = new StitchWindow(nullptr);
  win->setAttribute(Qt::WA_DeleteOnClose, true);
  m_stitchWindow = win;
  win->setPinsSupplier([this]() {
    QVector<QPair<QString, QImage>> res;
    const auto&                     pins = m_pinManager->pins();
    for (int i = 0; i < pins.size(); ++i) {
      if (pins.at(i) && !pins.at(i)->image().isNull()) {
        res.append({i18n::tr("Pin %1").arg(i + 1), pins.at(i)->image()});
      }
    }
    return res;
  });
  win->setHistorySupplier([this]() {
    QVector<QPair<QString, QImage>> res;
    if (!m_history) { return res; }
    for (int i = 0; i < m_history->count(); ++i) {
      const QImage img = m_history->imageAt(i);
      if (!img.isNull()) {
        res.append({i18n::tr("History %1").arg(i + 1), img});
      }
    }
    return res;
  });
  connect(win, &StitchWindow::copyRequested, this, [this](const QImage& img) {
    QString err;
    if (!Clipboard::copyImage(img, &err)) {
      reportError(err);
    } else if (m_tray) {
      m_tray->notify(i18n::tr("Copied stitched image"));
    }
  });
  connect(win, &StitchWindow::saveRequested, this, [this](const QImage& img) {
    savePictureAs(img, m_settings->defaultSavePath(), false);
  });
  connect(win, &StitchWindow::pinRequested, this, [this](const QImage& img) {
    m_pinManager->pinImage(img, m_pinManager->pinAnchor());
  });
  connect(win, &StitchWindow::editRequested, this, [this](const QImage& img) {
    openEditor(img, {});
  });
  win->show();
  win->raise();
  win->activateWindow();
}

void Application::refreshTrayScripts() {
  if (m_tray) { m_tray->setScriptActions(ScriptActionStore::loadAll()); }
}

void Application::reportError(const QString& message) {
  SS_WARN() << message;
  if (m_tray) {
    m_tray->notify(message);
  } else if (!isOneShot()) {
    QMessageBox::warning(nullptr, QStringLiteral("PinPix"), message);
  }
}

int Application::run() {
  QTextStream out(stdout);

  auto makeDiagnostics = [this]() {
    DiagnosticsHost host{
        m_options,
        m_choice,
        m_settings.get(),
        m_backend.get(),
        m_backendError,
        m_backendReason,
        m_selfExclusion,
        m_overlay.get(),
        m_recording->scrollCapturer(),
        [this]() -> const QVector<QPointer<PinWindow>>& {
          return m_pinManager->pins();
        },
        [this]() -> const SelectionResult& { return m_pendingSelection; },
        [this]() { return virtualGeometry(); },
        [this]() { startCapture(); },
        [this](const QImage& img, const QPoint& anchor) {
          m_pinManager->pinImage(img, anchor);
        },
        [](QEventLoop* loop) { setNestedEventLoop(loop); },
    };
    return DiagnosticsRunner(std::move(host), this);
  };

  if (m_options.doctor) { return makeDiagnostics().runDoctor(); }
  if (m_options.selftest) {
    out << "BACKEND_CHOICE " << m_backendReason << "\n";
    out.flush();
    return makeDiagnostics().runSelfTest();
  }
  if (m_options.probePortal) {
    return makeDiagnostics().runPortalScreencastProbe(
        m_options.portalTokenFile);
  }
  if (!m_options.benchCapturePath.isEmpty()) {
    return makeDiagnostics().runBenchCapture(m_options.benchCapturePath);
  }
  if (!m_options.inplaceDemoOut.isEmpty()) {
    return makeDiagnostics().runInplaceDemo(m_options.inplaceDemoOut);
  }
  if (!m_options.pinDemoOut.isEmpty()) {
    return makeDiagnostics().runPinDemo(m_options.pinDemoOut);
  }
  if (!m_options.pinPath.isEmpty()) {
    return m_pinManager->runPinFile(m_options.pinPath);
  }
  if (m_options.printConfig) { return makeDiagnostics().runPrintConfig(); }
  if (m_options.hotkeyStatus) { return m_hotkeys->runStatusCli(); }
  if (!m_options.setHotkey.isEmpty()) {
    return m_hotkeys->runSetHotkeyCli(m_options.setHotkey);
  }
  if (m_options.settings) {
    if (sendToExistingInstance(QStringLiteral("settings"))) { return 0; }
    openSettings();
    return QCoreApplication::exec();
  }
  if (m_options.recordStop) {
    if (sendToExistingInstance(QStringLiteral("stop-record"))) {
      out << "RECORD_STOP_FORWARDED\n";
      out.flush();
      return 0;
    }
    out << "RECORD_STOP no-running-instance\n";
    out.flush();
    return 1;
  }
  if (m_options.record) {
    RecordingRequest request;
    request.hasRect = m_options.hasRect;
    request.rect    = m_options.rect;
    request.seconds = m_options.seconds;
    request.saveTo  = m_options.saveTo.isEmpty()
                          ? QString()
                          : QFileInfo(m_options.saveTo).absoluteFilePath();
    request.quitWhenFinished = true;
    QString                           forwardError;
    const ActionRouter::ForwardResult forwarded
        = ActionRouter::sendRecordToExistingInstance(request, &forwardError);
    if (forwarded == ActionRouter::ForwardResult::Accepted) {
      out << "RECORD_FORWARDED " << (request.hasRect ? "rect" : "interactive")
          << "\n";
      out.flush();
      return 0;
    }
    if (forwarded == ActionRouter::ForwardResult::Rejected
        || forwarded == ActionRouter::ForwardResult::Unconfirmed) {
      out << "RECORD_ERROR " << forwardError << "\n";
      out.flush();
      return 3;
    }
    qApp->setQuitOnLastWindowClosed(false);
    if (!startServer() || !m_recording->startRecordingRequest(request)) {
      return 3;
    }
    return QCoreApplication::exec();
  }
  if (m_options.hotkeyPortalStatus) { return m_hotkeys->runPortalStatusCli(); }
  if (m_options.hotkeyPortalRequest) {
    return m_hotkeys->runPortalRequestCli();
  }
  if (!m_options.qrPath.isEmpty()) {
    const auto result = decodeQr(QImage(m_options.qrPath));
    const auto json   = QJsonDocument(QJsonArray::fromStringList(result.texts))
                            .toJson(QJsonDocument::Compact);
    out << QString::fromUtf8(json) << "\n";
    if (!result.error.isEmpty()) {
      QTextStream(stderr) << result.error << "\n";
    }
    return result.texts.isEmpty() ? 3 : 0;
  }
  if (!m_options.runScript.isEmpty() || !m_options.scriptFile.isEmpty()) {
    if (!m_options.runScript.isEmpty()
        && sendToExistingInstance(QStringLiteral("run-script:")
                                  + m_options.runScript)) {
      out << "FORWARDED_TO_RUNNING_INSTANCE\n";
      out.flush();
      return 0;
    }
    const auto res = !m_options.scriptFile.isEmpty()
                         ? m_scriptEngine->evaluateFile(m_options.scriptFile)
                         : m_scriptEngine->evaluate(m_options.runScript);
    if (!res.ok) {
      QTextStream(stderr) << "SCRIPT_ERROR line=" << res.errorLine << " "
                          << res.error << "\n";
      return 2;
    }
    if (!res.value.isEmpty()) { out << res.value << "\n"; }
    out << "SCRIPT_OK\n";
    out.flush();
    return 0;
  }
  if (!m_options.ocrPath.isEmpty()) {
    return m_recognition->runOcrCli(m_options.ocrPath);
  }
  if (!m_options.formulaPath.isEmpty()) {
    return m_recognition->runFormulaCli(m_options.formulaPath);
  }
  if (m_options.scrollCapture) {
    qApp->setQuitOnLastWindowClosed(false);
    return m_recording->runScrollCaptureCli();
  }
  if (m_options.listWindows) { return makeDiagnostics().runListWindows(); }
  if (!m_options.annotateOut.isEmpty()) {
    return makeDiagnostics().runAnnotateDemo();
  }
  if (!m_options.editPath.isEmpty()) {
    const auto image = loadEditableFile(m_options.editPath);
    if (image.isNull()) {
      out << "EDITOR_ERROR failed to read " << m_options.editPath << "\n";
      return 2;
    }
    openEditor(image, m_options.editPath);
    return QCoreApplication::exec();
  }
  if (m_options.captureScreen || m_options.hasRect
      || !m_options.windowHandle.isEmpty()) {
    const int code = runNonInteractiveCapture();
    if (m_editorOpened) { return QCoreApplication::exec(); }
    return code;
  }
  if (m_options.overlayHoldMs > 0) {
    if (sendToExistingInstance(QStringLiteral("capture"))) {
      out << "FORWARDED_TO_RUNNING_INSTANCE\n";
      return 0;
    }
    if (!startServer()) { return 1; }
    return makeDiagnostics().showOverlayAndHold();
  }
  if (!m_options.presetName.isEmpty()) {
    bool                found = false;
    const CapturePreset preset
        = CapturePresetStore::findByName(m_options.presetName, &found);
    if (!found) {
      out << "PRESET_ERROR preset not found: " << m_options.presetName << "\n";
      return 2;
    }
    qApp->setQuitOnLastWindowClosed(false);
    QTimer::singleShot(0, this, [this, preset]() { runCapturePreset(preset); });
    return QCoreApplication::exec();
  }
  if (m_options.capture && m_options.captureDelaySec > 0 && isOneShot()) {
    qApp->setQuitOnLastWindowClosed(false);
    startDelayedCapture(m_options.captureDelaySec);
    return QCoreApplication::exec();
  }
  if (m_options.capture && isOneShot()) {
    if (!m_backend || !m_backendError.isEmpty()) {
      out << "CAPTURE_ERROR " << m_backendError << "\n";
      return 2;
    }
    qApp->setQuitOnLastWindowClosed(false);
    QTimer::singleShot(0, this, &Application::startCapture);
    return QCoreApplication::exec();
  }
  if (m_options.capture || !m_options.residentAction.isEmpty()) {
    const QString action = m_options.capture ? QStringLiteral("capture")
                                             : m_options.residentAction;
    if (sendToExistingInstance(action)) {
      out << "FORWARDED_TO_RUNNING_INSTANCE\n";
      out.flush();
      return 0;
    }
    if (!startServer()) { return 1; }
    startResident();
    QTimer::singleShot(0, this, [this, action]() {
      handleInstanceCommand(action);
    });
    return QCoreApplication::exec();
  }

  if (sendToExistingInstance(QStringLiteral("capture-already-running-check"))) {
    out << "PINPIX_ALREADY_RUNNING\n";
    out.flush();
    return 0;
  }
  if (!startServer()) { return 1; }
  startResident();
  out << "PINPIX_READY backend="
      << (m_backend ? m_backend->name() : QStringLiteral("none")) << " hotkey="
      << (m_settings->hotkey().isEmpty() ? i18n::tr("(Unbound)")
                                         : m_settings->hotkey())
      << "\n";
  out.flush();
  return QCoreApplication::exec();
}

}  // namespace pinpix
