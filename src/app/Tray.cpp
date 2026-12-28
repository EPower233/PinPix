#include "app/Tray.h"

#include "i18n/I18n.h"
#include "script/ScriptEngine.h"
#include "ui/Theme.h"
#include "util/Log.h"

#include <QAction>
#include <QMenu>
#include <QSystemTrayIcon>

#ifdef PINPIX_HAVE_KSNI
#include <KStatusNotifierItem>
#endif

namespace pinpix {

Tray::Tray(QObject* parent) : QObject(parent) {
  m_menu = new QMenu();
  populateMenu();

#ifdef PINPIX_HAVE_KSNI
  m_item = new KStatusNotifierItem(this);
  m_item->setCategory(KStatusNotifierItem::ApplicationStatus);
  m_item->setStatus(KStatusNotifierItem::Active);
  m_item->setIconByPixmap(ui::appIcon());
  m_item->setTitle(QStringLiteral("PinPix"));
  m_item->setToolTip(ui::appIcon(),
                     QStringLiteral("PinPix"),
                     i18n::tr("Screenshot Tool"));
  m_item->setContextMenu(
      m_menu);  // KStatusNotifierItem takes ownership of m_menu
  m_ownsMenu = false;
  connect(this, &Tray::notify, this, [this](const QString& message) {
    m_item->showMessage(QStringLiteral("PinPix"),
                        message,
                        QStringLiteral("dialog-information"),
                        5000);
  });
  connect(m_item,
          &KStatusNotifierItem::activateRequested,
          this,
          [this](bool, const QPoint&) { emit captureRequested(); });
  connect(m_item,
          &KStatusNotifierItem::secondaryActivateRequested,
          this,
          [this](const QPoint&) { emit middleClickRequested(); });
  m_available = true;
  SS_INFO() << "[tray] KStatusNotifierItem created";
#else
  m_qtTray = new QSystemTrayIcon(ui::appIcon(), this);
  m_qtTray->setToolTip(i18n::tr("PinPix · Screenshot Tool"));
  m_qtTray->setContextMenu(m_menu);
  m_ownsMenu = true;
  connect(this, &Tray::notify, this, [this](const QString& message) {
    if (m_qtTray && QSystemTrayIcon::supportsMessages()) {
      m_qtTray->showMessage(QStringLiteral("PinPix"),
                            message,
                            QSystemTrayIcon::Information,
                            5000);
    }
  });
  connect(m_qtTray,
          &QSystemTrayIcon::activated,
          this,
          [this](QSystemTrayIcon::ActivationReason reason) {
            if (reason == QSystemTrayIcon::Trigger) {
              emit captureRequested();
            } else if (reason == QSystemTrayIcon::DoubleClick) {
              emit doubleClickRequested();
            } else if (reason == QSystemTrayIcon::MiddleClick) {
              emit middleClickRequested();
            }
          });
  m_qtTray->show();
  m_available = true;
  SS_INFO() << "[tray] QSystemTrayIcon created (no-KF6 fallback mode)";
#endif
}

Tray::~Tray() {
  if (m_ownsMenu) { delete m_menu; }
  m_menu = nullptr;
}

void Tray::populateMenu() {
  if (!m_menu) { return; }
  m_menu->clear();
  QAction* captureAction = m_menu->addAction(i18n::tr("Screenshot"));
  connect(captureAction, &QAction::triggered, this, &Tray::captureRequested);
  const auto add = [this](const QString& text, const QString& command) {
    connect(m_menu->addAction(text),
            &QAction::triggered,
            this,
            [this, command]() { emit actionRequested(command); });
  };
  add(i18n::tr("Delayed Capture (3 s)"), QStringLiteral("capture-delay:3"));
  auto* delayMenu = m_menu->addMenu(i18n::tr("More Delayed Captures"));
  for (int sec : {1, 3, 5, 10}) {
    connect(delayMenu->addAction(i18n::tr("Delay %1 s").arg(sec)),
            &QAction::triggered,
            this,
            [this, sec]() {
              emit actionRequested(QStringLiteral("capture-delay:%1").arg(sec));
            });
  }
  add(i18n::tr("Custom Capture / Presets…"), QStringLiteral("custom-capture"));
  add(i18n::tr("Quick Region Capture and Copy"),
      QStringLiteral("capture-quick-copy"));
  add(i18n::tr("Show / Hide Floating Ball"),
      QStringLiteral("toggle-floating-ball"));
  add(i18n::tr("Pin Clipboard"), QStringLiteral("pin-clipboard"));
  add(i18n::tr("Reopen Last Closed Pin"), QStringLiteral("restore-pin"));
  add(i18n::tr("Hide / Show All Pins"), QStringLiteral("toggle-pins"));
  add(i18n::tr("Exit Click-through and Show Pins"),
      QStringLiteral("recover-pins"));
  m_pinGroupMenu = m_menu->addMenu(i18n::tr("Pin Groups"));
  setPinGroups(m_pinGroups, m_activePinGroup);
  add(i18n::tr("Clear Pin History"), QStringLiteral("clear-pin-history"));
  add(i18n::tr("Close All Pins"), QStringLiteral("close-pins"));
  m_scriptMenu = m_menu->addMenu(i18n::tr("Quick Actions / Scripts"));
  setScriptActions(ScriptActionStore::loadAll());
  m_menu->addSeparator();
  add(i18n::tr("Screenshot History…"), QStringLiteral("history"));
  add(i18n::tr("Free Collage…"), QStringLiteral("open-stitch"));
  m_recordAction = m_menu->addAction(m_recording ? i18n::tr("Stop Recording")
                                                 : i18n::tr("Record Screen…"));
  connect(m_recordAction,
          &QAction::triggered,
          this,
          &Tray::recordToggleRequested);
  m_menu->addSeparator();
  QAction* saveExportAction
      = m_menu->addAction(i18n::tr("Save / Export Last Result…"));
  connect(saveExportAction,
          &QAction::triggered,
          this,
          &Tray::saveExportRequested);
  m_menu->addSeparator();
  QAction* settingsAction = m_menu->addAction(i18n::tr("Settings…"));
  connect(settingsAction, &QAction::triggered, this, &Tray::settingsRequested);
  QAction* keysAction = m_menu->addAction(i18n::tr("KDE Shortcut Settings…"));
  connect(keysAction,
          &QAction::triggered,
          this,
          &Tray::shortcutSettingsRequested);
  QAction* portalKeyAction
      = m_menu->addAction(i18n::tr("Register Global Shortcuts (Request Now)…"));
  connect(portalKeyAction,
          &QAction::triggered,
          this,
          &Tray::portalHotkeyRequested);
  m_menu->addSeparator();
  QAction* quitAction = m_menu->addAction(i18n::tr("Quit PinPix"));
  connect(quitAction, &QAction::triggered, this, &Tray::quitRequested);
}

void Tray::retranslateUi() {
  populateMenu();
  setHotkeyLabel(m_hotkeyLabel);
}

void Tray::setHotkeyLabel(const QString& label) {
  m_hotkeyLabel = label;
  const QString tip
      = label.isEmpty()
            ? i18n::tr("Shortcut: Unbound (bindable in System Settings)")
            : i18n::tr("Shortcut: %1").arg(label);
#ifdef PINPIX_HAVE_KSNI
  if (m_item) {
    m_item->setToolTip(ui::appIcon(), QStringLiteral("PinPix"), tip);
  }
#else
  if (m_qtTray) { m_qtTray->setToolTip(QStringLiteral("PinPix · ") + tip); }
#endif
}

void Tray::setRecording(bool recording) {
  m_recording = recording;
  if (!m_recordAction) { return; }
  m_recordAction->setText(recording ? i18n::tr("Stop Recording")
                                    : i18n::tr("Record Screen…"));
}

void Tray::setPinGroups(const QStringList& groups, const QString& activeGroup) {
  m_pinGroups      = groups;
  m_activePinGroup = activeGroup;
  if (!m_pinGroupMenu) { return; }
  m_pinGroupMenu->clear();
  auto* allAct = m_pinGroupMenu->addAction(i18n::tr("All Pins"));
  allAct->setCheckable(true);
  allAct->setChecked(activeGroup.isEmpty());
  connect(allAct, &QAction::triggered, this, [this]() {
    emit actionRequested(QStringLiteral("switch-pin-group:"));
  });
  m_pinGroupMenu->addSeparator();
  for (const QString& g : groups) {
    const QString display
        = (g == QStringLiteral("Default")) ? i18n::tr("Default") : g;
    auto* act = m_pinGroupMenu->addAction(display);
    act->setCheckable(true);
    act->setChecked(activeGroup == g);
    connect(act, &QAction::triggered, this, [this, g]() {
      emit actionRequested(QStringLiteral("switch-pin-group:") + g);
    });
  }
  m_pinGroupMenu->addSeparator();
  auto* newAct = m_pinGroupMenu->addAction(i18n::tr("New Group…"));
  connect(newAct, &QAction::triggered, this, [this]() {
    emit actionRequested(QStringLiteral("create-pin-group"));
  });
}

void Tray::setScriptActions(const QVector<ScriptActionItem>& items) {
  if (!m_scriptMenu) { return; }
  m_scriptMenu->clear();
  int added = 0;
  for (const auto& item : items) {
    if (!item.enabled || !item.showOnTray) { continue; }
    auto* act = m_scriptMenu->addAction(item.title);
    connect(act, &QAction::triggered, this, [this, id = item.id]() {
      emit actionRequested(QStringLiteral("run-script-id:") + id);
    });
    ++added;
  }
  if (added > 0) { m_scriptMenu->addSeparator(); }
  auto* manage
      = m_scriptMenu->addAction(i18n::tr("Manage Quick Actions and Scripts…"));
  connect(manage, &QAction::triggered, this, [this]() {
    emit actionRequested(QStringLiteral("open-script-manager"));
  });
}

QStringList Tray::menuActionTexts() const {
  QStringList texts;
  if (!m_menu) { return texts; }
  for (QAction* action : m_menu->actions()) {
    if (action->isSeparator()) { continue; }
    texts << action->text();
  }
  return texts;
}

}  // namespace pinpix
