#ifdef _WIN32
#include "record/PortalScreencast.h"

namespace pinpix {

namespace {
QString portalUnavailable() {
  return QStringLiteral("The Linux ScreenCast portal is unavailable on Windows.");
}
}  // namespace

PortalScreencast::PortalScreencast(QObject* parent) : QObject(parent) {}
QString PortalScreencast::Result::describe() const { return error; }
void PortalScreencast::start(const QString&, uint, Callback callback, bool) {
  Result result;
  result.error = portalUnavailable();
  if (callback) { callback(result); }
}
int PortalScreencast::openPipeWireRemote(QString* error) {
  if (error) { *error = portalUnavailable(); }
  return -1;
}
void PortalScreencast::closeSession() {}
QString PortalScreencast::hostAppId() { return {}; }
bool PortalScreencast::registerHostAppId(const QString&, QString* error) {
  if (error) { *error = portalUnavailable(); }
  return false;
}
int PortalScreencast::portalVersion() { return 0; }
void PortalScreencast::onPortalResponse(uint, const QVariantMap&) {}

}  // namespace pinpix

#else
#include "record/PortalScreencast.h"

#include "i18n/I18n.h"
#include "util/Log.h"

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusUnixFileDescriptor>
#include <QElapsedTimer>
#include <QRandomGenerator>
#include <QTextStream>
#include <QTimer>

#include <unistd.h>

namespace pinpix {

namespace {
constexpr const char* kPortalService   = "org.freedesktop.portal.Desktop";
constexpr const char* kPortalPath      = "/org/freedesktop/portal/desktop";
constexpr const char* kScreenCastIface = "org.freedesktop.portal.ScreenCast";
constexpr const char* kSessionIface    = "org.freedesktop.portal.Session";
constexpr const char* kRequestIface    = "org.freedesktop.portal.Request";

// Source types: 1=monitor 2=window 4=virtual
constexpr uint kSourceTypeMonitor = 1;
// Cursor modes: 0=hidden 1=embedded 2=metadata
constexpr uint kCursorModeEmbedded = 1;

// App ID reported to the portal (matches
// ~/.local/share/applications/pinpix.desktop)
constexpr const char* kHostAppId = "pinpix";

// Portal app ID association is **per D-Bus connection** and can only be bound
// once per connection lifetime: On the default connection, the portal already
// infers an ID, so explicit Register is rejected:
//   "Connection already associated with an application ID"
// Therefore we open a **private connection** and make Register its very first
// call to establish identity. (Observed: when identity is unknown, KDE
// short-circuits persistence entirely: neither Lookup nor SetPermission runs,
//   so restoreToken is always empty and the prompt appears every time.)
struct PortalIdentity {
  // QDBusConnection has no default constructor; initialize with sessionBus()
  // then replace with a private connection
  QDBusConnection connection = QDBusConnection::sessionBus();
  bool            registered = false;
  QString         error;
};

PortalIdentity& portalIdentity() {
  static PortalIdentity identity = [] {
    PortalIdentity id;
    id.connection
        = QDBusConnection::connectToBus(QDBusConnection::SessionBus,
                                        QStringLiteral("pinpix-portal"));
    if (!id.connection.isConnected()) {
      id.error = i18n::tr("Failed to establish private D-Bus connection");
      return id;
    }
    QDBusMessage msg = QDBusMessage::createMethodCall(
        QString::fromLatin1(kPortalService),
        QString::fromLatin1(kPortalPath),
        QStringLiteral("org.freedesktop.host.portal.Registry"),
        QStringLiteral("Register"));
    msg << QString::fromLatin1(kHostAppId) << QVariantMap{};
    const QDBusMessage reply = id.connection.call(msg, QDBus::Block, 5000);
    id.registered            = reply.type() != QDBusMessage::ErrorMessage;
    if (!id.registered) { id.error = reply.errorMessage(); }
    return id;
  }();
  return identity;
}

/// All portal calls use this private connection (including baseService for
/// predicting Request object paths)
QDBusConnection portalConnection() {
  return portalIdentity().connection;
}
}  // namespace

QDBusArgument& operator<<(QDBusArgument&                      argument,
                          const PortalScreencast::StreamInfo& stream) {
  argument.beginStructure();
  argument << stream.nodeId << stream.properties;
  argument.endStructure();
  return argument;
}

const QDBusArgument& operator>>(const QDBusArgument&          argument,
                                PortalScreencast::StreamInfo& stream) {
  argument.beginStructure();
  argument >> stream.nodeId >> stream.properties;
  argument.endStructure();
  return argument;
}

QDBusArgument& operator<<(
    QDBusArgument&                               argument,
    const QVector<PortalScreencast::StreamInfo>& streams) {
  argument.beginArray(qMetaTypeId<PortalScreencast::StreamInfo>());
  for (const PortalScreencast::StreamInfo& stream : streams) {
    argument << stream;
  }
  argument.endArray();
  return argument;
}

const QDBusArgument& operator>>(
    const QDBusArgument&                   argument,
    QVector<PortalScreencast::StreamInfo>& streams) {
  argument.beginArray();
  streams.clear();
  while (!argument.atEnd()) {
    PortalScreencast::StreamInfo stream;
    argument >> stream;
    streams.append(stream);
  }
  argument.endArray();
  return argument;
}

QString PortalScreencast::newToken(const QString& prefix) {
  // Portal tokens must match [A-Za-z0-9_] (validated as D-Bus object path
  // elements). WARNING: QString::arg(value, 10) takes **field width**, not
  // base, as its second parameter;
  //    doing that previously produced "pinpix_  61130904" (with spaces),
  //    causing the portal to reject with Invalid token.
  const quint32 value = QRandomGenerator::global()->generate();
  return QStringLiteral("%1_%2").arg(prefix, QString::number(value, 16));
}

QString PortalScreencast::requestPathFor(const QString& token) {
  // Spec: /org/freedesktop/portal/desktop/request/<sender>/<handle_token>.
  // WARNING: Observed via dbus-monitor: the portal strips the leading ':' from
  // the unique name and replaces '.' with '_'
  //    (":1.50529" -> "1_50529"); replacing ':' with '_' ("_1_50529")
  //    subscribes to the wrong path, causing Response signals to be missed
  //    (appearing as an indefinite hang).
  QString sender = portalConnection().baseService();
  if (sender.startsWith(QLatin1Char(':'))) { sender.remove(0, 1); }
  sender.replace(QLatin1Char('.'), QLatin1Char('_'));
  return QStringLiteral("/org/freedesktop/portal/desktop/request/%1/%2")
      .arg(sender, token);
}

QString PortalScreencast::Result::describe() const {
  QStringList parts;
  parts << QStringLiteral("ok=%1").arg(ok ? 1 : 0);
  parts << QStringLiteral("session=%1")
               .arg(sessionPath.isEmpty() ? QStringLiteral("(none)")
                                          : sessionPath);
  parts << QStringLiteral("streams=%1").arg(streams.size());
  parts << QStringLiteral("streamsPresent=%1").arg(streamsPresent ? 1 : 0);
  for (const StreamInfo& stream : streams) {
    parts << QStringLiteral("node=%1").arg(stream.nodeId);
  }
  parts << QStringLiteral("usedRestoreToken=%1").arg(usedRestoreToken ? 1 : 0);
  parts << QStringLiteral("restoreToken=%1")
               .arg(restoreToken.isEmpty() ? QStringLiteral("(none)")
                                           : QStringLiteral("(available)"));
  parts << QStringLiteral("startLatencyMs=%1").arg(startLatencyMs);
  if (!error.isEmpty()) { parts << QStringLiteral("error=%1").arg(error); }
  return parts.join(QLatin1Char(' '));
}

PortalScreencast::PortalScreencast(QObject* parent) : QObject(parent) {
  // Must register the metatype before reading a(ua{sv}), otherwise qdbus_cast
  // fails
  static bool registered = false;
  if (!registered) {
    qDBusRegisterMetaType<StreamInfo>();
    qDBusRegisterMetaType<QVector<StreamInfo>>();
    registered = true;
  }
}

int PortalScreencast::portalVersion() {
  QDBusMessage msg = QDBusMessage::createMethodCall(
      QString::fromLatin1(kPortalService),
      QString::fromLatin1(kPortalPath),
      QStringLiteral("org.freedesktop.DBus.Properties"),
      QStringLiteral("Get"));
  msg << QString::fromLatin1(kScreenCastIface) << QStringLiteral("version");
  const QDBusMessage reply = portalConnection().call(msg, QDBus::Block, 3000);
  if (reply.type() == QDBusMessage::ErrorMessage
      || reply.arguments().isEmpty()) {
    return -1;
  }
  return reply.arguments().first().value<QDBusVariant>().variant().toInt();
}

void PortalScreencast::fail(const QString& message) {
  if (m_finished) { return; }
  m_finished        = true;
  m_responseHandler = nullptr;
  Result result;
  result.sessionPath = m_sessionPath;
  result.error       = message;
  if (m_callback) { m_callback(result); }
}

void PortalScreencast::onPortalResponse(uint               response,
                                        const QVariantMap& results) {
  auto handler      = m_responseHandler;
  m_responseHandler = nullptr;
  if (!handler) { return; }
  handler(response, results);
}

void PortalScreencast::callWithResponse(
    const QString&                                       interface,
    const QString&                                       method,
    const QVariantList&                                  leadingArgs,
    const QVariantMap&                                   options,
    const std::function<void(uint, const QVariantMap&)>& callback) {
  const QString token = newToken(QStringLiteral("pinpix"));
  const QString path  = requestPathFor(token);

  // Subscribe to Response before calling the method (signals may arrive before
  // the reply, per spec)
  m_responseHandler = callback;
  portalConnection().connect(QString::fromLatin1(kPortalService),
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
                                       interface,
                                       method);
  QVariantList args = leadingArgs;
  args << callOptions;
  msg.setArguments(args);

  QTextStream diag(stdout);
  diag << "PORTAL_SCREENCAST_REQUEST " << method << " predictedPath=" << path
       << "\n";
  diag.flush();

  auto* watcher
      = new QDBusPendingCallWatcher(portalConnection().asyncCall(msg, 30000),
                                    this);
  QObject::connect(
      watcher,
      &QDBusPendingCallWatcher::finished,
      this,
      [this, watcher, method](QDBusPendingCallWatcher*) {
        const QDBusMessage reply = watcher->reply();
        watcher->deleteLater();
        if (reply.type() == QDBusMessage::ErrorMessage) {
          SS_WARN() << "[portal]" << method
                    << "call failed:" << reply.errorMessage();
          fail(
              i18n::tr("%1 call failed: %2").arg(method, reply.errorMessage()));
          return;
        }
        // The method reply returns the actual Request object path; verify our
        // predicted path against it
        if (!reply.arguments().isEmpty()) {
          const QString actual
              = reply.arguments().first().value<QDBusObjectPath>().path();
          QTextStream out(stdout);
          out << "PORTAL_SCREENCAST_REQUEST_HANDLE " << method << " actualPath="
              << (actual.isEmpty() ? QStringLiteral("(empty)") : actual)
              << "\n";
          out.flush();
        }
      });

  // Per-step timeout: report an explicit error if the portal stops responding
  // instead of hanging
  QTimer::singleShot(20000, this, [this, method]() {
    if (m_responseHandler != nullptr) {
      fail(i18n::tr("%1 response timed out (20s) — portal did not emit "
                    "Response signal")
               .arg(method));
    }
  });
}

QString PortalScreencast::hostAppId() {
  // Matches the desktop entry name: ~/.local/share/applications/pinpix.desktop
  // -> "pinpix"
  return QString::fromLatin1(kHostAppId);
}

bool PortalScreencast::registerHostAppId(const QString& appId, QString* error) {
  // Actual registration happens when creating the private connection (first
  // call on it in portalIdentity()). Here we only return the cached outcome.
  const PortalIdentity& identity = portalIdentity();
  if (appId != QString::fromLatin1(kHostAppId)) {
    if (error) {
      *error = i18n::tr("Only %1 registration is supported")
                   .arg(QString::fromLatin1(kHostAppId));
    }
    return false;
  }
  if (!identity.registered && error) { *error = identity.error; }
  return identity.registered;
}

void PortalScreencast::start(const QString& restoreToken,
                             uint           persistMode,
                             Callback       callback,
                             bool           stopBeforeStart) {
  {
    QString     registerError;
    const bool  registered = registerHostAppId(hostAppId(), &registerError);
    QTextStream out(stdout);
    out << "PORTAL_SCREENCAST_REGISTER appId=" << hostAppId()
        << " ok=" << (registered ? 1 : 0);
    if (!registered) { out << " error=" << registerError; }
    out << "\n";
    out.flush();
  }

  m_callback            = std::move(callback);
  m_finished            = false;
  const bool usingToken = !restoreToken.isEmpty();

  QTextStream out(stdout);
  out << "PORTAL_SCREENCAST_BEGIN restoreToken="
      << (usingToken ? QStringLiteral("(stored)") : QStringLiteral("(none)"))
      << " persistMode=" << persistMode << " portalVersion=" << portalVersion()
      << "\n";
  out.flush();

  // WARNING: CreateSession only accepts session_handle_token / handle_token in
  // options.
  //    persist_mode and restore_token belong in **SelectSources** (below) and
  //    are silently ignored here: KDE's CreateSession marks options Q_UNUSED,
  //    and the portal frontend only validates those two keys in
  //    screen_cast_select_sources_options[].
  QVariantMap createOptions;
  createOptions.insert(QStringLiteral("session_handle_token"),
                       newToken(QStringLiteral("pinpix_s")));

  callWithResponse(
      QString::fromLatin1(kScreenCastIface),
      QStringLiteral("CreateSession"),
      {},
      createOptions,
      [this, usingToken, stopBeforeStart, persistMode, restoreToken](
          uint               code,
          const QVariantMap& results) {
        if (code != 0) {
          fail(i18n::tr("CreateSession rejected or canceled (response=%1)")
                   .arg(code));
          return;
        }
        {
          QTextStream diag(stdout);
          diag << "PORTAL_SCREENCAST_RESPONSE CreateSession code=" << code
               << " keys=" << results.keys().join(QLatin1Char(','))
               << " session_handleType="
               << results.value(QStringLiteral("session_handle")).typeName()
               << "\n";
          diag.flush();
        }
        m_sessionPath
            = results.value(QStringLiteral("session_handle")).toString();
        if (m_sessionPath.isEmpty()) {
          // Some versions return an object path type
          m_sessionPath = results.value(QStringLiteral("session_handle"))
                              .value<QDBusObjectPath>()
                              .path();
        }
        if (m_sessionPath.isEmpty()) {
          fail(i18n::tr("CreateSession did not return session_handle"));
          return;
        }

        // WARNING: persist_mode / restore_token must be passed here
        // (SelectSources), not in CreateSession:
        //   - frontend screen-cast.c only checks these two keys in
        //   screen_cast_select_sources_options[];
        //   - KDE reads them in SelectSources (screencast.cpp:206
        //   session->setPersistMode(...)); if misplaced, KDE's persistMode()
        //   stays NoPersist -> Start omits restore_data
        //   -> frontend mints no restore_token -> authorization dialog pops up
        //   every time.
        QVariantMap selectOptions;
        selectOptions.insert(QStringLiteral("types"), kSourceTypeMonitor);
        selectOptions.insert(QStringLiteral("multiple"), false);
        selectOptions.insert(QStringLiteral("cursor_mode"),
                             kCursorModeEmbedded);
        if (persistMode > 0) {
          selectOptions.insert(QStringLiteral("persist_mode"), persistMode);
        }
        if (usingToken) {
          selectOptions.insert(QStringLiteral("restore_token"), restoreToken);
        }

        callWithResponse(
            QString::fromLatin1(kScreenCastIface),
            QStringLiteral("SelectSources"),
            {QVariant::fromValue(QDBusObjectPath(m_sessionPath))},
            selectOptions,
            [this, usingToken, stopBeforeStart](uint selectCode,
                                                const QVariantMap&) {
              if (selectCode != 0) {
                fail(i18n::tr("SelectSources failed (response=%1)")
                         .arg(selectCode));
                return;
              }
              if (stopBeforeStart) {
                m_finished = true;
                Result result;
                result.sessionPath      = m_sessionPath;
                result.usedRestoreToken = usingToken;
                result.ok = true;  // Pipeline self-check: reaching
                                   // SelectSources confirms connectivity
                QTextStream(stdout) << "PORTAL_SCREENCAST_DRY_RUN ok=1 session="
                                    << m_sessionPath
                                    << " (Start skipped, so no authorization "
                                       "dialog was shown)\n";
                QTextStream(stdout).flush();
                if (m_callback) { m_callback(result); }
                return;
              }
              auto timer = std::make_shared<QElapsedTimer>();
              timer->start();
              callWithResponse(
                  QString::fromLatin1(kScreenCastIface),
                  QStringLiteral("Start"),
                  {QVariant::fromValue(QDBusObjectPath(m_sessionPath)),
                   QString()},
                  {},
                  [this, usingToken, timer](uint               startCode,
                                            const QVariantMap& startResults) {
                    if (m_finished) { return; }
                    m_finished = true;
                    Result result;
                    result.sessionPath      = m_sessionPath;
                    result.startLatencyMs   = timer->elapsed();
                    result.usedRestoreToken = usingToken;
                    result.streamsPresent
                        = startResults.contains(QStringLiteral("streams"));
                    if (result.streamsPresent) {
                      result.streams = qdbus_cast<QVector<StreamInfo>>(
                          startResults.value(QStringLiteral("streams")));
                    }
                    {
                      QTextStream diag(stdout);
                      diag << "PORTAL_SCREENCAST_RESPONSE Start code="
                           << startCode << " keys="
                           << startResults.keys().join(QLatin1Char(','))
                           << " startLatencyMs=" << result.startLatencyMs
                           << "\n";
                      diag.flush();
                    }
                    if (startCode != 0) {
                      result.error
                          = i18n::tr("Start canceled or failed (response=%1)")
                                .arg(startCode);
                      if (m_callback) { m_callback(result); }
                      return;
                    }
                    result.restoreToken
                        = startResults.value(QStringLiteral("restore_token"))
                              .toString();
                    // Note: intentionally **avoiding manual iteration over
                    // streams** (a(ua{sv})). Observed: Qt aborts when manually
                    // reading the nested structure:
                    //   "QDBusArgument: write from a read-only object" +
                    //   SIGABRT。
                    // For diagnostics we only need to know whether a stream
                    // exists, which OpenPipeWireRemote can verify (tested: it
                    // returns "No streams available" when no streams exist).
                    result.ok = !result.sessionPath.isEmpty()
                                && result.streamsPresent;
                    if (!result.ok && result.error.isEmpty()) {
                      result.error
                          = i18n::tr("Start succeeded but returned no streams");
                    }
                    SS_INFO() << "[portal] ScreenCast session established:"
                              << result.describe();
                    if (m_callback) { m_callback(result); }
                  });
            });
      });
}

int PortalScreencast::openPipeWireRemote(QString* error) {
  if (m_sessionPath.isEmpty()) {
    if (error) {
      *error
          = i18n::tr("No active session yet; cannot obtain PipeWire remote fd");
    }
    return -1;
  }
  QDBusMessage msg
      = QDBusMessage::createMethodCall(QString::fromLatin1(kPortalService),
                                       QString::fromLatin1(kPortalPath),
                                       QString::fromLatin1(kScreenCastIface),
                                       QStringLiteral("OpenPipeWireRemote"));
  msg << QVariant::fromValue(QDBusObjectPath(m_sessionPath)) << QVariantMap();
  const QDBusMessage reply = portalConnection().call(msg, QDBus::Block, 10000);
  if (reply.type() == QDBusMessage::ErrorMessage
      || reply.arguments().isEmpty()) {
    if (error) {
      *error = reply.type() == QDBusMessage::ErrorMessage
                   ? reply.errorMessage()
                   : i18n::tr("OpenPipeWireRemote did not return an fd");
    }
    return -1;
  }
  const QDBusUnixFileDescriptor descriptor
      = reply.arguments().first().value<QDBusUnixFileDescriptor>();
  if (!descriptor.isValid()) {
    if (error) {
      *error = i18n::tr("OpenPipeWireRemote returned an invalid fd");
    }
    return -1;
  }
  return ::dup(descriptor.fileDescriptor());  // Duplicate the fd so it is not
                                              // closed when reply is destroyed
}

void PortalScreencast::closeSession() {
  if (m_sessionPath.isEmpty()) { return; }
  QDBusMessage msg
      = QDBusMessage::createMethodCall(QString::fromLatin1(kPortalService),
                                       m_sessionPath,
                                       QString::fromLatin1(kSessionIface),
                                       QStringLiteral("Close"));
  portalConnection().call(msg, QDBus::NoBlock);
  m_sessionPath.clear();
}

}  // namespace pinpix
#endif  // _WIN32
