// Persistent configuration (~/.config/pinpix/pinpix.conf); changes take effect
// immediately
#pragma once

#include "config/ConfigModels.h"
#include "core/Types.h"

#include <QImage>
#include <QObject>
#include <QPoint>
#include <QString>

namespace pinpix {

class Settings : public QObject {
  Q_OBJECT

public:
  explicit Settings(QObject* parent = nullptr);

  // Domain-grouped configuration snapshots
  CaptureConfig captureConfig() const;
  PinConfig     pinConfig() const;
  RecordConfig  recordConfig() const;
  AiConfig      aiConfig() const;
  UiConfig      uiConfig() const;

  bool copyAfterCapture() const;
  void setCopyAfterCapture(bool value);

  QString saveDir() const;
  void    setSaveDir(const QString& value);

  QString filenameTemplate() const;
  void    setFilenameTemplate(const QString& value);

  bool autoSaveAfterCapture() const;
  void setAutoSaveAfterCapture(bool value);

  // Open editor directly after capture (skips result overlay).
  bool openEditorAfterCapture() const;
  void setOpenEditorAfterCapture(bool value);

  bool keepShadowMargin() const;
  void setKeepShadowMargin(bool value);

  // Capture entry points, snapping, color picker, cursor, styling, and history
  bool   floatingBallEnabled() const;
  void   setFloatingBallEnabled(bool value);
  QPoint floatingBallPos() const;
  void   setFloatingBallPos(const QPoint& pos);

  int  captureDelaySeconds() const;
  void setCaptureDelaySeconds(int seconds);

  bool captureAllScreens() const;
  void setCaptureAllScreens(bool value);

  bool captureIncludeCursor() const;
  void setCaptureIncludeCursor(bool value);

  bool showAlignmentGuides() const;
  void setShowAlignmentGuides(bool value);

  bool showRuleOfThirds() const;
  void setShowRuleOfThirds(bool value);

  QString colorFormatTemplate() const;
  void    setColorFormatTemplate(const QString& tpl);

  CaptureStyle defaultCaptureStyle() const;
  void         setDefaultCaptureStyle(const CaptureStyle& style);

  bool captureHistoryEnabled() const;
  void setCaptureHistoryEnabled(bool value);
  int  captureHistoryMaxCount() const;
  void setCaptureHistoryMaxCount(int count);
  int  captureHistoryMaxMiB() const;
  void setCaptureHistoryMaxMiB(int mib);

  bool        selectionHistoryEnabled() const;
  void        setSelectionHistoryEnabled(bool value);
  int         selectionHistoryMaxCount() const;
  void        setSelectionHistoryMaxCount(int count);
  static int  selectionHistoryCount();
  static void clearSelectionHistory();

  // Export quality and auto-backup
  int  exportQuality() const;
  void setExportQuality(int quality);

  bool        autoBackupEnabled() const;
  void        setAutoBackupEnabled(bool enabled);
  QString     autoBackupDir() const;
  void        setAutoBackupDir(const QString& dir);
  QStringList autoBackupTriggers() const;  ///< copy|save|pin|quickSave|plain
  void        setAutoBackupTriggers(const QStringList& triggers);
  int         autoBackupRetentionDays() const;  ///< 0 = keep forever
  void        setAutoBackupRetentionDays(int days);
  int         autoBackupMaxFiles() const;  ///< 0 = unlimited count
  void        setAutoBackupMaxFiles(int count);

  /// Execute auto-backup by trigger action and prune expired/excess backups;
  /// returns whether backup was written.
  bool performAutoBackup(const QImage&  image,
                         const QString& trigger,
                         QString*       savedPath = nullptr,
                         QString*       error     = nullptr) const;
  int  cleanupAutoBackup() const;

  /// 0 off, 1 window only, 2 UI elements. Tab toggles mode for the current
  /// capture only.
  int  detectionMode() const;
  void setDetectionMode(int value);
  /// Auto-selection edge padding in logical pixels (-24 to 48).
  int  detectionMargin() const;
  void setDetectionMargin(int value);
  bool accessibleDetection() const;
  void setAccessibleDetection(bool value);

  int  pinZoomStep() const;
  void setPinZoomStep(int value);
  /// 0 cursor position, 1 top-left, 2 center.
  int  pinZoomAnchor() const;
  void setPinZoomAnchor(int value);
  int  pinDefaultOpacity() const;
  void setPinDefaultOpacity(int value);
  bool pinBorder() const;
  void setPinBorder(bool value);
  // Run background OCR on static image pins for quick text selection.
  bool pinAutoOcr() const;
  void setPinAutoOcr(bool value);
  // Pin close history limit and sort order ("closed" | "created").
  int     pinHistoryMaxCount() const;
  void    setPinHistoryMaxCount(int value);
  QString pinHistorySortOrder() const;
  void    setPinHistorySortOrder(const QString& order);
  // Default placement policy for new pins ("cascade" | "cursor" | "center" |
  // "remember").
  QString pinPlacementPolicy() const;
  void    setPinPlacementPolicy(const QString& policy);
  // Duplicate clipboard pin policy ("allow" | "focus" | "replace").
  QString pinDuplicatePolicy() const;
  void    setPinDuplicatePolicy(const QString& policy);
  /// Allow local caching of open static pins and their projects (including
  /// pre-redaction originals).
  bool pinRestoreSession() const;
  void setPinRestoreSession(bool value);

  // Global capture hotkey (empty = unbound by default).
  QString hotkey() const;
  /// Prompt once on first run for portal authorization: set true once asked
  /// (whether granted or denied).
  bool portalHotkeyAsked() const;
  void setPortalHotkeyAsked(bool value);
  void setHotkey(const QString& value);

  /// Intermediate recording format:
  ///  - "lossless" (default): lossless FFV1; subsequent GIF/MP4 export suffers
  ///  only one lossy pass, but temp files are large
  ///    (measured ~554 MB/min for fullscreen 1920x1080)
  ///  - "mp4": record H.264 MP4 directly; much smaller temp files, extra lossy
  ///  pass if converted to GIF
  /// Unrecognized values default to "lossless".
  QString recordFormat() const;
  void    setRecordFormat(const QString& value);
  bool    recordLossless() const;

  int  gifFps() const;
  void setGifFps(int value);

  // Recording options
  int     recordCountdownSeconds() const;  ///< 0..10s, default 0
  void    setRecordCountdownSeconds(int seconds);
  bool    quickRecordAutoMp4() const;
  void    setQuickRecordAutoMp4(bool enabled);
  bool    recordSystemAudio() const;
  void    setRecordSystemAudio(bool enabled);
  bool    recordMicrophone() const;
  void    setRecordMicrophone(bool enabled);
  QString recordSystemSource() const;
  void    setRecordSystemSource(const QString& source);
  QString recordMicSource() const;
  void    setRecordMicSource(const QString& source);
  int     recordSystemVolume() const;  ///< 0..200%
  void    setRecordSystemVolume(int percent);
  int     recordMicVolume() const;  ///< 0..200%
  void    setRecordMicVolume(int percent);
  bool    recordInputHud() const;
  void    setRecordInputHud(bool enabled);
  bool    recordWebcamEnabled() const;
  void    setRecordWebcamEnabled(bool enabled);
  QString recordWebcamDevice() const;
  void    setRecordWebcamDevice(const QString& device);
  int     recordWebcamCorner() const;  ///< 0=TL,1=TR,2=BL,3=BR
  void    setRecordWebcamCorner(int corner);

  // Formula recognition engines (ONNX / CLI / VLM / heuristic)
  QString formulaEngine() const;  ///< auto | onnx | cli | vlm | heuristic
  void    setFormulaEngine(const QString& engine);
  QString formulaModelDir()
      const;  ///< Empty = default ~/.local/share/pinpix/models/formula
  void    setFormulaModelDir(const QString& dir);
  QString formulaCliCommand()
      const;  ///< Optional external command, supports {image} placeholder
  void    setFormulaCliCommand(const QString& cmd);
  QString formulaVlmEndpoint()
      const;  ///< Optional OpenAI-compatible vision API
  void    setFormulaVlmEndpoint(const QString& endpoint);
  QString formulaVlmModel() const;
  void    setFormulaVlmModel(const QString& model);
  QString formulaVlmApiKey() const;
  void    setFormulaVlmApiKey(const QString& apiKey);

  // Offline AI vision engine preferences (PP-OCRv4 / ISNet / Big-LaMa)
  QString ocrEngine() const;  ///< auto | ppocr | tesseract
  void    setOcrEngine(const QString& engine);
  QString bgRemovalEngine() const;  ///< auto | onnx | classic
  void    setBgRemovalEngine(const QString& engine);
  QString inpaintEngine() const;  ///< auto | onnx | classic
  void    setInpaintEngine(const QString& engine);

  bool trayPersistent() const;
  void setTrayPersistent(bool value);

  // System integration, appearance, tray actions, hotkeys, ignore list, and pin
  // gestures
  bool           autostartEnabled() const;
  void           setAutostartEnabled(bool enabled);
  static QString autostartDesktopFilePath();
  static bool    writeAutostartEntry(bool           enable,
                                     const QString& execPath = {},
                                     QString*       error    = nullptr);

  QString uiLanguage() const;  ///< system | zh_CN | en
  void    setUiLanguage(const QString& language);

  QString themeMode() const;  ///< system | light | dark
  void    setThemeMode(const QString& mode);
  QString uiFontFamily() const;
  void    setUiFontFamily(const QString& family);
  int     uiFontSize() const;  ///< 0 = follow system, 8..24 pt
  void    setUiFontSize(int pt);
  double  toolbarIconScale() const;  ///< 0.8 .. 1.6
  void    setToolbarIconScale(double scale);

  QString trayLeftClickAction() const;
  void    setTrayLeftClickAction(const QString& action);
  QString trayDoubleClickAction() const;
  void    setTrayDoubleClickAction(const QString& action);
  QString trayMiddleClickAction() const;
  void    setTrayMiddleClickAction(const QString& action);

  enum class SecretImportPolicy {
    /// Preserve local credentials only when the paired service endpoint is
    /// unchanged; when a redacted import switches to a different endpoint, keep
    /// the entire local service group intact rather than cross-binding keys or
    /// silently wiping local setup.
    KeepLocalServiceGroup,
    /// Apply the imported service endpoint/model and clear the old local key
    /// (never pair an old local key with a different endpoint).
    SwitchServiceClearKey,
    /// Do not preserve any omitted local credentials.
    ClearOmittedSecrets,
  };

  struct ImportPreview {
    bool    hasSecretServiceConflict = false;
    QString localVlmEndpoint;
    QString importedVlmEndpoint;
  };

  static bool isSensitiveKey(const QString& key);
  bool        hasExportableSecrets() const;
  QByteArray  exportToJson(QString* error          = nullptr,
                           bool     includeSecrets = false) const;
  bool        exportToFile(const QString& path,
                           QString*       error          = nullptr,
                           bool           includeSecrets = false) const;
  bool        inspectImportJson(const QByteArray& json,
                                ImportPreview*    preview,
                                QString*          error = nullptr) const;
  bool        inspectImportFile(const QString& path,
                                ImportPreview* preview,
                                QString*       error = nullptr) const;
  bool        importFromJson(const QByteArray& json,
                             QString*          error                  = nullptr,
                             bool              preserveMissingSecrets = true);
  bool        importFromJson(const QByteArray&  json,
                             SecretImportPolicy policy,
                             QString*           error = nullptr);
  bool        importFromFile(const QString& path,
                             QString*       error                  = nullptr,
                             bool           preserveMissingSecrets = true);
  bool        importFromFile(const QString&     path,
                             SecretImportPolicy policy,
                             QString*           error = nullptr);

  QString globalActionHotkey(const QString& actionId) const;
  void setGlobalActionHotkey(const QString& actionId, const QString& sequence);
  QMap<QString, QString> globalActionHotkeys() const;

  QStringList ignoredApps() const;
  void        setIgnoredApps(const QStringList& apps);
  bool isAppIgnored(const QString& appId, const QString& actionId = {}) const;

  QString pinLeftDblClickAction() const;  ///< close|thumbnail|copy|edit|none
  void    setPinLeftDblClickAction(const QString& action);
  QString pinMiddleClickAction() const;  ///< reset|close|copy|lock|through|none
  void    setPinMiddleClickAction(const QString& action);
  QString pinWheelAction() const;  ///< zoom|opacity|none
  void    setPinWheelAction(const QString& action);
  QString pinCtrlWheelAction() const;  ///< opacity|zoom|none
  void    setPinCtrlWheelAction(const QString& action);

  /// Legacy result-overlay timeout (0 = persistent, default)
  int  toastAutoHideMs() const;
  void setToastAutoHideMs(int value);

  QString configFilePath() const;

  /// Reset to defaults (deletes all keys so next read returns defaults)
  void clearAll();

  /// Generate default save path from template (saveDir + filenameTemplate;
  /// never overwrites existing files)
  QString defaultSavePath(const QString& suffix = QStringLiteral("png")) const;
  /// Save image by file extension (PNG/JPEG/WebP/BMP/TIFF/AVIF; defaults to PNG
  /// if omitted); writes *error on failure
  static bool saveImage(const QString& path,
                        const QImage&  image,
                        QString*       error,
                        int            quality = -1);

  /// Notify subscribers that settings or shortcut maps changed (refreshes open
  /// built-in shortcut dialogs immediately)
  void notifyChanged() { emit changed(); }

signals:
  void changed();

private:
  QString uniquePath(const QString& directory,
                     const QString& baseName,
                     const QString& suffix) const;
};

}  // namespace pinpix
