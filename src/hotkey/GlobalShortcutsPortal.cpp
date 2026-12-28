#include "hotkey/GlobalShortcutsPortal.h"

#include "i18n/I18n.h"
#include "util/Log.h"

#include <QDBusArgument>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDBusReply>
#include <QDBusVariant>
#include <QElapsedTimer>
#include <QRandomGenerator>
#include <QTextStream>
#include <QTimer>

namespace pinpix {

namespace {
constexpr const char* kPortalService = "org.freedesktop.portal.Desktop";
constexpr const char* kPortalPath    = "/org/freedesktop/portal/desktop";
constexpr const char* kShortcutsIface
    = "org.freedesktop.portal.GlobalShortcuts";
constexpr const char* kSessionIface = "org.freedesktop.portal.Session";
constexpr const char* kRequestIface = "org.freedesktop.portal.Request";
constexpr const char* kHostAppId    = "pinpix";

/// Registers the a(sa{sv}) D-Bus metatypes required by BindShortcuts.
/// NOTE: Both the element struct and QList container must be registered or Qt
/// D-Bus marshalling fails.
void ensureShortcutListTypeRegistered() {
  static const bool registered = [] {
    qDBusRegisterMetaType<PortalShortcutEntry>();
    qDBusRegisterMetaType<QList<PortalShortcutEntry>>();
    return true;
  }();
  Q_UNUSED(registered)
}

/// Portal app ID association is per D-Bus connection and immutable once set;
/// open a private connection so Register is guaranteed to be the first call on
/// it.
QDBusConnection portalBus() {
  static QDBusConnection connection = [] {
    QDBusConnection bus
        = QDBusConnection::connectToBus(QDBusConnection::SessionBus,
                                        QStringLiteral("pinpix-portal"));
    if (!bus.isConnected()) {
      SS_WARN() << "[hotkey-portal] Failed to open private D-Bus connection; "
                   "falling back to session bus";
      return QDBusConnection::sessionBus();
    }
    QDBusMessage msg = QDBusMessage::createMethodCall(
        QString::fromLatin1(kPortalService),
        QString::fromLatin1(kPortalPath),
        QStringLiteral("org.freedesktop.host.portal.Registry"),
        QStringLiteral("Register"));
    msg << QString::fromLatin1(kHostAppId) << QVariantMap();
    const QDBusMessage reply = bus.call(msg, QDBus::Block, 5000);
    if (reply.type() == QDBusMessage::ErrorMessage) {
      // "already associated" means identity is already bound on this
      // connection.
      if (!reply.errorMessage().contains(QLatin1String("already"))) {
        SS_WARN() << "[hotkey-portal] Register appId failed:"
                  << reply.errorMessage();
      }
    }
    return bus;
  }();
  return connection;
}
}  // namespace

QDBusArgument& operator<<(QDBusArgument&             argument,
                          const PortalShortcutEntry& entry) {
  argument.beginStructure();
  argument << entry.id << entry.properties;
  argument.endStructure();
  return argument;
}

const QDBusArgument& operator>>(const QDBusArgument& argument,
                                PortalShortcutEntry& entry) {
  argument.beginStructure();
  argument >> entry.id >> entry.properties;
  argument.endStructure();
  return argument;
}

QString GlobalShortcutsPortal::Result::describe() const {
  QStringList parts;
  parts << QStringLiteral("ok=%1").arg(ok ? 1 : 0)
        << QStringLiteral("denied=%1").arg(denied ? 1 : 0);
  for (const Shortcut& shortcut : shortcuts) {
    parts << QStringLiteral("%1=%2").arg(
        shortcut.id,
        shortcut.trigger.isEmpty() ? i18n::tr("(Unbound)") : shortcut.trigger);
  }
  if (latencyMs >= 0) {
    parts << QStringLiteral("latencyMs=%1").arg(latencyMs);
  }
  if (!error.isEmpty()) { parts << QStringLiteral("error=%1").arg(error); }
  return parts.join(QLatin1Char(' '));
}

GlobalShortcutsPortal::GlobalShortcutsPortal(QObject* parent)
    : QObject(parent), m_bus(portalBus()) {
  ensureShortcutListTypeRegistered();
}

bool GlobalShortcutsPortal::available(uint* version, QString* error) {
  QDBusMessage msg = QDBusMessage::createMethodCall(
      QString::fromLatin1(kPortalService),
      QString::fromLatin1(kPortalPath),
      QStringLiteral("org.freedesktop.DBus.Properties"),
      QStringLiteral("Get"));
  msg << QString::fromLatin1(kShortcutsIface) << QStringLiteral("version");
  const QDBusMessage reply
      = QDBusConnection::sessionBus().call(msg, QDBus::Block, 5000);
  if (reply.type() == QDBusMessage::ErrorMessage) {
    if (error) {
      *error = i18n::tr("Portal has no GlobalShortcuts interface: %1")
                   .arg(reply.errorMessage());
    }
    return false;
  }
  if (version) {
    const QVariant value
        = reply.arguments().value(0).value<QDBusVariant>().variant();
    *version = value.toUInt();
  }
  if (error) { error->clear(); }
  return true;
}

QString GlobalShortcutsPortal::toXdgTrigger(const QString& qtSequence) {
  if (qtSequence.trimmed().isEmpty()) { return QString(); }
  QString xdg = qtSequence.trimmed().toUpper();
  xdg.replace(QLatin1Char(' '), QString());
  return xdg;
}

QString GlobalShortcutsPortal::shortcutId() {
  return QStringLiteral("screenshot");
}

QString GlobalShortcutsPortal::newToken(const QString& prefix) {
  const quint32 value = QRandomGenerator::global()->generate();
  return QStringLiteral("%1_%2").arg(prefix, QString::number(value, 16));
}

QString GlobalShortcutsPortal::requestPathFor(const QString& token) {
  QString sender = portalBus().baseService();
  if (sender.startsWith(QLatin1Char(':'))) { sender.remove(0, 1); }
  sender.replace(QLatin1Char('.'), QLatin1Char('_'));
  return QStringLiteral("/org/freedesktop/portal/desktop/request/%1/%2")
      .arg(sender, token);
}

QVector<GlobalShortcutsPortal::Shortcut> GlobalShortcutsPortal::parseShortcuts(
    const QVariant& value) {
  QVector<Shortcut> shortcuts;
  if (!value.canConvert<QDBusArgument>()) { return shortcuts; }
  QDBusArgument              argument = value.value<QDBusArgument>();
  QList<PortalShortcutEntry> entries;
  argument >> entries;
  for (const PortalShortcutEntry& entry : entries) {
    Shortcut shortcut;
    shortcut.id = entry.id;
    for (const QString& key : {QStringLiteral("trigger_description"),
                               QStringLiteral("trigger"),
                               QStringLiteral("preferred_trigger")}) {
      if (entry.properties.contains(key)) {
        shortcut.trigger = entry.properties.value(key).toString();
        break;
      }
    }
    shortcuts.append(shortcut);
  }
  return shortcuts;
}

void GlobalShortcutsPortal::finishResult(Result result) {
  if (result.denied) { emit denied(result.error); }
  if (m_pendingOp == PendingOp::List) {
    emit listed(result);
  } else {
    emit bound(result);
  }
}

void GlobalShortcutsPortal::callWithResponse(
    const QString&                                       method,
    const QVariantList&                                  leadingArgs,
    const QVariantMap&                                   options,
    const std::function<void(uint, const QVariantMap&)>& callback,
    int                                                  timeoutMs) {
  const QString token      = newToken(QStringLiteral("pinpix"));
  const QString path       = requestPathFor(token);
  m_responseHandler        = callback;
  m_pendingMethod          = method;
  const quint64 generation = ++m_generation;

  // Subscribe before calling because Response can arrive before the method
  // reply.
  m_bus.connect(QString::fromLatin1(kPortalService),
                path,
                QString::fromLatin1(kRequestIface),
                QStringLiteral("Response"),
                this,
                SLOT(onPortalResponse(uint, QVariantMap)));

  QVariantMap callOptions = options;
  callOptions.insert(QStringLiteral("handle_token"), token);

  QDBusMessage msg
      = QDBusMessage::createMethodCall(QString::fromLatin1(kPortalService),
                                       QString::fromLatin1(kPortalPath),
                                       QString::fromLatin1(kShortcutsIface),
                                       method);
  QVariantList args = leadingArgs;
  args << callOptions;
  msg.setArguments(args);

  QTextStream diag(stdout);
  diag << "HOTKEY_PORTAL_REQUEST " << method << " predictedPath=" << path
       << " args=" << args.size() << " signature=" << msg.signature() << "\n";
  diag.flush();

  auto* watcher
      = new QDBusPendingCallWatcher(m_bus.asyncCall(msg, 30000), this);
  connect(watcher,
          &QDBusPendingCallWatcher::finished,
          this,
          [this, watcher, method, generation]() {
            const QDBusMessage reply = watcher->reply();
            watcher->deleteLater();
            if (generation != m_generation) { return; }
            if (reply.type() == QDBusMessage::ErrorMessage) {
              SS_WARN() << "[hotkey-portal]" << method
                        << "call failed:" << reply.errorMessage();
              if (m_responseHandler) {
                m_responseHandler = nullptr;
                Result result;
                result.error = i18n::tr("%1 call failed: %2")
                                   .arg(method, reply.errorMessage());
                finishResult(result);
              }
            }
          });

  QTimer::singleShot(timeoutMs, this, [this, method, timeoutMs, generation]() {
    // WARNING: Guard with generation so an earlier call's timer (e.g.,
    // CreateSession) cannot fire and falsely time out a subsequent
    // BindShortcuts call.
    if (m_responseHandler == nullptr || generation != m_generation) { return; }
    m_responseHandler = nullptr;
    Result result;
    result.denied
        = true;  // Treat missing response as unauthorized rather than fatal.
    result.error = i18n::tr(
                       "%1 timed out waiting for user response (%2ms) — was "
                       "the authorization dialog dismissed?")
                       .arg(method)
                       .arg(timeoutMs);
    finishResult(result);
  });
}

void GlobalShortcutsPortal::onPortalResponse(uint               response,
                                             const QVariantMap& results) {
  const std::function<void(uint, const QVariantMap&)> handler
      = m_responseHandler;
  m_responseHandler = nullptr;
  if (handler) { handler(response, results); }
}

void GlobalShortcutsPortal::createSession(const std::function<void(bool)>& then,
                                          int timeoutMs) {
  if (!m_sessionPath.isEmpty()) {
    then(true);
    return;
  }
  QVariantMap options;
  options.insert(QStringLiteral("session_handle_token"),
                 newToken(QStringLiteral("pinpix_s")));
  callWithResponse(
      QStringLiteral("CreateSession"),
      {},
      options,
      [this, then](uint response, const QVariantMap& results) {
        if (response != 0) {
          then(false);
          return;
        }
        m_sessionPath
            = results.value(QStringLiteral("session_handle")).toString();
        SS_INFO() << "[hotkey-portal] Session created:" << m_sessionPath;
        then(!m_sessionPath.isEmpty());
      },
      qMax(1000, timeoutMs));
}

void GlobalShortcutsPortal::connectActivationSignals() {
  static bool connected = false;
  if (connected) { return; }
  connected = m_bus.connect(
      QString::fromLatin1(kPortalService),
      QString::fromLatin1(kPortalPath),
      QString::fromLatin1(kShortcutsIface),
      QStringLiteral("Activated"),
      this,
      SLOT(onActivated(QDBusObjectPath, QString, qulonglong, QVariantMap)));
  SS_INFO() << "[hotkey-portal] Activated signal subscription:"
            << (connected ? "ok" : "failed");
  const bool changed
      = m_bus.connect(QString::fromLatin1(kPortalService),
                      QString::fromLatin1(kPortalPath),
                      QString::fromLatin1(kShortcutsIface),
                      QStringLiteral("ShortcutsChanged"),
                      this,
                      SLOT(onShortcutsChanged(QDBusObjectPath, QVariantMap)));
  SS_INFO() << "[hotkey-portal] ShortcutsChanged signal subscription:"
            << (changed ? "ok" : "failed");
}

void GlobalShortcutsPortal::onShortcutsChanged(const QDBusObjectPath& session,
                                               const QVariantMap& shortcuts) {
  Q_UNUSED(session)
  Result result;
  result.ok        = true;
  result.shortcuts = parseShortcuts(QVariant::fromValue(shortcuts));
  SS_INFO() << "[hotkey-portal] Bindings changed:" << result.describe();
  emit shortcutsChanged(result);
  emit listed(result);  // Also emit listed() so callers monitoring bindings
                        // only need one signal.
}

void GlobalShortcutsPortal::onActivated(const QDBusObjectPath& session,
                                        const QString&         shortcutId,
                                        qulonglong             timestamp,
                                        const QVariantMap&     options) {
  Q_UNUSED(timestamp)
  Q_UNUSED(options)
  if (!m_sessionPath.isEmpty() && session.path() != m_sessionPath) { return; }
  SS_INFO() << "[hotkey-portal] Shortcut activated:" << shortcutId;
  emit activated(shortcutId);
}

void GlobalShortcutsPortal::requestBind(const QVector<Shortcut>& shortcuts,
                                        int                      timeoutMs) {
  if (shortcuts.isEmpty()) { return; }
  m_pendingOp = PendingOp::Bind;
  m_requested = shortcuts;
  QElapsedTimer timer;
  timer.start();
  connectActivationSignals();

  createSession(
      [this, shortcuts, timeoutMs, timer](bool sessionOk) {
        if (!sessionOk) {
          Result result;
          result.error
              = i18n::tr("Failed to establish GlobalShortcuts session");
          finishResult(result);
          return;
        }
        // Encode a(sa{sv}): each entry is (id, {description,
        // preferred_trigger}).
        QList<PortalShortcutEntry> list;
        for (const Shortcut& shortcut : shortcuts) {
          QVariantMap props;
          props.insert(QStringLiteral("description"), shortcut.description);
          if (!shortcut.preferredTrigger.isEmpty()) {
            props.insert(QStringLiteral("preferred_trigger"),
                         shortcut.preferredTrigger);
          }
          list.append({shortcut.id, props});
        }
        QVariantMap options;
        callWithResponse(
            QStringLiteral("BindShortcuts"),
            {QVariant::fromValue(QDBusObjectPath(m_sessionPath)),
             QVariant::fromValue(list),
             QString()},
            options,
            [this, timer](uint response, const QVariantMap& results) {
              Result result;
              result.latencyMs = timer.elapsed();
              if (response != 0) {
                result.denied = true;
                result.error
                    = response == 1
                          ? i18n::tr("User denied this authorization")
                          : i18n::tr("Authorization canceled (response=%1)")
                                .arg(response);
                SS_WARN() << "[hotkey-portal] Not authorized:" << result.error;
              } else {
                result.ok        = true;
                result.shortcuts = parseShortcuts(
                    results.value(QStringLiteral("shortcuts")));
                // Preserve requested IDs with empty triggers when the portal
                // omits trigger metadata.
                if (result.shortcuts.isEmpty()) {
                  result.shortcuts = m_requested;
                }
                SS_INFO() << "[hotkey-portal] Authorized:" << result.describe();
              }
              finishResult(result);
            },
            timeoutMs);
      },
      qMin(20000, qMax(1000, timeoutMs)));
}

void GlobalShortcutsPortal::configure(const QString& parentWindow) {
  if (m_sessionPath.isEmpty()) {
    m_pendingOp = PendingOp::Bind;
    Result result;
    result.error
        = i18n::tr("No active session yet; request registration first");
    finishResult(result);
    return;
  }
  QDBusMessage msg
      = QDBusMessage::createMethodCall(QString::fromLatin1(kPortalService),
                                       QString::fromLatin1(kPortalPath),
                                       QString::fromLatin1(kShortcutsIface),
                                       QStringLiteral("ConfigureShortcuts"));
  // WARNING: session_handle has D-Bus type 'o' (object path). Passing a QString
  // causes the call to be dropped silently in NoBlock mode without reaching the
  // portal.
  msg << QVariant::fromValue(QDBusObjectPath(m_sessionPath)) << parentWindow
      << QVariantMap();
  const QDBusMessage reply = m_bus.call(msg, QDBus::Block, 5000);
  if (reply.type() == QDBusMessage::ErrorMessage) {
    SS_WARN() << "[hotkey-portal] ConfigureShortcuts failed:"
              << reply.errorMessage();
    QTextStream stream(stdout);
    stream << "HOTKEY_PORTAL_CONFIGURE_ERROR " << reply.errorMessage() << "\n";
    stream.flush();
    return;
  }
  SS_INFO() << "[hotkey-portal] Requested system shortcut configuration dialog";
  QTextStream stream(stdout);
  stream << "HOTKEY_PORTAL_CONFIGURE_SENT\n";
  stream.flush();
  // Callers refresh bindings via ListShortcuts after the user finishes
  // configuring.
}

void GlobalShortcutsPortal::listShortcuts(int timeoutMs) {
  m_pendingOp = PendingOp::List;
  createSession(
      [this, timeoutMs](bool sessionOk) {
        if (!sessionOk) {
          Result result;
          result.error
              = i18n::tr("Failed to establish GlobalShortcuts session");
          finishResult(result);
          return;
        }
        callWithResponse(
            QStringLiteral("ListShortcuts"),
            {QVariant::fromValue(QDBusObjectPath(m_sessionPath))},
            {},
            [this](uint response, const QVariantMap& results) {
              Result result;
              result.ok = response == 0;
              if (response != 0) {
                result.error
                    = QStringLiteral("ListShortcuts response=%1").arg(response);
              } else {
                result.shortcuts = parseShortcuts(
                    results.value(QStringLiteral("shortcuts")));
              }
              emit listed(result);
            },
            timeoutMs);
      },
      timeoutMs);
}

void GlobalShortcutsPortal::closeSession() {
  if (m_sessionPath.isEmpty()) { return; }
  QDBusMessage msg
      = QDBusMessage::createMethodCall(QString::fromLatin1(kPortalService),
                                       m_sessionPath,
                                       QString::fromLatin1(kSessionIface),
                                       QStringLiteral("Close"));
  m_bus.call(msg, QDBus::NoBlock);
  m_sessionPath.clear();
}

}  // namespace pinpix
