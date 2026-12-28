#include "app/ActionRouter.h"

#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QLocalServer>
#include <QLocalSocket>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest>

#include <atomic>
#include <thread>

namespace pinpix {

class TestActionRouter final : public QObject {
  Q_OBJECT

private slots:
  void initTestCase() {
    QVERIFY(m_runtime.isValid());
    QVERIFY(QFile::setPermissions(
        m_runtime.path(),
        QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
    qputenv("XDG_RUNTIME_DIR", m_runtime.path().toUtf8());
  }

  void recordCommandRoundTrip() {
    RecordingRequest src;
    src.hasRect = true;
    src.rect    = QRectF(12, 34, 640, 480);
    src.seconds = 9;
    src.saveTo  = QStringLiteral("/tmp/demo clip.mp4");

    const QString    encoded = ActionRouter::encodeRecordCommand(src);
    RecordingRequest decoded;
    QVERIFY(ActionRouter::parseRecordCommand(encoded, &decoded));
    QVERIFY(decoded.hasRect);
    QCOMPARE(decoded.rect, src.rect);
    QCOMPARE(decoded.seconds, 9);
    QCOMPARE(decoded.saveTo, src.saveTo);

    RecordingRequest legacy;
    QVERIFY(ActionRouter::parseRecordCommand(
        QStringLiteral("record-rect 1,2,300,200"),
        &legacy));
    QVERIFY(legacy.hasRect);
    QCOMPARE(legacy.rect, QRectF(1, 2, 300, 200));

    RecordingRequest bad;
    QVERIFY(!ActionRouter::parseRecordCommand(
        QStringLiteral("{\"command\":\"other\"}"),
        &bad));
    QVERIFY(!ActionRouter::parseRecordCommand(
        QStringLiteral("{\"command\":\"record\",\"seconds\":-1}"),
        &bad));
    QVERIFY(!ActionRouter::parseRecordCommand(
        QStringLiteral("{\"command\":\"record\",\"rect\":[1,2]}"),
        &bad));
  }

  void dispatchesActionsAndLockPreventsSecondServer() {
    ActionRouter first;
    QVERIFY(first.startServer());
    QVERIFY(first.isListening());

    ActionRouter second;
    QVERIFY(!second.startServer());
    QVERIFY(!second.isListening());

    QSignalSpy actions(&first, &ActionRouter::actionTriggered);
    QSignalSpy records(&first, &ActionRouter::recordRequested);

    QVERIFY(
        ActionRouter::sendToExistingInstance(QStringLiteral("pin-clipboard")));
    QTRY_COMPARE(actions.count(), 1);
    QCOMPARE(actions.first().first().toString(),
             QStringLiteral("pin-clipboard"));

    RecordingRequest req;
    req.hasRect = true;
    req.rect    = QRectF(5, 6, 70, 80);
    req.seconds = 2;
    QVERIFY(ActionRouter::sendToExistingInstance(
        ActionRouter::encodeRecordCommand(req)));
    QTRY_COMPARE(records.count(), 1);
    QCOMPARE(records.first().first().value<RecordingRequest>().rect, req.rect);
  }

  void forwardedCommandsSurviveNestedEventLoopAndSocketDeletion() {
    ActionRouter router;
    QVERIFY(router.startServer());

    QStringList               receivedActions;
    QVector<RecordingRequest> receivedRecords;
    auto                      spinNestedLoop = []() {
      QEventLoop nested;
      QTimer::singleShot(40, &nested, &QEventLoop::quit);
      nested.exec();
    };
    connect(&router,
            &ActionRouter::actionTriggered,
            this,
            [&](const QString& action) {
              spinNestedLoop();
              receivedActions.append(action);
            });
    connect(&router,
            &ActionRouter::recordRequested,
            this,
            [&](const RecordingRequest& req) {
              spinNestedLoop();
              receivedRecords.append(req);
            });

    // Simulate a CLI client sending capture/record and disconnecting
    // immediately while the receiver enters a nested event loop
    QVERIFY(ActionRouter::sendToExistingInstance(QStringLiteral("capture")));
    QTRY_COMPARE(receivedActions.size(), 1);
    QCOMPARE(receivedActions.first(), QStringLiteral("capture"));

    RecordingRequest req;
    req.hasRect = true;
    req.rect    = QRectF(1200, 211, 512, 424);
    req.seconds = 2;
    req.saveTo  = QStringLiteral("/tmp/pinpix-qa.gif");
    QVERIFY(ActionRouter::sendToExistingInstance(
        ActionRouter::encodeRecordCommand(req)));
    QTRY_COMPARE(receivedRecords.size(), 1);
    QCOMPARE(receivedRecords.first().rect, req.rect);

    // Daemon remains alive after forwarding, continuing to dispatch subsequent
    // commands
    QVERIFY(router.isListening());
    QVERIFY(
        ActionRouter::sendToExistingInstance(QStringLiteral("pin-clipboard")));
    QTRY_COMPARE(receivedActions.size(), 2);
    QCOMPARE(receivedActions.last(), QStringLiteral("pin-clipboard"));
  }

  void recordValidatorRejectsConcurrentRequestSynchronously() {
    ActionRouter router;
    bool         busy = true;
    router.setRecordValidator([&](const RecordingRequest&, QString* error) {
      if (busy) {
        if (error) {
          *error = QStringLiteral(
              "Another recording is already in progress or finishing");
        }
        return false;
      }
      return true;
    });
    QVERIFY(router.startServer());

    QSignalSpy       records(&router, &ActionRouter::recordRequested);
    RecordingRequest req;
    req.hasRect = true;
    req.rect    = QRectF(10, 20, 300, 200);
    req.seconds = 2;
    req.saveTo  = QStringLiteral("/tmp/second.mp4");

    auto sendFromThread = [](const RecordingRequest& r, QString* outErr) {
      std::atomic<bool>           done{false};
      ActionRouter::ForwardResult result
          = ActionRouter::ForwardResult::NoServer;
      QString       errLocal;
      std::thread   client([&]() {
        result = ActionRouter::sendRecordToExistingInstance(r, &errLocal);
        done.store(true);
      });
      QElapsedTimer timer;
      timer.start();
      while (!done.load() && timer.elapsed() < 5000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(5);
      }
      client.join();
      if (outErr) { *outErr = errLocal; }
      return result;
    };

    QString err;
    QCOMPARE(sendFromThread(req, &err), ActionRouter::ForwardResult::Rejected);
    QVERIFY(err.contains(QStringLiteral("already in progress")));
    QTest::qWait(50);
    QCOMPARE(records.count(), 0);

    busy = false;
    err.clear();
    QCOMPARE(sendFromThread(req, &err), ActionRouter::ForwardResult::Accepted);
    QVERIFY(err.isEmpty());
    QTRY_COMPARE(records.count(), 1);
    QCOMPARE(records.first().first().value<RecordingRequest>().saveTo,
             req.saveTo);
    router.stopServer();

    // R2-02 regression: only an explicit newline-terminated "OK\n" counts as
    // Accepted. Silent peer EOF (older version / crash), truncated response, or
    // timeout (stalled peer) must return Unconfirmed rather than Accepted.
    auto runRawServerCase = [&](const QByteArray&           replyBytes,
                                bool                        closeImmediately,
                                ActionRouter::ForwardResult expected) {
      QLocalServer::removeServer(ActionRouter::socketPath());
      QLocalServer raw;
      QVERIFY(raw.listen(ActionRouter::socketPath()));
      QVector<QLocalSocket*> heldSockets;
      connect(&raw, &QLocalServer::newConnection, this, [&]() {
        while (auto* sock = raw.nextPendingConnection()) {
          heldSockets.append(sock);
          connect(sock,
                  &QLocalSocket::readyRead,
                  this,
                  [sock, replyBytes, closeImmediately]() {
                    (void)sock->readAll();
                    if (!replyBytes.isEmpty()) {
                      sock->write(replyBytes);
                      sock->flush();
                    }
                    if (closeImmediately) { sock->disconnectFromServer(); }
                  });
        }
      });
      QString rawErr;
      QCOMPARE(sendFromThread(req, &rawErr), expected);
      if (expected == ActionRouter::ForwardResult::Unconfirmed) {
        QVERIFY(!rawErr.isEmpty());
      }
      for (QLocalSocket* s : heldSockets) { s->abort(); }
      raw.close();
      QLocalServer::removeServer(ActionRouter::socketPath());
    };

    runRawServerCase(QByteArray(),
                     /*closeImmediately=*/true,
                     ActionRouter::ForwardResult::Unconfirmed);
    runRawServerCase(QByteArrayLiteral("OK"),
                     /*closeImmediately=*/true,
                     ActionRouter::ForwardResult::Unconfirmed);
    runRawServerCase(QByteArray(),
                     /*closeImmediately=*/false,
                     ActionRouter::ForwardResult::Unconfirmed);
    runRawServerCase(QByteArrayLiteral("OK\n"),
                     /*closeImmediately=*/true,
                     ActionRouter::ForwardResult::Accepted);
  }

private:
  QTemporaryDir m_runtime;
};

}  // namespace pinpix

QTEST_MAIN(pinpix::TestActionRouter)
#include "TestActionRouter.moc"
