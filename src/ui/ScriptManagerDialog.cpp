#include "ui/ScriptManagerDialog.h"

#include "i18n/I18n.h"

#include <QCheckBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QUuid>
#include <QVBoxLayout>

namespace pinpix {

// ── ScriptManagerDialog ─────────────────────────────────────────
ScriptManagerDialog::ScriptManagerDialog(ScriptEngine* engine, QWidget* parent)
    : QDialog(parent), m_engine(engine) {
  setWindowTitle(i18n::tr("Quick Actions & JavaScript Scripts"));
  resize(720, 460);

  auto* root    = new QHBoxLayout(this);
  auto* leftCol = new QVBoxLayout();
  m_list        = new QListWidget(this);
  leftCol->addWidget(m_list, 1);

  auto* leftBtns = new QHBoxLayout();
  auto* addBtn   = new QPushButton(i18n::tr("New Script"), this);
  auto* delBtn   = new QPushButton(i18n::tr("Delete"), this);
  auto* resetBtn = new QPushButton(i18n::tr("Reset to Defaults"), this);
  leftBtns->addWidget(addBtn);
  leftBtns->addWidget(delBtn);
  leftBtns->addWidget(resetBtn);
  leftCol->addLayout(leftBtns);
  root->addLayout(leftCol, 2);

  auto* rightCol = new QVBoxLayout();
  auto* form     = new QFormLayout();
  m_titleEdit    = new QLineEdit(this);
  m_shortcutEdit = new QLineEdit(this);
  m_shortcutEdit->setPlaceholderText(i18n::tr("e.g. Ctrl+Shift+9"));
  m_trayBox
      = new QCheckBox(i18n::tr("Show in tray \"Quick Actions\" submenu"), this);
  form->addRow(i18n::tr("Action Name"), m_titleEdit);
  form->addRow(i18n::tr("Shortcuts"), m_shortcutEdit);
  form->addRow(QString(), m_trayBox);
  rightCol->addLayout(form);

  m_codeEdit = new QPlainTextEdit(this);
  m_codeEdit->setPlaceholderText(
      i18n::tr("Example: pixpin.screenShot(ShotAction.Copy)"));
  rightCol->addWidget(m_codeEdit, 1);

  m_statusLabel
      = new QLabel(i18n::tr("Available objects: pixpin, ShotAction, PixConst"),
                   this);
  m_statusLabel->setWordWrap(true);
  rightCol->addWidget(m_statusLabel);

  auto* rightBtns = new QHBoxLayout();
  auto* saveBtn   = new QPushButton(i18n::tr("Save Action"), this);
  auto* runBtn    = new QPushButton(i18n::tr("Test Run"), this);
  auto* closeBtn  = new QPushButton(i18n::tr("Close"), this);
  rightBtns->addWidget(saveBtn);
  rightBtns->addWidget(runBtn);
  rightBtns->addStretch(1);
  rightBtns->addWidget(closeBtn);
  rightCol->addLayout(rightBtns);
  root->addLayout(rightCol, 3);

  connect(m_list, &QListWidget::currentRowChanged, this, [this](int) {
    loadSelected();
  });
  connect(addBtn, &QPushButton::clicked, this, [this]() {
    ScriptActionItem item;
    item.id         = QStringLiteral("custom_")
                      + QUuid::createUuid().toString(QUuid::Id128).left(8);
    item.title      = i18n::tr("Custom Actions");
    item.script     = QStringLiteral("pixpin.screenShot(ShotAction.Copy)");
    item.showOnTray = true;
    item.builtin    = false;
    ScriptActionStore::upsert(item);
    reloadList();
    m_list->setCurrentRow(m_list->count() - 1);
    emit scriptsChanged();
  });
  connect(delBtn, &QPushButton::clicked, this, [this]() {
    const int row = m_list->currentRow();
    if (row < 0 || row >= m_items.size() || m_items.at(row).builtin) { return; }
    ScriptActionStore::removeById(m_items.at(row).id);
    reloadList();
    emit scriptsChanged();
  });
  connect(resetBtn, &QPushButton::clicked, this, [this]() {
    ScriptActionStore::resetAll();
    reloadList();
    emit scriptsChanged();
  });
  connect(saveBtn, &QPushButton::clicked, this, [this]() {
    const int row = m_list->currentRow();
    if (row < 0 || row >= m_items.size()) { return; }
    ScriptActionItem item = m_items.at(row);
    item.title            = m_titleEdit->text().trimmed().isEmpty()
                                ? item.title
                                : m_titleEdit->text().trimmed();
    item.shortcut         = m_shortcutEdit->text().trimmed();
    item.showOnTray       = m_trayBox->isChecked();
    item.script           = m_codeEdit->toPlainText().trimmed();
    ScriptActionStore::upsert(item);
    reloadList();
    m_list->setCurrentRow(qMin(row, m_list->count() - 1));
    m_statusLabel->setText(i18n::tr("Saved: %1").arg(item.title));
    emit scriptsChanged();
  });
  connect(runBtn, &QPushButton::clicked, this, [this]() {
    if (!m_engine) { return; }
    const auto res = m_engine->evaluate(m_codeEdit->toPlainText());
    if (res.ok) {
      m_statusLabel->setText(
          res.value.isEmpty()
              ? i18n::tr("Executed successfully")
              : i18n::tr("Executed successfully: %1").arg(res.value));
    } else {
      m_statusLabel->setText(
          i18n::tr("Line %1 error: %2").arg(res.errorLine).arg(res.error));
    }
  });
  connect(closeBtn, &QPushButton::clicked, this, &QDialog::accept);

  reloadList();
}

void ScriptManagerDialog::reloadList() {
  m_items = ScriptActionStore::loadAll();
  m_list->clear();
  for (const auto& item : m_items) {
    const QString prefix
        = item.builtin ? i18n::tr("[Preset] ") : i18n::tr("[Custom] ");
    m_list->addItem(prefix + item.title);
  }
  if (!m_items.isEmpty()) { m_list->setCurrentRow(0); }
}

void ScriptManagerDialog::loadSelected() {
  const int row = m_list->currentRow();
  if (row < 0 || row >= m_items.size()) { return; }
  const auto& item = m_items.at(row);
  m_titleEdit->setText(item.title);
  m_shortcutEdit->setText(item.shortcut);
  m_trayBox->setChecked(item.showOnTray);
  m_codeEdit->setPlainText(item.script);
}

}  // namespace pinpix
