// Tray abstraction: prefers KF6 KStatusNotifierItem when enabled at build time,
// falling back to standard QSystemTrayIcon
#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

class KStatusNotifierItem;
class QAction;
class QMenu;
class QSystemTrayIcon;

namespace pinpix {

struct ScriptActionItem;

class Tray : public QObject {
  Q_OBJECT

public:
  explicit Tray(QObject* parent = nullptr);
  ~Tray() override;

  void setHotkeyLabel(const QString& label);
  bool available() const { return m_available; }

  /// Tray menu item labels (for tests and acceptance)
  QStringList menuActionTexts() const;

  /// Recording active: switch first item from "Record Screen..." to "Stop
  /// Recording"
  void setRecording(bool recording);

  /// Update pin group submenu in tray (P21)
  void setPinGroups(const QStringList& groups, const QString& activeGroup);

  /// Update quick script actions submenu in tray (P35)
  void setScriptActions(const QVector<ScriptActionItem>& items);

  /// Refresh tray menu and tooltip text immediately after UI language change
  void retranslateUi();

  /// Allow external callers to append dynamic menu actions (for presets and
  /// script menus)
  QMenu* contextMenu() const { return m_menu; }

signals:
  void captureRequested();
  void doubleClickRequested();
  void middleClickRequested();
  void actionRequested(const QString& command);
  void notify(const QString& message);
  void recordToggleRequested();
  void settingsRequested();
  void shortcutSettingsRequested();
  void portalHotkeyRequested();
  void saveExportRequested();
  void quitRequested();

private:
  void populateMenu();

  KStatusNotifierItem* m_item         = nullptr;
  QSystemTrayIcon*     m_qtTray       = nullptr;
  QMenu*               m_menu         = nullptr;
  QMenu*               m_pinGroupMenu = nullptr;
  QMenu*               m_scriptMenu   = nullptr;
  QAction*             m_recordAction = nullptr;
  bool                 m_available    = false;
  bool                 m_ownsMenu     = false;
  bool                 m_recording    = false;
  QString              m_hotkeyLabel;
  QStringList          m_pinGroups{QStringLiteral("Default")};
  QString              m_activePinGroup;
};

}  // namespace pinpix
