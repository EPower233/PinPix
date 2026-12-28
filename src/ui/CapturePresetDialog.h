// Dialog for creating, editing, and launching custom capture presets.
#pragma once

#include "config/CapturePreset.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QLineEdit;
class QListWidget;
class QSpinBox;

namespace pinpix {

class CapturePresetDialog final : public QDialog {
  Q_OBJECT

public:
  explicit CapturePresetDialog(QWidget* parent = nullptr);

  CapturePreset currentPreset() const;
  void          setPreset(const CapturePreset& preset);

signals:
  void captureRequested(const CapturePreset& preset);

private:
  void reloadList(const QString& selectName = {});
  void loadSelectedPreset();
  void saveCurrentPreset();
  void deleteSelectedPreset();

  QListWidget* m_list          = nullptr;
  QLineEdit*   m_nameEdit      = nullptr;
  QCheckBox*   m_usePosCheck   = nullptr;
  QSpinBox*    m_xSpin         = nullptr;
  QSpinBox*    m_ySpin         = nullptr;
  QSpinBox*    m_wSpin         = nullptr;
  QSpinBox*    m_hSpin         = nullptr;
  QSpinBox*    m_delaySpin     = nullptr;
  QCheckBox*   m_lockDragCheck = nullptr;
  QComboBox*   m_actionCombo   = nullptr;
};

}  // namespace pinpix
