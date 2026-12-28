// Settings dialog shell: navigation sidebar, page container assembly, unified
// signal wiring, and config reload. Individual page implementations live in
// SettingsDialogPages.cpp and SettingsDialogAiPage.cpp.
#include "ui/SettingsDialog.h"

#include "backend/CaptureBackend.h"
#include "i18n/I18n.h"
#include "ui/Theme.h"
#include "util/DesktopServices.h"
#include "util/Log.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPalette>
#include <QPushButton>
#include <QResizeEvent>
#include <QScreen>
#include <QScrollArea>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTextStream>
#include <QToolButton>
#include <QVBoxLayout>

namespace pinpix {

QLabel* SettingsDialog::hintLabel(const QString& text, QWidget* parent) {
  auto* label = new QLabel(text, parent);
  label->setWordWrap(true);
  label->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
  QFont font = label->font();
  if (font.pointSizeF() > 0) { font.setPointSizeF(font.pointSizeF() * 0.94); }
  label->setFont(font);
  QPalette palette = label->palette();
  palette.setColor(QPalette::WindowText,
                   palette.color(QPalette::PlaceholderText));
  label->setPalette(palette);
  return label;
}

QWidget* SettingsDialog::makePage(const QString& title,
                                  const QString& subtitle,
                                  QWidget*       parent,
                                  QFormLayout**  formOut) {
  auto* page   = new QWidget(parent);
  auto* layout = new QVBoxLayout(page);
  layout->setContentsMargins(12, 8, 12, 12);
  layout->setSpacing(ui::spec::gap);

  auto* heading     = new QLabel(title, page);
  QFont headingFont = heading->font();
  headingFont.setBold(true);
  heading->setFont(headingFont);
  layout->addWidget(heading);
  if (!subtitle.isEmpty()) { layout->addWidget(hintLabel(subtitle, page)); }

  auto* form = new QFormLayout();
  form->setContentsMargins(0, 4, 0, 0);
  form->setHorizontalSpacing(ui::spec::cardPadding);
  form->setVerticalSpacing(ui::spec::gap);
  form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
  form->setRowWrapPolicy(QFormLayout::WrapLongRows);
  form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
  layout->addLayout(form);
  layout->addStretch(1);
  if (formOut) { *formOut = form; }
  return page;
}

QComboBox* SettingsDialog::makeCompactCombo(QWidget*       parent,
                                            const QString& objectName) {
  auto* combo = new QComboBox(parent);
  combo->setObjectName(objectName);
  combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  combo->setMinimumContentsLength(16);
  combo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  return combo;
}

SettingsDialog::SettingsDialog(Settings*       settings,
                               CaptureBackend* backend,
                               QWidget*        parent)
    : QDialog(parent), m_settings(settings), m_backend(backend) {
  setWindowTitle(i18n::tr("PinPix Settings"));
  setWindowIcon(ui::appIcon());
  buildUi();
  loadFromSettings();
  QSize preferred(790, 560);
  if (const auto* display = screen()) {
    preferred = preferred.boundedTo(display->availableGeometry().size()
                                    - QSize(32, 64));
  }
  resize(preferred);
}

void SettingsDialog::resizeEvent(QResizeEvent* event) {
  QDialog::resizeEvent(event);
  const bool compact = width() < m_nav->width() + 480;
  m_nav->setVisible(!compact);
  m_compactNav->setVisible(compact);
  m_configPathLabel->setText(
      m_configPathLabel->fontMetrics().elidedText(m_configPathLabel->toolTip(),
                                                  Qt::ElideMiddle,
                                                  m_configPathLabel->width()));
}

int SettingsDialog::currentPageIndex() const {
  return m_nav ? m_nav->currentRow() : 0;
}

void SettingsDialog::setCurrentPageIndex(int index) {
  if (m_nav && index >= 0 && index < m_nav->count()) {
    m_nav->setCurrentRow(index);
  }
}

void SettingsDialog::buildUi() {
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(16, 14, 16, 14);
  layout->setSpacing(12);

  // ── Header: App Icon + Title + Subtitle ────────────────────────
  auto* header = new QHBoxLayout();
  header->setSpacing(ui::spec::cardPadding);
  auto*         logo       = new QLabel(this);
  const QPixmap logoPixmap = ui::appIconPixmap(40);
  if (!logoPixmap.isNull()) { logo->setPixmap(logoPixmap); }
  header->addWidget(logo, 0, Qt::AlignTop);
  auto* titleBox = new QVBoxLayout();
  titleBox->setSpacing(2);
  auto* title     = new QLabel(QStringLiteral("PinPix"), this);
  QFont titleFont = title->font();
  titleFont.setBold(true);
  titleFont.setPointSizeF(titleFont.pointSizeF() * 1.15);
  title->setFont(titleFont);
  titleBox->addWidget(title);
  titleBox->addWidget(hintLabel(i18n::tr("Screenshot, Pin & Screen Recording. "
                                         "Settings are saved automatically."),
                                this));
  header->addLayout(titleBox, 1);
  layout->addLayout(header);

  // ── Left Navigation + Right Category Pages ─────────────────────
  m_nav = new QListWidget(this);
  m_nav->setObjectName(QStringLiteral("nav"));
  m_nav->setFixedWidth(
      qMax(144,
           fontMetrics().horizontalAdvance(i18n::tr("Global Shortcuts")) + 64));
  m_nav->setIconSize(QSize(ui::spec::iconSize, ui::spec::iconSize));
  m_nav->setFrameShape(QFrame::NoFrame);
  m_nav->setUniformItemSizes(true);

  m_compactNav = new QComboBox(this);
  m_compactNav->setObjectName(QStringLiteral("compactNav"));
  m_compactNav->setAccessibleName(i18n::tr("Settings Category"));
  m_compactNav->hide();
  layout->addWidget(m_compactNav);

  auto*      pages = new QStackedWidget(this);
  const auto addPage
      = [this,
         pages](QWidget* page, const QString& pageTitle, const QIcon& icon) {
          auto* item = new QListWidgetItem(icon, pageTitle, m_nav);
          item->setSizeHint(QSize(0, qMax(42, fontMetrics().height() + 16)));
          m_compactNav->addItem(icon, pageTitle);
          for (auto* combo : page->findChildren<QComboBox*>()) {
            combo->setSizeAdjustPolicy(
                QComboBox::AdjustToMinimumContentsLengthWithIcon);
            combo->setMinimumContentsLength(10);
            combo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
          }
          for (auto* box : page->findChildren<QCheckBox*>()) {
            box->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
          }
          auto* scroll = new QScrollArea(pages);
          scroll->setFrameShape(QFrame::NoFrame);
          scroll->setWidgetResizable(true);
          scroll->setWidget(page);
          pages->addWidget(scroll);
        };

  addPage(buildDetectionPage(pages),
          i18n::tr("Smart Detection"),
          ui::iconToolSelect());
  addPage(buildAfterCapturePage(pages),
          i18n::tr("After Capture"),
          ui::iconCapture());
  addPage(buildPinPage(pages),
          i18n::tr("Pin"),
          ui::icon(QStringLiteral("window-pin")));
  addPage(buildSavePage(pages), i18n::tr("Save"), ui::iconSave());
  addPage(buildUiPage(pages), i18n::tr("Interface"), ui::iconSettings());
  addPage(buildHotkeyPage(pages),
          i18n::tr("Global Shortcuts"),
          ui::icon({QStringLiteral("input-keyboard"),
                    QStringLiteral("preferences-desktop-keyboard")}));
  addPage(buildRecordPage(pages),
          i18n::tr("Screen Recording"),
          ui::iconRecord());
  addPage(buildAiPage(pages), i18n::tr("AI & Recognition"), ui::iconToolText());

  connect(m_nav,
          &QListWidget::currentRowChanged,
          pages,
          &QStackedWidget::setCurrentIndex);
  connect(m_nav,
          &QListWidget::currentRowChanged,
          m_compactNav,
          &QComboBox::setCurrentIndex);
  connect(m_compactNav,
          &QComboBox::currentIndexChanged,
          this,
          [this](int index) { m_nav->setCurrentRow(index); });
  m_nav->setCurrentRow(0);

  auto* content = new QHBoxLayout();
  content->setSpacing(ui::spec::cardPadding);
  content->addWidget(m_nav);
  content->addWidget(pages, 1);
  layout->addLayout(content, 1);

  // ── Footer: Config File Path + Right-Aligned Buttons ───────────
  auto* footer = new QHBoxLayout();
  footer->setSpacing(ui::spec::gap);
  m_configPathLabel = new QLabel(this);
  m_configPathLabel->setObjectName(QStringLiteral("configPath"));
  m_configPathLabel->setSizePolicy(QSizePolicy::Ignored,
                                   QSizePolicy::Preferred);
  m_configPathLabel->setTextFormat(Qt::PlainText);
  m_configPathLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
  QFont smallFont = m_configPathLabel->font();
  smallFont.setPointSizeF(smallFont.pointSizeF() * 0.92);
  m_configPathLabel->setFont(smallFont);
  QPalette pathPalette = m_configPathLabel->palette();
  pathPalette.setColor(QPalette::WindowText,
                       pathPalette.color(QPalette::PlaceholderText));
  m_configPathLabel->setPalette(pathPalette);
  footer->addWidget(m_configPathLabel, 1);

  auto* buttons     = new QDialogButtonBox(this);
  auto* resetButton = buttons->addButton(i18n::tr("Reset to Defaults"),
                                         QDialogButtonBox::ResetRole);
  resetButton->setObjectName(QStringLiteral("resetDefaults"));
  resetButton->setIcon(ui::iconUndo());
  auto* closeButton
      = buttons->addButton(i18n::tr("Close"), QDialogButtonBox::AcceptRole);
  closeButton->setObjectName(QStringLiteral("close"));
  closeButton->setIcon(ui::iconClose());
  closeButton->setDefault(true);
  footer->addWidget(buttons);
  layout->addLayout(footer);

  connect(resetButton,
          &QPushButton::clicked,
          this,
          &SettingsDialog::resetToDefaults);
  connect(closeButton, &QPushButton::clicked, this, &QDialog::accept);
  bindSignals();
}

void SettingsDialog::bindSignals() {
  const auto bind = [this]<typename T>(auto* widget,
                                       auto  signal,
                                       void (Settings::*setter)(T)) {
    connect(widget, signal, this, [this, setter](T value) {
      if (m_loading) { return; }
      (m_settings->*setter)(value);
      logUpdate();
    });
  };
  const auto bindData
      = [this](QComboBox* combo, void (Settings::*setter)(const QString&)) {
          connect(combo,
                  &QComboBox::currentIndexChanged,
                  this,
                  [this, combo, setter](int) {
                    if (!m_loading) {
                      (m_settings->*setter)(combo->currentData().toString());
                    }
                  });
        };

  bind(m_detectionMode,
       &QComboBox::currentIndexChanged,
       &Settings::setDetectionMode);
  bind(m_detectionMargin,
       &QSpinBox::valueChanged,
       &Settings::setDetectionMargin);
  bind(m_accessibleDetection,
       &QCheckBox::toggled,
       &Settings::setAccessibleDetection);
  bind(m_allScreensBox, &QCheckBox::toggled, &Settings::setCaptureAllScreens);
  bind(m_includeCursorBox,
       &QCheckBox::toggled,
       &Settings::setCaptureIncludeCursor);
  bind(m_guidesBox, &QCheckBox::toggled, &Settings::setShowAlignmentGuides);
  bind(m_thirdsBox, &QCheckBox::toggled, &Settings::setShowRuleOfThirds);
  bind(m_delaySpin, &QSpinBox::valueChanged, &Settings::setCaptureDelaySeconds);
  bind(m_colorFormatEdit,
       &QLineEdit::textChanged,
       &Settings::setColorFormatTemplate);

  bind(m_copyBox, &QCheckBox::toggled, &Settings::setCopyAfterCapture);
  bind(m_openEditorBox,
       &QCheckBox::toggled,
       &Settings::setOpenEditorAfterCapture);
  bind(m_autoSaveBox, &QCheckBox::toggled, &Settings::setAutoSaveAfterCapture);

  bind(m_pinZoomStep, &QSpinBox::valueChanged, &Settings::setPinZoomStep);
  bind(m_pinZoomAnchor,
       &QComboBox::currentIndexChanged,
       &Settings::setPinZoomAnchor);
  bind(m_pinDefaultOpacity,
       &QSpinBox::valueChanged,
       &Settings::setPinDefaultOpacity);
  bind(m_pinBorder, &QCheckBox::toggled, &Settings::setPinBorder);
  bind(m_pinAutoOcr, &QCheckBox::toggled, &Settings::setPinAutoOcr);
  bind(m_pinHistoryMaxSpin,
       &QSpinBox::valueChanged,
       &Settings::setPinHistoryMaxCount);
  bindData(m_pinHistorySortCombo, &Settings::setPinHistorySortOrder);
  bindData(m_pinPlacementCombo, &Settings::setPinPlacementPolicy);
  bindData(m_pinDuplicateCombo, &Settings::setPinDuplicatePolicy);
  bindData(m_pinLeftDblCombo, &Settings::setPinLeftDblClickAction);
  bindData(m_pinMiddleClickCombo, &Settings::setPinMiddleClickAction);
  bindData(m_pinWheelCombo, &Settings::setPinWheelAction);
  bindData(m_pinCtrlWheelCombo, &Settings::setPinCtrlWheelAction);
  bind(m_pinRestoreSession,
       &QCheckBox::toggled,
       &Settings::setPinRestoreSession);

  bind(m_keepShadowBox, &QCheckBox::toggled, &Settings::setKeepShadowMargin);
  bind(m_templateEdit, &QLineEdit::textChanged, &Settings::setFilenameTemplate);
  connect(m_dirEdit, &QLineEdit::textChanged, this, [this](const QString& dir) {
    if (m_loading) { return; }
    m_settings->setSaveDir(dir.trimmed());
    logUpdate();
  });
  connect(m_browseDirButton,
          &QToolButton::clicked,
          this,
          &SettingsDialog::chooseSaveDir);
  const auto updateStyle = [this]() {
    if (m_loading) { return; }
    CaptureStyle style = m_settings->defaultCaptureStyle();
    style.cornerRadius = m_styleRadiusSpin->value();
    style.borderWidth  = m_styleBorderSpin->value();
    style.shadowRadius = m_styleShadowSpin->value();
    m_settings->setDefaultCaptureStyle(style);
    logUpdate();
  };
  connect(m_styleRadiusSpin, &QSpinBox::valueChanged, this, updateStyle);
  connect(m_styleBorderSpin, &QSpinBox::valueChanged, this, updateStyle);
  connect(m_styleShadowSpin, &QSpinBox::valueChanged, this, updateStyle);

  bind(m_trayBox, &QCheckBox::toggled, &Settings::setTrayPersistent);
  bind(m_autostartBox, &QCheckBox::toggled, &Settings::setAutostartEnabled);
  connect(m_languageCombo, &QComboBox::currentIndexChanged, this, [this](int) {
    if (m_loading) { return; }
    i18n::clearCliLanguageOverride();
    m_settings->setUiLanguage(m_languageCombo->currentData().toString());
  });
  bindData(m_themeModeCombo, &Settings::setThemeMode);
  bindData(m_trayLeftCombo, &Settings::setTrayLeftClickAction);
  bindData(m_trayMiddleCombo, &Settings::setTrayMiddleClickAction);
  bind(m_floatingBallBox,
       &QCheckBox::toggled,
       &Settings::setFloatingBallEnabled);
  bind(m_captureHistoryEnabledBox,
       &QCheckBox::toggled,
       &Settings::setCaptureHistoryEnabled);
  bind(m_captureHistoryCountSpin,
       &QSpinBox::valueChanged,
       &Settings::setCaptureHistoryMaxCount);
  bind(m_captureHistoryMiBSpin,
       &QSpinBox::valueChanged,
       &Settings::setCaptureHistoryMaxMiB);
  bind(m_selectionHistoryEnabledBox,
       &QCheckBox::toggled,
       &Settings::setSelectionHistoryEnabled);
  bind(m_selectionHistoryCountSpin,
       &QSpinBox::valueChanged,
       &Settings::setSelectionHistoryMaxCount);
  bind(m_toastSpin, &QSpinBox::valueChanged, &Settings::setToastAutoHideMs);

  connect(m_ignoredAppsEdit, &QLineEdit::editingFinished, this, [this]() {
    if (!m_loading) {
      m_settings->setIgnoredApps(
          m_ignoredAppsEdit->text().split(u',', Qt::SkipEmptyParts));
    }
  });
  connect(m_hotkeyEdit, &QKeySequenceEdit::editingFinished, this, [this]() {
    if (m_loading) { return; }
    m_settings->setHotkey(
        m_hotkeyEdit->keySequence().toString(QKeySequence::NativeText));
    emit hotkeyChanged(m_settings->hotkey());
    updateHotkeyStatus();
  });
  connect(m_clearHotkeyButton, &QPushButton::clicked, this, [this]() {
    m_hotkeyEdit->clear();
    m_settings->setHotkey(QString());
    emit hotkeyChanged(QString());
    updateHotkeyStatus();
  });
  connect(m_kdeKeysButton, &QPushButton::clicked, this, [this]() {
    QString error;
    if (!openKdeShortcutSettings(&error)) { m_hotkeyStatus->setText(error); }
  });

  bindData(m_recordFormatBox, &Settings::setRecordFormat);
  bind(m_fpsSpin, &QSpinBox::valueChanged, &Settings::setGifFps);
  bind(m_recordCountdownSpin,
       &QSpinBox::valueChanged,
       &Settings::setRecordCountdownSeconds);
  bind(m_quickRecordMp4Box,
       &QCheckBox::toggled,
       &Settings::setQuickRecordAutoMp4);
  bind(m_recordSysAudioBox,
       &QCheckBox::toggled,
       &Settings::setRecordSystemAudio);
  bindData(m_recordSysSourceCombo, &Settings::setRecordSystemSource);
  bind(m_recordSysVolSpin,
       &QSpinBox::valueChanged,
       &Settings::setRecordSystemVolume);
  bind(m_recordMicAudioBox,
       &QCheckBox::toggled,
       &Settings::setRecordMicrophone);
  bindData(m_recordMicSourceCombo, &Settings::setRecordMicSource);
  bind(m_recordMicVolSpin,
       &QSpinBox::valueChanged,
       &Settings::setRecordMicVolume);
  bind(m_recordInputHudBox, &QCheckBox::toggled, &Settings::setRecordInputHud);
  bind(m_recordWebcamBox,
       &QCheckBox::toggled,
       &Settings::setRecordWebcamEnabled);
  bind(m_recordWebcamCornerCombo,
       &QComboBox::currentIndexChanged,
       &Settings::setRecordWebcamCorner);

  bindData(m_ocrEngineCombo, &Settings::setOcrEngine);
  bindData(m_bgRemovalEngineCombo, &Settings::setBgRemovalEngine);
  bindData(m_inpaintEngineCombo, &Settings::setInpaintEngine);
  bindData(m_formulaEngineCombo, &Settings::setFormulaEngine);
  connect(m_formulaModelDirEdit, &QLineEdit::editingFinished, this, [this]() {
    if (m_loading) { return; }
    m_settings->setFormulaModelDir(m_formulaModelDirEdit->text());
    refreshFormulaStatus();
  });
  bind(m_formulaCliEdit,
       &QLineEdit::textChanged,
       &Settings::setFormulaCliCommand);
  bind(m_formulaVlmEndpointEdit,
       &QLineEdit::textChanged,
       &Settings::setFormulaVlmEndpoint);
  bind(m_formulaVlmModelEdit,
       &QLineEdit::textChanged,
       &Settings::setFormulaVlmModel);
  bind(m_formulaVlmKeyEdit,
       &QLineEdit::textChanged,
       &Settings::setFormulaVlmApiKey);
}

void SettingsDialog::loadFromSettings() {
  m_loading = true;
  const auto selectData
      = [](QComboBox* box, const QString& val, bool appendMissing = false) {
          int idx = box->findData(val);
          if (idx < 0 && appendMissing && !val.isEmpty()) {
            box->addItem(val, val);
            idx = box->count() - 1;
          }
          box->setCurrentIndex(qMax(0, idx));
        };

  m_detectionMode->setCurrentIndex(m_settings->detectionMode());
  m_detectionMargin->setValue(m_settings->detectionMargin());
  m_accessibleDetection->setChecked(m_settings->accessibleDetection());
  m_allScreensBox->setChecked(m_settings->captureAllScreens());
  m_includeCursorBox->setChecked(m_settings->captureIncludeCursor());
  m_guidesBox->setChecked(m_settings->showAlignmentGuides());
  m_thirdsBox->setChecked(m_settings->showRuleOfThirds());
  m_delaySpin->setValue(m_settings->captureDelaySeconds());
  m_colorFormatEdit->setText(m_settings->colorFormatTemplate());

  m_copyBox->setChecked(m_settings->copyAfterCapture());
  m_openEditorBox->setChecked(m_settings->openEditorAfterCapture());
  m_autoSaveBox->setChecked(m_settings->autoSaveAfterCapture());

  m_pinZoomStep->setValue(m_settings->pinZoomStep());
  m_pinZoomAnchor->setCurrentIndex(m_settings->pinZoomAnchor());
  m_pinDefaultOpacity->setValue(m_settings->pinDefaultOpacity());
  m_pinBorder->setChecked(m_settings->pinBorder());
  m_pinAutoOcr->setChecked(m_settings->pinAutoOcr());
  m_pinHistoryMaxSpin->setValue(m_settings->pinHistoryMaxCount());
  selectData(m_pinHistorySortCombo, m_settings->pinHistorySortOrder());
  selectData(m_pinPlacementCombo, m_settings->pinPlacementPolicy());
  selectData(m_pinDuplicateCombo, m_settings->pinDuplicatePolicy());
  selectData(m_pinLeftDblCombo, m_settings->pinLeftDblClickAction());
  selectData(m_pinMiddleClickCombo, m_settings->pinMiddleClickAction());
  selectData(m_pinWheelCombo, m_settings->pinWheelAction());
  selectData(m_pinCtrlWheelCombo, m_settings->pinCtrlWheelAction());
  m_pinRestoreSession->setChecked(m_settings->pinRestoreSession());

  m_dirEdit->setText(m_settings->saveDir());
  m_templateEdit->setText(m_settings->filenameTemplate());
  m_keepShadowBox->setChecked(m_settings->keepShadowMargin());
  const CaptureStyle style = m_settings->defaultCaptureStyle();
  m_styleRadiusSpin->setValue(style.cornerRadius);
  m_styleBorderSpin->setValue(style.borderWidth);
  m_styleShadowSpin->setValue(style.shadowRadius);

  m_trayBox->setChecked(m_settings->trayPersistent());
  m_autostartBox->setChecked(m_settings->autostartEnabled());
  selectData(m_languageCombo, m_settings->uiLanguage());
  selectData(m_themeModeCombo, m_settings->themeMode());
  selectData(m_trayLeftCombo, m_settings->trayLeftClickAction());
  selectData(m_trayMiddleCombo, m_settings->trayMiddleClickAction());
  m_floatingBallBox->setChecked(m_settings->floatingBallEnabled());
  m_captureHistoryEnabledBox->setChecked(m_settings->captureHistoryEnabled());
  m_captureHistoryCountSpin->setValue(m_settings->captureHistoryMaxCount());
  m_captureHistoryMiBSpin->setValue(m_settings->captureHistoryMaxMiB());
  m_selectionHistoryEnabledBox->setChecked(
      m_settings->selectionHistoryEnabled());
  m_selectionHistoryCountSpin->setValue(m_settings->selectionHistoryMaxCount());
  m_toastSpin->setValue(m_settings->toastAutoHideMs());

  m_ignoredAppsEdit->setText(
      m_settings->ignoredApps().join(QStringLiteral(", ")));
  m_hotkeyEdit->setKeySequence(QKeySequence(m_settings->hotkey()));

  selectData(m_recordFormatBox, m_settings->recordFormat());
  m_fpsSpin->setValue(m_settings->gifFps());
  m_recordCountdownSpin->setValue(m_settings->recordCountdownSeconds());
  m_quickRecordMp4Box->setChecked(m_settings->quickRecordAutoMp4());
  m_recordSysAudioBox->setChecked(m_settings->recordSystemAudio());
  selectData(m_recordSysSourceCombo, m_settings->recordSystemSource(), true);
  m_recordSysVolSpin->setValue(m_settings->recordSystemVolume());
  m_recordMicAudioBox->setChecked(m_settings->recordMicrophone());
  selectData(m_recordMicSourceCombo, m_settings->recordMicSource(), true);
  m_recordMicVolSpin->setValue(m_settings->recordMicVolume());
  m_recordInputHudBox->setChecked(m_settings->recordInputHud());
  m_recordWebcamBox->setChecked(m_settings->recordWebcamEnabled());
  m_recordWebcamCornerCombo->setCurrentIndex(m_settings->recordWebcamCorner());

  selectData(m_ocrEngineCombo, m_settings->ocrEngine());
  selectData(m_bgRemovalEngineCombo, m_settings->bgRemovalEngine());
  selectData(m_inpaintEngineCombo, m_settings->inpaintEngine());
  selectData(m_formulaEngineCombo, m_settings->formulaEngine());
  m_formulaModelDirEdit->setText(m_settings->formulaModelDir());
  m_formulaCliEdit->setText(m_settings->formulaCliCommand());
  m_formulaVlmEndpointEdit->setText(m_settings->formulaVlmEndpoint());
  m_formulaVlmModelEdit->setText(m_settings->formulaVlmModel());
  m_formulaVlmKeyEdit->setText(m_settings->formulaVlmApiKey());

  m_configPathLabel->setToolTip(
      i18n::tr("Config file %1").arg(m_settings->configFilePath()));
  m_loading = false;
  updateHotkeyStatus();
  refreshFormulaStatus();
}

void SettingsDialog::logUpdate() const {
  SS_INFO() << "[settings] Updated (applied immediately)";
  QTextStream(stdout) << "SETTINGS_UPDATED copy="
                      << (m_copyBox->isChecked() ? 1 : 0) << " openEditor="
                      << (m_openEditorBox->isChecked() ? 1 : 0)
                      << " autoSave=" << (m_autoSaveBox->isChecked() ? 1 : 0)
                      << " toastAutoHideMs=" << m_toastSpin->value()
                      << " fps=" << m_fpsSpin->value() << "\n";
}

void SettingsDialog::chooseSaveDir() {
  const QString dir = QFileDialog::getExistingDirectory(
      this,
      i18n::tr("Select Default Save Directory"),
      m_dirEdit->text(),
      QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);
  if (!dir.isEmpty()) { m_dirEdit->setText(dir); }
}

void SettingsDialog::resetToDefaults() {
  m_settings->clearAll();
  m_hotkeyEdit->clear();
  loadFromSettings();
  emit hotkeyChanged(QString());
  QTextStream(stdout) << "SETTINGS_RESET\n";
}

void SettingsDialog::setPortalStatus(const QString& text) {
  m_portalStatusText = text;
  updateHotkeyStatus();
}

void SettingsDialog::updateHotkeyStatus() {
  if (!m_hotkeyStatus) { return; }
  const QString configured = m_settings->hotkey();
  const QString actual
      = m_backend ? m_backend->hotkeyStatus() : i18n::tr("(Unknown)");
  QString text
      = i18n::tr(
            "Current: %1 (configured) · Registration: %2\nYou can also rebind "
            "PinPix's capture action in KDE System Settings.")
            .arg(configured.isEmpty() ? i18n::tr("Unbound") : configured,
                 actual);
  if (!m_portalStatusText.isEmpty()) {
    text += QStringLiteral("\n") + m_portalStatusText;
  }
  m_hotkeyStatus->setText(text);
}

}  // namespace pinpix
