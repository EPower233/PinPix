// Unified action routing and single-instance IPC shared by CLI, tray, global
// hotkeys, and instance forwarding.
#pragma once

#include <QMetaType>
#include <QObject>
#include <QRectF>
#include <QString>
#include <QVector>

#include <functional>
#include <memory>

class QLocalServer;
class QLockFile;

namespace pinpix {

struct RecordingRequest {
  bool    hasRect = false;
  QRectF  rect;
  QString saveTo;
  int     seconds          = 0;
  bool    quitWhenFinished = false;
};

struct ActionSpec {
  QString id;
  QString description;
};

class ActionRouter : public QObject {
  Q_OBJECT

public:
  enum class ForwardResult { NoServer, Accepted, Rejected, Unconfirmed };

  using RecordValidator
      = std::function<bool(const RecordingRequest&, QString* error)>;

  explicit ActionRouter(QObject* parent = nullptr);
  ~ActionRouter() override;

  /// Resident actions eligible for single-instance forwarding (single source of
  /// truth shared with main.cpp).
  static QVector<ActionSpec> residentActions();

  static QString       socketPath();
  static bool          sendToExistingInstance(const QString& command);
  static ForwardResult sendRecordToExistingInstance(
      const RecordingRequest& request,
      QString*                error = nullptr);
  static bool    forwardAction(const QString& command);
  static QString encodeRecordCommand(const RecordingRequest& request);
  static bool    parseRecordCommand(const QString&    command,
                                    RecordingRequest* request);

  /// Optional synchronous guard checked on incoming IPC record requests before
  /// accepting and queuing dispatch(). Must be non-blocking (no nested loops).
  void setRecordValidator(RecordValidator validator) {
    m_recordValidator = std::move(validator);
  }

  bool          startServer();
  void          stopServer();
  bool          isListening() const;
  QLocalServer* server() const { return m_server; }

  /// Parse and dispatch a single command from the local socket, tray menu, or
  /// launch arguments.
  void dispatch(const QString& command);

signals:
  void actionTriggered(const QString& action);
  void recordRequested(const pinpix::RecordingRequest& request);

private:
  QLocalServer*              m_server = nullptr;
  std::unique_ptr<QLockFile> m_instanceLock;
  RecordValidator            m_recordValidator;
};

}  // namespace pinpix

Q_DECLARE_METATYPE(pinpix::RecordingRequest)
