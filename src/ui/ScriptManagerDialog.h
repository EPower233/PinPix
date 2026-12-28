// Dialog for managing and test-running custom JavaScript actions.
#pragma once

#include "script/ScriptEngine.h"

#include <QDialog>

class QCheckBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;

namespace pinpix {

/// Dialog for managing and test-running custom scripts.
class ScriptManagerDialog : public QDialog {
  Q_OBJECT

public:
  explicit ScriptManagerDialog(ScriptEngine* engine, QWidget* parent = nullptr);

signals:
  void scriptsChanged();

private:
  void reloadList();
  void loadSelected();

  ScriptEngine*             m_engine = nullptr;
  QVector<ScriptActionItem> m_items;
  QListWidget*              m_list         = nullptr;
  QLineEdit*                m_titleEdit    = nullptr;
  QLineEdit*                m_shortcutEdit = nullptr;
  QCheckBox*                m_trayBox      = nullptr;
  QPlainTextEdit*           m_codeEdit     = nullptr;
  QLabel*                   m_statusLabel  = nullptr;
};

}  // namespace pinpix
