#include "app/ActionRouter.h"

#include "i18n/I18n.h"
#include "util/Log.h"

#include <QElapsedTimer>
#include <QDir>
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLockFile>
#include <QPointer>
#include <QStandardPaths>
#include <QTextStream>
#include <QTimer>

#include <limits>
#include <memory>

namespace pinpix {

ActionRouter::ActionRouter(QObject* parent) : QObject(parent) {}

ActionRouter::~ActionRouter() {
  stopServer();
}

QVector<ActionSpec> ActionRouter::residentActions() {
  return {
      {QStringLiteral("pin-clipboard"),
       i18n::tr("Pin image, text, or color from clipboard")},
      {QStringLiteral("restore-pin"), i18n::tr("Reopen Recently Closed Pin")},
      {QStringLiteral("toggle-pins"), i18n::tr("Hide or show all pins")},
      {QStringLiteral("recover-pins"),
       i18n::tr("Exit click-through and show all pins")},
      {QStringLiteral("close-pins"), i18n::tr("Close All Pins")},
      {QStringLiteral("history"),
       i18n::tr("Browse screenshot history for this session")},
      {QStringLiteral("capture-delay"),
       i18n::tr("Capture after the configured delay in seconds")},
      {QStringLiteral("capture-quick-copy"),
       i18n::tr("Quick region select and copy to clipboard")},
      {QStringLiteral("custom-capture"),
       i18n::tr("Open Custom Capture & Presets Window")},
      {QStringLiteral("toggle-floating-ball"),
       i18n::tr("Show or hide the desktop Floating Ball")},
      {QStringLiteral("hide-selected-pins"),
       i18n::tr("Hide all multi-selected pins")},
      {QStringLiteral("clear-pin-history"),
       i18n::tr("Clear Closed Pin History")},
      {QStringLiteral("open-stitch"), i18n::tr("Open Free Collage Window")},
  };
}

QString ActionRouter::socketPath() {
  const auto key = QCryptographicHash::hash(QDir::homePath().toUtf8(),QCryptographicHash::Sha256).toHex().left(16);
  return QStringLiteral("PinPix-Windows-Preview-") + QString::fromLatin1(key);
}

bool ActionRouter::forwardAction(const QString& command) {
  if (!sendToExistingInstance(command)) { return false; }
  QTextStream(stdout) << "FORWARDED_TO_RUNNING_INSTANCE\n";
  return true;
}

bool ActionRouter::sendToExistingInstance(const QString& command) {
  QLocalSocket socket;
  socket.connectToServer(socketPath());
  if (!socket.waitForConnected(300)) { return false; }
  if (socket.write(command.toUtf8() + '\n') < 0) { return false; }
  while (socket.bytesToWrite() > 0) {
    if (!socket.waitForBytesWritten(500)) { return false; }
  }
  socket.disconnectFromServer();
  return true;
}

ActionRouter::ForwardResult ActionRouter::sendRecordToExistingInstance(
    const RecordingRequest& request,
    QString*                error) {
  if (error) { error->clear(); }
  QLocalSocket socket;
  socket.connectToServer(socketPath());
  if (!socket.waitForConnected(300)) { return ForwardResult::NoServer; }
  const QByteArray payload = encodeRecordCommand(request).toUtf8() + '\n';
  if (socket.write(payload) < 0) { return ForwardResult::NoServer; }
  while (socket.bytesToWrite() > 0) {
    if (!socket.waitForBytesWritten(500)) {
      socket.abort();
      if (error) {
        *error = i18n::tr(
            "Timed out sending recording request to the running instance; "
            "recording state is unconfirmed (not retried)");
      }
      return ForwardResult::Unconfirmed;
    }
  }
  constexpr qint64 kReplyTimeoutMs = 2000;
  QElapsedTimer    timer;
  timer.start();
  QByteArray response;
  bool       timedOut = false;
  while (response.indexOf('\n') < 0) {
    const qint64 remaining = kReplyTimeoutMs - timer.elapsed();
    if (remaining <= 0) {
      timedOut = true;
      break;
    }
    if (socket.bytesAvailable() <= 0
        && !socket.waitForReadyRead(int(remaining))) {
      if (socket.error() == QLocalSocket::SocketTimeoutError
          || timer.elapsed() >= kReplyTimeoutMs) {
        timedOut = true;
      }
      break;
    }
    response.append(socket.readAll());
    if (response.size() > 64 * 1024) { break; }
  }
  socket.disconnectFromServer();
  const qsizetype nl = response.indexOf('\n');
  if (nl >= 0) {
    const QString line = QString::fromUtf8(response.left(nl)).trimmed();
    if (line == QLatin1String("OK")) { return ForwardResult::Accepted; }
    if (line.startsWith(QLatin1String("ERR"))) {
      if (error) {
        const QString detail = line.mid(3).trimmed();
        *error = detail.isEmpty()
                     ? i18n::tr(
                           "Another recording is already in progress or "
                           "finishing")
                     : detail;
      }
      return ForwardResult::Rejected;
    }
    if (error) {
      *error = i18n::tr(
                   "Unexpected response from running instance (%1); recording "
                   "state is unconfirmed (not retried)")
                   .arg(line);
    }
    return ForwardResult::Unconfirmed;
  }
  if (error) {
    *error = timedOut
                 ? i18n::tr(
                       "Timed out waiting for confirmation from the running "
                       "instance; recording state is unconfirmed (not retried)")
                 : i18n::tr(
                       "Running instance closed the connection without "
                       "confirming (recording state is unconfirmed, or an "
                       "older PinPix instance is running); not starting a "
                       "second recording");
  }
  return ForwardResult::Unconfirmed;
}

QString ActionRouter::encodeRecordCommand(const RecordingRequest& request) {
  QJsonObject message{{QStringLiteral("command"), QStringLiteral("record")},
                      {QStringLiteral("seconds"), request.seconds},
                      {QStringLiteral("saveTo"), request.saveTo}};
  if (request.hasRect) {
    message.insert(QStringLiteral("rect"),
                   QJsonArray{request.rect.x(),
                              request.rect.y(),
                              request.rect.width(),
                              request.rect.height()});
  }
  return QString::fromUtf8(
      QJsonDocument(message).toJson(QJsonDocument::Compact));
}

bool ActionRouter::parseRecordCommand(const QString&    command,
                                      RecordingRequest* request) {
  if (!request) { return false; }
  if (command.startsWith(QLatin1Char('{'))) {
    const QJsonObject message
        = QJsonDocument::fromJson(command.toUtf8()).object();
    if (message.value(QStringLiteral("command")).toString()
        != QLatin1String("record")) {
      return false;
    }
    RecordingRequest parsed;
    parsed.saveTo  = message.value(QStringLiteral("saveTo")).toString();
    parsed.seconds = message.value(QStringLiteral("seconds")).toInt();
    if (parsed.seconds < 0
        || parsed.seconds > std::numeric_limits<int>::max() / 1000) {
      return false;
    }
    const QJsonArray rect = message.value(QStringLiteral("rect")).toArray();
    parsed.hasRect        = !rect.isEmpty();
    if (parsed.hasRect) {
      if (rect.size() != 4) { return false; }
      parsed.rect = QRectF(rect.at(0).toDouble(),
                           rect.at(1).toDouble(),
                           rect.at(2).toDouble(),
                           rect.at(3).toDouble());
      if (!parsed.rect.isValid()) { return false; }
    }
    *request = parsed;
    return true;
  }
  if (command.startsWith(QLatin1String("record-rect "))) {
    const QStringList parts = command.mid(12).split(QLatin1Char(','));
    if (parts.size() != 4) { return false; }
    RecordingRequest parsed;
    parsed.hasRect = true;
    parsed.rect    = QRectF(parts.at(0).toDouble(),
                            parts.at(1).toDouble(),
                            parts.at(2).toDouble(),
                            parts.at(3).toDouble());
    if (!parsed.rect.isValid()) { return false; }
    *request = parsed;
    return true;
  }
  return false;
}

bool ActionRouter::startServer() {
  auto lock
      = std::make_unique<QLockFile>(QDir::temp().filePath(socketPath() + QStringLiteral(".lock")));
  if (!lock->tryLock(0)) {
    SS_WARN() << "[app] another instance already holds the service lock";
    return false;
  }
  QLocalServer::removeServer(socketPath());
  m_server = new QLocalServer(this);
  m_server->setSocketOptions(QLocalServer::UserAccessOption);
  if (!m_server->listen(socketPath())) {
    SS_WARN() << "[app] failed to listen on" << socketPath()
              << m_server->errorString();
    delete m_server;
    m_server = nullptr;
    return false;
  }
  m_instanceLock = std::move(lock);
  connect(m_server, &QLocalServer::newConnection, this, [this]() {
    while (m_server && m_server->hasPendingConnections()) {
      QLocalSocket*                socket = m_server->nextPendingConnection();
      const QPointer<QLocalSocket> guardedSocket(socket);
      const auto                   buffer  = std::make_shared<QByteArray>();
      const auto                   handled = std::make_shared<bool>(false);
      const auto receive = [this, guardedSocket, buffer, handled](bool closed) {
        if (*handled || !guardedSocket) { return; }
        buffer->append(guardedSocket->readAll());
        if (buffer->size() > 1024 * 1024) {
          *handled = true;
          guardedSocket->abort();
          return;
        }
        const qsizetype end = buffer->indexOf('\n');
        if (end < 0 && !closed) { return; }
        *handled = true;
        const QString command
            = QString::fromUtf8(end >= 0 ? buffer->left(end) : *buffer)
                  .trimmed();
        buffer->clear();
        bool shouldDispatch = !command.isEmpty();
        if (shouldDispatch) {
          RecordingRequest parsed;
          if (parseRecordCommand(command, &parsed)) {
            QString    rejectError;
            const bool accepted
                = !m_recordValidator || m_recordValidator(parsed, &rejectError);
            if (!accepted) {
              shouldDispatch         = false;
              const QByteArray reply = QByteArrayLiteral("ERR ")
                                       + rejectError.simplified().toUtf8()
                                       + '\n';
              if (guardedSocket->state() == QLocalSocket::ConnectedState) {
                guardedSocket->write(reply);
                guardedSocket->flush();
              }
            } else if (guardedSocket->state() == QLocalSocket::ConnectedState) {
              guardedSocket->write("OK\n");
              guardedSocket->flush();
            }
          }
        }
        // Disconnect before asynchronously dispatching: dispatch() may enter a
        // nested event loop (e.g. KWin snapshot or first-frame recording wait),
        // during which peer disconnect triggers deleteLater() on the socket.
        // Never touch the socket after dispatch().
        if (guardedSocket->state() != QLocalSocket::UnconnectedState) {
          guardedSocket->disconnectFromServer();
        }
        if (shouldDispatch) {
          const QPointer<ActionRouter> self(this);
          QTimer::singleShot(0, this, [self, command]() {
            if (self) { self->dispatch(command); }
          });
        }
      };
      connect(socket, &QLocalSocket::readyRead, this, [receive]() {
        receive(false);
      });
      connect(socket, &QLocalSocket::disconnected, this, [receive]() {
        receive(true);
      });
      connect(socket,
              &QLocalSocket::disconnected,
              socket,
              &QObject::deleteLater);
      if (socket->bytesAvailable() > 0) { receive(false); }
    }
  });
  return true;
}

void ActionRouter::stopServer() {
  if (m_server) {
    m_server->close();
    delete m_server;
    m_server = nullptr;
    QLocalServer::removeServer(socketPath());
  }
  m_instanceLock.reset();
}

bool ActionRouter::isListening() const {
  return m_server && m_server->isListening();
}

void ActionRouter::dispatch(const QString& command) {
  SS_INFO() << "[app] received inter-instance command:" << command;
  RecordingRequest request;
  if (parseRecordCommand(command, &request)) {
    emit recordRequested(request);
    return;
  }
  if (command.startsWith(QLatin1Char('{'))
      || command.startsWith(QLatin1String("record-rect "))) {
    return;
  }
  emit actionTriggered(command);
}

}  // namespace pinpix
