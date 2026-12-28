#include "app/HotkeyController.h"

#include "app/Tray.h"
#include "backend/CaptureBackend.h"
#include "config/Settings.h"
#include "hotkey/GlobalShortcutsPortal.h"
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
  // Order matters: decide whether to prompt on first run before setupPortal
  // sends the single ListShortcuts call.
  maybeAskOnFirstRun();
  setupPortal();
}

void HotkeyController::setupPortal() {
  // X11 sessions natively support multi-action global hotkeys via XGrabKey
  // without Wayland GlobalShortcuts portal prompts
  if (m_backend && m_backend->name() == QLatin1String("x11")) {
    m_portalStateKnown = true;
    return;
  }
  uint    version = 0;
  QString error;
  if (!GlobalShortcutsPortal::available(&version, &error)) {
    m_portalStateKnown = true;
    return;
  }
  ensurePortal()->listShortcuts();
}

void HotkeyController::maybeAskOnFirstRun() {
  if (m_backend && m_backend->name() == QLatin1String("x11")) { return; }
  if (qEnvironmentVariableIsSet("PINPIX_NO_FIRST_RUN_ASK")) { return; }
  if (!m_settings || m_settings->portalHotkeyAsked()) { return; }
  if (!m_settings->hotkey().isEmpty()) { return; }
  uint    version = 0;
  QString error;
  if (!GlobalShortcutsPortal::available(&version, &error)) {
    QTextStream(stdout) << "HOTKEY_FIRST_RUN skip (no GlobalShortcuts portal: "
                        << error << ")\n";
    QTextStream(stdout).flush();
    return;
  }
  m_firstRunAskPending = true;
}

QString HotkeyController::expectedPortalShortcutId() const {
  return m_portalOptions.id.isEmpty() ? GlobalShortcutsPortal::shortcutId()
                                      : m_portalOptions.id;
}

void HotkeyController::restoreNativeHotkey() {
  m_portalSessionBindPending = false;
  m_portalHotkeyActive       = false;
  m_portalStateKnown         = true;
  m_hotkeyApplied            = false;
  if (m_settings) { apply(m_settings->hotkey()); }
}

GlobalShortcutsPortal* HotkeyController::ensurePortal() {
  if (m_shortcutPortal) { return m_shortcutPortal.get(); }
  m_shortcutPortal = std::make_unique<GlobalShortcutsPortal>();

  auto findPortalTrigger
      = [this](const QVector<GlobalShortcutsPortal::Shortcut>& shortcuts,
               QString*                                        matchedId) {
          const QString wantedId = expectedPortalShortcutId();
          for (const auto& item : shortcuts) {
            if (item.id == wantedId && !item.trigger.isEmpty()) {
              if (matchedId) { *matchedId = item.id; }
              return item.trigger;
            }
          }
          if (matchedId) { matchedId->clear(); }
          return QString();
        };

  connect(m_shortcutPortal.get(),
          &GlobalShortcutsPortal::activated,
          this,
          [this](const QString& shortcutId) {
            if (m_shortcutsDisabled) { return; }
            QTextStream stream(stdout);
            stream << "HOTKEY_PORTAL_ACTIVATED id=" << shortcutId << "\n";
            stream.flush();
            if (shortcutId.isEmpty() || shortcutId == expectedPortalShortcutId()
                || shortcutId == GlobalShortcutsPortal::shortcutId()
                || shortcutId == QLatin1String("capture")) {
              emit triggered();
              emit actionTriggered(QStringLiteral("capture"));
            } else {
              emit actionTriggered(shortcutId);
            }
          });

  connect(
      m_shortcutPortal.get(),
      &GlobalShortcutsPortal::shortcutsChanged,
      this,
      [this, findPortalTrigger](const GlobalShortcutsPortal::Result& result) {
        QTextStream   stream(stdout);
        const QString trigger = findPortalTrigger(result.shortcuts, nullptr);
        stream << "HOTKEY_PORTAL_CHANGED " << result.describe() << "\n";
        stream.flush();
        if (!trigger.isEmpty()) {
          m_portalSessionBindPending = false;
          applyPortalShortcut(trigger);
          emit portalFlowFinished(true, trigger);
        } else if (m_portalHotkeyActive) {
          restoreNativeHotkey();
        }
      });

  connect(
      m_shortcutPortal.get(),
      &GlobalShortcutsPortal::bound,
      this,
      [this, findPortalTrigger](const GlobalShortcutsPortal::Result& result) {
        QTextStream stream(stdout);
        if (!result.ok) {
          stream << "HOTKEY_PORTAL_DENIED " << result.describe() << "\n";
          stream.flush();
          if (!m_portalStateKnown || m_portalSessionBindPending) {
            m_firstRunAskPending = false;
            restoreNativeHotkey();
          }
          emit portalFlowFinished(false, QString());
          return;
        }
        const QString trigger = findPortalTrigger(result.shortcuts, nullptr);
        stream << "HOTKEY_PORTAL_BOUND " << result.describe() << "\n";
        stream.flush();
        if (!trigger.isEmpty()) {
          m_portalSessionBindPending = false;
          applyPortalShortcut(trigger);
          emit portalFlowFinished(true, trigger);
          return;
        }
        stream << "HOTKEY_PORTAL_RELIST (no trigger in response; querying "
                  "current bindings again)\n";
        stream.flush();
        m_portalRelistPending = true;
        m_shortcutPortal->listShortcuts();
      });

  connect(
      m_shortcutPortal.get(),
      &GlobalShortcutsPortal::listed,
      this,
      [this, findPortalTrigger](const GlobalShortcutsPortal::Result& result) {
        if (!result.ok) {
          SS_INFO() << "[hotkey-portal] Failed to query bindings (treating as "
                       "unauthorized):"
                    << result.error;
          const bool wasRelisting = m_portalRelistPending;
          m_portalRelistPending   = false;
          if (!m_portalStateKnown || m_portalSessionBindPending) {
            m_firstRunAskPending = false;
            restoreNativeHotkey();
          }
          if (wasRelisting) {
            QTextStream out(stdout);
            out << "HOTKEY_PORTAL_ERROR " << result.error << "\n";
            out.flush();
            emit portalFlowFinished(false, QString());
          }
          return;
        }
        QString       triggerId;
        const QString trigger = findPortalTrigger(result.shortcuts, &triggerId);
        QTextStream   out(stdout);
        if (m_portalRelistPending) {
          m_portalRelistPending = false;
          if (trigger.isEmpty()) {
            out << "HOTKEY_PORTAL_NO_TRIGGER (authorized, but no trigger "
                   "assigned by system — click "
                   "\"Change Shortcut...\" in Settings, or rerun with "
                   "--hotkey-portal-configure)\n";
            out.flush();
            if (m_portalSessionBindPending) { restoreNativeHotkey(); }
            if (m_portalOptions.configureAfterBind) { configurePortal(); }
            emit portalFlowFinished(true, QString());
          } else {
            out << "HOTKEY_PORTAL_TRIGGER " << trigger << "\n";
            out.flush();
            m_portalSessionBindPending = false;
            applyPortalShortcut(trigger);
            emit portalFlowFinished(true, trigger);
          }
          return;
        }
        if (m_firstRunAskPending) {
          m_firstRunAskPending = false;
          if (!trigger.isEmpty()) {
            out << "HOTKEY_FIRST_RUN already-authorized trigger=" << trigger
                << " (won't ask again)\n";
            out.flush();
          } else {
            m_settings->setPortalHotkeyAsked(true);
            out << "HOTKEY_FIRST_RUN asking (first run: requesting "
                   "registration from system, authorization dialog will "
                   "appear)\n";
            out.flush();
            requestPortal();
            return;
          }
        }
        if (!m_portalStateKnown) {
          m_portalStateKnown = true;
          if (trigger.isEmpty()) {
            apply(m_settings ? m_settings->hotkey() : QString());
          }
        }
        if (!trigger.isEmpty() && !m_portalHotkeyActive
            && !m_portalSessionBindPending) {
          // Only bind the dedicated portal action ID and defer releasing native
          // backend shortcuts until BindShortcuts confirms a usable trigger.
          m_portalSessionBindPending = true;
          m_portalBoundInSession     = true;
          GlobalShortcutsPortal::Shortcut existing;
          existing.id          = triggerId;
          existing.description = i18n::tr("Screenshot (PinPix Capture)");
          existing.preferredTrigger
              = GlobalShortcutsPortal::toXdgTrigger(trigger);
          out << "HOTKEY_PORTAL_BIND_SESSION id=" << existing.id
              << " trigger=" << existing.preferredTrigger
              << " (confirming portal session before releasing native "
                 "bindings)\n";
          out.flush();
          ensurePortal()->requestBind({existing}, 30000);
        }
        out << (trigger.isEmpty()
                    ? QStringLiteral("HOTKEY_PORTAL_STATE not-authorized")
                    : QStringLiteral(
                          "HOTKEY_PORTAL_STATE authorized id=%1 trigger=%2")
                          .arg(triggerId, trigger))
            << "\n";
        out.flush();
      });
  return m_shortcutPortal.get();
}

void HotkeyController::apply(const QString& sequence) {
  if (!m_backend) { return; }
  if (!m_portalStateKnown && m_shortcutPortal) {
    SS_INFO() << "[app] Deferring native hotkey registration until portal "
                 "status is resolved";
    return;
  }
  if (m_portalHotkeyActive) {
    SS_INFO() << "[app] Global shortcut provided by portal; skipping backend "
                 "registration:"
              << sequence;
    return;
  }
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
    SS_WARN() << "[app] Failed to set hotkey:" << error;
    return;
  }
  if (!error.isEmpty()) {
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

void HotkeyController::requestPortal() {
  QTextStream out(stdout);
  uint        version = 0;
  QString     error;
  if (!GlobalShortcutsPortal::available(&version, &error)) {
    out << "HOTKEY_PORTAL_ERROR " << error << "\n";
    out.flush();
    emit portalFlowFinished(false, QString());
    return;
  }
  GlobalShortcutsPortal*                   portal = ensurePortal();
  QVector<GlobalShortcutsPortal::Shortcut> list;
  GlobalShortcutsPortal::Shortcut          shortcut;
  shortcut.id          = m_portalOptions.id.isEmpty()
                             ? GlobalShortcutsPortal::shortcutId()
                             : m_portalOptions.id;
  shortcut.description = i18n::tr("Screenshot (PinPix Capture)");
  QString preferred    = m_portalOptions.trigger;
  if (preferred.isEmpty()) {
    preferred = m_settings && !m_settings->hotkey().isEmpty()
                    ? m_settings->hotkey()
                    : QStringLiteral("Ctrl+1");
  }
  shortcut.preferredTrigger = GlobalShortcutsPortal::toXdgTrigger(preferred);
  list.append(shortcut);
  if (m_settings && m_portalOptions.id.isEmpty()) {
    static const QPair<const char*, const char*> extras[] = {
        {"pin-clipboard", "Pin clipboard (PinPix)"},
        {"restore-pin", "Restore closed pin (PinPix)"},
        {"toggle-pins", "Show/hide all pins (PinPix)"},
        {"close-pins", "Close all pins (PinPix)"},
        {"history", "Open capture history (PinPix)"},
        {"record", "Start/stop recording (PinPix)"},
        {"custom-capture", "Custom capture / presets (PinPix)"},
    };
    for (const auto& [id, desc] : extras) {
      const QString seq
          = m_settings->globalActionHotkey(QString::fromLatin1(id));
      if (seq.isEmpty()) { continue; }
      GlobalShortcutsPortal::Shortcut extra;
      extra.id               = QString::fromLatin1(id);
      extra.description      = QString::fromUtf8(desc);
      extra.preferredTrigger = GlobalShortcutsPortal::toXdgTrigger(seq);
      list.append(extra);
    }
  }
  out << "HOTKEY_PORTAL_REQUESTING id=" << shortcut.id
      << " total=" << list.size() << "\n";
  out.flush();
  portal->requestBind(list, qMax(1000, m_portalOptions.timeoutMs));
}

void HotkeyController::configurePortal() {
  ensurePortal()->configure();
}

void HotkeyController::applyPortalShortcut(const QString& trigger) {
  if (!m_settings) { return; }
  if (!trigger.isEmpty()) {
    if (!m_portalHotkeyActive && m_backend) {
      QString error;
      m_backend->setActionHotkeys({}, &error);
      m_hotkeyApplied = false;
    }
    m_portalStateKnown         = true;
    m_portalHotkeyActive       = true;
    m_portalBoundInSession     = true;
    m_portalSessionBindPending = false;
    if (m_settings->hotkey() != trigger) { m_settings->setHotkey(trigger); }
    if (m_tray) { m_tray->setHotkeyLabel(trigger + i18n::tr("(Portal)")); }
    QTextStream out(stdout);
    out << "HOTKEY_PORTAL_WINS portal trigger confirmed; native backend "
           "bindings released\n";
    out.flush();
  }
  QTextStream out(stdout);
  out << "HOTKEY_PORTAL_APPLIED trigger="
      << (trigger.isEmpty()
              ? i18n::tr("(No key returned; confirm in the system dialog)")
              : trigger)
      << "\n";
  out.flush();
}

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
  QTextStream out(stdout);
  uint        version = 0;
  QString     portalError;
  if (GlobalShortcutsPortal::available(&version, &portalError)) {
    GlobalShortcutsPortal portal;
    QEventLoop            loop;
    QStringList           triggers;
    int                   boundCount = 0;
    connect(&portal,
            &GlobalShortcutsPortal::listed,
            &loop,
            [&triggers, &boundCount, &loop](
                const GlobalShortcutsPortal::Result& result) {
              const QString wantedId = GlobalShortcutsPortal::shortcutId();
              for (const auto& shortcut : result.shortcuts) {
                if (shortcut.id == wantedId && !shortcut.trigger.isEmpty()) {
                  ++boundCount;
                }
                triggers << QStringLiteral("%1=%2").arg(
                    shortcut.id,
                    shortcut.trigger.isEmpty() ? QStringLiteral("(unbound)")
                                               : shortcut.trigger);
              }
              loop.quit();
            });
    QTimer::singleShot(8000, &loop, &QEventLoop::quit);
    portal.listShortcuts();
    loop.exec();
    portal.closeSession();
    out << "HOTKEY_PORTAL_STATE available=1 version=" << version
        << " authorized=" << (boundCount > 0 ? 1 : 0) << " shortcuts="
        << (triggers.isEmpty() ? i18n::tr("(Empty)")
                               : triggers.join(QLatin1Char(',')))
        << "\n";
  } else {
    out << "HOTKEY_PORTAL_STATE available=0 error=" << portalError << "\n";
  }
  const QString configured = m_settings ? m_settings->hotkey() : QString();
  out << "HOTKEY configured="
      << (configured.isEmpty() ? QStringLiteral("(none)") : configured)
      << " actual="
      << (m_backend ? m_backend->hotkeyStatus() : QStringLiteral("-")) << "\n";
  out.flush();
  return 0;
}

int HotkeyController::runPortalStatusCli() {
  QTextStream out(stdout);
  uint        version = 0;
  QString     error;
  const bool  ok = GlobalShortcutsPortal::available(&version, &error);
  out << "HOTKEY_PORTAL available=" << (ok ? 1 : 0) << " version=" << version
      << " error=" << (error.isEmpty() ? QStringLiteral("(none)") : error)
      << "\n";
  out.flush();
  if (!ok) { return 1; }

  GlobalShortcutsPortal portal;
  QEventLoop            loop;
  int                   count = -1;
  QStringList           triggers;
  connect(&portal,
          &GlobalShortcutsPortal::listed,
          this,
          [&](const GlobalShortcutsPortal::Result& result) {
            count = result.shortcuts.size();
            for (const auto& shortcut : result.shortcuts) {
              triggers << QStringLiteral("%1=%2").arg(
                  shortcut.id,
                  shortcut.trigger.isEmpty() ? i18n::tr("(Unbound)")
                                             : shortcut.trigger);
            }
            if (!result.ok) {
              triggers << QStringLiteral("error=%1").arg(result.error);
            }
            loop.quit();
          });
  QTimer::singleShot(20000, &loop, &QEventLoop::quit);
  portal.listShortcuts();
  loop.exec();
  portal.closeSession();
  out << "HOTKEY_PORTAL_LIST count=" << count << " shortcuts="
      << (triggers.isEmpty() ? i18n::tr("(Empty)")
                             : triggers.join(QLatin1Char(',')))
      << "\n";
  out.flush();
  return count >= 0 ? 0 : 1;
}

int HotkeyController::runPortalRequestCli() {
  QTextStream out(stdout);
  uint        version = 0;
  QString     error;
  if (!GlobalShortcutsPortal::available(&version, &error)) {
    out << "HOTKEY_PORTAL_ERROR " << error << "\n";
    out.flush();
    return 2;
  }
  int        code = 1;
  QEventLoop loop;
  connect(this,
          &HotkeyController::portalFlowFinished,
          &loop,
          [&](bool ok, const QString& trigger) {
            code = ok ? 0 : 3;
            out << (ok ? "HOTKEY_PORTAL_FLOW ok=1 trigger="
                       : "HOTKEY_PORTAL_FLOW ok=0 trigger=")
                << (trigger.isEmpty() ? i18n::tr("(Not set)") : trigger)
                << "\n";
            out.flush();
            loop.quit();
          });
  QTimer::singleShot(qMax(1000, m_portalOptions.timeoutMs),
                     &loop,
                     &QEventLoop::quit);
  requestPortal();
  loop.exec();

  if (code == 0 && m_portalOptions.listenMs != 0 && m_shortcutPortal) {
    const int listenMs
        = m_portalOptions.listenMs < 0 ? 3600000 : m_portalOptions.listenMs;
    out << "HOTKEY_PORTAL_LISTENING ms=" << listenMs
        << " (press the assigned key to capture)\n";
    out.flush();
    QEventLoop listenLoop;
    connect(m_shortcutPortal.get(),
            &GlobalShortcutsPortal::activated,
            &listenLoop,
            [&listenLoop](const QString& shortcutId) {
              QTextStream stream(stdout);
              stream << "HOTKEY_PORTAL_ACTIVATED id=" << shortcutId << "\n";
              stream.flush();
              QTimer::singleShot(800, &listenLoop, &QEventLoop::quit);
            });
    QTimer::singleShot(listenMs, &listenLoop, &QEventLoop::quit);
    listenLoop.exec();
  }
  if (m_shortcutPortal) { m_shortcutPortal->closeSession(); }
  return code;
}

}  // namespace pinpix
