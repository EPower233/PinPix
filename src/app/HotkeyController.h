// Global hotkey coordinator: arbitrates between xdg-desktop-portal
// GlobalShortcuts and native backend hotkeys.
#pragma once

#include <QMap>
#include <QObject>
#include <QPointer>
#include <QString>

#include <memory>

namespace pinpix {

class CaptureBackend;
class GlobalShortcutsPortal;
class Settings;
class Tray;

class HotkeyController : public QObject {
  Q_OBJECT

public:
  struct PortalOptions {
    QString id;
    QString trigger;
    int     timeoutMs          = 180000;
    int     listenMs           = 0;
    bool    configureAfterBind = false;
  };

  HotkeyController(Settings*       settings,
                   CaptureBackend* backend,
                   QObject*        parent = nullptr);
  ~HotkeyController() override;

  void setTray(Tray* tray);
  void setPortalOptions(const PortalOptions& options) {
    m_portalOptions = options;
  }

  /// Daemon startup entry: decide first-run prompt eligibility, then silently
  /// query portal bindings
  void startResident();

  /// Apply configured hotkey (skip backend registration when portal owns it to
  /// avoid duplicate registration)
  void apply(const QString& sequence);

  /// User explicitly set hotkey via --set-hotkey (yield portal priority to
  /// backend)
  int runSetHotkeyCli(const QString& rawSequence);
  int runStatusCli() const;
  int runPortalStatusCli();
  int runPortalRequestCli();

  void requestPortal();
  void configurePortal();

  bool hasPortal() const { return m_shortcutPortal != nullptr; }
  void setShortcutsDisabled(bool disabled) { m_shortcutsDisabled = disabled; }
  bool isShortcutsDisabled() const { return m_shortcutsDisabled; }

signals:
  void triggered();
  void actionTriggered(const QString& actionId);
  void portalFlowFinished(bool ok, const QString& trigger);

private:
  void                   setupPortal();
  void                   maybeAskOnFirstRun();
  GlobalShortcutsPortal* ensurePortal();
  void                   applyPortalShortcut(const QString& trigger);
  void                   restoreNativeHotkey();
  QString                expectedPortalShortcutId() const;

  Settings*       m_settings = nullptr;
  CaptureBackend* m_backend  = nullptr;
  QPointer<Tray>  m_tray;
  PortalOptions   m_portalOptions;

  std::unique_ptr<GlobalShortcutsPortal> m_shortcutPortal;
  bool                                   m_portalRelistPending      = false;
  bool                                   m_firstRunAskPending       = false;
  bool                                   m_portalHotkeyActive       = false;
  bool                                   m_portalStateKnown         = false;
  bool                                   m_portalBoundInSession     = false;
  bool                                   m_portalSessionBindPending = false;
  QString                                m_appliedHotkey;
  QMap<QString, QString>                 m_appliedActionHotkeys;
  bool                                   m_hotkeyApplied     = false;
  bool                                   m_shortcutsDisabled = false;
};

}  // namespace pinpix
