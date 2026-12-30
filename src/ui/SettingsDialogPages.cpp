#include <QStyle>
// Settings dialog core pages: Region/OCR, Post-Capture, Pin, Save, Interface,
// Global Hotkeys, and Screen Recording.
#include "ui/SettingsDialog.h"

#include "config/ShortcutMap.h"
#include "i18n/I18n.h"
#include "record/AudioCapturer.h"
#include "ui/Theme.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QTableWidget>
#include <QToolButton>
#include <QVBoxLayout>

namespace pinpix {

QWidget* SettingsDialog::buildDetectionPage(QWidget* parent) {
  QFormLayout* form = nullptr;
  QWidget*     page = makePage(
      i18n::tr("Smart Detection"),
      i18n::tr("Press Tab while capturing to toggle detection mode; use the "
               "scroll wheel to step through selection levels."),
      parent,
      &form);

  m_detectionMode = new QComboBox(page);
  m_detectionMode->setObjectName(QStringLiteral("detectionMode"));
  m_detectionMode->addItems({i18n::tr("Close"),
                             i18n::tr("Windows Only"),
                             i18n::tr("Recognize Element")});
  form->addRow(i18n::tr("Default Mode"), m_detectionMode);

  m_detectionMargin = new QSpinBox(page);
  m_detectionMargin->setObjectName(QStringLiteral("detectionMargin"));
  m_detectionMargin->setRange(-24, 48);
  m_detectionMargin->setSuffix(QStringLiteral(" px"));
  form->addRow(i18n::tr("Selection Margin"), m_detectionMargin);
  form->addRow(hintLabel(
      i18n::tr(
          "Adjust the four edges of the auto-selection in logical pixels. "
          "Positive values expand outward; negative values shrink inward."),
      page));

  m_accessibleDetection
      = new QCheckBox(i18n::tr("Detect widgets via accessibility service"),
                      page);
  m_accessibleDetection->setObjectName(QStringLiteral("accessibleDetection"));
  form->addRow(m_accessibleDetection);
  auto* accessHint = hintLabel(
      i18n::tr("Queries widget bounds only from enabled accessibility "
               "services. Does not read text or start system services."),
      page);
  m_accessibleDetection->setAccessibleDescription(accessHint->text());
  form->addRow(accessHint);

  m_allScreensBox = new QCheckBox(
      i18n::tr("Span across monitors by default (press M to toggle)"),
      page);
  m_allScreensBox->setObjectName(QStringLiteral("captureAllScreens"));
  form->addRow(m_allScreensBox);

  m_includeCursorBox = new QCheckBox(
      i18n::tr("Include mouse cursor in screenshot (press P to toggle)"),
      page);
  m_includeCursorBox->setObjectName(QStringLiteral("captureIncludeCursor"));
  form->addRow(m_includeCursorBox);

  m_guidesBox = new QCheckBox(
      i18n::tr("Show alignment guides by default (press G to cycle)"),
      page);
  m_guidesBox->setObjectName(QStringLiteral("showAlignmentGuides"));
  form->addRow(m_guidesBox);

  m_thirdsBox
      = new QCheckBox(i18n::tr("Show Rule of Thirds grid by default"), page);
  m_thirdsBox->setObjectName(QStringLiteral("showRuleOfThirds"));
  form->addRow(m_thirdsBox);

  m_delaySpin = new QSpinBox(page);
  m_delaySpin->setObjectName(QStringLiteral("captureDelaySeconds"));
  m_delaySpin->setRange(0, 60);
  m_delaySpin->setSuffix(i18n::tr(" s"));
  form->addRow(i18n::tr("Default Delay"), m_delaySpin);

  m_colorFormatEdit = new QLineEdit(page);
  m_colorFormatEdit->setObjectName(QStringLiteral("colorFormatTemplate"));
  m_colorFormatEdit->setPlaceholderText(
      i18n::tr("Leave blank for default; e.g., 0x%RR%%GG%%BB%"));
  m_colorFormatEdit->setClearButtonEnabled(true);
  form->addRow(i18n::tr("Color Format Template"), m_colorFormatEdit);
  return page;
}

QWidget* SettingsDialog::buildAfterCapturePage(QWidget* parent) {
  QFormLayout* form = nullptr;
  QWidget* page = makePage(i18n::tr("After Capture"),
                           i18n::tr("Action after completing capture. Save As "
                                    "and Pin work independently."),
                           parent,
                           &form);

  m_copyBox = new QCheckBox(i18n::tr("Copy to clipboard on capture completion"),
                            page);
  m_copyBox->setObjectName(QStringLiteral("copyAfterCapture"));
  form->addRow(QString(), m_copyBox);

  m_openEditorBox
      = new QCheckBox(i18n::tr("Open editor directly, skipping result overlay"),
                      page);
  m_openEditorBox->setObjectName(QStringLiteral("openEditorAfterCapture"));
  form->addRow(QString(), m_openEditorBox);

  m_autoSaveBox
      = new QCheckBox(i18n::tr("Auto-save a copy to default directory"), page);
  m_autoSaveBox->setObjectName(QStringLiteral("autoSaveAfterCapture"));
  form->addRow(QString(), m_autoSaveBox);
  return page;
}

QWidget* SettingsDialog::buildPinPage(QWidget* parent) {
  QFormLayout* form = nullptr;
  QWidget*     page
      = makePage(i18n::tr("Pin"),
                 i18n::tr("Scroll to zoom, Alt + Scroll for 1% fine-tuning, "
                          "Ctrl + Scroll to adjust opacity."),
                 parent,
                 &form);

  m_pinZoomStep = new QSpinBox(page);
  m_pinZoomStep->setObjectName(QStringLiteral("pinZoomStep"));
  m_pinZoomStep->setRange(1, 50);
  m_pinZoomStep->setSuffix(QStringLiteral("%"));
  form->addRow(i18n::tr("Scale per Cell"), m_pinZoomStep);

  m_pinZoomAnchor = new QComboBox(page);
  m_pinZoomAnchor->setObjectName(QStringLiteral("pinZoomAnchor"));
  m_pinZoomAnchor->addItems({i18n::tr("Cursor Position"),
                             i18n::tr("Top Left"),
                             i18n::tr("Pin Center")});
  form->addRow(i18n::tr("Zoom Anchor"), m_pinZoomAnchor);

  m_pinDefaultOpacity = new QSpinBox(page);
  m_pinDefaultOpacity->setObjectName(QStringLiteral("pinDefaultOpacity"));
  m_pinDefaultOpacity->setRange(10, 100);
  m_pinDefaultOpacity->setSuffix(QStringLiteral("%"));
  form->addRow(i18n::tr("Default Opacity"), m_pinDefaultOpacity);

  m_pinBorder = new QCheckBox(i18n::tr("Show Pin Border"), page);
  m_pinBorder->setObjectName(QStringLiteral("pinBorder"));
  form->addRow(m_pinBorder);

  m_pinAutoOcr = new QCheckBox(
      i18n::tr("Auto-recognize text when pinning (press T to select text)"),
      page);
  m_pinAutoOcr->setObjectName(QStringLiteral("pinAutoOcr"));
  form->addRow(m_pinAutoOcr);

  m_pinHistoryMaxSpin = new QSpinBox(page);
  m_pinHistoryMaxSpin->setObjectName(QStringLiteral("pinHistoryMaxCount"));
  m_pinHistoryMaxSpin->setRange(1, 100);
  m_pinHistoryMaxSpin->setSuffix(i18n::tr(" items"));
  form->addRow(i18n::tr("Disable History Limit"), m_pinHistoryMaxSpin);

  m_pinHistorySortCombo = new QComboBox(page);
  m_pinHistorySortCombo->setObjectName(QStringLiteral("pinHistorySortOrder"));
  m_pinHistorySortCombo->addItem(i18n::tr("By Close Time"),
                                 QStringLiteral("closed"));
  m_pinHistorySortCombo->addItem(i18n::tr("By Creation Time"),
                                 QStringLiteral("created"));
  form->addRow(i18n::tr("Reset Order"), m_pinHistorySortCombo);

  m_pinPlacementCombo = new QComboBox(page);
  m_pinPlacementCombo->setObjectName(QStringLiteral("pinPlacementPolicy"));
  m_pinPlacementCombo->addItem(i18n::tr("Cascade"), QStringLiteral("cascade"));
  m_pinPlacementCombo->addItem(i18n::tr("Cursor Position"),
                               QStringLiteral("cursor"));
  m_pinPlacementCombo->addItem(i18n::tr("Screen Center"),
                               QStringLiteral("center"));
  m_pinPlacementCombo->addItem(i18n::tr("Remember last position"),
                               QStringLiteral("remember"));
  form->addRow(i18n::tr("New Pin Position"), m_pinPlacementCombo);

  m_pinDuplicateCombo = new QComboBox(page);
  m_pinDuplicateCombo->setObjectName(QStringLiteral("pinDuplicatePolicy"));
  m_pinDuplicateCombo->addItem(i18n::tr("Allow Duplicate Pins"),
                               QStringLiteral("allow"));
  m_pinDuplicateCombo->addItem(i18n::tr("Activate Existing Pin"),
                               QStringLiteral("focus"));
  m_pinDuplicateCombo->addItem(i18n::tr("Replace Existing Pin"),
                               QStringLiteral("replace"));
  form->addRow(i18n::tr("Duplicate Clipboard"), m_pinDuplicateCombo);

  m_pinLeftDblCombo = new QComboBox(page);
  m_pinLeftDblCombo->setObjectName(QStringLiteral("pinLeftDblClickAction"));
  m_pinLeftDblCombo->addItem(i18n::tr("Close Pin"), QStringLiteral("close"));
  m_pinLeftDblCombo->addItem(i18n::tr("Toggle Thumbnail"),
                             QStringLiteral("thumbnail"));
  m_pinLeftDblCombo->addItem(i18n::tr("Copy Pin"), QStringLiteral("copy"));
  m_pinLeftDblCombo->addItem(i18n::tr("In-Place Annotation"),
                             QStringLiteral("edit"));
  m_pinLeftDblCombo->addItem(i18n::tr("No Action"), QStringLiteral("none"));
  form->addRow(i18n::tr("Double-click Left Button"), m_pinLeftDblCombo);

  m_pinMiddleClickCombo = new QComboBox(page);
  m_pinMiddleClickCombo->setObjectName(QStringLiteral("pinMiddleClickAction"));
  m_pinMiddleClickCombo->addItem(i18n::tr("Reset Zoom & Opacity"),
                                 QStringLiteral("reset"));
  m_pinMiddleClickCombo->addItem(i18n::tr("Close Pin"),
                                 QStringLiteral("close"));
  m_pinMiddleClickCombo->addItem(i18n::tr("Copy Pin"), QStringLiteral("copy"));
  m_pinMiddleClickCombo->addItem(i18n::tr("Lock / Unlock"),
                                 QStringLiteral("lock"));
  m_pinMiddleClickCombo->addItem(i18n::tr("Click-through"),
                                 QStringLiteral("through"));
  m_pinMiddleClickCombo->addItem(i18n::tr("No Action"), QStringLiteral("none"));
  form->addRow(i18n::tr("Middle Click"), m_pinMiddleClickCombo);

  m_pinWheelCombo = new QComboBox(page);
  m_pinWheelCombo->setObjectName(QStringLiteral("pinWheelAction"));
  m_pinWheelCombo->addItem(i18n::tr("Zoom"), QStringLiteral("zoom"));
  m_pinWheelCombo->addItem(i18n::tr("Adjust Opacity"),
                           QStringLiteral("opacity"));
  m_pinWheelCombo->addItem(i18n::tr("No Action"), QStringLiteral("none"));
  form->addRow(i18n::tr("Direct Wheel"), m_pinWheelCombo);

  m_pinCtrlWheelCombo = new QComboBox(page);
  m_pinCtrlWheelCombo->setObjectName(QStringLiteral("pinCtrlWheelAction"));
  m_pinCtrlWheelCombo->addItem(i18n::tr("Adjust Opacity"),
                               QStringLiteral("opacity"));
  m_pinCtrlWheelCombo->addItem(i18n::tr("Zoom"), QStringLiteral("zoom"));
  m_pinCtrlWheelCombo->addItem(i18n::tr("No Action"), QStringLiteral("none"));
  form->addRow(i18n::tr("Ctrl+Wheel"), m_pinCtrlWheelCombo);

  m_pinRestoreSession
      = new QCheckBox(i18n::tr("Restore previous pins on startup"), page);
  m_pinRestoreSession->setObjectName(QStringLiteral("pinRestoreSession"));
  form->addRow(m_pinRestoreSession);

  auto* privacyHint = new QLabel(
      i18n::tr("On normal daemon exit, saves up to 16 open static pins locally "
               "(~67 MP total). Unencrypted; includes unredacted originals and "
               "hidden layers, without undo history. Cache is cleared after "
               "restore or when disabled."),
      page);
  privacyHint->setWordWrap(true);
  m_pinRestoreSession->setAccessibleDescription(privacyHint->text());
  form->addRow(privacyHint);
  return page;
}

QWidget* SettingsDialog::buildSavePage(QWidget* parent) {
  QFormLayout* form = nullptr;
  QWidget*     page
      = makePage(i18n::tr("Save"),
                 i18n::tr("Configure default save location and naming rules. "
                          "Save As allows choosing a different path."),
                 parent,
                 &form);

  auto* dirRow    = new QWidget(page);
  auto* dirLayout = new QHBoxLayout(dirRow);
  dirLayout->setContentsMargins(0, 0, 0, 0);
  dirLayout->setSpacing(ui::spec::gap);
  m_dirEdit = new QLineEdit(dirRow);
  m_dirEdit->setObjectName(QStringLiteral("saveDir"));
  m_dirEdit->setClearButtonEnabled(true);
  dirLayout->addWidget(m_dirEdit, 1);

  m_browseDirButton = new QToolButton(dirRow);
  m_browseDirButton->setObjectName(QStringLiteral("browseSaveDir"));
  m_browseDirButton->setIcon(ui::icon(
      {QStringLiteral("folder-open"), QStringLiteral("document-open")}));
  if (m_browseDirButton->icon().isNull()) m_browseDirButton->setIcon(style()->standardIcon(QStyle::SP_DirOpenIcon));
  m_browseDirButton->setIconSize(QSize(ui::spec::iconSize, ui::spec::iconSize));
  m_browseDirButton->setToolTip(i18n::tr("Select Save Directory"));
  dirLayout->addWidget(m_browseDirButton);
  form->addRow(i18n::tr("Default Save Directory"), dirRow);

  m_templateEdit = new QLineEdit(page);
  m_templateEdit->setObjectName(QStringLiteral("filenameTemplate"));
  m_templateEdit->setClearButtonEnabled(true);
  form->addRow(i18n::tr("Filename Template"), m_templateEdit);
  form->addRow(hintLabel(
      i18n::tr("%1 represents date and time (yyyyMMdd_HHmmss), %d date, %t "
               "time. Duplicate filenames are numbered automatically."),
      page));

  m_keepShadowBox = new QCheckBox(
      i18n::tr("Include window shadows/decoration margins in window capture"),
      page);
  m_keepShadowBox->setObjectName(QStringLiteral("keepShadowMargin"));
  form->addRow(QString(), m_keepShadowBox);

  m_styleRadiusSpin = new QSpinBox(page);
  m_styleRadiusSpin->setObjectName(QStringLiteral("styleCornerRadius"));
  m_styleRadiusSpin->setRange(0, 128);
  m_styleRadiusSpin->setSuffix(QStringLiteral(" px"));
  form->addRow(i18n::tr("Default Corner Radius"), m_styleRadiusSpin);

  m_styleBorderSpin = new QSpinBox(page);
  m_styleBorderSpin->setObjectName(QStringLiteral("styleBorderWidth"));
  m_styleBorderSpin->setRange(0, 32);
  m_styleBorderSpin->setSuffix(QStringLiteral(" px"));
  form->addRow(i18n::tr("Default Border"), m_styleBorderSpin);

  m_styleShadowSpin = new QSpinBox(page);
  m_styleShadowSpin->setObjectName(QStringLiteral("styleShadowRadius"));
  m_styleShadowSpin->setRange(0, 48);
  m_styleShadowSpin->setSuffix(QStringLiteral(" px"));
  form->addRow(i18n::tr("Default Shadow"), m_styleShadowSpin);
  return page;
}

QWidget* SettingsDialog::buildUiPage(QWidget* parent) {
  QFormLayout* form = nullptr;
  QWidget*     page
      = makePage(i18n::tr("Interface"),
                 i18n::tr("Screenshot history is kept for this session only "
                          "and cleared automatically on exit."),
                 parent,
                 &form);

  m_toastSpin = new QSpinBox(page);
  m_toastSpin->setObjectName(QStringLiteral("toastAutoHideMs"));
  m_toastSpin->setRange(0, 60000);
  m_toastSpin->setSingleStep(500);
  m_toastSpin->setSuffix(QStringLiteral(" ms"));
  m_toastSpin->setSpecialValueText(i18n::tr("Never auto-hide"));
  m_toastSpin->hide();

  form->addRow(
      QString(),
      hintLabel(i18n::tr("Open Screenshot History from the tray menu (keeps up "
                         "to 30 images, max 256 MiB total).\n\nPins support "
                         "scroll-wheel zoom, Ctrl + scroll for opacity, L to "
                         "lock, Space to annotate, and T to select text."),
                page));

  m_trayBox = new QCheckBox(i18n::tr("Keep in System Tray"), page);
  m_trayBox->hide();
  m_trayBox->setObjectName(QStringLiteral("trayPersistent"));
  form->addRow(QString(), m_trayBox);

  m_autostartBox = new QCheckBox(
      i18n::tr("Start automatically on desktop login (XDG Autostart)"),
      page);
  m_autostartBox->hide();
  m_autostartBox->setObjectName(QStringLiteral("autostartEnabled"));
  form->addRow(QString(), m_autostartBox);

  m_languageCombo = new QComboBox(page);
  m_languageCombo->setObjectName(QStringLiteral("uiLanguage"));
  m_languageCombo->addItem(i18n::tr("Follow System"), QStringLiteral("system"));
  m_languageCombo->addItem(QStringLiteral("简体中文"), QStringLiteral("zh_CN"));
  m_languageCombo->addItem(QStringLiteral("English"), QStringLiteral("en"));
  form->addRow(i18n::tr("UI Language"), m_languageCombo);
  form->addRow(hintLabel(
      i18n::tr(
          "Takes effect immediately for the tray and newly opened windows."),
      page));

  m_themeModeCombo = new QComboBox(page);
  m_themeModeCombo->setObjectName(QStringLiteral("themeMode"));
  m_themeModeCombo->addItem(i18n::tr("Follow System"),
                            QStringLiteral("system"));
  m_themeModeCombo->addItem(i18n::tr("Light"), QStringLiteral("light"));
  m_themeModeCombo->addItem(i18n::tr("Dark"), QStringLiteral("dark"));
  form->addRow(i18n::tr("Theme"), m_themeModeCombo);

  const auto fillTrayActions = [](QComboBox* box) {
    box->addItem(i18n::tr("Screenshot"), QStringLiteral("capture"));
    box->addItem(i18n::tr("Pin Clipboard"), QStringLiteral("pin-clipboard"));
    box->addItem(i18n::tr("Custom Capture"), QStringLiteral("custom-capture"));
    box->addItem(i18n::tr("Screenshot History"), QStringLiteral("history"));
    box->addItem(i18n::tr("Show/Hide Pins"), QStringLiteral("toggle-pins"));
    box->addItem(i18n::tr("Screen Recording"), QStringLiteral("record"));
    box->addItem(i18n::tr("Settings"), QStringLiteral("settings"));
    box->addItem(i18n::tr("No Action"), QStringLiteral("none"));
  };
  m_trayLeftCombo = new QComboBox(page);
  m_trayLeftCombo->setObjectName(QStringLiteral("trayLeftClickAction"));
  fillTrayActions(m_trayLeftCombo);
  form->addRow(i18n::tr("System Tray Left-Click"), m_trayLeftCombo);

  m_trayMiddleCombo = new QComboBox(page);
  m_trayMiddleCombo->setObjectName(QStringLiteral("trayMiddleClickAction"));
  fillTrayActions(m_trayMiddleCombo);
  form->addRow(i18n::tr("System Tray Middle-Click"), m_trayMiddleCombo);

  auto* cfgBtns      = new QHBoxLayout();
  auto* exportCfgBtn = new QPushButton(i18n::tr("Export Config…"), page);
  auto* importCfgBtn = new QPushButton(i18n::tr("Import Config…"), page);
  cfgBtns->addWidget(exportCfgBtn);
  cfgBtns->addWidget(importCfgBtn);
  cfgBtns->addStretch(1);
  form->addRow(i18n::tr("Config Migration"), cfgBtns);
  connect(exportCfgBtn, &QPushButton::clicked, this, [this]() {
    const QString path = QFileDialog::getSaveFileName(
        this,
        i18n::tr("Export PinPix Config"),
        QDir::home().filePath(QStringLiteral("pinpix-settings.json")),
        i18n::tr("JSON Config (*.json)"));
    if (path.isEmpty()) { return; }
    bool includeSecrets = false;
    if (m_settings->hasExportableSecrets()) {
      QMessageBox box(this);
      box.setIcon(QMessageBox::Question);
      box.setWindowTitle(i18n::tr("Export Sensitive Credentials"));
      box.setText(
          i18n::tr("Your configuration contains saved API keys (such as the "
                   "Formula VLM API Key). Credentials are excluded by default "
                   "so exported files can be shared safely."));
      box.setInformativeText(
          i18n::tr("Choose how to export this configuration file:"));
      QPushButton* excludeBtn
          = box.addButton(i18n::tr("Export Without Credentials"),
                          QMessageBox::AcceptRole);
      QPushButton* includeBtn
          = box.addButton(i18n::tr("Include Plaintext Credentials"),
                          QMessageBox::DestructiveRole);
      QPushButton* cancelBtn = box.addButton(QMessageBox::Cancel);
      box.setDefaultButton(excludeBtn);
      box.exec();
      if (box.clickedButton() == cancelBtn || !box.clickedButton()) { return; }
      includeSecrets = (box.clickedButton() == includeBtn);
    }
    QString err;
    if (!m_settings->exportToFile(path, &err, includeSecrets)) {
      QMessageBox::warning(this, i18n::tr("Export Failed"), err);
    }
  });
  connect(importCfgBtn, &QPushButton::clicked, this, [this]() {
    const QString path
        = QFileDialog::getOpenFileName(this,
                                       i18n::tr("Import PinPix Config"),
                                       QDir::homePath(),
                                       i18n::tr("JSON Config (*.json)"));
    if (path.isEmpty()) { return; }
    Settings::ImportPreview preview;
    QString                 err;
    if (!m_settings->inspectImportFile(path, &preview, &err)) {
      QMessageBox::warning(this, i18n::tr("Import Failed"), err);
      return;
    }
    auto policy = Settings::SecretImportPolicy::KeepLocalServiceGroup;
    if (preview.hasSecretServiceConflict) {
      const QString localDesc    = preview.localVlmEndpoint.isEmpty()
                                       ? i18n::tr("(Not set)")
                                       : preview.localVlmEndpoint;
      const QString importedDesc = preview.importedVlmEndpoint.isEmpty()
                                       ? i18n::tr("(Not set)")
                                       : preview.importedVlmEndpoint;
      QMessageBox   box(this);
      box.setIcon(QMessageBox::Warning);
      box.setWindowTitle(i18n::tr("Formula VLM Service Changed"));
      box.setText(
          i18n::tr("The imported config omits API keys and changes the Formula "
                   "VLM service endpoint:\n\nCurrent: %1\nImported: %2\n\nTo "
                   "prevent sending your local API key to a different service, "
                   "it will not be paired automatically.")
              .arg(localDesc, importedDesc));
      box.setInformativeText(
          i18n::tr("Choose how to handle your Formula VLM settings:"));
      QPushButton* keepBtn = box.addButton(i18n::tr("Keep Local VLM Settings"),
                                           QMessageBox::AcceptRole);
      QPushButton* switchBtn
          = box.addButton(i18n::tr("Use New Endpoint (Clear API Key)"),
                          QMessageBox::DestructiveRole);
      QPushButton* cancelBtn = box.addButton(QMessageBox::Cancel);
      box.setDefaultButton(keepBtn);
      box.exec();
      if (box.clickedButton() == cancelBtn || !box.clickedButton()) { return; }
      if (box.clickedButton() == switchBtn) {
        policy = Settings::SecretImportPolicy::SwitchServiceClearKey;
      }
    }
    if (m_settings->importFromFile(path, policy, &err)) {
      loadFromSettings();
    } else {
      QMessageBox::warning(this, i18n::tr("Import Failed"), err);
    }
  });

  m_floatingBallBox
      = new QCheckBox(i18n::tr("Show desktop quick-capture Floating Ball"),
                      page);
  m_floatingBallBox->setObjectName(QStringLiteral("floatingBallEnabled"));
  form->addRow(QString(), m_floatingBallBox);

  m_captureHistoryEnabledBox
      = new QCheckBox(i18n::tr("Keep Session Screenshot History"), page);
  m_captureHistoryEnabledBox->setObjectName(
      QStringLiteral("captureHistoryEnabled"));
  form->addRow(QString(), m_captureHistoryEnabledBox);

  m_captureHistoryCountSpin = new QSpinBox(page);
  m_captureHistoryCountSpin->setObjectName(
      QStringLiteral("captureHistoryMaxCount"));
  m_captureHistoryCountSpin->setRange(1, 200);
  m_captureHistoryCountSpin->setSuffix(i18n::tr(" images"));
  form->addRow(i18n::tr("Screenshot History Limit"), m_captureHistoryCountSpin);

  m_captureHistoryMiBSpin = new QSpinBox(page);
  m_captureHistoryMiBSpin->setObjectName(
      QStringLiteral("captureHistoryMaxMiB"));
  m_captureHistoryMiBSpin->setRange(16, 2048);
  m_captureHistoryMiBSpin->setSingleStep(32);
  m_captureHistoryMiBSpin->setSuffix(QStringLiteral(" MiB"));
  form->addRow(i18n::tr("Screenshot Memory Limit"), m_captureHistoryMiBSpin);

  m_selectionHistoryEnabledBox = new QCheckBox(
      i18n::tr("Remember selection history (R / Shift+R to reuse)"),
      page);
  m_selectionHistoryEnabledBox->setObjectName(
      QStringLiteral("selectionHistoryEnabled"));
  form->addRow(QString(), m_selectionHistoryEnabledBox);

  m_selectionHistoryCountSpin = new QSpinBox(page);
  m_selectionHistoryCountSpin->setObjectName(
      QStringLiteral("selectionHistoryMaxCount"));
  m_selectionHistoryCountSpin->setRange(1, 500);
  m_selectionHistoryCountSpin->setSuffix(i18n::tr(" items"));
  form->addRow(i18n::tr("Selection History Limit"),
               m_selectionHistoryCountSpin);

  auto* clearSelBtn
      = new QPushButton(i18n::tr("Clear Selection History"), page);
  clearSelBtn->setObjectName(QStringLiteral("clearSelectionHistory"));
  connect(clearSelBtn, &QPushButton::clicked, this, []() {
    Settings::clearSelectionHistory();
  });
  form->addRow(QString(), clearSelBtn);
  return page;
}

QWidget* SettingsDialog::buildHotkeyPage(QWidget* parent) {
  QFormLayout* form = nullptr;
  QWidget*     page = makePage(
      i18n::tr("Global Shortcuts"),
      i18n::tr("Press the capture shortcut again while recording to stop."),
      parent,
      &form);

  auto* keyRow    = new QWidget(page);
  auto* keyLayout = new QHBoxLayout(keyRow);
  keyLayout->setContentsMargins(0, 0, 0, 0);
  keyLayout->setSpacing(ui::spec::gap);
  m_hotkeyEdit = new QKeySequenceEdit(keyRow);
  m_hotkeyEdit->setObjectName(QStringLiteral("hotkey"));
  m_hotkeyEdit->setMaximumSequenceLength(1);
  keyLayout->addWidget(m_hotkeyEdit, 1);

  m_clearHotkeyButton = new QPushButton(i18n::tr("Clear"), keyRow);
  m_clearHotkeyButton->setObjectName(QStringLiteral("clearHotkey"));
  m_clearHotkeyButton->setIcon(ui::icon(
      {QStringLiteral("edit-clear"), QStringLiteral("edit-clear-history")}));
  keyLayout->addWidget(m_clearHotkeyButton);
  form->addRow(i18n::tr("Capture Screen"), keyRow);

  m_hotkeyStatus = new QLabel(page);
  m_hotkeyStatus->setObjectName(QStringLiteral("hotkeyStatus"));
  m_hotkeyStatus->setWordWrap(true);
  form->addRow(m_hotkeyStatus);

  auto* portalButton
      = new QPushButton(i18n::tr("Request System Authorization…"), page);
  portalButton->hide();
  portalButton->setObjectName(QStringLiteral("portalRequestHotkey"));
  portalButton->setToolTip(i18n::tr(
      "PinPix registers global shortcuts directly with the system: a dialog "
      "will list the requested shortcuts,\nand you can allow, deny, or rebind "
      "them on the spot. Your choice is remembered by the desktop."));
  auto* portalConfigure
      = new QPushButton(i18n::tr("Change System Shortcuts…"), page);
  portalConfigure->hide();
  portalConfigure->setObjectName(QStringLiteral("portalConfigureHotkey"));
  portalConfigure->setToolTip(i18n::tr(
      "Open the system shortcut configuration dialog to edit this binding"));
  auto* portalRow = new QHBoxLayout();
  portalRow->addWidget(portalButton);
  portalRow->addWidget(portalConfigure);
  portalRow->addStretch(1);
  form->addRow(portalRow);
  connect(portalButton,
          &QPushButton::clicked,
          this,
          &SettingsDialog::hotkeyPortalRequested);
  connect(portalConfigure,
          &QPushButton::clicked,
          this,
          &SettingsDialog::hotkeyPortalConfigureRequested);

  m_kdeKeysButton
      = new QPushButton(i18n::tr("Open KDE Shortcuts Settings…"), page);
  m_kdeKeysButton->hide();
  m_kdeKeysButton->setObjectName(QStringLiteral("openKdeKeys"));
  m_kdeKeysButton->setIcon(ui::iconSettings());
  m_kdeKeysButton->setToolTip(
      i18n::tr("Bind or change the shortcut for PinPix's capture action in "
               "System Settings → Shortcuts"));
  auto* kdeRow = new QHBoxLayout();
  kdeRow->addWidget(m_kdeKeysButton);
  kdeRow->addStretch(1);
  form->addRow(kdeRow);

  m_ignoredAppsEdit = new QLineEdit(page);
  m_ignoredAppsEdit->setObjectName(QStringLiteral("ignoredApps"));
  m_ignoredAppsEdit->setPlaceholderText(
      i18n::tr("Comma-separated, e.g., gamescope, keepassxc"));
  m_ignoredAppsEdit->setClearButtonEnabled(true);
  form->addRow(i18n::tr("Ignore Foreground App"), m_ignoredAppsEdit);

  auto* advBtns        = new QHBoxLayout();
  auto* builtinKeysBtn = new QPushButton(i18n::tr("Built-in Shortcuts…"), page);
  auto* scriptsBtn     = new QPushButton(i18n::tr("JS Quick Actions…"), page);
  advBtns->addWidget(builtinKeysBtn);
  advBtns->addWidget(scriptsBtn);
  advBtns->addStretch(1);
  form->addRow(i18n::tr("Advanced"), advBtns);
  connect(scriptsBtn,
          &QPushButton::clicked,
          this,
          &SettingsDialog::scriptManagerRequested);
  connect(builtinKeysBtn, &QPushButton::clicked, this, [this]() {
    QDialog dlg(this);
    dlg.setWindowTitle(i18n::tr("Customize Built-in Shortcuts"));
    dlg.resize(520, 380);
    auto* lay      = new QVBoxLayout(&dlg);
    auto* ctxCombo = new QComboBox(&dlg);
    ctxCombo->addItem(i18n::tr("Pin Floating Window"),
                      int(ShortcutMap::Context::Pin));
    ctxCombo->addItem(i18n::tr("Capture Overlay"),
                      int(ShortcutMap::Context::Overlay));
    ctxCombo->addItem(i18n::tr("Annotation Editor"),
                      int(ShortcutMap::Context::Editor));
    lay->addWidget(ctxCombo);

    auto* table = new QTableWidget(&dlg);
    table->setColumnCount(3);
    table->setHorizontalHeaderLabels({i18n::tr("Features"),
                                      i18n::tr("Current Shortcut"),
                                      i18n::tr("Default")});
    table->horizontalHeader()->setStretchLastSection(true);
    lay->addWidget(table, 1);

    auto fill = [this, table, ctxCombo]() {
      const auto ctx  = ShortcutMap::Context(ctxCombo->currentData().toInt());
      const auto list = ShortcutMap::entries(ctx);
      table->setRowCount(list.size());
      for (int r = 0; r < list.size(); ++r) {
        auto* nameItem = new QTableWidgetItem(list.at(r).label);
        nameItem->setFlags(nameItem->flags() & ~Qt::ItemIsEditable);
        nameItem->setData(Qt::UserRole, list.at(r).actionId);
        table->setItem(r, 0, nameItem);

        auto* edit
            = new QKeySequenceEdit(QKeySequence(list.at(r).sequence), table);
        edit->setMaximumSequenceLength(1);
        QObject::connect(
            edit,
            &QKeySequenceEdit::editingFinished,
            table,
            [this, ctx, id = list.at(r).actionId, edit]() {
              QString conflict;
              if (!ShortcutMap::setSequence(
                      ctx,
                      id,
                      edit->keySequence().toString(QKeySequence::PortableText),
                      &conflict)) {
                QMessageBox::warning(
                    edit,
                    i18n::tr("Shortcut Conflict"),
                    i18n::tr("Conflicts with \"%1\"; reverted.").arg(conflict));
                edit->setKeySequence(
                    QKeySequence(ShortcutMap::sequenceFor(ctx, id)));
              } else if (m_settings) {
                m_settings->notifyChanged();
              }
            });
        table->setCellWidget(r, 1, edit);

        auto* defItem = new QTableWidgetItem(list.at(r).defaultSequence);
        defItem->setFlags(defItem->flags() & ~Qt::ItemIsEditable);
        table->setItem(r, 2, defItem);
      }
    };
    QObject::connect(ctxCombo,
                     &QComboBox::currentIndexChanged,
                     &dlg,
                     [fill](int) { fill(); });
    auto* btns     = new QHBoxLayout();
    auto* resetBtn = new QPushButton(i18n::tr("Reset Current Context"), &dlg);
    auto* okBtn    = new QPushButton(i18n::tr("Close"), &dlg);
    btns->addWidget(resetBtn);
    btns->addStretch(1);
    btns->addWidget(okBtn);
    lay->addLayout(btns);
    QObject::connect(resetBtn,
                     &QPushButton::clicked,
                     &dlg,
                     [this, ctxCombo, fill]() {
                       ShortcutMap::resetContext(ShortcutMap::Context(
                           ctxCombo->currentData().toInt()));
                       if (m_settings) { m_settings->notifyChanged(); }
                       fill();
                     });
    QObject::connect(okBtn, &QPushButton::clicked, &dlg, &QDialog::accept);
    fill();
    dlg.exec();
  });

  return page;
}

QWidget* SettingsDialog::buildRecordPage(QWidget* parent) {
  QFormLayout* form = nullptr;
  QWidget*     page
      = makePage(i18n::tr("Screen Recording"),
                 i18n::tr("Records only the selected region. Saves a temporary "
                          "file during recording and transcodes on export."),
                 parent,
                 &form);

  m_recordFormatBox = new QComboBox(page);
  m_recordFormatBox->setObjectName(QStringLiteral("recordFormat"));
  m_recordFormatBox->addItem(i18n::tr("Lossless FFV1 (Recommended)"),
                             QStringLiteral("lossless"));
  m_recordFormatBox->addItem(i18n::tr("MP4 (Space-saving)"),
                             QStringLiteral("mp4"));
  m_recordFormatBox->setToolTip(
      i18n::tr("Records to a temporary file first, then transcodes to your "
               "chosen export format.\nLossless: best quality, ~550MB/min for "
               "fullscreen.\nMP4: much smaller temp file, ideal for long "
               "recordings; exporting to GIF adds a lossy pass."));
  form->addRow(i18n::tr("Recording Format"), m_recordFormatBox);

  m_fpsSpin = new QSpinBox(page);
  m_fpsSpin->setObjectName(QStringLiteral("gifFps"));
  m_fpsSpin->setRange(1, 60);
  m_fpsSpin->setSuffix(QStringLiteral(" fps"));
  form->addRow(i18n::tr("Frame Rate"), m_fpsSpin);

  m_recordCountdownSpin = new QSpinBox(page);
  m_recordCountdownSpin->setObjectName(
      QStringLiteral("recordCountdownSeconds"));
  m_recordCountdownSpin->setRange(0, 10);
  m_recordCountdownSpin->setSuffix(i18n::tr(" s"));
  m_recordCountdownSpin->setSpecialValueText(i18n::tr("No Countdown"));
  form->addRow(i18n::tr("Pre-recording Countdown"), m_recordCountdownSpin);

  m_quickRecordMp4Box
      = new QCheckBox(i18n::tr("Export MP4 directly after quick recording"),
                      page);
  m_quickRecordMp4Box->setObjectName(QStringLiteral("quickRecordAutoMp4"));
  form->addRow(QString(), m_quickRecordMp4Box);

  const int mediaRow = form->rowCount();
  m_recordSysAudioBox
      = new QCheckBox(i18n::tr("Record system audio (Pulse/PipeWire)"), page);
  m_recordSysAudioBox->setObjectName(QStringLiteral("recordSystemAudio"));
  form->addRow(QString(), m_recordSysAudioBox);

  m_recordSysSourceCombo
      = makeCompactCombo(page, QStringLiteral("recordSystemSource"));
  m_recordSysSourceCombo->addItem(i18n::tr("Auto Default"), QString());
  m_recordMicSourceCombo
      = makeCompactCombo(page, QStringLiteral("recordMicSource"));
  m_recordMicSourceCombo->addItem(i18n::tr("Auto Default"), QString());
  if (AudioCapturer::pactlAvailable()) {
    for (const AudioSourceInfo& src : AudioCapturer::listSources()) {
      if (src.isMonitor) {
        m_recordSysSourceCombo->addItem(src.description, src.name);
      } else {
        m_recordMicSourceCombo->addItem(src.description, src.name);
      }
    }
  }
  form->addRow(i18n::tr("System Audio Source"), m_recordSysSourceCombo);

  m_recordSysVolSpin = new QSpinBox(page);
  m_recordSysVolSpin->setObjectName(QStringLiteral("recordSystemVolume"));
  m_recordSysVolSpin->setRange(0, 200);
  m_recordSysVolSpin->setSuffix(QStringLiteral(" %"));
  form->addRow(i18n::tr("System Volume"), m_recordSysVolSpin);

  m_recordMicAudioBox
      = new QCheckBox(i18n::tr("Record microphone (dual-track auto-mix)"),
                      page);
  m_recordMicAudioBox->setObjectName(QStringLiteral("recordMicrophone"));
  form->addRow(QString(), m_recordMicAudioBox);
  form->addRow(i18n::tr("Microphone Source"), m_recordMicSourceCombo);

  m_recordMicVolSpin = new QSpinBox(page);
  m_recordMicVolSpin->setObjectName(QStringLiteral("recordMicVolume"));
  m_recordMicVolSpin->setRange(0, 200);
  m_recordMicVolSpin->setSuffix(QStringLiteral(" %"));
  form->addRow(i18n::tr("Microphone Volume"), m_recordMicVolSpin);

  m_recordInputHudBox
      = new QCheckBox(i18n::tr("Show keystroke and mouse click overlay (HUD)"),
                      page);
  m_recordInputHudBox->setObjectName(QStringLiteral("recordInputHud"));
  form->addRow(QString(), m_recordInputHudBox);

  m_recordWebcamBox
      = new QCheckBox(i18n::tr("Camera PiP Overlay (V4L2)"), page);
  m_recordWebcamBox->setObjectName(QStringLiteral("recordWebcamEnabled"));
  form->addRow(QString(), m_recordWebcamBox);

  m_recordWebcamCornerCombo = new QComboBox(page);
  m_recordWebcamCornerCombo->setObjectName(
      QStringLiteral("recordWebcamCorner"));
  m_recordWebcamCornerCombo->addItems({i18n::tr("Top Left"),
                                       i18n::tr("Top Right"),
                                       i18n::tr("Bottom Left"),
                                       i18n::tr("Bottom Right")});
  form->addRow(i18n::tr("Camera Position"), m_recordWebcamCornerCombo);
  for(int row=mediaRow;row<form->rowCount();++row) form->setRowVisible(row,false);
  form->addRow(hintLabel(i18n::currentLanguage().startsWith(QLatin1String("zh"))
      ? QStringLiteral("Windows 内测版仅支持无声录屏。请自行提供 ffmpeg.exe 和 ffprobe.exe，放在 PinPix.exe 旁或加入 PATH。")
      : QStringLiteral("Windows preview supports silent recording only. Supply ffmpeg.exe and ffprobe.exe beside PinPix.exe or on PATH."), page));
  return page;
}

}  // namespace pinpix
