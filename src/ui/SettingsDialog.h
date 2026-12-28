// Settings UI (Phase 3)
//
// Convention: **changes take effect immediately** (each control change writes
// back to QSettings and emits Settings::changed); no "Save" button needed;
// "Restore Defaults" clears config. Hotkeys write directly to KGlobalAccel via
// QKeySequenceEdit (and persist to settings); also provides a button to open
// KDE System Settings Shortcuts for finer control.
#pragma once

#include "config/Settings.h"

#include <QDialog>

class QCheckBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QListWidget;
class QKeySequenceEdit;
class QProgressBar;
class QPushButton;
class QSpinBox;
class QStackedWidget;
class QToolButton;
class QComboBox;

namespace pinpix {

class CaptureBackend;
class FormulaModelDownloader;
class OnnxModelDownloader;

class SettingsDialog : public QDialog {
  Q_OBJECT

public:
  SettingsDialog(Settings*       settings,
                 CaptureBackend* backend,
                 QWidget*        parent = nullptr);

signals:
  /// User changed hotkey in UI (Application handles actual registration)
  void hotkeyChanged(const QString& sequence);
  /// Phase F: user clicked "Request System Registration" — Application sends
  /// portal request (triggers auth dialog)
  void hotkeyPortalRequested();
  /// Phase F: user clicked "Change Shortcut (System Dialog)" — Application
  /// opens system configuration dialog
  void hotkeyPortalConfigureRequested();
  /// P35: open JavaScript Quick Actions Manager
  void scriptManagerRequested();

protected:
  void resizeEvent(QResizeEvent* event) override;

private:
  void              buildUi();
  void              bindSignals();
  QWidget*          buildDetectionPage(QWidget* parent);
  QWidget*          buildAfterCapturePage(QWidget* parent);
  QWidget*          buildPinPage(QWidget* parent);
  QWidget*          buildSavePage(QWidget* parent);
  QWidget*          buildUiPage(QWidget* parent);
  QWidget*          buildHotkeyPage(QWidget* parent);
  QWidget*          buildRecordPage(QWidget* parent);
  QWidget*          buildAiPage(QWidget* parent);
  static QLabel*    hintLabel(const QString& text, QWidget* parent);
  static QWidget*   makePage(const QString& title,
                             const QString& subtitle,
                             QWidget*       parent,
                             QFormLayout**  formOut);
  static QComboBox* makeCompactCombo(QWidget*       parent,
                                     const QString& objectName);
  void              loadFromSettings();
  void              logUpdate() const;
  void              chooseSaveDir();
  void              resetToDefaults();
  void              updateHotkeyStatus();
  void              refreshFormulaStatus();
  QListWidget*      m_nav                 = nullptr;
  QComboBox*        m_compactNav          = nullptr;
  QComboBox*        m_detectionMode       = nullptr;
  QSpinBox*         m_detectionMargin     = nullptr;
  QCheckBox*        m_accessibleDetection = nullptr;
  QSpinBox*         m_pinZoomStep         = nullptr;
  QComboBox*        m_pinZoomAnchor       = nullptr;
  QSpinBox*         m_pinDefaultOpacity   = nullptr;
  QCheckBox*        m_pinBorder           = nullptr;
  QCheckBox*        m_pinAutoOcr          = nullptr;
  QSpinBox*         m_pinHistoryMaxSpin   = nullptr;
  QComboBox*        m_pinHistorySortCombo = nullptr;
  QComboBox*        m_pinPlacementCombo   = nullptr;
  QComboBox*        m_pinDuplicateCombo   = nullptr;
  QComboBox*        m_pinLeftDblCombo     = nullptr;
  QComboBox*        m_pinMiddleClickCombo = nullptr;
  QComboBox*        m_pinWheelCombo       = nullptr;
  QComboBox*        m_pinCtrlWheelCombo   = nullptr;
  QCheckBox*        m_pinRestoreSession   = nullptr;

  /// Phase F: write portal availability/binding state into status label
  /// (populated by Application)
public:
  void setPortalStatus(const QString& text);
  int  currentPageIndex() const;
  void setCurrentPageIndex(int index);

  QString m_portalStatusText;  ///< Phase F: portal status (populated by
                               ///< Application)
  Settings*       m_settings = nullptr;
  CaptureBackend* m_backend  = nullptr;

  QCheckBox*              m_copyBox                    = nullptr;
  QCheckBox*              m_openEditorBox              = nullptr;
  QCheckBox*              m_autoSaveBox                = nullptr;
  QCheckBox*              m_keepShadowBox              = nullptr;
  QCheckBox*              m_trayBox                    = nullptr;
  QCheckBox*              m_autostartBox               = nullptr;
  QComboBox*              m_languageCombo              = nullptr;
  QComboBox*              m_themeModeCombo             = nullptr;
  QComboBox*              m_trayLeftCombo              = nullptr;
  QComboBox*              m_trayMiddleCombo            = nullptr;
  QLineEdit*              m_ignoredAppsEdit            = nullptr;
  QCheckBox*              m_floatingBallBox            = nullptr;
  QCheckBox*              m_allScreensBox              = nullptr;
  QCheckBox*              m_includeCursorBox           = nullptr;
  QCheckBox*              m_guidesBox                  = nullptr;
  QCheckBox*              m_thirdsBox                  = nullptr;
  QSpinBox*               m_delaySpin                  = nullptr;
  QLineEdit*              m_colorFormatEdit            = nullptr;
  QSpinBox*               m_styleRadiusSpin            = nullptr;
  QSpinBox*               m_styleBorderSpin            = nullptr;
  QSpinBox*               m_styleShadowSpin            = nullptr;
  QCheckBox*              m_captureHistoryEnabledBox   = nullptr;
  QSpinBox*               m_captureHistoryCountSpin    = nullptr;
  QSpinBox*               m_captureHistoryMiBSpin      = nullptr;
  QCheckBox*              m_selectionHistoryEnabledBox = nullptr;
  QSpinBox*               m_selectionHistoryCountSpin  = nullptr;
  QLineEdit*              m_dirEdit                    = nullptr;
  QLineEdit*              m_templateEdit               = nullptr;
  QSpinBox*               m_toastSpin                  = nullptr;
  QSpinBox*               m_fpsSpin                    = nullptr;
  QComboBox*              m_recordFormatBox            = nullptr;
  QSpinBox*               m_recordCountdownSpin        = nullptr;
  QCheckBox*              m_quickRecordMp4Box          = nullptr;
  QCheckBox*              m_recordSysAudioBox          = nullptr;
  QComboBox*              m_recordSysSourceCombo       = nullptr;
  QSpinBox*               m_recordSysVolSpin           = nullptr;
  QCheckBox*              m_recordMicAudioBox          = nullptr;
  QComboBox*              m_recordMicSourceCombo       = nullptr;
  QSpinBox*               m_recordMicVolSpin           = nullptr;
  QCheckBox*              m_recordInputHudBox          = nullptr;
  QCheckBox*              m_recordWebcamBox            = nullptr;
  QComboBox*              m_recordWebcamCornerCombo    = nullptr;
  QComboBox*              m_formulaEngineCombo         = nullptr;
  QComboBox*              m_ocrEngineCombo             = nullptr;
  QLabel*                 m_ppocrStatusLabel           = nullptr;
  QPushButton*            m_ppocrDownloadBtn           = nullptr;
  QProgressBar*           m_ppocrDownloadBar           = nullptr;
  OnnxModelDownloader*    m_ppocrDownloader            = nullptr;
  QComboBox*              m_bgRemovalEngineCombo       = nullptr;
  QLabel*                 m_bgRemovalStatusLabel       = nullptr;
  QPushButton*            m_bgRemovalDownloadBtn       = nullptr;
  QProgressBar*           m_bgRemovalDownloadBar       = nullptr;
  OnnxModelDownloader*    m_bgRemovalDownloader        = nullptr;
  QComboBox*              m_inpaintEngineCombo         = nullptr;
  QLabel*                 m_inpaintStatusLabel         = nullptr;
  QPushButton*            m_inpaintDownloadBtn         = nullptr;
  QProgressBar*           m_inpaintDownloadBar         = nullptr;
  OnnxModelDownloader*    m_inpaintDownloader          = nullptr;
  QLineEdit*              m_formulaModelDirEdit        = nullptr;
  QLabel*                 m_formulaStatusLabel         = nullptr;
  QPushButton*            m_formulaDownloadBtn         = nullptr;
  QProgressBar*           m_formulaDownloadBar         = nullptr;
  FormulaModelDownloader* m_formulaDownloader          = nullptr;
  QLineEdit*              m_formulaCliEdit             = nullptr;
  QLineEdit*              m_formulaVlmEndpointEdit     = nullptr;
  QLineEdit*              m_formulaVlmModelEdit        = nullptr;
  QLineEdit*              m_formulaVlmKeyEdit          = nullptr;
  QKeySequenceEdit*       m_hotkeyEdit                 = nullptr;
  QToolButton*            m_browseDirButton            = nullptr;
  QPushButton*            m_clearHotkeyButton          = nullptr;
  QPushButton*            m_kdeKeysButton              = nullptr;
  QLabel*                 m_hotkeyStatus               = nullptr;
  QLabel*                 m_configPathLabel            = nullptr;
  bool m_loading = false;  ///< Prevent writeback while loading
};

}  // namespace pinpix
