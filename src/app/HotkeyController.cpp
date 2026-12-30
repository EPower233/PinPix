#include "app/HotkeyController.h"

#include "app/Tray.h"
#include "backend/CaptureBackend.h"
#include "config/Settings.h"

#include "i18n/I18n.h"
#include "util/Log.h"

#include <QEventLoop>
#include <QKeySequence>
#include <QTextStream>
#include <QTimer>

namespace pinpix {

HotkeyController::HotkeyController(Settings*       settings,
                                   CaptureBackend* backend,
                                   QObject*        parent)
    : QObject(parent), m_settings(settings), m_backend(backend) {}

HotkeyController::~HotkeyController() = default;

void HotkeyController::setTray(Tray* tray) {
  m_tray = tray;
}

void HotkeyController::startResident() {
  if (m_backend) {
    m_backend->setHotkeyCallback([this]() {
      if (m_shortcutsDisabled) { return; }
      emit triggered();
      emit actionTriggered(QStringLiteral("capture"));
    });
    m_backend->setActionHotkeyCallback([this](const QString& actionId) {
      if (m_shortcutsDisabled) { return; }
      if (actionId.isEmpty() || actionId == QLatin1String("capture")) {
        emit triggered();
        emit actionTriggered(QStringLiteral("capture"));
      } else {
        emit actionTriggered(actionId);
      }
    });
  }
  m_portalStateKnown = true;
}

void HotkeyController::apply(const QString& sequence) {
  if (!m_backend) { return; }
  QMap<QString, QString> desiredText;
  if (m_settings) { desiredText = m_settings->globalActionHotkeys(); }
  desiredText.insert(QStringLiteral("capture"), sequence.trimmed());
  if (m_hotkeyApplied && sequence == m_appliedHotkey
      && desiredText == m_appliedActionHotkeys) {
    return;
  }

  QMap<QString, QKeySequence> seqMap;
  for (auto it = desiredText.constBegin(); it != desiredText.constEnd(); ++it) {
    if (!it.value().isEmpty()) {
      seqMap.insert(it.key(), QKeySequence(it.value()));
    }
  }
  QString    error;
  const bool ok = m_backend->setActionHotkeys(seqMap, &error);
  if (!ok) {
    if(m_tray) m_tray->notify(error);
    SS_WARN() << "[app] Failed to set hotkey:" << error;
    return;
  }
  if (!error.isEmpty()) {
    if(m_tray) m_tray->notify(error);
    SS_WARN() << "[app] Partial hotkey registration warning:" << error;
  }
  m_appliedHotkey        = sequence;
  m_appliedActionHotkeys = desiredText;
  m_hotkeyApplied        = true;
  if (m_tray) { m_tray->setHotkeyLabel(sequence); }
  SS_INFO() << "[app] Hotkey updated:"
            << (sequence.isEmpty() ? QStringLiteral("(unbound)") : sequence)
            << "effective:" << m_backend->hotkeyStatus();
}

void HotkeyController::requestPortal() {}
void HotkeyController::configurePortal() {}
int HotkeyController::runPortalStatusCli() {return 2;}
int HotkeyController::runPortalRequestCli() {return 2;}
int HotkeyController::runSetHotkeyCli(const QString& rawSequence) {
  const QString sequence
      = rawSequence == QLatin1String("none") ? QString() : rawSequence;
  m_portalHotkeyActive = false;
  m_portalStateKnown   = true;
  if (m_settings) { m_settings->setHotkey(sequence); }
  apply(sequence);
  QTextStream out(stdout);
  out << "HOTKEY_SET "
      << (sequence.isEmpty() ? QStringLiteral("(none)") : sequence)
      << " actual="
      << (m_backend ? m_backend->hotkeyStatus() : QStringLiteral("-")) << "\n";
  out.flush();
  return 0;
}

int HotkeyController::runStatusCli() const {
  QTextStream(stdout) << "HOTKEY_WINDOWS " << m_settings->hotkey() << Qt::endl;
  return 0;
}
}  // namespace pinpix
