#include "ui/CapturePresetDialog.h"

#include "i18n/I18n.h"
#include "ui/Theme.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

namespace pinpix {

CapturePresetDialog::CapturePresetDialog(QWidget* parent) : QDialog(parent) {
  setWindowTitle(i18n::tr("Custom Capture & Presets"));
  setWindowIcon(ui::appIcon());
  resize(620, 400);

  auto* root = new QVBoxLayout(this);
  auto* body = new QHBoxLayout();

  // Left: saved preset list
  auto* left = new QVBoxLayout();
  left->addWidget(new QLabel(i18n::tr("Name Preset"), this));
  m_list = new QListWidget(this);
  m_list->setObjectName(QStringLiteral("presetList"));
  left->addWidget(m_list, 1);

  auto* listBtns = new QHBoxLayout();
  auto* saveBtn  = new QPushButton(i18n::tr("Save Preset"), this);
  saveBtn->setObjectName(QStringLiteral("savePresetButton"));
  auto* delBtn = new QPushButton(i18n::tr("Delete"), this);
  delBtn->setObjectName(QStringLiteral("deletePresetButton"));
  listBtns->addWidget(saveBtn);
  listBtns->addWidget(delBtn);
  left->addLayout(listBtns);
  body->addLayout(left, 1);

  // Right: parameter editor
  auto* form = new QFormLayout();
  m_nameEdit = new QLineEdit(this);
  m_nameEdit->setObjectName(QStringLiteral("presetName"));
  m_nameEdit->setPlaceholderText(i18n::tr("Enter preset name…"));
  form->addRow(i18n::tr("Preset Name"), m_nameEdit);

  m_wSpin = new QSpinBox(this);
  m_wSpin->setObjectName(QStringLiteral("presetWidth"));
  m_wSpin->setRange(16, 16384);
  m_wSpin->setValue(800);
  m_wSpin->setSuffix(QStringLiteral(" px"));

  m_hSpin = new QSpinBox(this);
  m_hSpin->setObjectName(QStringLiteral("presetHeight"));
  m_hSpin->setRange(16, 16384);
  m_hSpin->setValue(600);
  m_hSpin->setSuffix(QStringLiteral(" px"));

  auto* sizeRow = new QHBoxLayout();
  sizeRow->addWidget(m_wSpin);
  sizeRow->addWidget(new QLabel(QStringLiteral("×"), this));
  sizeRow->addWidget(m_hSpin);
  form->addRow(i18n::tr("W × H"), sizeRow);

  m_usePosCheck = new QCheckBox(
      i18n::tr("Fixed coordinates (otherwise position manually)"),
      this);
  m_usePosCheck->setObjectName(QStringLiteral("presetUsePosition"));
  form->addRow(QString(), m_usePosCheck);

  m_xSpin = new QSpinBox(this);
  m_xSpin->setObjectName(QStringLiteral("presetX"));
  m_xSpin->setRange(-16384, 16384);
  m_xSpin->setEnabled(false);

  m_ySpin = new QSpinBox(this);
  m_ySpin->setObjectName(QStringLiteral("presetY"));
  m_ySpin->setRange(-16384, 16384);
  m_ySpin->setEnabled(false);

  auto* posRow = new QHBoxLayout();
  posRow->addWidget(new QLabel(QStringLiteral("X"), this));
  posRow->addWidget(m_xSpin);
  posRow->addWidget(new QLabel(QStringLiteral("Y"), this));
  posRow->addWidget(m_ySpin);
  form->addRow(i18n::tr("Coordinates"), posRow);

  m_lockDragCheck
      = new QCheckBox(i18n::tr("Lock size and drag on screen to position"),
                      this);
  m_lockDragCheck->setObjectName(QStringLiteral("presetLockDrag"));
  m_lockDragCheck->setChecked(true);
  form->addRow(QString(), m_lockDragCheck);

  m_delaySpin = new QSpinBox(this);
  m_delaySpin->setObjectName(QStringLiteral("presetDelay"));
  m_delaySpin->setRange(0, 60);
  m_delaySpin->setSuffix(i18n::tr(" s"));
  form->addRow(i18n::tr("Delay Timer"), m_delaySpin);

  m_actionCombo = new QComboBox(this);
  m_actionCombo->setObjectName(QStringLiteral("presetAction"));
  m_actionCombo->addItem(i18n::tr("Enter Annotation / Edit"),
                         QStringLiteral("edit"));
  m_actionCombo->addItem(i18n::tr("Copy directly to clipboard"),
                         QStringLiteral("copy"));
  m_actionCombo->addItem(i18n::tr("Pin directly to desktop"),
                         QStringLiteral("pin"));
  m_actionCombo->addItem(i18n::tr("Save As…"), QStringLiteral("save"));
  m_actionCombo->addItem(i18n::tr("Quick Save to Default Folder"),
                         QStringLiteral("quickSave"));
  form->addRow(i18n::tr("Post-Capture Action"), m_actionCombo);

  body->addLayout(form, 2);
  root->addLayout(body, 1);

  auto* buttons  = new QDialogButtonBox(this);
  auto* startBtn = buttons->addButton(i18n::tr("Start Custom Capture"),
                                      QDialogButtonBox::AcceptRole);
  startBtn->setObjectName(QStringLiteral("startCustomCapture"));
  startBtn->setDefault(true);
  buttons->addButton(i18n::tr("Close"), QDialogButtonBox::RejectRole);
  root->addWidget(buttons);

  connect(m_usePosCheck, &QCheckBox::toggled, this, [this](bool on) {
    m_xSpin->setEnabled(on);
    m_ySpin->setEnabled(on);
    if (on) { m_lockDragCheck->setChecked(false); }
  });
  connect(m_lockDragCheck, &QCheckBox::toggled, this, [this](bool on) {
    if (on) { m_usePosCheck->setChecked(false); }
  });
  connect(m_list, &QListWidget::currentRowChanged, this, [this](int) {
    loadSelectedPreset();
  });
  connect(saveBtn,
          &QPushButton::clicked,
          this,
          &CapturePresetDialog::saveCurrentPreset);
  connect(delBtn,
          &QPushButton::clicked,
          this,
          &CapturePresetDialog::deleteSelectedPreset);
  connect(buttons, &QDialogButtonBox::accepted, this, [this]() {
    emit captureRequested(currentPreset());
    accept();
  });
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

  reloadList();
}

CapturePreset CapturePresetDialog::currentPreset() const {
  CapturePreset p;
  p.name = m_nameEdit->text().trimmed();
  if (p.name.isEmpty()) {
    p.name
        = QStringLiteral("%1×%2").arg(m_wSpin->value()).arg(m_hSpin->value());
  }
  p.usePosition  = m_usePosCheck->isChecked();
  p.position     = QPoint(m_xSpin->value(), m_ySpin->value());
  p.size         = QSize(m_wSpin->value(), m_hSpin->value());
  p.delaySeconds = m_delaySpin->value();
  p.lockSizeDrag = m_lockDragCheck->isChecked();
  p.action       = m_actionCombo->currentData().toString();
  return p;
}

void CapturePresetDialog::setPreset(const CapturePreset& preset) {
  m_nameEdit->setText(preset.name);
  m_usePosCheck->setChecked(preset.usePosition);
  m_xSpin->setValue(preset.position.x());
  m_ySpin->setValue(preset.position.y());
  m_wSpin->setValue(qBound(16, preset.size.width(), 16384));
  m_hSpin->setValue(qBound(16, preset.size.height(), 16384));
  m_delaySpin->setValue(qBound(0, preset.delaySeconds, 60));
  m_lockDragCheck->setChecked(preset.lockSizeDrag && !preset.usePosition);
  const int idx = m_actionCombo->findData(preset.action);
  m_actionCombo->setCurrentIndex(idx >= 0 ? idx : 0);
}

void CapturePresetDialog::reloadList(const QString& selectName) {
  m_list->clear();
  const auto presets   = CapturePresetStore::load();
  int        selectRow = 0;
  for (int i = 0; i < presets.size(); ++i) {
    m_list->addItem(presets.at(i).name);
    if (!selectName.isEmpty() && presets.at(i).name == selectName) {
      selectRow = i;
    }
  }
  if (m_list->count() > 0) { m_list->setCurrentRow(selectRow); }
}

void CapturePresetDialog::loadSelectedPreset() {
  const int  row     = m_list->currentRow();
  const auto presets = CapturePresetStore::load();
  if (row >= 0 && row < presets.size()) { setPreset(presets.at(row)); }
}

void CapturePresetDialog::saveCurrentPreset() {
  const CapturePreset preset = currentPreset();
  CapturePresetStore::upsert(preset);
  reloadList(preset.name);
}

void CapturePresetDialog::deleteSelectedPreset() {
  auto* item = m_list->currentItem();
  if (!item) { return; }
  CapturePresetStore::remove(item->text());
  reloadList();
}

}  // namespace pinpix
