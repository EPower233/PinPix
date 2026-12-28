#include "backend/wayland/KWinBridge.h"

#include "i18n/I18n.h"
#include "util/Log.h"

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusReply>
#include <QDateTime>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>
#include <QStringList>
#include <QTimer>

namespace pinpix {

namespace {
constexpr const char* kServiceTemplate        = "org.pinpix.PinPix.p%1";
constexpr const char* kServicePlaceholder     = "__PINPIX_SERVICE__";
constexpr const char* kPidPlaceholder         = "__PINPIX_PID__";
constexpr const char* kObjectPath             = "/KWinBridge";
constexpr const char* kKWinService            = "org.kde.KWin";
constexpr const char* kScriptingPath          = "/Scripting";
constexpr const char* kScriptingIface         = "org.kde.kwin.Scripting";
constexpr int         kScriptCallTimeoutMs    = 2500;
constexpr int         kFirstSnapshotTimeoutMs = 1500;
constexpr int         kRefreshTimeoutMs
    = 150;  // Covers three 50 ms script polling intervals.

QDBusMessage scriptingCall(const QString& method) {
  return QDBusMessage::createMethodCall(QString::fromLatin1(kKWinService),
                                        QString::fromLatin1(kScriptingPath),
                                        QString::fromLatin1(kScriptingIface),
                                        method);
}

void requestUnload(const QDBusConnection& bus, const QString& pluginName) {
  // Do not wait for a reply on shutdown/cleanup so an unresponsive compositor
  // cannot block exit.
  auto unload = scriptingCall(QStringLiteral("unloadScript"));
  unload << pluginName;
  if (!bus.send(unload)) {
    SS_WARN() << "[kwin] Failed to send unload request:" << pluginName;
  }
}

QString serviceNameFor(qint64 pid) {
  return QString::fromLatin1(kServiceTemplate).arg(pid);
}

QRectF rectFromJson(const QJsonObject& obj) {
  if (obj.isEmpty()) { return {}; }
  return QRectF(obj.value(QStringLiteral("x")).toDouble(),
                obj.value(QStringLiteral("y")).toDouble(),
                obj.value(QStringLiteral("width")).toDouble(),
                obj.value(QStringLiteral("height")).toDouble());
}

QString scriptResourcePath() {
  return QStringLiteral(":/pinpix/resources/pinpix-kwin.js");
}
}  // namespace

KWinBridge::KWinBridge(QObject* parent) : QObject(parent) {
  m_pluginName
      = QStringLiteral("pinpix-%1").arg(QCoreApplication::applicationPid());
}

QString KWinBridge::serviceName() {
  return serviceNameFor(QCoreApplication::applicationPid());
}

KWinBridge::~KWinBridge() {
  stop();
}

bool KWinBridge::writeScriptToCache(QString* path, QString* error) const {
  const QString cacheDir
      = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
  if (cacheDir.isEmpty()) {
    if (error) {
      *error = i18n::tr("Unable to retrieve cache directory (XDG_CACHE_HOME)");
    }
    return false;
  }
  QDir().mkpath(cacheDir);
  // Suffix cache file with PID because the script embeds this process's D-Bus
  // service name.
  const QString target = cacheDir
                         + QStringLiteral("/pinpix-kwin-%1.js")
                               .arg(QCoreApplication::applicationPid());
  QFile         source(scriptResourcePath());
  if (!source.exists() || !source.open(QIODevice::ReadOnly)) {
    if (error) {
      *error = i18n::tr("Embedded KWin script resource missing: %1")
                   .arg(scriptResourcePath());
    }
    return false;
  }
  QByteArray content = source.readAll();
  source.close();

  const QByteArray placeholder(kServicePlaceholder);
  if (!content.contains(placeholder) || !content.contains(kPidPlaceholder)) {
    if (error) {
      *error
          = i18n::tr("KWin script is missing service name or PID placeholder");
    }
    return false;
  }
  content.replace(placeholder, serviceName().toUtf8());
  content.replace(kPidPlaceholder,
                  QByteArray::number(QCoreApplication::applicationPid()));

  // Skip rewriting unchanged content to preserve mtime.
  QFile existing(target);
  if (existing.exists() && existing.open(QIODevice::ReadOnly)
      && existing.readAll() == content) {
    existing.close();
    *path = target;
    return true;
  }
  existing.close();

  QSaveFile out(target);
  if (!out.open(QIODevice::WriteOnly) || out.write(content) != content.size()
      || !out.commit()) {
    if (error) {
      *error
          = i18n::tr("Failed to write %1: %2").arg(target, out.errorString());
    }
    return false;
  }
  *path = target;
  return true;
}

bool KWinBridge::start(QString* error) {
  if (m_running) { return true; }

  if (!QDBusConnection::sessionBus().interface()
      || !QDBusConnection::sessionBus().interface()->isServiceRegistered(
          QString::fromLatin1(kKWinService))) {
    if (error) {
      *error = i18n::tr("%1 not found on session bus (not a KWin session?)")
                   .arg(kKWinService);
    }
    return false;
  }

  // 1) Register our D-Bus service first because the script pushes a snapshot
  // immediately on run.
  QDBusConnection bus     = QDBusConnection::sessionBus();
  const QString   service = serviceName();
  if (!bus.registerService(service)) {
    if (error) {
      *error = i18n::tr("Failed to register D-Bus service %1").arg(service);
    }
    return false;
  }
  m_serviceRegistered = true;
  if (!bus.registerObject(QString::fromLatin1(kObjectPath),
                          this,
                          QDBusConnection::ExportAllSlots)) {
    bus.unregisterService(service);
    m_serviceRegistered = false;
    if (error) {
      *error = i18n::tr("Failed to export D-Bus object %1").arg(kObjectPath);
    }
    return false;
  }

  // 2) Sweep stale scripts from dead instances, extract ours, and load it into
  // KWin.
  sweepStaleScripts();
  QString scriptPath;
  if (!writeScriptToCache(&scriptPath, error)) {
    stop();
    return false;
  }

  auto load = scriptingCall(QStringLiteral("loadScript"));
  load << scriptPath << m_pluginName;
  const QDBusReply<int> loaded
      = bus.call(load, QDBus::Block, kScriptCallTimeoutMs);
  if (!loaded.isValid() || loaded.value() < 0) {
    if (error) {
      *error = loaded.isValid()
                   ? i18n::tr("loadScript failed: script %1 already exists")
                         .arg(m_pluginName)
                   : i18n::tr("loadScript failed: %1")
                         .arg(loaded.error().message());
    }
    stop();
    return false;
  }
  m_scriptLoaded     = true;
  const int scriptId = loaded.value();

  // 3) Run only our script object so other loaded KWin scripts are unaffected.
  const QString scriptObject
      = QStringLiteral("/Scripting/Script%1").arg(scriptId);
  const auto run
      = QDBusMessage::createMethodCall(QString::fromLatin1(kKWinService),
                                       scriptObject,
                                       QStringLiteral("org.kde.kwin.Script"),
                                       QStringLiteral("run"));
  const QDBusReply<void> ran
      = bus.call(run, QDBus::Block, kScriptCallTimeoutMs);
  if (!ran.isValid()) {
    if (error) {
      *error = i18n::tr("Script%1.run failed: %2")
                   .arg(scriptId)
                   .arg(ran.error().message());
    }
    stop();
    return false;
  }

  // 4) KWin may still reply OK to run() on JS evaluation errors; require an
  // initial snapshot
  //    (an empty window list is valid).
  if (!m_publishedCount) {
    QEventLoop loop;
    connect(this, &KWinBridge::windowsChanged, &loop, &QEventLoop::quit);
    QTimer::singleShot(kFirstSnapshotTimeoutMs, &loop, &QEventLoop::quit);
    loop.exec();
  }
  if (!m_publishedCount) {
    if (error) {
      *error
          = i18n::tr(
                "No valid window snapshot received within %2 ms after "
                "Script%1.run (if an earlier PinPix process was killed under "
                "a different cache directory, a stale pinpix-* KWin script "
                "may still be loaded)")
                .arg(scriptId)
                .arg(kFirstSnapshotTimeoutMs);
    }
    stop();
    return false;
  }

  m_running = true;
  SS_INFO() << "[kwin] Helper script ready pluginName=" << m_pluginName
            << "id=" << scriptId;
  return true;
}

void KWinBridge::stop() {
  if (m_serviceRegistered) {
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (m_scriptLoaded) {
      requestUnload(bus, m_pluginName);
      m_scriptLoaded = false;
    }
    bus.unregisterObject(QString::fromLatin1(kObjectPath));
    bus.unregisterService(serviceName());
    m_serviceRegistered = false;
    // Remove our cached script file so the next startup does not treat it as
    // stale.
    const QString cacheDir
        = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (!cacheDir.isEmpty()) {
      QFile::remove(cacheDir
                    + QStringLiteral("/pinpix-kwin-%1.js")
                          .arg(QCoreApplication::applicationPid()));
    }
  }
  m_running = false;
  m_windows.clear();
  m_cursorPosition.reset();
  m_pendingCommand = QJsonObject{};
  m_lastSnapshotMs = 0;
  m_snapshotAge.invalidate();
  m_publishedCount = 0;
}

void KWinBridge::refreshSnapshot() {
  if (!m_running) { return; }

  // Coalesce with any pending self-exclusion command so exclusion applies
  // before sampling.
  if (m_pendingCommand.isEmpty()) {
    m_pendingCommand.insert(QStringLiteral("action"),
                            QStringLiteral("snapshot"));
  }
  const QString key = QStringLiteral("requestId");
  if (!m_pendingCommand.contains(key)) {
    m_pendingCommand.insert(key, QString::number(++m_snapshotSerial));
  }
  const QString id = m_pendingCommand.value(key).toString();

  // Keep dispatching D-Bus events; ignore heartbeats, throttled pushes, and
  // stale replies.
  QEventLoop loop;
  connect(this,
          &KWinBridge::windowsChanged,
          &loop,
          [&loop, id](const QString& replyId) {
            if (replyId == id) { loop.quit(); }
          });
  QTimer::singleShot(kRefreshTimeoutMs, &loop, &QEventLoop::quit);
  loop.exec(QEventLoop::ExcludeUserInputEvents);
  if (m_pendingCommand.value(key).toString() == id) {
    m_pendingCommand.remove(key);
    if (m_pendingCommand.value(QStringLiteral("action"))
        == QStringLiteral("snapshot")) {
      m_pendingCommand = QJsonObject{};
    }
  }
}

QString KWinBridge::activeWindowId() const {
  for (const WindowInfo& w : m_windows) {
    if (w.active) { return w.id; }
  }
  return {};
}

bool KWinBridge::requestExcludeOwnWindows(bool value, QString* error) {
  if (!m_running) {
    if (error) {
      *error = i18n::tr(
          "KWin helper script is not running; cannot configure self-exclusion");
    }
    return false;
  }
  // Self-exclusion is stateful; overwriting keeps only the latest desired value
  // before the next poll.
  m_pendingCommand.insert(QStringLiteral("action"),
                          QStringLiteral("exclude-from-capture"));
  m_pendingCommand.insert(QStringLiteral("match"), QStringLiteral("pinpix"));
  m_pendingCommand.insert(QStringLiteral("value"), value);
  return true;
}

bool KWinBridge::ownWindowsExcluded() const {
  bool found = false;
  for (const WindowInfo& w : m_windows) {
    if (w.captureOverlay) {
      found = true;
      if (!w.excludedFromCapture) { return false; }
    }
  }
  return found;
}

QString KWinBridge::diagnostics() const {
  return i18n::tr(
             "KWin helper script: %1 (pluginName=%2)\nSnapshot windows: %3 "
             "(received %4 recent pushes)\nLatest snapshot: %5 ms ago")
      .arg(m_running ? i18n::tr("Running") : i18n::tr("Not running"),
           m_pluginName)
      .arg(m_windows.size())
      .arg(m_publishedCount)
      .arg(m_lastSnapshotMs == 0
               ? QStringLiteral("-")
               : QString::number(QDateTime::currentMSecsSinceEpoch()
                                 - m_lastSnapshotMs));
}

void KWinBridge::sweepStaleScripts() {
  // Unload helper scripts left registered in KWin when previous instances
  // exited abnormally.
  const QString cacheDir
      = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
  if (cacheDir.isEmpty()) { return; }
  QDir              dir(cacheDir);
  const QStringList stale
      = dir.entryList({QStringLiteral("pinpix-kwin-*.js")}, QDir::Files);
  if (stale.isEmpty()) { return; }

  const auto   bus    = QDBusConnection::sessionBus();
  const qint64 ownPid = QCoreApplication::applicationPid();
  for (const QString& fileName : stale) {
    QString pidText = fileName;
    pidText.remove(QStringLiteral("pinpix-kwin-"))
        .remove(QStringLiteral(".js"));
    const qint64 pid = pidText.toLongLong();
    if (pid == ownPid || pid <= 0) { continue; }
    if (QFile::exists(QStringLiteral("/proc/%1").arg(pid))) {
      continue;  // Process is still alive (coexisting instance).
    }
    const QString pluginName = QStringLiteral("pinpix-%1").arg(pid);
    requestUnload(bus, pluginName);
    QFile::remove(dir.filePath(fileName));
    SS_INFO() << "[kwin] Requested cleanup of stale helper script:"
              << pluginName;
  }
}

void KWinBridge::Publish(const QString& json) {
  if (!m_scriptLoaded) { return; }
  QJsonParseError     parseError{};
  const QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8(), &parseError);
  if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
    SS_WARN() << "[kwin] Failed to parse snapshot JSON:"
              << parseError.errorString();
    return;
  }

  const auto windowList = doc.object().value(QStringLiteral("windows"));
  if (!windowList.isArray()) {
    SS_WARN() << "[kwin] Snapshot missing windows array";
    return;
  }
  const QJsonArray    array = windowList.toArray();
  QVector<WindowInfo> windows;
  windows.reserve(array.size());
  for (const QJsonValue& value : array) {
    const QJsonObject obj = value.toObject();
    WindowInfo        info;
    info.id    = obj.value(QStringLiteral("id")).toString();
    info.pid   = obj.value(QStringLiteral("pid")).toInt();
    info.appId = obj.value(QStringLiteral("appId")).toString();
    info.title = obj.value(QStringLiteral("title")).toString();
    info.frameGeometry
        = rectFromJson(obj.value(QStringLiteral("frame")).toObject());
    info.clientGeometry
        = rectFromJson(obj.value(QStringLiteral("client")).toObject());
    info.stackIndex = obj.value(QStringLiteral("stackIndex")).toInt(-1);
    info.active     = obj.value(QStringLiteral("active")).toBool();
    info.minimized  = obj.value(QStringLiteral("minimized")).toBool();
    info.normal     = obj.value(QStringLiteral("normal")).toBool();
    info.visible    = obj.value(QStringLiteral("visible")).toBool(true);
    info.excludedFromCapture
        = obj.value(QStringLiteral("excludedFromCapture")).toBool();
    info.captureOverlay = obj.value(QStringLiteral("captureOverlay")).toBool();
    if (info.id.isEmpty() || info.frameGeometry.isEmpty()) { continue; }
    windows.append(info);
  }

  const auto cursor = doc.object().value(QStringLiteral("cursor")).toObject();
  const auto x      = cursor.value(QStringLiteral("x"));
  const auto y      = cursor.value(QStringLiteral("y"));
  m_cursorPosition.reset();
  if (x.isDouble() && y.isDouble() && x.toDouble() == x.toInt()
      && y.toDouble() == y.toInt()) {
    m_cursorPosition.emplace(x.toInt(), y.toInt());
  }

  m_windows        = windows;
  m_lastSnapshotMs = QDateTime::currentMSecsSinceEpoch();
  m_snapshotAge.start();
  ++m_publishedCount;
  emit windowsChanged(
      doc.object().value(QStringLiteral("requestId")).toString());
}

QString KWinBridge::TakeCommand() {
  if (m_pendingCommand.isEmpty()) { return {}; }
  const auto json
      = QJsonDocument(m_pendingCommand).toJson(QJsonDocument::Compact);
  m_pendingCommand = QJsonObject{};
  return QString::fromUtf8(json);
}

}  // namespace pinpix
