#include "overlay/SmartSelection.h"

#include <QMutex>
#include <QSemaphore>
#include <QThreadPool>
#include <QtTest>

#include <atomic>
#include <memory>

namespace pinpix {
namespace {
using Kind = SmartSelection::Kind;
const QRect  output(-1200, 140, 600, 400);
const QRect  screen(QPoint(), output.size());
const QRect  frame(36, 30, 350, 250);
const QRect  client(40, 55, 342, 221);
const QRect  panel(70, 70, 180, 120);
const QRect  button(95, 85, 65, 29);
const QPoint cursor(110, 95);

WindowInfo target() {
  WindowInfo w;
  w.id             = QStringLiteral("target");
  w.pid            = 101;
  w.frameGeometry  = frame.translated(output.topLeft());
  w.clientGeometry = client.translated(output.topLeft());
  return w;
}

QImage image() {
  QImage result(output.size(), QImage::Format_RGB32);
  result.fill(Qt::black);
  return result;
}

SmartSelection::Detect fixedRegions(QVector<QRect> regions) {
  return [regions](const QImage&, QPoint, const QRect&) { return regions; };
}

QVector<QRectF> noControls(const WindowInfo&, QPointF, int) {
  return {};
}

// Block only the first query. All call records are mutex-protected and QtTest
// assertions run on the main thread only.
struct Gate {
  QSemaphore      resume;
  QMutex          lock;
  QVector<QPoint> calls;

  QRect visit(QPoint pt) {
    bool first;
    {
      QMutexLocker guard(&lock);
      calls.append(pt);
      first = calls.size() == 1;
    }
    if (first) { resume.acquire(); }
    // Both rects contain the initial and final positions so geometry filtering
    // cannot mask stale results.
    return first ? panel : button;
  }

  QVector<QPoint> points() {
    QMutexLocker guard(&lock);
    return calls;
  }
};
}  // namespace

class TestSmartSelection final : public QObject {
  Q_OBJECT

private slots:
  void modesAndFallbacks() {
    SmartSelection model(nullptr, fixedRegions({button}), noControls);
    model.begin(image(), output, {target()}, {0, 0, false});
    model.move(cursor);
    QCOMPARE(model.count(), 0);
    QVERIFY(!model.window().isValid());

    model.begin(image(), output, {target()}, {1, 0, false});
    model.move(cursor);
    QCOMPARE(model.count(), 1);
    QCOMPARE(model.current().kind, Kind::Window);
    QCOMPARE(model.current().rect, frame);
    model.toggleMode();
    QCOMPARE(model.mode(), 2);
    QTRY_COMPARE(model.current().rect, button);
    QCOMPARE(model.count(), 4);
    model.toggleMode();
    QCOMPARE(model.mode(), 1);
    QCOMPARE(model.count(), 1);
    QCOMPARE(model.current().rect, frame);
    model.move(QPoint(-1, cursor.y()));
    QCOMPARE(model.count(), 0);
    QVERIFY(!model.window().isValid());

    model.begin(image(), output, {}, {2, 0, false});
    model.move(cursor);
    QTRY_COMPARE(model.count(), 2);
    QCOMPARE(model.current().kind, Kind::Element);
    QCOMPARE(model.candidates().last().kind, Kind::Screen);
    QCOMPARE(model.candidates().last().rect, screen);
    model.begin({}, output, {target()}, {2, 0, true});
    model.move(cursor);
    QCOMPARE(model.count(), 1);
    QCOMPARE(model.current().kind, Kind::Window);
    model.toggleMode();
    QCOMPARE(model.mode(), 2);
  }

  void mergesLocalAndGlobalResults() {
    // Prefer widget geometry on near-duplicates; output origin is negative and
    // widget rect has fractional coords.
    auto           badArguments = std::make_shared<std::atomic_bool>(false);
    SmartSelection model(
        nullptr,
        [badArguments](const QImage& source, QPoint pt, const QRect& bounds) {
          if (source.size() != output.size() || pt != cursor
              || bounds != client) {
            badArguments->store(true);
          }
          return QVector<QRect>{panel,
                                button,
                                panel,
                                QRect(1, 1, 5, 5),
                                QRect(90, 75, 45, 58),
                                frame};
        },
        [badArguments](const WindowInfo& w, QPointF global, int timeout) {
          if (w.id != target().id || w.pid != target().pid || timeout <= 0
              || global != QPointF(output.topLeft() + cursor)) {
            badArguments->store(true);
          }
          return QVector<QRectF>{QRectF(-1105.75, 225.5, 64, 28),
                                 QRectF(20, 30, 60, 40),
                                 w.frameGeometry};
        });
    model.begin(image(), output, {target()}, {2, 4, true});
    model.move(cursor);
    QTRY_COMPARE(model.current().rect, QRect(90, 81, 73, 37));
    QTRY_COMPARE(model.count(), 5);
    QVERIFY(!badArguments->load());
    const auto chain = model.candidates();
    QCOMPARE(chain[0].kind, Kind::Element);
    QCOMPARE(chain[1].kind, Kind::Element);
    QCOMPARE(chain[1].rect, QRect(66, 66, 188, 128));
    QCOMPARE(chain[2].kind, Kind::Client);
    QCOMPARE(chain[2].rect, client);
    QCOMPARE(chain[3].kind, Kind::Window);
    QCOMPARE(chain[3].rect, frame);
    QCOMPARE(chain[4].kind, Kind::Screen);
    QCOMPARE(chain[4].rect, screen);
  }

  void margins_data() {
    QTest::addColumn<int>("pad");
    QTest::addColumn<QRect>("region");
    QTest::addColumn<QRect>("expected");
    QTest::newRow("clips-to-client")
        << 10 << QRect(41, 56, 72, 60) << QRect(40, 55, 83, 71);
    QTest::newRow("inset") << -4 << button << QRect(99, 89, 57, 21);
    QTest::newRow("upper-limit") << 77 << button << QRect(47, 55, 161, 107);
    // Insetting makes width/height negative; QRect::intersected must not invert
    // into a larger widget.
    QTest::newRow("collapsed-child")
        << -99 << QRect(107, 91, 8, 8) << QRect(74, 84, 212, 152);
  }

  void margins() {
    QFETCH(int, pad);
    QFETCH(QRect, region);
    QFETCH(QRect, expected);
    SmartSelection model(nullptr,
                         fixedRegions({region, QRect(50, 60, 260, 200)}),
                         noControls);
    model.begin(image(), output, {target()}, {2, pad, false});
    model.move(cursor);
    QTRY_COMPARE(model.current().rect, expected);
    QCOMPARE(model.current().kind, Kind::Element);
    for (const auto& c : model.candidates()) {
      QVERIFY(c.rect.contains(cursor));
      if (c.kind == Kind::Element) { QVERIFY(client.contains(c.rect)); }
    }
  }

  void holdsChosenParentAndPrunesStaleChildren() {
    auto           calls = std::make_shared<std::atomic_int>(0);
    SmartSelection model(
        nullptr,
        [calls](const QImage&, QPoint, const QRect&) {
          ++*calls;
          return QVector<QRect>{panel, button};
        },
        noControls);
    model.begin(image(), output, {target()}, {});
    model.move(cursor);
    QTRY_COMPARE(model.count(), 5);
    model.step(-1);
    QCOMPARE(model.index(), 0);
    model.step(1);
    QCOMPARE(model.index(), 1);
    QCOMPARE(model.current().rect, panel);
    model.move(QPoint(220, 130));
    QCOMPARE(model.count(), 4);
    QCOMPARE(model.index(), 0);
    QCOMPARE(model.current().rect, panel);
    model.move(cursor);
    QTest::qWait(40);
    QCOMPARE(calls->load(), 1);
    QCOMPARE(model.current().rect, panel);
    model.step(100);
    QCOMPARE(model.current().kind, Kind::Screen);
    model.step(-1);
    QCOMPARE(model.current().kind, Kind::Window);
    model.step(-1);
    QCOMPARE(model.current().kind, Kind::Client);
    model.step(-100);
    QCOMPARE(model.current().rect, panel);
    model.move(QPoint(300, 210));
    QCOMPARE(model.current().kind, Kind::Window);
    QTRY_COMPARE(calls->load(), 2);
  }

  void screenSelectionCrossesOverlappingWindows() {
    auto front          = target();
    front.id            = QStringLiteral("front");
    front.stackIndex    = 2;
    front.pid           = 102;
    front.frameGeometry = QRect(125, 45, 170, 180).translated(output.topLeft());
    front.clientGeometry
        = QRect(130, 72, 160, 149).translated(output.topLeft());
    const QRect    newButton(132, 80, 70, 42);
    SmartSelection model(nullptr,
                         fixedRegions({button, newButton}),
                         noControls);
    model.begin(image(), output, {target(), front}, {});
    model.move(cursor);
    QTRY_COMPARE(model.current().rect, button);
    model.step(100);
    QCOMPARE(model.current().kind, Kind::Screen);
    // Pointer still lies inside the old button, which is now occluded by a
    // higher window.
    model.move(QPoint(145, 95));
    QCOMPARE(model.current().kind, Kind::Screen);
    QCOMPARE(model.count(), 1);
    model.step(-1);
    QTRY_COMPARE(model.current().rect, newButton);
    QCOMPARE(model.window().id, front.id);
  }

  void inspectionPolicy_data() {
    QTest::addColumn<bool>("optIn");
    QTest::addColumn<int>("pid");
    QTest::addColumn<int>("otherPid");
    QTest::addColumn<bool>("onTitle");
    QTest::addColumn<int>("expectedCalls");
    QTest::newRow("disabled") << false << 101 << 102 << false << 0;
    QTest::newRow("unknown-pid") << true << 0 << 102 << false << 0;
    QTest::newRow("two-windows-same-process")
        << true << 101 << 101 << false << 0;
    QTest::newRow("decoration") << true << 101 << 102 << true << 0;
    QTest::newRow("different-processes") << true << 101 << 102 << false << 1;
  }

  void inspectionPolicy() {
    QFETCH(bool, optIn);
    QFETCH(int, pid);
    QFETCH(int, otherPid);
    QFETCH(bool, onTitle);
    QFETCH(int, expectedCalls);
    auto w               = target();
    auto other           = target();
    w.pid                = pid;
    other.id             = QStringLiteral("other");
    other.pid            = otherPid;
    other.stackIndex     = 1;
    w.stackIndex         = 2;
    auto           calls = std::make_shared<std::atomic_int>(0);
    SmartSelection model(nullptr,
                         fixedRegions({}),
                         [calls](const WindowInfo&, QPointF, int) {
                           ++*calls;
                           return QVector<QRectF>{};
                         });
    model.begin(image(), output, {w, other}, {2, 0, optIn});
    model.move(onTitle ? QPoint(110, 40) : cursor);
    QCOMPARE(model.window().id, w.id);
    QCOMPARE(model.current().rect, frame);
    if (expectedCalls) {
      QTRY_COMPARE(calls->load(), expectedCalls);
    } else {
      QTest::qWait(120);  // Exceeds the 60 ms hover debounce
      QVERIFY(QThreadPool::globalInstance()->waitForDone(2000));
      QCOMPARE(calls->load(), 0);
    }
  }

  void lateResults_data() {
    QTest::addColumn<bool>("inspect");
    QTest::addColumn<QByteArray>("action");
    for (bool inspect : {false, true}) {
      for (const char* action :
           {"move", "restart", "cross", "freeze", "stop", "step"}) {
        QTest::addRow("%s-%s", inspect ? "inspect" : "visual", action)
            << inspect << QByteArray(action);
      }
    }
  }

  void lateResults() {
    QFETCH(bool, inspect);
    QFETCH(QByteArray, action);
    auto           gate           = std::make_shared<Gate>();
    bool           publishedStale = false;
    SmartSelection model(
        nullptr,
        [gate, inspect](const QImage&, QPoint pt, const QRect&) {
          return inspect ? QVector<QRect>{} : QVector<QRect>{gate->visit(pt)};
        },
        [gate](const WindowInfo&, QPointF global, int) {
          const auto r = gate->visit(global.toPoint() - output.topLeft());
          return QVector<QRectF>{QRectF(r.translated(output.topLeft()))};
        });
    QSemaphoreReleaser onFailure(gate->resume);
    connect(&model, &SmartSelection::changed, &model, [&] {
      for (const auto& c : model.candidates()) {
        if (c.rect == panel) { publishedStale = true; }
      }
    });
    const SmartSelection::Options options{2, 0, inspect};
    model.begin(image(), output, {target()}, options);
    model.move(cursor);
    QTRY_COMPARE(gate->points().size(), 1);
    QCOMPARE(model.current().kind, Kind::Window);
    auto last = cursor;
    if (action == "move") {
      for (int x = 1; x <= 40; ++x) {
        last = cursor + QPoint(x, 0);
        model.move(last);
      }
      QTest::qWait(100);  // Old task is still running when timer expires
    } else if (action == "restart") {
      model.begin(image(), output, {target()}, options);
      model.move(cursor);
    } else if (action == "cross") {
      model.move(QPoint(500, 310));
      model.move(cursor);
    } else if (action == "freeze") {
      model.freeze();
    } else if (action == "stop") {
      model.stop();
      model.move(cursor + QPoint(1, 0));
    } else {
      model.step(1);
    }
    QCOMPARE(gate->points(), QVector<QPoint>{cursor});
    QSignalSpy changes(&model, &SmartSelection::changed);
    gate->resume.release();
    onFailure.cancel();
    if (action == "move" || action == "restart" || action == "cross") {
      QTRY_COMPARE(model.current().rect, button);
      const QVector<QPoint> expected{cursor, last};
      QCOMPARE(gate->points(), expected);
    } else {
      QVERIFY(QThreadPool::globalInstance()->waitForDone(2000));
      QCoreApplication::sendPostedEvents();
      QCOMPARE(changes.size(), 0);
      QCOMPARE(gate->points(), QVector<QPoint>{cursor});
      if (action == "stop") {
        QCOMPARE(model.count(), 0);
        QVERIFY(!model.window().isValid());
      } else {
        QCOMPARE(model.current().kind,
                 action == "step" ? Kind::Screen : Kind::Window);
      }
    }
    QVERIFY(!publishedStale);
  }
};

}  // namespace pinpix

QTEST_GUILESS_MAIN(pinpix::TestSmartSelection)
#include "TestSmartSelection.moc"
