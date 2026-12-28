// Global shortcuts via xdg-desktop-portal's GlobalShortcuts interface.
//
// This is the standard Wayland mechanism for app-requested global shortcuts
// with explicit user consent: BindShortcuts displays a desktop authorization
// dialog and remembers the grant per app ID. Only one of portal or KGlobalAccel
// should be active at a time to avoid double fires.
//
// Request/Response invariants (same as ScreenCast):
// - Predicted Response path:
// /org/freedesktop/portal/desktop/request/<sender>/<token>,
//   with leading ':' stripped from sender and '.' replaced by '_'.
// - Tokens may contain only [A-Za-z0-9_].
// - Subscribe to Response before sending the D-Bus method call (signals can
// race ahead of replies).
// - Register the app ID on a dedicated private D-Bus connection so the portal
// associates it
//   with pinpix.desktop and persists authorization.
#pragma once

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusObjectPath>
#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <QVariantMap>
#include <QVector>

#include <functional>

namespace pinpix {

// BindShortcuts takes a(sa{sv}) as its second argument.
// WARNING: Do not substitute QList<QPair<QString, QVariantMap>> — it compiles
// and sends, but Qt silently drops the argument (turning 4 args into 3),
// causing a portal signature mismatch "(osa{sv}) vs (oa(sa{sv})sa{sv})". Using
// an explicit struct + stream operators ensures both element and array D-Bus
// signatures are deduced accurately.
struct PortalShortcutEntry {
  QString     id;
  QVariantMap properties;
};
QDBusArgument&       operator<<(QDBusArgument&             argument,
                                const PortalShortcutEntry& entry);
const QDBusArgument& operator>>(const QDBusArgument& argument,
                                PortalShortcutEntry& entry);

class GlobalShortcutsPortal : public QObject {
  Q_OBJECT

public:
  struct Shortcut {
    QString id;           ///< Stable shortcut identifier.
    QString description;  ///< Human-readable description shown in the portal
                          ///< dialog.
    QString trigger;      ///< Active trigger returned by the portal.
    QString preferredTrigger;  ///< Requested trigger (empty lets the user
                               ///< choose in the dialog).
  };

  struct Result {
    bool ok     = false;
    bool denied = false;  ///< User denied/canceled (distinct from
                          ///< transport/portal errors).
    QVector<Shortcut> shortcuts;
    QString           error;
    qint64 latencyMs = -1;  ///< Elapsed time from request to response
                            ///< (indicates dialog interaction).
    QString describe() const;
  };

  explicit GlobalShortcutsPortal(QObject* parent = nullptr);

  /// Checks whether the GlobalShortcuts portal interface exists and optionally
  /// fetches its version.
  static bool available(uint* version = nullptr, QString* error = nullptr);

  /// Converts a Qt shortcut string into XDG portal trigger syntax (uppercase
  /// modifiers). WARNING: Passing mixed-case modifiers like "Ctrl+Alt+S" causes
  /// KDE to reject them with `Unknown modifier "Ctrl"`, leaving the shortcut
  /// unbound; use "CTRL+ALT+S".
  static QString toXdgTrigger(const QString& qtSequence);

  /// Portal shortcut ID to bind.
  /// NOTE: Intentionally distinct from KGlobalAccel's "capture" ID. On KDE 6,
  /// KGlobalAccel and the portal share kglobalshortcutsrc, so reusing "capture"
  /// makes the portal treat the entry as pre-authorized and skip the consent
  /// dialog.
  static QString shortcutId();

  /// Request shortcut binding (shows an authorization dialog on first request;
  /// silent thereafter).
  void requestBind(const QVector<Shortcut>& shortcuts, int timeoutMs = 180000);

  /// Opens the desktop's shortcut configuration dialog.
  void configure(const QString& parentWindow = QStringLiteral(""));
  /// Returns true once a portal session handle has been established.
  bool sessionReady() const { return !m_sessionPath.isEmpty(); }

  /// Query current shortcut bindings without showing a dialog.
  void listShortcuts(int timeoutMs = 20000);

  /// Close the active portal session.
  void closeSession();

  QString sessionPath() const { return m_sessionPath; }

signals:
  void activated(const QString& shortcutId);
  /// Emitted when the user updates bindings in the system configuration dialog.
  void shortcutsChanged(const GlobalShortcutsPortal::Result& result);
  void bound(const GlobalShortcutsPortal::Result& result);
  void listed(const GlobalShortcutsPortal::Result& result);
  void denied(const QString& reason);
  void failed(const QString& error);

private slots:
  void onPortalResponse(uint response, const QVariantMap& results);
  void onShortcutsChanged(const QDBusObjectPath& session,
                          const QVariantMap&     shortcuts);
  void onActivated(const QDBusObjectPath& session,
                   const QString&         shortcutId,
                   qulonglong             timestamp,
                   const QVariantMap&     options);

private:
  enum class PendingOp { Bind, List };

  void createSession(const std::function<void(bool)>& then,
                     int                              timeoutMs = 20000);
  void callWithResponse(
      const QString&                                       method,
      const QVariantList&                                  leadingArgs,
      const QVariantMap&                                   options,
      const std::function<void(uint, const QVariantMap&)>& callback,
      int                                                  timeoutMs);
  void                     connectActivationSignals();
  static QString           newToken(const QString& prefix);
  static QString           requestPathFor(const QString& token);
  static QVector<Shortcut> parseShortcuts(const QVariant& value);
  void                     finishResult(Result result);

  QDBusConnection                               m_bus;
  QString                                       m_sessionPath;
  std::function<void(uint, const QVariantMap&)> m_responseHandler;
  QVector<Shortcut>                             m_requested;
  QString                                       m_pendingMethod;
  PendingOp                                     m_pendingOp = PendingOp::Bind;
  quint64                                       m_generation
      = 0;  ///< Incremented per call so stale timeout timers self-cancel.
};

}  // namespace pinpix

Q_DECLARE_METATYPE(pinpix::PortalShortcutEntry)
