// Config key-value I/O (~/.config/pinpix/pinpix.conf);
// backup/import-export/image saving live in SettingsStorage.cpp
#include "config/Settings.h"

#include <QFile>
#include <QSettings>
#include <QStandardPaths>

#include <initializer_list>

namespace pinpix {

namespace {

struct IntegerSetting {
  const char* key;
  int         minimum;
  int         maximum;
  int         fallback;

  int read() const {
    bool      ok    = false;
    const int value = QSettings().value(QLatin1String(key)).toInt(&ok);
    return ok ? qBound(minimum, value, maximum) : fallback;
  }

  void write(int value) const {
    QSettings().setValue(QLatin1String(key), qBound(minimum, value, maximum));
  }
};

// Privacy options require explicit opt-in; corrupted or unknown values must
// never be treated as consent.
bool optedIn(const char* key) {
  const auto value
      = QSettings().value(QLatin1String(key)).toString().trimmed().toLower();
  return value == QLatin1String("true") || value == QLatin1String("1");
}

bool readBool(const char* key, bool fallback) {
  return QSettings().value(QLatin1String(key), fallback).toBool();
}

QString readTrimmed(const char* key, const QString& fallback = {}) {
  return QSettings().value(QLatin1String(key), fallback).toString().trimmed();
}

QString cleanChoice(const QString&                     value,
                    std::initializer_list<const char*> allowed,
                    const char*                        fallback) {
  for (const char* candidate : allowed) {
    if (value == QLatin1String(candidate)) { return value; }
  }
  return QString::fromLatin1(fallback);
}

QString readChoice(const char*                        key,
                   std::initializer_list<const char*> allowed,
                   const char*                        fallback,
                   bool                               normalizeLower = false) {
  QString v = QSettings()
                  .value(QLatin1String(key), QString::fromLatin1(fallback))
                  .toString();
  if (normalizeLower) { v = v.trimmed().toLower(); }
  return cleanChoice(v, allowed, fallback);
}

QString cleanTrayAction(const QString& v, const char* fallback) {
  return cleanChoice(v,
                     {"capture",
                      "pin-clipboard",
                      "custom-capture",
                      "history",
                      "toggle-pins",
                      "record",
                      "settings",
                      "none"},
                     fallback);
}

constexpr IntegerSetting kDetectionMode{"capture/detectionMode", 0, 2, 2};
constexpr IntegerSetting kDetectionMargin{"capture/detectionMargin",
                                          -24,
                                          48,
                                          0};
constexpr const char*    kAccessibleDetection = "capture/accessibleDetection";
constexpr IntegerSetting kPinZoomStep{"pin/zoomStep", 1, 50, 10};
constexpr IntegerSetting kPinZoomAnchor{"pin/zoomAnchor", 0, 2, 0};
constexpr IntegerSetting kPinDefaultOpacity{"pin/defaultOpacity", 10, 100, 100};
constexpr const char*    kPinBorder  = "pin/border";
constexpr const char*    kPinAutoOcr = "pin/autoOcr";
constexpr IntegerSetting kPinHistoryMaxCount{"pin/historyMaxCount", 1, 100, 16};
constexpr const char*    kPinHistorySortOrder = "pin/historySortOrder";
constexpr const char*    kPinPlacementPolicy  = "pin/placementPolicy";
constexpr const char*    kPinDuplicatePolicy  = "pin/duplicatePolicy";
constexpr const char*    kPinRestoreSession   = "pin/restoreSession";

constexpr const char*    kCopyAfterCapture = "capture/copyAfterCapture";
constexpr const char*    kSaveDir          = "capture/saveDir";
constexpr const char*    kFilenameTemplate = "capture/filenameTemplate";
constexpr const char*    kAutoSave         = "capture/autoSave";
constexpr const char*    kOpenEditor       = "capture/openEditorAfterCapture";
constexpr const char*    kKeepShadow       = "capture/keepShadowMargin";
constexpr const char*    kHotkey           = "shortcut/hotkey";
constexpr const char*    kPortalAsked      = "shortcut/portalAsked";
constexpr const char*    kGifFps           = "record/fps";
constexpr const char*    kRecordFormat     = "record/format";
constexpr const char*    kTrayPersistent   = "ui/trayPersistent";
constexpr const char*    kAutostartEnabled = "system/autostart";
constexpr const char*    kUiLanguage       = "ui/language";
constexpr const char*    kThemeMode        = "ui/themeMode";
constexpr const char*    kUiFontFamily     = "ui/fontFamily";
constexpr IntegerSetting kUiFontSize{"ui/fontSize", 0, 24, 0};
constexpr const char*    kToolbarIconScale    = "ui/toolbarIconScale";
constexpr const char*    kTrayLeftClick       = "ui/trayLeftClick";
constexpr const char*    kTrayDoubleClick     = "ui/trayDoubleClick";
constexpr const char*    kTrayMiddleClick     = "ui/trayMiddleClick";
constexpr const char*    kIgnoredApps         = "shortcut/ignoredApps";
constexpr const char*    kPinLeftDblClick     = "pin/gestureLeftDblClick";
constexpr const char*    kPinMiddleClick      = "pin/gestureMiddleClick";
constexpr const char*    kPinWheel            = "pin/gestureWheel";
constexpr const char*    kPinCtrlWheel        = "pin/gestureCtrlWheel";
constexpr const char*    kToastAutoHideMs     = "ui/toastAutoHideMs";
constexpr const char*    kFloatingBallEnabled = "ui/floatingBallEnabled";
constexpr const char*    kFloatingBallPos     = "ui/floatingBallPos";
constexpr IntegerSetting kCaptureDelaySeconds{"capture/delaySeconds", 0, 60, 3};
constexpr const char*    kCaptureAllScreens    = "capture/allScreens";
constexpr const char*    kCaptureIncludeCursor = "capture/includeCursor";
constexpr const char*    kShowAlignmentGuides  = "capture/showAlignmentGuides";
constexpr const char*    kShowRuleOfThirds     = "capture/showRuleOfThirds";
constexpr const char*    kColorFormatTemplate  = "capture/colorFormatTemplate";
constexpr IntegerSetting kStyleCornerRadius{"capture/styleCornerRadius",
                                            0,
                                            128,
                                            0};
constexpr IntegerSetting kStyleBorderWidth{"capture/styleBorderWidth",
                                           0,
                                           32,
                                           0};
constexpr const char*    kStyleBorderColor = "capture/styleBorderColor";
constexpr IntegerSetting kStyleShadowRadius{"capture/styleShadowRadius",
                                            0,
                                            48,
                                            0};
constexpr IntegerSetting kStylePadding{"capture/stylePadding", 0, 64, 0};
constexpr const char*    kCaptureHistoryEnabled = "history/captureEnabled";
constexpr IntegerSetting kCaptureHistoryMaxCount{"history/captureMaxCount",
                                                 1,
                                                 200,
                                                 30};
constexpr IntegerSetting kCaptureHistoryMaxMiB{"history/captureMaxMiB",
                                               16,
                                               2048,
                                               256};
constexpr const char*    kSelectionHistoryEnabled = "history/selectionEnabled";
constexpr IntegerSetting kSelectionHistoryMaxCount{"history/selectionMaxCount",
                                                   1,
                                                   500,
                                                   100};
constexpr const char*    kSelectionHistoryList = "capture/selectionHistory";
constexpr IntegerSetting kExportQuality{"capture/exportQuality", 1, 100, 92};
constexpr const char*    kAutoBackupEnabled  = "backup/enabled";
constexpr const char*    kAutoBackupDir      = "backup/dir";
constexpr const char*    kAutoBackupTriggers = "backup/triggers";
constexpr IntegerSetting kAutoBackupRetentionDays{"backup/retentionDays",
                                                  0,
                                                  365,
                                                  30};
constexpr IntegerSetting kAutoBackupMaxFiles{"backup/maxFiles", 0, 10000, 500};
constexpr IntegerSetting kRecordCountdownSeconds{"record/countdownSeconds",
                                                 0,
                                                 10,
                                                 0};
constexpr const char*    kQuickRecordAutoMp4 = "record/quickAutoMp4";
constexpr const char*    kRecordSystemAudio  = "record/systemAudio";
constexpr const char*    kRecordMicrophone   = "record/microphone";
constexpr const char*    kRecordSystemSource = "record/systemSource";
constexpr const char*    kRecordMicSource    = "record/micSource";
constexpr IntegerSetting kRecordSystemVolume{"record/systemVolume",
                                             0,
                                             200,
                                             100};
constexpr IntegerSetting kRecordMicVolume{"record/micVolume", 0, 200, 100};
constexpr const char*    kRecordInputHud      = "record/inputHud";
constexpr const char*    kRecordWebcamEnabled = "record/webcamEnabled";
constexpr const char*    kRecordWebcamDevice  = "record/webcamDevice";
constexpr IntegerSetting kRecordWebcamCorner{"record/webcamCorner", 0, 3, 3};
constexpr const char*    kFormulaEngine      = "ocr/formulaEngine";
constexpr const char*    kFormulaModelDir    = "ocr/formulaModelDir";
constexpr const char*    kFormulaCliCommand  = "ocr/formulaCliCommand";
constexpr const char*    kFormulaVlmEndpoint = "ocr/formulaVlmEndpoint";
constexpr const char*    kFormulaVlmModel    = "ocr/formulaVlmModel";
constexpr const char*    kFormulaVlmApiKey   = "ocr/formulaVlmApiKey";
constexpr const char*    kOcrEngine          = "ocr/engine";
constexpr const char*    kBgRemovalEngine    = "ai/bgRemovalEngine";
constexpr const char*    kInpaintEngine      = "ai/inpaintEngine";

}  // namespace

Settings::Settings(QObject* parent) : QObject(parent) {
  // Organization/application name set to pinpix in main(), so config path is
  // ~/.config/pinpix/pinpix.conf
}

QString Settings::configFilePath() const {
  return QSettings().fileName();
}

// ── Capture & Save ───────────────────────────────────────────────
bool Settings::copyAfterCapture() const {
  return readBool(kCopyAfterCapture, true);
}
void Settings::setCopyAfterCapture(bool value) {
  QSettings().setValue(QLatin1String(kCopyAfterCapture), value);
  emit changed();
}

QString Settings::saveDir() const {
  const QString fallback
      = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation)
        + QStringLiteral("/Screenshots");
  return QSettings().value(QLatin1String(kSaveDir), fallback).toString();
}
void Settings::setSaveDir(const QString& value) {
  QSettings().setValue(QLatin1String(kSaveDir), value);
  emit changed();
}

QString Settings::filenameTemplate() const {
  return QSettings()
      .value(QLatin1String(kFilenameTemplate), QStringLiteral("pinpix_%1"))
      .toString();
}
void Settings::setFilenameTemplate(const QString& value) {
  QSettings().setValue(QLatin1String(kFilenameTemplate), value);
  emit changed();
}

bool Settings::autoSaveAfterCapture() const {
  return readBool(kAutoSave, false);
}
void Settings::setAutoSaveAfterCapture(bool value) {
  QSettings().setValue(QLatin1String(kAutoSave), value);
  emit changed();
}

bool Settings::openEditorAfterCapture() const {
  return readBool(kOpenEditor, false);
}
void Settings::setOpenEditorAfterCapture(bool value) {
  QSettings().setValue(QLatin1String(kOpenEditor), value);
  emit changed();
}

bool Settings::keepShadowMargin() const {
  return readBool(kKeepShadow, true);
}
void Settings::setKeepShadowMargin(bool value) {
  QSettings().setValue(QLatin1String(kKeepShadow), value);
  emit changed();
}

// ── Floating Ball, Delay, Multi-Screen, Guides, Style & History ──
bool Settings::floatingBallEnabled() const {
  return readBool(kFloatingBallEnabled, false);
}
void Settings::setFloatingBallEnabled(bool value) {
  QSettings().setValue(QLatin1String(kFloatingBallEnabled), value);
  emit changed();
}

QPoint Settings::floatingBallPos() const {
  return QSettings()
      .value(QLatin1String(kFloatingBallPos), QPoint(-1, -1))
      .toPoint();
}
void Settings::setFloatingBallPos(const QPoint& pos) {
  QSettings().setValue(QLatin1String(kFloatingBallPos), pos);
}

int Settings::captureDelaySeconds() const {
  return kCaptureDelaySeconds.read();
}
void Settings::setCaptureDelaySeconds(int seconds) {
  kCaptureDelaySeconds.write(seconds);
  emit changed();
}

bool Settings::captureAllScreens() const {
  return readBool(kCaptureAllScreens, false);
}
void Settings::setCaptureAllScreens(bool value) {
  QSettings().setValue(QLatin1String(kCaptureAllScreens), value);
  emit changed();
}

bool Settings::captureIncludeCursor() const {
  return readBool(kCaptureIncludeCursor, false);
}
void Settings::setCaptureIncludeCursor(bool value) {
  QSettings().setValue(QLatin1String(kCaptureIncludeCursor), value);
  emit changed();
}

bool Settings::showAlignmentGuides() const {
  return readBool(kShowAlignmentGuides, false);
}
void Settings::setShowAlignmentGuides(bool value) {
  QSettings().setValue(QLatin1String(kShowAlignmentGuides), value);
  emit changed();
}

bool Settings::showRuleOfThirds() const {
  return readBool(kShowRuleOfThirds, false);
}
void Settings::setShowRuleOfThirds(bool value) {
  QSettings().setValue(QLatin1String(kShowRuleOfThirds), value);
  emit changed();
}

QString Settings::colorFormatTemplate() const {
  return QSettings()
      .value(QLatin1String(kColorFormatTemplate), QString())
      .toString();
}
void Settings::setColorFormatTemplate(const QString& tpl) {
  QSettings().setValue(QLatin1String(kColorFormatTemplate), tpl.trimmed());
  emit changed();
}

CaptureStyle Settings::defaultCaptureStyle() const {
  CaptureStyle s;
  s.cornerRadius      = kStyleCornerRadius.read();
  s.borderWidth       = kStyleBorderWidth.read();
  const QColor border = QColor(
      QSettings()
          .value(QLatin1String(kStyleBorderColor), QStringLiteral("#3daeff"))
          .toString());
  s.borderColor  = border.isValid() ? border : QColor(0x3d, 0xae, 0xff);
  s.shadowRadius = kStyleShadowRadius.read();
  s.padding      = kStylePadding.read();
  return s;
}

void Settings::setDefaultCaptureStyle(const CaptureStyle& style) {
  kStyleCornerRadius.write(style.cornerRadius);
  kStyleBorderWidth.write(style.borderWidth);
  QSettings().setValue(QLatin1String(kStyleBorderColor),
                       style.borderColor.name(QColor::HexArgb));
  kStyleShadowRadius.write(style.shadowRadius);
  kStylePadding.write(style.padding);
  emit changed();
}

bool Settings::captureHistoryEnabled() const {
  return readBool(kCaptureHistoryEnabled, true);
}
void Settings::setCaptureHistoryEnabled(bool value) {
  QSettings().setValue(QLatin1String(kCaptureHistoryEnabled), value);
  emit changed();
}

int Settings::captureHistoryMaxCount() const {
  return kCaptureHistoryMaxCount.read();
}
void Settings::setCaptureHistoryMaxCount(int count) {
  kCaptureHistoryMaxCount.write(count);
  emit changed();
}

int Settings::captureHistoryMaxMiB() const {
  return kCaptureHistoryMaxMiB.read();
}
void Settings::setCaptureHistoryMaxMiB(int mib) {
  kCaptureHistoryMaxMiB.write(mib);
  emit changed();
}

bool Settings::selectionHistoryEnabled() const {
  return readBool(kSelectionHistoryEnabled, true);
}
void Settings::setSelectionHistoryEnabled(bool value) {
  QSettings().setValue(QLatin1String(kSelectionHistoryEnabled), value);
  emit changed();
}

int Settings::selectionHistoryMaxCount() const {
  return kSelectionHistoryMaxCount.read();
}
void Settings::setSelectionHistoryMaxCount(int count) {
  kSelectionHistoryMaxCount.write(count);
  emit changed();
}

int Settings::selectionHistoryCount() {
  return int(
      QSettings().value(QLatin1String(kSelectionHistoryList)).toList().size());
}

void Settings::clearSelectionHistory() {
  QSettings().remove(QLatin1String(kSelectionHistoryList));
}

// ── Export Quality & Auto-Backup Settings ────────────────────────
int Settings::exportQuality() const {
  return kExportQuality.read();
}
void Settings::setExportQuality(int quality) {
  kExportQuality.write(quality);
  emit changed();
}

bool Settings::autoBackupEnabled() const {
  return readBool(kAutoBackupEnabled, false);
}
void Settings::setAutoBackupEnabled(bool enabled) {
  QSettings().setValue(QLatin1String(kAutoBackupEnabled), enabled);
  emit changed();
}

QString Settings::autoBackupDir() const {
  return QSettings()
      .value(QLatin1String(kAutoBackupDir),
             saveDir() + QStringLiteral("/PinPix-Backup"))
      .toString();
}
void Settings::setAutoBackupDir(const QString& dir) {
  QSettings().setValue(QLatin1String(kAutoBackupDir), dir.trimmed());
  emit changed();
}

QStringList Settings::autoBackupTriggers() const {
  const QStringList def{QStringLiteral("copy"),
                        QStringLiteral("save"),
                        QStringLiteral("pin"),
                        QStringLiteral("quickSave"),
                        QStringLiteral("plain")};
  const QVariant    val = QSettings().value(QLatin1String(kAutoBackupTriggers));
  return val.isValid() ? val.toStringList() : def;
}
void Settings::setAutoBackupTriggers(const QStringList& triggers) {
  QSettings().setValue(QLatin1String(kAutoBackupTriggers), triggers);
  emit changed();
}

int Settings::autoBackupRetentionDays() const {
  return kAutoBackupRetentionDays.read();
}
void Settings::setAutoBackupRetentionDays(int days) {
  kAutoBackupRetentionDays.write(days);
  emit changed();
}

int Settings::autoBackupMaxFiles() const {
  return kAutoBackupMaxFiles.read();
}
void Settings::setAutoBackupMaxFiles(int count) {
  kAutoBackupMaxFiles.write(count);
  emit changed();
}

// ── Offline AI & Formula Recognition Settings ────────────────────
QString Settings::formulaEngine() const {
  return readChoice(kFormulaEngine,
                    {"onnx", "cli", "vlm", "heuristic"},
                    "auto",
                    true);
}
void Settings::setFormulaEngine(const QString& engine) {
  QSettings().setValue(QLatin1String(kFormulaEngine),
                       engine.trimmed().toLower());
  emit changed();
}

QString Settings::formulaModelDir() const {
  return readTrimmed(kFormulaModelDir);
}
void Settings::setFormulaModelDir(const QString& dir) {
  QSettings().setValue(QLatin1String(kFormulaModelDir), dir.trimmed());
  emit changed();
}

QString Settings::formulaCliCommand() const {
  return readTrimmed(kFormulaCliCommand);
}
void Settings::setFormulaCliCommand(const QString& cmd) {
  QSettings().setValue(QLatin1String(kFormulaCliCommand), cmd.trimmed());
  emit changed();
}

QString Settings::formulaVlmEndpoint() const {
  return readTrimmed(kFormulaVlmEndpoint);
}
void Settings::setFormulaVlmEndpoint(const QString& endpoint) {
  QSettings().setValue(QLatin1String(kFormulaVlmEndpoint), endpoint.trimmed());
  emit changed();
}

QString Settings::formulaVlmModel() const {
  return readTrimmed(kFormulaVlmModel, QStringLiteral("qwen2.5vl"));
}
void Settings::setFormulaVlmModel(const QString& model) {
  QSettings().setValue(QLatin1String(kFormulaVlmModel), model.trimmed());
  emit changed();
}

QString Settings::formulaVlmApiKey() const {
  return readTrimmed(kFormulaVlmApiKey);
}
void Settings::setFormulaVlmApiKey(const QString& apiKey) {
  QSettings().setValue(QLatin1String(kFormulaVlmApiKey), apiKey.trimmed());
  emit changed();
}

QString Settings::ocrEngine() const {
  return readChoice(kOcrEngine, {"ppocr", "tesseract"}, "auto", true);
}
void Settings::setOcrEngine(const QString& engine) {
  QSettings().setValue(QLatin1String(kOcrEngine), engine.trimmed().toLower());
  emit changed();
}

QString Settings::bgRemovalEngine() const {
  return readChoice(kBgRemovalEngine, {"onnx", "classic"}, "auto", true);
}
void Settings::setBgRemovalEngine(const QString& engine) {
  QSettings().setValue(QLatin1String(kBgRemovalEngine),
                       engine.trimmed().toLower());
  emit changed();
}

QString Settings::inpaintEngine() const {
  return readChoice(kInpaintEngine, {"onnx", "classic"}, "auto", true);
}
void Settings::setInpaintEngine(const QString& engine) {
  QSettings().setValue(QLatin1String(kInpaintEngine),
                       engine.trimmed().toLower());
  emit changed();
}

// ── Auto-Recognition & Pin Behavior ──────────────────────────────
int Settings::detectionMode() const {
  return kDetectionMode.read();
}
void Settings::setDetectionMode(int value) {
  kDetectionMode.write(value);
  emit changed();
}

int Settings::detectionMargin() const {
  return kDetectionMargin.read();
}
void Settings::setDetectionMargin(int value) {
  kDetectionMargin.write(value);
  emit changed();
}

bool Settings::accessibleDetection() const {
  return optedIn(kAccessibleDetection);
}
void Settings::setAccessibleDetection(bool value) {
  QSettings().setValue(QLatin1String(kAccessibleDetection), value);
  emit changed();
}

int Settings::pinZoomStep() const {
  return kPinZoomStep.read();
}
void Settings::setPinZoomStep(int value) {
  kPinZoomStep.write(value);
  emit changed();
}

int Settings::pinZoomAnchor() const {
  return kPinZoomAnchor.read();
}
void Settings::setPinZoomAnchor(int value) {
  kPinZoomAnchor.write(value);
  emit changed();
}

int Settings::pinDefaultOpacity() const {
  return kPinDefaultOpacity.read();
}
void Settings::setPinDefaultOpacity(int value) {
  kPinDefaultOpacity.write(value);
  emit changed();
}

bool Settings::pinBorder() const {
  return readBool(kPinBorder, true);
}
void Settings::setPinBorder(bool value) {
  QSettings().setValue(QLatin1String(kPinBorder), value);
  emit changed();
}

bool Settings::pinAutoOcr() const {
  return readBool(kPinAutoOcr, false);
}
void Settings::setPinAutoOcr(bool value) {
  QSettings().setValue(QLatin1String(kPinAutoOcr), value);
  emit changed();
}

int Settings::pinHistoryMaxCount() const {
  return kPinHistoryMaxCount.read();
}
void Settings::setPinHistoryMaxCount(int value) {
  kPinHistoryMaxCount.write(value);
  emit changed();
}

QString Settings::pinHistorySortOrder() const {
  return readChoice(kPinHistorySortOrder, {"created"}, "closed");
}
void Settings::setPinHistorySortOrder(const QString& order) {
  QSettings().setValue(QLatin1String(kPinHistorySortOrder),
                       cleanChoice(order, {"created"}, "closed"));
  emit changed();
}

QString Settings::pinPlacementPolicy() const {
  return readChoice(kPinPlacementPolicy,
                    {"cursor", "center", "remember"},
                    "cascade");
}
void Settings::setPinPlacementPolicy(const QString& policy) {
  QSettings().setValue(
      QLatin1String(kPinPlacementPolicy),
      cleanChoice(policy, {"cursor", "center", "remember"}, "cascade"));
  emit changed();
}

QString Settings::pinDuplicatePolicy() const {
  return readChoice(kPinDuplicatePolicy, {"focus", "replace"}, "allow");
}
void Settings::setPinDuplicatePolicy(const QString& policy) {
  QSettings().setValue(QLatin1String(kPinDuplicatePolicy),
                       cleanChoice(policy, {"focus", "replace"}, "allow"));
  emit changed();
}

bool Settings::pinRestoreSession() const {
  return optedIn(kPinRestoreSession);
}
void Settings::setPinRestoreSession(bool value) {
  QSettings().setValue(QLatin1String(kPinRestoreSession), value);
  emit changed();
}

// ── Global Hotkeys & Screen Recording Settings ───────────────────
QString Settings::hotkey() const {
  return QSettings().value(QLatin1String(kHotkey), QString()).toString();
}
void Settings::setHotkey(const QString& value) {
  QSettings().setValue(QLatin1String(kHotkey), value);
  emit changed();
}

bool Settings::portalHotkeyAsked() const {
  return readBool(kPortalAsked, false);
}
void Settings::setPortalHotkeyAsked(bool value) {
  QSettings().setValue(QLatin1String(kPortalAsked), value);
}

QString Settings::recordFormat() const {
  return readChoice(kRecordFormat, {"mp4"}, "lossless");
}
void Settings::setRecordFormat(const QString& value) {
  QSettings().setValue(QLatin1String(kRecordFormat),
                       cleanChoice(value, {"mp4"}, "lossless"));
}
bool Settings::recordLossless() const {
  return recordFormat() != QLatin1String("mp4");
}

int Settings::gifFps() const {
  return QSettings().value(QLatin1String(kGifFps), 15).toInt();
}
void Settings::setGifFps(int value) {
  QSettings().setValue(QLatin1String(kGifFps), value);
  emit changed();
}

int Settings::recordCountdownSeconds() const {
  return kRecordCountdownSeconds.read();
}
void Settings::setRecordCountdownSeconds(int seconds) {
  kRecordCountdownSeconds.write(seconds);
  emit changed();
}

bool Settings::quickRecordAutoMp4() const {
  return readBool(kQuickRecordAutoMp4, false);
}
void Settings::setQuickRecordAutoMp4(bool enabled) {
  QSettings().setValue(QLatin1String(kQuickRecordAutoMp4), enabled);
  emit changed();
}

bool Settings::recordSystemAudio() const {
  return readBool(kRecordSystemAudio, false);
}
void Settings::setRecordSystemAudio(bool enabled) {
  QSettings().setValue(QLatin1String(kRecordSystemAudio), enabled);
  emit changed();
}

bool Settings::recordMicrophone() const {
  return readBool(kRecordMicrophone, false);
}
void Settings::setRecordMicrophone(bool enabled) {
  QSettings().setValue(QLatin1String(kRecordMicrophone), enabled);
  emit changed();
}

QString Settings::recordSystemSource() const {
  return readTrimmed(kRecordSystemSource);
}
void Settings::setRecordSystemSource(const QString& source) {
  QSettings().setValue(QLatin1String(kRecordSystemSource), source.trimmed());
  emit changed();
}

QString Settings::recordMicSource() const {
  return readTrimmed(kRecordMicSource);
}
void Settings::setRecordMicSource(const QString& source) {
  QSettings().setValue(QLatin1String(kRecordMicSource), source.trimmed());
  emit changed();
}

int Settings::recordSystemVolume() const {
  return kRecordSystemVolume.read();
}
void Settings::setRecordSystemVolume(int percent) {
  kRecordSystemVolume.write(percent);
  emit changed();
}

int Settings::recordMicVolume() const {
  return kRecordMicVolume.read();
}
void Settings::setRecordMicVolume(int percent) {
  kRecordMicVolume.write(percent);
  emit changed();
}

bool Settings::recordInputHud() const {
  return readBool(kRecordInputHud, false);
}
void Settings::setRecordInputHud(bool enabled) {
  QSettings().setValue(QLatin1String(kRecordInputHud), enabled);
  emit changed();
}

bool Settings::recordWebcamEnabled() const {
  return readBool(kRecordWebcamEnabled, false);
}
void Settings::setRecordWebcamEnabled(bool enabled) {
  QSettings().setValue(QLatin1String(kRecordWebcamEnabled), enabled);
  emit changed();
}

QString Settings::recordWebcamDevice() const {
  return readTrimmed(kRecordWebcamDevice);
}
void Settings::setRecordWebcamDevice(const QString& device) {
  QSettings().setValue(QLatin1String(kRecordWebcamDevice), device.trimmed());
  emit changed();
}

int Settings::recordWebcamCorner() const {
  return kRecordWebcamCorner.read();
}
void Settings::setRecordWebcamCorner(int corner) {
  kRecordWebcamCorner.write(corner);
  emit changed();
}

// ── UI, Tray, Multi-Hotkey, Ignore List & Pin Gestures ───────────
bool Settings::trayPersistent() const {
  return readBool(kTrayPersistent, true);
}
void Settings::setTrayPersistent(bool value) {
  QSettings().setValue(QLatin1String(kTrayPersistent), value);
  emit changed();
}

bool Settings::autostartEnabled() const {
  return QSettings()
      .value(QLatin1String(kAutostartEnabled),
             QFile::exists(autostartDesktopFilePath()))
      .toBool();
}
void Settings::setAutostartEnabled(bool enabled) {
  QSettings().setValue(QLatin1String(kAutostartEnabled), enabled);
  writeAutostartEntry(enabled);
  emit changed();
}

QString Settings::uiLanguage() const {
  return readChoice(kUiLanguage, {"zh_CN", "en"}, "system");
}
void Settings::setUiLanguage(const QString& language) {
  QSettings().setValue(QLatin1String(kUiLanguage),
                       cleanChoice(language, {"zh_CN", "en"}, "system"));
  emit changed();
}

QString Settings::themeMode() const {
  return readChoice(kThemeMode, {"light", "dark"}, "system");
}
void Settings::setThemeMode(const QString& mode) {
  QSettings().setValue(QLatin1String(kThemeMode),
                       cleanChoice(mode, {"light", "dark"}, "system"));
  emit changed();
}

QString Settings::uiFontFamily() const {
  return readTrimmed(kUiFontFamily);
}
void Settings::setUiFontFamily(const QString& family) {
  QSettings().setValue(QLatin1String(kUiFontFamily), family.trimmed());
  emit changed();
}

int Settings::uiFontSize() const {
  return kUiFontSize.read();
}
void Settings::setUiFontSize(int pt) {
  kUiFontSize.write(pt);
  emit changed();
}

double Settings::toolbarIconScale() const {
  return qBound(
      0.8,
      QSettings().value(QLatin1String(kToolbarIconScale), 1.0).toDouble(),
      1.6);
}
void Settings::setToolbarIconScale(double scale) {
  QSettings().setValue(QLatin1String(kToolbarIconScale),
                       qBound(0.8, scale, 1.6));
  emit changed();
}

QString Settings::trayLeftClickAction() const {
  return cleanTrayAction(
      QSettings()
          .value(QLatin1String(kTrayLeftClick), QStringLiteral("capture"))
          .toString(),
      "capture");
}
void Settings::setTrayLeftClickAction(const QString& action) {
  QSettings().setValue(QLatin1String(kTrayLeftClick),
                       cleanTrayAction(action, "capture"));
  emit changed();
}

QString Settings::trayDoubleClickAction() const {
  return cleanTrayAction(
      QSettings()
          .value(QLatin1String(kTrayDoubleClick), QStringLiteral("capture"))
          .toString(),
      "capture");
}
void Settings::setTrayDoubleClickAction(const QString& action) {
  QSettings().setValue(QLatin1String(kTrayDoubleClick),
                       cleanTrayAction(action, "capture"));
  emit changed();
}

QString Settings::trayMiddleClickAction() const {
  return cleanTrayAction(QSettings()
                             .value(QLatin1String(kTrayMiddleClick),
                                    QStringLiteral("pin-clipboard"))
                             .toString(),
                         "pin-clipboard");
}
void Settings::setTrayMiddleClickAction(const QString& action) {
  QSettings().setValue(QLatin1String(kTrayMiddleClick),
                       cleanTrayAction(action, "pin-clipboard"));
  emit changed();
}

QString Settings::globalActionHotkey(const QString& actionId) const {
  if (actionId == QLatin1String("capture")) { return hotkey(); }
  return QSettings()
      .value(QStringLiteral("shortcut/actions/%1").arg(actionId))
      .toString()
      .trimmed();
}

void Settings::setGlobalActionHotkey(const QString& actionId,
                                     const QString& sequence) {
  if (actionId == QLatin1String("capture")) {
    setHotkey(sequence);
    return;
  }
  QSettings().setValue(QStringLiteral("shortcut/actions/%1").arg(actionId),
                       sequence.trimmed());
  emit changed();
}

QMap<QString, QString> Settings::globalActionHotkeys() const {
  static const QStringList ids{QStringLiteral("capture"),
                               QStringLiteral("pin-clipboard"),
                               QStringLiteral("restore-pin"),
                               QStringLiteral("toggle-pins"),
                               QStringLiteral("close-pins"),
                               QStringLiteral("history"),
                               QStringLiteral("record"),
                               QStringLiteral("custom-capture"),
                               QStringLiteral("capture-quick-copy")};
  QMap<QString, QString>   map;
  for (const QString& id : ids) { map.insert(id, globalActionHotkey(id)); }
  return map;
}

QStringList Settings::ignoredApps() const {
  const QStringList raw
      = QSettings().value(QLatin1String(kIgnoredApps)).toStringList();
  QStringList out;
  for (const QString& item : raw) {
    const QString t = item.trimmed();
    if (!t.isEmpty()) { out.append(t); }
  }
  return out;
}

void Settings::setIgnoredApps(const QStringList& apps) {
  QStringList clean;
  for (const QString& item : apps) {
    const QString t = item.trimmed();
    if (!t.isEmpty() && !clean.contains(t, Qt::CaseInsensitive)) {
      clean.append(t);
    }
  }
  QSettings().setValue(QLatin1String(kIgnoredApps), clean);
  emit changed();
}

bool Settings::isAppIgnored(const QString& appId,
                            const QString& actionId) const {
  const QString id = appId.trimmed();
  if (id.isEmpty()) { return false; }
  for (const QString& rule : ignoredApps()) {
    const qsizetype colon  = rule.indexOf(u':');
    const QString   appPat = colon >= 0 ? rule.left(colon).trimmed() : rule;
    const QString   actPat
        = colon >= 0 ? rule.mid(colon + 1).trimmed() : QString();
    if (appPat.isEmpty()) { continue; }
    if (!actPat.isEmpty() && !actionId.isEmpty()
        && actPat.compare(actionId, Qt::CaseInsensitive) != 0) {
      continue;
    }
    if (id.contains(appPat, Qt::CaseInsensitive)) { return true; }
  }
  return false;
}

QString Settings::pinLeftDblClickAction() const {
  return readChoice(kPinLeftDblClick,
                    {"close", "thumbnail", "copy", "edit", "none"},
                    "close");
}
void Settings::setPinLeftDblClickAction(const QString& action) {
  QSettings().setValue(QLatin1String(kPinLeftDblClick), action);
  emit changed();
}

QString Settings::pinMiddleClickAction() const {
  return readChoice(kPinMiddleClick,
                    {"reset", "close", "copy", "lock", "through", "none"},
                    "reset");
}
void Settings::setPinMiddleClickAction(const QString& action) {
  QSettings().setValue(QLatin1String(kPinMiddleClick), action);
  emit changed();
}

QString Settings::pinWheelAction() const {
  return readChoice(kPinWheel, {"opacity", "none"}, "zoom");
}
void Settings::setPinWheelAction(const QString& action) {
  QSettings().setValue(QLatin1String(kPinWheel), action);
  emit changed();
}

QString Settings::pinCtrlWheelAction() const {
  return readChoice(kPinCtrlWheel, {"zoom", "none"}, "opacity");
}
void Settings::setPinCtrlWheelAction(const QString& action) {
  QSettings().setValue(QLatin1String(kPinCtrlWheel), action);
  emit changed();
}

int Settings::toastAutoHideMs() const {
  return QSettings().value(QLatin1String(kToastAutoHideMs), 0).toInt();
}
void Settings::setToastAutoHideMs(int value) {
  QSettings().setValue(QLatin1String(kToastAutoHideMs), qMax(0, value));
  emit changed();
}

void Settings::clearAll() {
  QSettings settings;
  settings.clear();
  settings.sync();
  emit changed();
}

CaptureConfig Settings::captureConfig() const {
  return CaptureConfig{
      copyAfterCapture(),
      autoSaveAfterCapture(),
      openEditorAfterCapture(),
      keepShadowMargin(),
      captureAllScreens(),
      captureIncludeCursor(),
      showAlignmentGuides(),
      showRuleOfThirds(),
      captureDelaySeconds(),
      detectionMode(),
      detectionMargin(),
      accessibleDetection(),
      saveDir(),
      filenameTemplate(),
      colorFormatTemplate(),
      defaultCaptureStyle(),
      exportQuality(),
      captureHistoryEnabled(),
      captureHistoryMaxCount(),
      captureHistoryMaxMiB(),
      selectionHistoryEnabled(),
      selectionHistoryMaxCount(),
  };
}

PinConfig Settings::pinConfig() const {
  return PinConfig{
      pinZoomStep(),
      pinZoomAnchor(),
      pinDefaultOpacity(),
      pinBorder(),
      pinAutoOcr(),
      pinHistoryMaxCount(),
      pinHistorySortOrder(),
      pinPlacementPolicy(),
      pinDuplicatePolicy(),
      pinRestoreSession(),
      pinLeftDblClickAction(),
      pinMiddleClickAction(),
      pinWheelAction(),
      pinCtrlWheelAction(),
  };
}

RecordConfig Settings::recordConfig() const {
  return RecordConfig{
      recordFormat(),
      recordLossless(),
      gifFps(),
      recordCountdownSeconds(),
      quickRecordAutoMp4(),
      recordSystemAudio(),
      recordMicrophone(),
      recordSystemSource(),
      recordMicSource(),
      recordSystemVolume(),
      recordMicVolume(),
      recordInputHud(),
      recordWebcamEnabled(),
      recordWebcamDevice(),
      recordWebcamCorner(),
  };
}

AiConfig Settings::aiConfig() const {
  return AiConfig{
      ocrEngine(),
      bgRemovalEngine(),
      inpaintEngine(),
      formulaEngine(),
      formulaModelDir(),
      formulaCliCommand(),
      formulaVlmEndpoint(),
      formulaVlmModel(),
      formulaVlmApiKey(),
  };
}

UiConfig Settings::uiConfig() const {
  return UiConfig{
      uiLanguage(),
      themeMode(),
      uiFontFamily(),
      uiFontSize(),
      toolbarIconScale(),
      trayPersistent(),
      floatingBallEnabled(),
      floatingBallPos(),
      trayLeftClickAction(),
      trayDoubleClickAction(),
      trayMiddleClickAction(),
  };
}

}  // namespace pinpix
