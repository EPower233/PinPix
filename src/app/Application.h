// Application orchestrator: single-instance routing, tray, hotkeys, capture,
// pins, scrolling capture, recording, and diagnostics.
#pragma once

#include "app/ActionRouter.h"
#include "backend/BackendFactory.h"
#include "core/Types.h"
#include "editor/LayeredImage.h"
#include "overlay/Overlay.h"

#include <QImage>
#include <QObject>
#include <QPointer>
#include <QRectF>
#include <QString>
#include <QTimer>

#include <functional>
#include <memory>
#include <vector>

class QEvent;
class QEventLoop;
class QScreen;
class QWidget;
class QSessionManager;

namespace pinpix {

class CaptureBackend;
class CaptureHistory;
class EditorWindow;
class FloatingBall;
class HotkeyController;
class Overlay;
class PinManager;
class PinWindow;
class RecognitionCoordinator;
class RecordingController;
class RecordingIndicator;
class SaveExportDialog;
class ScriptEngine;
class Settings;
class StitchWindow;
class Tray;

struct Options {
  QString residentAction;
  QString backend     = QStringLiteral("auto");  ///< auto|wayland|x11
  bool    selftest    = false;
  bool    doctor      = false;
  bool    listWindows = false;
  bool capture = false;  ///< Interactive capture (forwards to running instance
                         ///< if present)
  bool    captureScreen   = false;  ///< Non-interactive: entire virtual desktop
  int     captureDelaySec = 0;  ///< --delay N: delay N seconds before capture
  QString presetName;           ///< --preset NAME: run a named capture preset
  bool    allScreens
      = false;  ///< --all-screens: span entire multi-monitor virtual desktop
  bool includeCursor
      = false;   ///< --include-cursor: include mouse pointer in capture
  QRectF  rect;  ///< Non-interactive: --rect x,y,w,h
  bool    hasRect = false;
  QString windowHandle;           ///< Non-interactive: --window <handle>
  QString saveTo;                 ///< --save PATH
  bool    noCopy        = false;  ///< Skip clipboard write (overrides setting)
  int     overlayHoldMs = 0;  ///< --overlay-hold MS: show overlay for N ms then
                              ///< exit (verification)
  QString editPath;     ///< --edit PATH: open an image or project in the editor
  QString annotateIn;   ///< --annotate-in: input image for annotation demo
  QString annotateOut;  ///< --annotate-out: output image for annotation demo
  bool    openEditor
      = false;  ///< --open-editor: open editor immediately after capture
  bool settings = false;  ///< --settings: open settings dialog
  QString
       setHotkey;  ///< --set-hotkey <seq>: save and register hotkey then exit
  bool hotkeyStatus = false;  ///< --hotkey-status: print active hotkey bindings
  bool printConfig  = false;  ///< --print-config: print effective configuration
  bool record       = false;  ///< --record: start recording flow
  bool recordStop
      = false;  ///< --record-stop: ask running instance to stop recording
  int seconds
      = 0;  ///< --seconds N: auto-stop after N seconds (0 = manual stop)
  QString pinPath;  ///< --pin PATH: pin an image or project onto the screen
  bool    scrollCapture = false;  ///< --scroll-capture: scrolling capture
  int     scrollMs
      = 0;  ///< --scroll-ms N: max duration for scrolling capture in ms
  QString qrPath;
  QString ocrPath;   ///< --ocr PATH: run OCR on an image
  QString ocrLangs;  ///< --ocr-langs "chi_sim+eng"
  QString
      formulaPath;  ///< --formula PATH: recognize LaTeX from a formula image
  QString formulaEngine;    ///< --formula-engine auto|onnx|cli|vlm|heuristic
  QString formulaModelDir;  ///< --formula-model-dir DIR: override offline
                            ///< formula model dir
  QString runScript;   ///< --run-script CODE: run inline JS quick-action script
  QString scriptFile;  ///< --script-file PATH: run JS script file
  bool    hotkeyPortalStatus  = false;
  bool    hotkeyPortalRequest = false;
  QString hotkeyPortalTrigger;
  int     hotkeyPortalMs       = 180000;
  int     hotkeyPortalListenMs = 0;
  QString hotkeyPortalId;
  bool    hotkeyPortalConfigure = false;
  QString pinDemoOut;        ///< --pin-demo PREFIX: automated pin verification
  QString inplaceDemoOut;    ///< --inplace-demo PATH: automated in-place
                             ///< annotation verification
  QString benchCapturePath;  ///< --bench-capture PATH: diagnostic fullscreen
                             ///< capture
  bool    probePortal = false;
  QString portalTokenFile;
  bool    probePortalNoStart  = false;
  int     probePipewireFrames = 0;
  QString probePipewireOut;
  int     probePipewireLib = 0;
};

class Application : public QObject {
  Q_OBJECT

public:
  explicit Application(const Options& options, QObject* parent = nullptr);
  Application(const Options&                  options,
              std::unique_ptr<CaptureBackend> backend,
              QObject*                        parent);
  ~Application() override;

  /// Returns the process exit code.
  int                  run();
  static bool          forwardAction(const QString& command);
  PinManager*          pinManager() const { return m_pinManager.get(); }
  RecordingController* recording() const { return m_recording.get(); }

protected:
  bool eventFilter(QObject* watched, QEvent* event) override;

private:
  struct OutputFrame {
    OutputInfo   output;
    CaptureImage capture;
  };
  friend class TestApplication;
  friend class TestLayerWorkflow;
  friend class TestResidentPins;
  friend class TestPinSuiteV2;
  friend class TestAutomationAndScripts;

  static void         setNestedEventLoop(QEventLoop* loop);
  static LayeredImage loadEditableFile(const QString& path);
  static QString      socketPath();
  static bool         sendToExistingInstance(const QString& command);

  // Core lifecycle and action dispatch (Application.cpp)
  bool startServer();
  void handleInstanceCommand(const QString& command);
  void handleAction(const QString& action);
  void startResident();
  void applySettings();
  void ensureScrollStopAction();
  void openSettings();
  void openScriptManager();
  void openStitchWindow();
  bool isForegroundAppIgnored(const QString& actionId) const;
  void initScriptEngine();
  void refreshTrayScripts();
  void requestQuit();
  bool isOneShot() const;
  void reportError(const QString& message);

  // Capture, annotation delivery, and editor launch (ApplicationCapture.cpp)
  QRect        virtualGeometry() const;
  QRect        interactiveGeometry() const;
  bool         useMultiOutputOverlays() const;
  QScreen*     screenForOutput(const OutputInfo& output) const;
  QScreen*     screenForGeometry(const QRect& geometry) const;
  void         wireOverlay(Overlay* overlay);
  void         setActiveOverlay(Overlay* overlay);
  Overlay*     activeOverlay() const;
  void         stopAllOverlays();
  bool         isAnyOverlayVisible() const;
  CaptureImage composeMultiOutputRect(const QRectF& logicalRect) const;
  void         startMultiOutputCapture(quint64                    generation,
                                       const QVector<OutputInfo>& outputs,
                                       const QVector<WindowInfo>& windows,
                                       bool                       synthCursor);
  void         startRecordOverlay(const QVector<WindowInfo>& windows);
  void positionOverlay(const QRect& geometry, QVector<WindowInfo> windows);
  void startCapture();
  void startDelayedCapture(int seconds);
  void startDelayedAction(int seconds, std::function<void()> action);
  void cancelDelayedCapture();
  void openCustomCaptureDialog();
  void runCapturePreset(const struct CapturePreset& preset);
  void refreshOverlayFrame();
  void cancelPendingRefresh();
  void dismissOverlayForLiveCapture(std::function<void()> next,
                                    bool immediateOnOffscreen      = false,
                                    std::function<void()> onCancel = {});
  void toggleAllScreensCapture();
  void handleSelection(const SelectionResult& result);
  void enterAnnotationPhase();
  void finishSelectionPhase();
  void performCapture();
  void finishCapture(const CaptureImage& image,
                     const LayeredImage& content = {});
  int  runNonInteractiveCapture();
  void openEditor(const QImage& image, const QString& sourcePath);
  void openEditor(const LayeredImage& image,
                  const QString&      sourcePath,
                  PinWindow*          source = nullptr);
  void openSaveExport(bool recordingPage);
  void saveAs();
  void savePictureAs(const QImage&  image,
                     const QString& suggested,
                     bool           updateLast);
  void saveToDefault();
  void copyLast();
  void onCommitDataRequest(QSessionManager& manager);
  void quitWhenWindowsClose();

  Options                                 m_options;
  std::unique_ptr<Settings>               m_settings;
  BackendChoice                           m_choice;
  std::unique_ptr<CaptureBackend>         m_backend;
  std::unique_ptr<ActionRouter>           m_router;
  std::unique_ptr<HotkeyController>       m_hotkeys;
  std::unique_ptr<Overlay>                m_overlay;
  std::vector<std::unique_ptr<Overlay>>   m_extraOverlays;
  QPointer<Overlay>                       m_activeOverlay;
  QVector<OutputFrame>                    m_multiOutputFrames;
  bool                                    m_forwardingKey = false;
  std::unique_ptr<SaveExportDialog>       m_saveExport;
  std::unique_ptr<Tray>                   m_tray;
  std::unique_ptr<FloatingBall>           m_floatingBall;
  std::unique_ptr<RecordingIndicator>     m_recordingIndicator;
  std::unique_ptr<ScriptEngine>           m_scriptEngine;
  std::unique_ptr<PinManager>             m_pinManager;
  std::unique_ptr<RecognitionCoordinator> m_recognition;
  std::unique_ptr<RecordingController>    m_recording;
  CaptureHistory*                         m_history = nullptr;
  QPointer<QWidget>                       m_settingsDialog;
  QPointer<StitchWindow>                  m_stitchWindow;

  bool                   m_capturePreparing = false;
  bool                   m_refreshInFlight  = false;
  bool                   m_quickCopyMode    = false;
  QSize                  m_pendingPresetSize;
  Overlay::ConfirmAction m_presetConfirmAction = Overlay::ConfirmAction::Plain;
  quint64                m_captureGeneration   = 0;
  quint64                m_refreshGeneration   = 0;
  QTimer                 m_captureDelayTimer;
  QTimer                 m_captureDelayHideTimer;
  QTimer                 m_captureDelayFireTimer;
  int                    m_captureDelayRemaining = 0;
  std::function<void()>  m_captureDelayAction;
  QString                m_backendError;
  QString                m_backendReason;
  bool                   m_selfExclusion = false;
  QImage                 m_lastImage;
  LayeredImage           m_lastContent;
  QVector<QPointer<EditorWindow>> m_openEditors;
  bool                            m_resident = false;
  QString                         m_lastSavedPath;
  bool                            m_lastCopyRequested = false;
  bool                            m_lastCopySucceeded = false;
  QRect                           m_lastAnchorRect;
  bool                            m_editorOpened = false;
  Overlay::ConfirmAction m_pendingAction = Overlay::ConfirmAction::Plain;
  SelectionResult        m_pendingSelection;
};

}  // namespace pinpix
