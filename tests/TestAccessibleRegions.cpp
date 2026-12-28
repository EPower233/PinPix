#include "backend/AccessibleRegions.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusVirtualObject>
#include <QEventLoop>
#include <QFutureWatcher>
#include <QProcess>
#include <QStandardPaths>
#include <QTimer>
#include <QtConcurrent/QtConcurrentRun>
#include <QtTest>

namespace pinpix {
using namespace Qt::StringLiterals;
using Reference = std::pair<QString, QDBusObjectPath>;

class FakeTree final : public QDBusVirtualObject {
public:
  const QString base = u"/org/a11y/atspi/accessible/"_s;
  QString       service;
  bool          enabled         = true;
  bool          duplicateApp    = false;
  bool          multipleWindows = false;
  bool          screenOnly      = false;
  bool          badParent       = false;
  bool          cycle           = false;
  int           delay           = 0;
  int           calls           = 0;
  int           appCalls        = 0;
  int           unexpected      = 0;
  QRect         top{0, 0, 300, 200};
  QRect         leaf{12, 18, 40, 20};
  QRect         panel{5, 10, 130, 90};
  QVariantList  hit;

  Reference ref(const QString& name) const {
    return {service, QDBusObjectPath(base + name)};
  }
  QString introspect(const QString&) const override { return {}; }

  bool handleMessage(const QDBusMessage&    msg,
                     const QDBusConnection& bus) override {
    ++calls;
    const auto args        = msg.arguments();
    const bool application = bus.baseService() == service;
    if (application) { ++appCalls; }
    const auto send = [&](const QVariant& v) {
      msg.setDelayedReply(true);
      QTimer::singleShot(
          delay,
          this,
          [bus, reply = msg.createReply(QVariantList{v})] { bus.send(reply); });
      return true;
    };
    const bool get = msg.interface() == u"org.freedesktop.DBus.Properties"_s
                     && msg.member() == u"Get"_s;
    if (get && msg.path() == u"/org/a11y/bus"_s
        && args == QVariantList{u"org.a11y.Status"_s, u"IsEnabled"_s}) {
      return send(QVariant::fromValue(QDBusVariant(enabled)));
    }
    if (msg.interface() == u"org.a11y.atspi.Accessible"_s
        && msg.member() == u"GetChildren"_s && msg.path() == base + u"root"_s) {
      QList<Reference> list{ref(application ? u"window"_s : u"root"_s)};
      if (application && multipleWindows) { list.append(ref(u"other"_s)); }
      if (!application && duplicateApp) { list.append(ref(u"root"_s)); }
      return send(QVariant::fromValue(list));
    }
    if (application && msg.interface() == u"org.a11y.atspi.Component"_s) {
      if (msg.member() == u"GetExtents"_s && msg.signature() == u"u"_s) {
        if (screenOnly && args.first().toUInt() == 1) { return send(QRect()); }
        if (msg.path() == base + u"window"_s) { return send(top); }
        if (msg.path() == base + u"leaf"_s) {
          return send(leaf.translated(top.topLeft()));
        }
        if (msg.path() == base + u"panel"_s) {
          return send(panel.translated(top.topLeft()));
        }
      }
      if (msg.member() == u"GetAccessibleAtPoint"_s
          && msg.path() == base + u"window"_s && msg.signature() == u"iiu"_s) {
        hit = args;
        return send(QVariant::fromValue(ref(u"leaf"_s)));
      }
    }
    if (application && get
        && args == QVariantList{u"org.a11y.atspi.Accessible"_s, u"Parent"_s}) {
      auto parent
          = ref(msg.path() == base + u"leaf"_s ? u"panel"_s : u"window"_s);
      if (badParent) { parent.first = u":1.999999"_s; }
      if (cycle) { parent = ref(u"leaf"_s); }
      return send(
          QVariant::fromValue(QDBusVariant(QVariant::fromValue(parent))));
    }
    ++unexpected;
    return false;
  }
};

class TestAccessibleRegions final : public QObject {
  Q_OBJECT
  QProcess      daemon;
  FakeTree      tree;
  WindowInfo    window;
  const QPointF point{-378.5, 77.5};

  QVector<QRectF> query(int budget = 1500) {
    // The synchronous query runs on a worker thread; the main thread serves the
    // mock D-Bus requests.
    QFutureWatcher<QVector<QRectF>> watcher;
    QEventLoop                      loop;
    connect(&watcher, &QFutureWatcherBase::finished, &loop, &QEventLoop::quit);
    watcher.setFuture(
        QtConcurrent::run(accessibleRegionsAt, window, point, budget));
    loop.exec();
    return watcher.result();
  }

private slots:
  void initTestCase() {
    // Never register on or query the real user desktop session when running
    // tests directly.
    if (QStandardPaths::findExecutable(u"dbus-daemon"_s).isEmpty()) {
      QSKIP("dbus-daemon is required for this private bus test");
    }
    daemon.start(u"dbus-daemon"_s,
                 {u"--session"_s, u"--nofork"_s, u"--print-address=1"_s});
    QVERIFY(daemon.waitForReadyRead(3000));
    const auto address = daemon.readLine().trimmed();
    QVERIFY(!address.isEmpty());
    QVERIFY(qputenv("DBUS_SESSION_BUS_ADDRESS", address));
    qDBusRegisterMetaType<Reference>();
    qDBusRegisterMetaType<QList<Reference>>();
    const auto uri = QString::fromUtf8(address);
    QVERIFY(QDBusConnection::connectToBus(uri, u"a11y"_s).isConnected());
    auto service = QDBusConnection::connectToBus(uri, u"fake-app"_s);
    tree.service = service.baseService();
    QVERIFY(service.registerVirtualObject(u"/org/a11y"_s,
                                          &tree,
                                          QDBusConnection::SubPath));
    auto registry = QDBusConnection::connectToBus(uri, u"fake-registry"_s);
    QVERIFY(registry.registerService(u"org.a11y.Bus"_s));
    QVERIFY(registry.registerService(u"org.a11y.atspi.Registry"_s));
    QVERIFY(registry.registerVirtualObject(u"/org/a11y"_s,
                                           &tree,
                                           QDBusConnection::SubPath));
  }

  void cleanupTestCase() {
    if (daemon.state() != QProcess::NotRunning) {
      daemon.terminate();
      QVERIFY(daemon.waitForFinished(3000));
    }
  }

  void init() {
    window                = WindowInfo{};
    window.id             = u"fake"_s;
    window.pid            = int(QCoreApplication::applicationPid());
    window.frameGeometry  = QRectF(-402.25, 30.5, 304, 222);
    window.clientGeometry = QRectF(-400.25, 50.5, 300, 200);
    tree.enabled          = true;
    tree.duplicateApp = tree.multipleWindows = tree.screenOnly = false;
    tree.badParent = tree.cycle = false;
    tree.delay = tree.calls = tree.appCalls = tree.unexpected = 0;
    tree.top   = QRect(0, 0, 300, 200);
    tree.leaf  = QRect(12, 18, 40, 20);
    tree.panel = QRect(5, 10, 130, 90);
    tree.hit.clear();
  }

  void cleanup() { QCOMPARE(tree.unexpected, 0); }

  void coordinates_data() {
    QTest::addColumn<bool>("screen");
    QTest::addColumn<bool>("frame");
    QTest::newRow("client-relative") << false << false;
    QTest::newRow("frame-relative") << false << true;
    QTest::newRow("screen-negative") << true << false;
  }

  void coordinates() {
    QFETCH(bool, screen);
    QFETCH(bool, frame);
    const auto actual = frame ? window.frameGeometry : window.clientGeometry;
    tree.screenOnly   = screen;
    tree.top
        = QRect(screen ? QPoint(-400, 51) : QPoint(), actual.size().toSize());
    if (frame) {
      tree.leaf.translate(2, 20);
      tree.panel.translate(2, 20);
    }
    const QVector<QRectF> expected{QRectF(-388.25, 68.5, 40, 20),
                                   QRectF(-395.25, 60.5, 130, 90)};
    QCOMPARE(query(), expected);
    const QVariantList hit{screen ? -379 : (frame ? 23 : 21),
                           screen ? 78 : (frame ? 47 : 27),
                           screen ? 0u : 1u};
    QCOMPARE(tree.hit, hit);
  }

  void neverReadsUnmatchedApplications() {
    window.minimized = true;
    QVERIFY(query().isEmpty());
    window.minimized = false;
    QVERIFY(query(0).isEmpty());
    QCOMPARE(tree.calls, 0);
    tree.enabled = false;
    QVERIFY(query().isEmpty());
    QCOMPARE(tree.calls, 1);
    tree.enabled = true;
    ++window.pid;
    QVERIFY(query().isEmpty());
    --window.pid;
    tree.duplicateApp = true;
    QVERIFY(query().isEmpty());
    QCOMPARE(tree.appCalls, 0);
  }

  void rejectsAmbiguityAndForeignReferences() {
    tree.multipleWindows = true;
    QVERIFY(query().isEmpty());
    tree.multipleWindows = false;
    tree.top.setWidth(600);
    QVERIFY(query().isEmpty());
    QVERIFY(tree.hit.isEmpty());
    tree.top.setWidth(300);
    tree.badParent = true;
    QVERIFY(query().isEmpty());
    tree.badParent = false;
    tree.cycle     = true;
    QVERIFY(query().isEmpty());
  }

  void clipsAndDeduplicates() {
    tree.panel = tree.leaf = QRect(-4, 10, 60, 50);
    QCOMPARE(query(), QVector<QRectF>{QRectF(-400.25, 60.5, 56, 50)});
    tree.panel = QRect(10, 10, 80, 50);
    const QVector<QRectF> clipped{QRectF(-390.25, 60.5, 46, 50),
                                  QRectF(-390.25, 60.5, 80, 50)};
    QCOMPARE(query(), clipped);
    tree.panel = tree.leaf = tree.top;
    QVERIFY(query().isEmpty());
    tree.panel = QRect(0, 0, 60, 60);
    tree.leaf  = QRect(80, 80, 20, 20);
    QVERIFY(query().isEmpty());
  }

  void oneDeadlineForAllCalls() {
    tree.delay = 40;
    QElapsedTimer elapsed;
    elapsed.start();
    QVERIFY(query(110).isEmpty());
    QVERIFY(tree.calls > 0 && tree.calls <= 3);
    QVERIFY(elapsed.elapsed() < 500);
  }
};

}  // namespace pinpix

QTEST_GUILESS_MAIN(pinpix::TestAccessibleRegions)
#include "TestAccessibleRegions.moc"
