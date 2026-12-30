// PinPix entry point: CLI parsing and application metadata.
#include "app/ActionRouter.h"
#include "app/Application.h"
#include "config/Settings.h"
#include "i18n/I18n.h"
#include "ui/Theme.h"

#include <QApplication>
#include <QByteArrayView>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QDir>
#include <QLoggingCategory>
#include <QRegularExpression>
#include <QTextStream>
#include <QSettings>
#include <cmath>
#include <limits>

int main(int argc, char** argv) {
  // Allow informational subcommands to run headless or with stale
  // DISPLAY/WAYLAND_DISPLAY.
  if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) {
    const bool headlessEnv = qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY")
                             && qEnvironmentVariableIsEmpty("DISPLAY");
    for (int i = 1; i < argc; ++i) {
      const QByteArrayView arg(argv[i]);
      if (arg == "-v" || arg == "--version" || arg == "-h" || arg == "--help"
          || arg == "--help-all"
          || (headlessEnv && (arg == "--doctor" || arg == "--print-config"))) {
        qputenv("QT_QPA_PLATFORM", QByteArrayLiteral("offscreen"));
        break;
      }
    }
  }

  QApplication app(argc, argv);
  QCoreApplication::setApplicationName(QStringLiteral("PinPixWindowsPreview"));
  QCoreApplication::setApplicationVersion(QStringLiteral("1.0.0-win-preview.4"));
  QCoreApplication::setOrganizationName(QStringLiteral("PinPix"));
  QSettings::setDefaultFormat(QSettings::IniFormat);
  QCoreApplication::setOrganizationDomain(QStringLiteral("pinpix.local"));
  // app_id maps to KWin resourceClass; self-exclusion and --selftest Exec
  // checks rely on it.
  QGuiApplication::setDesktopFileName(QStringLiteral("pinpix"));
  QGuiApplication::setApplicationDisplayName(QStringLiteral("PinPix (Windows Preview)"));
  QGuiApplication::setWindowIcon(pinpix::ui::appIcon());

  // Qt >= 6.5 supports per-window shells via LayerShellQt::Window::get().
  // Do not force layer-shell globally: settings, editors and menus need
  // xdg-shell.

  // Suppress Qt's default info/debug categories; PinPix diagnostics
  // ([kwin]/[shot2]/[toast]/[app]) use dedicated output.
  QLoggingCategory::setFilterRules(
      QStringLiteral("*.info=false\n*.debug=false"));

  // Load UI language before CLI parsing so --help and argument errors are
  // localized.
  QString cliLang;
  for (int i = 1; i < argc; ++i) {
    const QString arg = QString::fromLocal8Bit(argv[i]);
    if (arg == QLatin1String("--lang") && i + 1 < argc) {
      cliLang = QString::fromLocal8Bit(argv[++i]);
    } else if (arg.startsWith(QLatin1String("--lang="))) {
      cliLang = arg.mid(7);
    }
  }
  if (!cliLang.isEmpty()) { pinpix::i18n::setCliLanguageOverride(cliLang); }
  pinpix::i18n::installLanguage(
      cliLang.isEmpty() ? pinpix::Settings().uiLanguage() : cliLang);

  QCommandLineParser parser;
  parser.setApplicationDescription(pinpix::i18n::tr(
      "PinPix - Windows x64 testing build"));
  parser.addHelpOption();
  parser.addVersionOption();

  QCommandLineOption langOption(
      QStringLiteral("lang"),
      pinpix::i18n::tr("UI language: system|zh_CN|en"),
      QStringLiteral("code"),
      QStringLiteral(""));
  QCommandLineOption selftestOption(
      QStringLiteral("selftest"),
      pinpix::i18n::tr(
          "Check capture capabilities item by item and print diagnostics"));
  QCommandLineOption doctorOption(
      QStringLiteral("doctor"),
      pinpix::i18n::tr("Detect distro, Wayland compositor, build features, and "
                       "all runtime dependencies with install commands"));
  QCommandLineOption listOption(
      QStringLiteral("list-windows"),
      pinpix::i18n::tr(
          "Print current window list (with geometry and stacking order)"));
  QCommandLineOption captureOption(
      QStringLiteral("capture"),
      pinpix::i18n::tr("Start an interactive capture (forwards to running "
                       "instance if present)"));
  QCommandLineOption screenOption(
      QStringLiteral("capture-screen"),
      pinpix::i18n::tr(
          "Non-interactive: capture entire virtual desktop and exit"));
  QCommandLineOption delayOption(
      QStringLiteral("delay"),
      pinpix::i18n::tr("Start capture after N-second delay"),
      QStringLiteral("seconds"),
      QStringLiteral("0"));
  QCommandLineOption presetOption(
      QStringLiteral("preset"),
      pinpix::i18n::tr("Run custom capture using a named capture preset"),
      QStringLiteral("name"));
  QCommandLineOption allScreensOption(
      QStringLiteral("all-screens"),
      pinpix::i18n::tr("Span selection across entire virtual desktop"));
  QCommandLineOption includeCursorOption(
      QStringLiteral("include-cursor"),
      pinpix::i18n::tr("Include mouse cursor in screenshot"));
  QCommandLineOption rectOption(
      QStringLiteral("rect"),
      pinpix::i18n::tr("Non-interactive: capture rectangle x,y,w,h"),
      QStringLiteral("x,y,w,h"));
  QCommandLineOption windowOption(
      QStringLiteral("window"),
      pinpix::i18n::tr("Non-interactive: capture window by handle"),
      QStringLiteral("handle"));
  QCommandLineOption saveOption(
      QStringLiteral("save"),
      pinpix::i18n::tr("Save the result to this path"),
      QStringLiteral("path"));
  QCommandLineOption noCopyOption(
      QStringLiteral("no-copy"),
      pinpix::i18n::tr(
          "Do not copy to clipboard this time (overrides setting)"));
  QCommandLineOption overlayHoldOption(
      QStringLiteral("overlay-hold"),
      pinpix::i18n::tr("Display the selection overlay for N milliseconds and "
                       "exit (for testing/debugging)"),
      QStringLiteral("ms"));
  QCommandLineOption backendOption(
      QStringLiteral("backend"),
      pinpix::i18n::tr("Backend: auto|windows"),
      QStringLiteral("name"),
      QStringLiteral("auto"));
  QCommandLineOption editOption(
      QStringLiteral("edit"),
      pinpix::i18n::tr("Open a PNG image in the editor"),
      QStringLiteral("path"));
  QCommandLineOption annotateInOption(
      QStringLiteral("annotate-in"),
      pinpix::i18n::tr("Diagnostic: input image for annotation demo"),
      QStringLiteral("path"));
  QCommandLineOption annotateOutOption(
      QStringLiteral("annotate-out"),
      pinpix::i18n::tr("Diagnostic: output image for annotation demo"),
      QStringLiteral("path"));
  QCommandLineOption openEditorOption(
      QStringLiteral("open-editor"),
      pinpix::i18n::tr("Open the editor immediately after this capture "
                       "(overrides capture/openEditorAfterCapture)"));
  QCommandLineOption settingsOption(QStringLiteral("settings"),
                                    pinpix::i18n::tr("Open Settings"));
  QCommandLineOption setHotkeyOption(
      QStringLiteral("set-hotkey"),
      pinpix::i18n::tr("Write and register global shortcut (none = unbind)"),
      QStringLiteral("keys"));
  QCommandLineOption hotkeyStatusOption(
      QStringLiteral("hotkey-status"),
      pinpix::i18n::tr("Print currently active shortcuts"));
  QCommandLineOption printConfigOption(
      QStringLiteral("print-config"),
      pinpix::i18n::tr("Print active configuration"));
  QCommandLineOption recordOption(
      QStringLiteral("record"),
      pinpix::i18n::tr(
          "Record screen (GIF, MP4, Animated WebP): interactive region (use "
          "--rect for direct rectangle, --seconds to auto-stop)"));
  QCommandLineOption recordStopOption(
      QStringLiteral("record-stop"),
      pinpix::i18n::tr("Ask running instance to stop the active recording"));
  QCommandLineOption secondsOption(
      QStringLiteral("seconds"),
      pinpix::i18n::tr("Auto-stop recording after N seconds (0 = manual stop)"),
      QStringLiteral("N"),
      QStringLiteral("0"));
  QCommandLineOption probePortalOption(
      QStringLiteral("probe-portal-screencast"),
      pinpix::i18n::tr(
          "Diagnostic: create portal ScreenCast session to verify persistent "
          "permission (prompts once, silent afterward)"));
  QCommandLineOption probePortalNoStartOption(
      QStringLiteral("probe-portal-no-start"),
      pinpix::i18n::tr("Diagnostic: portal pipeline self-check stopping at "
                       "SelectSources without showing auth dialog"));
  QCommandLineOption probePipewireFramesOption(
      QStringLiteral("probe-pipewire-frames"),
      pinpix::i18n::tr("Diagnostic: consume N frames from portal PipeWire fd "
                       "to disk (requires gst-launch-1.0)"),
      QStringLiteral("count"),
      QStringLiteral("0"));
  QCommandLineOption probePipewireOutOption(
      QStringLiteral("probe-pipewire-out"),
      pinpix::i18n::tr(
          "Diagnostic: directory to save received PipeWire frames"),
      QStringLiteral("dir"),
      QStringLiteral("/tmp/pinpix-pipewire"));
  QCommandLineOption probePipewireLibOption(
      QStringLiteral("probe-pipewire-lib"),
      pinpix::i18n::tr("Diagnostic: capture N frames directly via libpipewire, "
                       "save to disk, and report FPS"),
      QStringLiteral("count"),
      QStringLiteral("0"));
  QCommandLineOption portalTokenOption(
      QStringLiteral("portal-token-file"),
      pinpix::i18n::tr("File to load/save ScreenCast restore token"),
      QStringLiteral("path"),
      QDir::homePath() + QStringLiteral("/.cache/pinpix/screencast.token"));
  QCommandLineOption benchCaptureOption(
      QStringLiteral("bench-capture"),
      pinpix::i18n::tr("Diagnostic: capture a fullscreen frame to disk and "
                       "print frame timestamp"),
      QStringLiteral("path"));
  QCommandLineOption hotkeyPortalStatusOption(
      QStringLiteral("hotkey-portal-status"),
      pinpix::i18n::tr("Report xdg-desktop-portal GlobalShortcuts availability "
                       "and current bindings"));
  QCommandLineOption hotkeyPortalRequestOption(
      QStringLiteral("hotkey-portal-request"),
      pinpix::i18n::tr("Request global shortcut registration from the system "
                       "(prompts for authorization on first run)"));
  QCommandLineOption hotkeyPortalTriggerOption(
      QStringLiteral("hotkey-portal-trigger"),
      pinpix::i18n::tr("Preferred portal trigger, e.g., CTRL+ALT+S; leave "
                       "empty to choose in system dialog"),
      QStringLiteral("keys"),
      QStringLiteral(""));
  QCommandLineOption hotkeyPortalMsOption(
      QStringLiteral("hotkey-portal-ms"),
      pinpix::i18n::tr(
          "Timeout waiting for user response in portal shortcut dialog (ms)"),
      QStringLiteral("ms"),
      QStringLiteral("180000"));
  QCommandLineOption hotkeyPortalListenOption(
      QStringLiteral("hotkey-portal-listen-ms"),
      pinpix::i18n::tr(
          "How long to keep listening after portal shortcut authorization (ms; "
          "0 = exit immediately)"),
      QStringLiteral("ms"),
      QStringLiteral("0"));
  QCommandLineOption hotkeyPortalIdOption(
      QStringLiteral("hotkey-portal-id"),
      pinpix::i18n::tr("Portal shortcut ID (default: capture; a new ID "
                       "triggers re-authorization)"),
      QStringLiteral("id"),
      QStringLiteral(""));
  QCommandLineOption hotkeyPortalConfigureOption(
      QStringLiteral("hotkey-portal-configure"),
      pinpix::i18n::tr("Open the system shortcut configuration dialog after "
                       "portal authorization"));
  QCommandLineOption qrOption(
      QStringLiteral("qr"),
      pinpix::i18n::tr("Recognize QR codes locally and output as a JSON array"),
      QStringLiteral("path"));
  QCommandLineOption ocrOption(
      QStringLiteral("ocr"),
      pinpix::i18n::tr("Run OCR on an image and print result to stdout"),
      QStringLiteral("path"));
  QCommandLineOption ocrLangsOption(
      QStringLiteral("ocr-langs"),
      pinpix::i18n::tr("OCR language (Auto by default: uses chi_sim+eng if "
                       "both are installed)"),
      QStringLiteral("langs"),
      QStringLiteral(""));
  QCommandLineOption formulaOption(
      QStringLiteral("formula"),
      pinpix::i18n::tr("Recognize LaTeX from a math formula image (supports "
                       "offline Pix2Text-MFR ONNX / CLI / VLM / heuristic)"),
      QStringLiteral("path"));
  QCommandLineOption formulaEngineOption(
      QStringLiteral("formula-engine"),
      pinpix::i18n::tr(
          "Formula recognition engine: auto|onnx|cli|vlm|heuristic"),
      QStringLiteral("engine"),
      QStringLiteral(""));
  QCommandLineOption formulaModelDirOption(
      QStringLiteral("formula-model-dir"),
      pinpix::i18n::tr("Offline formula ONNX model directory (default "
                       "~/.local/share/pinpix/models/formula)"),
      QStringLiteral("dir"),
      QStringLiteral(""));
  QCommandLineOption runScriptOption(
      QStringLiteral("run-script"),
      pinpix::i18n::tr("Run a JavaScript quick-action script (supports pixpin "
                       "/ ShotAction / PixConst)"),
      QStringLiteral("code"));
  QCommandLineOption scriptFileOption(
      QStringLiteral("script-file"),
      pinpix::i18n::tr("Run a local JavaScript script file"),
      QStringLiteral("path"));
  QCommandLineOption scrollCaptureOption(
      QStringLiteral("scroll-capture"),
      pinpix::i18n::tr(
          "Scrolling capture: scroll the page while PinPix periodically "
          "captures and stitches frames; scriptable with --rect and "
          "--scroll-ms"),
      QStringLiteral(""));
  QCommandLineOption scrollMsOption(
      QStringLiteral("scroll-ms"),
      pinpix::i18n::tr("Run scrolling capture for at most N milliseconds "
                       "(defaults to 30 minutes fallback)"),
      QStringLiteral("ms"),
      QStringLiteral("0"));
  QCommandLineOption pinOption(
      QStringLiteral("pin"),
      pinpix::i18n::tr("Pin an image or .pinpix project onto the screen"),
      QStringLiteral("path"));
  QCommandLineOption pinDemoOption(
      QStringLiteral("pin-demo"),
      pinpix::i18n::tr(
          "Diagnostic: verify pin drag/zoom/menu/multi-pin/close workflows"),
      QStringLiteral("prefix"));
  QCommandLineOption inplaceDemoOption(
      QStringLiteral("inplace-demo"),
      pinpix::i18n::tr(
          "Diagnostic: verify in-place overlay 1:1 pixel parity and handles, "
          "writing <prefix>-overlay.png and <prefix>-frozen.png"),
      QStringLiteral("prefix"));

  parser.addOption(langOption);
  parser.addOption(selftestOption);
  parser.addOption(doctorOption);
  parser.addOption(listOption);
  parser.addOption(captureOption);
  parser.addOption(screenOption);
  parser.addOption(delayOption);
  parser.addOption(presetOption);
  parser.addOption(allScreensOption);
  parser.addOption(includeCursorOption);
  parser.addOption(rectOption);
  parser.addOption(windowOption);
  parser.addOption(saveOption);
  parser.addOption(noCopyOption);
  parser.addOption(overlayHoldOption);
  parser.addOption(backendOption);
  parser.addOption(editOption);
  parser.addOption(annotateInOption);
  parser.addOption(annotateOutOption);
  parser.addOption(openEditorOption);
  parser.addOption(settingsOption);
  parser.addOption(setHotkeyOption);
  parser.addOption(hotkeyStatusOption);
  parser.addOption(printConfigOption);
  parser.addOption(recordOption);
  parser.addOption(recordStopOption);
  parser.addOption(secondsOption);
  parser.addOption(probePortalOption);
  parser.addOption(probePortalNoStartOption);
  parser.addOption(probePipewireFramesOption);
  parser.addOption(probePipewireOutOption);
  parser.addOption(probePipewireLibOption);
  parser.addOption(portalTokenOption);
  parser.addOption(benchCaptureOption);
  parser.addOption(hotkeyPortalStatusOption);
  parser.addOption(hotkeyPortalRequestOption);
  parser.addOption(hotkeyPortalTriggerOption);
  parser.addOption(hotkeyPortalMsOption);
  parser.addOption(hotkeyPortalListenOption);
  parser.addOption(hotkeyPortalIdOption);
  parser.addOption(hotkeyPortalConfigureOption);
  parser.addOption(qrOption);
  parser.addOption(ocrOption);
  parser.addOption(ocrLangsOption);
  parser.addOption(formulaOption);
  parser.addOption(formulaEngineOption);
  parser.addOption(formulaModelDirOption);
  parser.addOption(runScriptOption);
  parser.addOption(scriptFileOption);
  parser.addOption(scrollCaptureOption);
  parser.addOption(scrollMsOption);
  parser.addOption(pinOption);
  parser.addOption(pinDemoOption);
  parser.addOption(inplaceDemoOption);
  const auto residentActions = pinpix::ActionRouter::residentActions();
  for (const auto& action : residentActions) {
    parser.addOption(QCommandLineOption(action.id, action.description));
  }
  parser.process(app);

  pinpix::Options options;
  for (const auto& action : residentActions) {
    if (!parser.isSet(action.id)) { continue; }
    if (!options.residentAction.isEmpty() || parser.optionNames().size() > 1) {
      QTextStream(stderr) << pinpix::i18n::tr(
          "Use pin, history, or delay options individually")
                          << '\n';
      return 2;
    }
    options.residentAction = action.id;
  }
  if (!options.residentAction.isEmpty()
      && pinpix::Application::forwardAction(options.residentAction)) {
    return 0;
  }
  if (parser.optionNames().size() == 1 && parser.isSet(captureOption)
      && pinpix::Application::forwardAction(QStringLiteral("capture"))) {
    return 0;
  }
  options.selftest      = parser.isSet(selftestOption);
  options.doctor        = parser.isSet(doctorOption);
  options.listWindows   = parser.isSet(listOption);
  options.capture       = parser.isSet(captureOption) || argc == 1;
  options.captureScreen = parser.isSet(screenOption);
  auto parseNonNegInt   = [](const QCommandLineParser& p,
                             const QCommandLineOption& opt,
                             int                       maxVal,
                             int*                      out) -> bool {
    if (!p.isSet(opt)) {
      *out = p.value(opt).toInt();
      return true;
    }
    bool      ok = false;
    const int v  = p.value(opt).trimmed().toInt(&ok);
    if (!ok || v < 0 || v > maxVal) { return false; }
    *out = v;
    return true;
  };

  if (!parseNonNegInt(parser, delayOption, 60, &options.captureDelaySec)) {
    QTextStream(stderr) << pinpix::i18n::tr(
        "--delay requires an integer between 0 and 60 seconds")
                        << '\n';
    return 2;
  }
  options.presetName    = parser.value(presetOption);
  options.allScreens    = parser.isSet(allScreensOption);
  options.includeCursor = parser.isSet(includeCursorOption);
  options.saveTo        = parser.value(saveOption);
  options.noCopy        = parser.isSet(noCopyOption);
  options.windowHandle  = parser.value(windowOption);
  options.backend       = parser.value(backendOption).trimmed();
  static const QStringList kValidBackends{
      QStringLiteral("auto"),
      QStringLiteral("windows"),
                                          QStringLiteral("wayland"),
      QStringLiteral("kwin"),
      QStringLiteral("wayland-kwin"),
      QStringLiteral("wlroots"),
      QStringLiteral("wayland-wlroots"),
      QStringLiteral("portal"),
      QStringLiteral("wayland-portal"),
      QStringLiteral("x11"),
  };
  if (!kValidBackends.contains(options.backend, Qt::CaseInsensitive)) {
    QTextStream(stderr) << pinpix::i18n::tr(
                               "--backend only supports "
                               "auto|wayland|kwin|wlroots|portal|x11, got: %1")
                               .arg(options.backend)
                        << '\n';
    return 2;
  }
  if (!parseNonNegInt(parser,
                      overlayHoldOption,
                      3600000,
                      &options.overlayHoldMs)) {
    QTextStream(stderr) << pinpix::i18n::tr(
        "--overlay-hold requires a valid non-negative millisecond value")
                        << '\n';
    return 2;
  }
  options.editPath     = parser.value(editOption);
  options.annotateIn   = parser.value(annotateInOption);
  options.annotateOut  = parser.value(annotateOutOption);
  options.openEditor   = parser.isSet(openEditorOption);
  options.settings     = parser.isSet(settingsOption);
  options.setHotkey    = parser.value(setHotkeyOption);
  options.hotkeyStatus = parser.isSet(hotkeyStatusOption);
  options.printConfig  = parser.isSet(printConfigOption);
  options.record       = parser.isSet(recordOption);
  options.recordStop   = parser.isSet(recordStopOption);
  bool secondsValid    = false;
  options.seconds      = parser.value(secondsOption).toInt(&secondsValid);
  if (!secondsValid || options.seconds < 0
      || options.seconds > std::numeric_limits<int>::max() / 1000) {
    QTextStream(stderr) << pinpix::i18n::tr(
        "--seconds requires a valid non-negative number of seconds")
                        << '\n';
    return 2;
  }
  options.benchCapturePath     = parser.value(benchCaptureOption);
  options.inplaceDemoOut       = parser.value(inplaceDemoOption);
  options.hotkeyPortalStatus   = parser.isSet(hotkeyPortalStatusOption);
  options.hotkeyPortalRequest  = parser.isSet(hotkeyPortalRequestOption);
  options.hotkeyPortalTrigger  = parser.value(hotkeyPortalTriggerOption);
  options.hotkeyPortalMs       = parser.value(hotkeyPortalMsOption).toInt();
  options.hotkeyPortalListenMs = parser.value(hotkeyPortalListenOption).toInt();
  options.hotkeyPortalId       = parser.value(hotkeyPortalIdOption);
  options.hotkeyPortalConfigure = parser.isSet(hotkeyPortalConfigureOption);
  options.qrPath                = parser.value(qrOption);
  options.ocrPath               = parser.value(ocrOption);
  options.ocrLangs              = parser.value(ocrLangsOption);
  options.formulaPath           = parser.value(formulaOption);
  options.formulaEngine         = parser.value(formulaEngineOption);
  options.formulaModelDir       = parser.value(formulaModelDirOption);
  options.runScript             = parser.value(runScriptOption);
  options.scriptFile            = parser.value(scriptFileOption);
  options.scrollCapture         = parser.isSet(scrollCaptureOption);
  if (!parseNonNegInt(parser,
                      scrollMsOption,
                      std::numeric_limits<int>::max(),
                      &options.scrollMs)) {
    QTextStream(stderr) << pinpix::i18n::tr(
        "--scroll-ms requires a valid non-negative millisecond value")
                        << '\n';
    return 2;
  }
  options.pinPath             = parser.value(pinOption);
  options.pinDemoOut          = parser.value(pinDemoOption);
  options.probePortal         = parser.isSet(probePortalOption);
  options.portalTokenFile     = parser.value(portalTokenOption);
  options.probePortalNoStart  = parser.isSet(probePortalNoStartOption);
  options.probePipewireFrames = parser.value(probePipewireFramesOption).toInt();
  options.probePipewireOut    = parser.value(probePipewireOutOption);
  options.probePipewireLib    = parser.value(probePipewireLibOption).toInt();

  if (parser.isSet(rectOption)) {
    const QStringList parts = parser.value(rectOption).split(QLatin1Char(','));
    if (parts.size() == 4) {
      bool         ok0 = false, ok1 = false, ok2 = false, ok3 = false;
      const double x = parts.at(0).trimmed().toDouble(&ok0);
      const double y = parts.at(1).trimmed().toDouble(&ok1);
      const double w = parts.at(2).trimmed().toDouble(&ok2);
      const double h = parts.at(3).trimmed().toDouble(&ok3);
      if (ok0 && ok1 && ok2 && ok3 && std::isfinite(x) && std::isfinite(y)
          && std::isfinite(w) && std::isfinite(h) && w > 0.0 && h > 0.0) {
        options.rect    = QRectF(x, y, w, h);
        options.hasRect = true;
      }
    }
    if (!options.hasRect) {
      QTextStream(stderr) << pinpix::i18n::tr(
          "--rect requires an argument formatted like 100,200,300,400")
                          << '\n';
      return 2;
    }
  }

  pinpix::Application application(options);
  return application.run();
}
