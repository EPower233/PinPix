#include "overlay/Overlay.h"

#include <QMouseEvent>
#include <QPainter>
#include <QScopeGuard>
#include <QSemaphore>
#include <QThreadPool>
#include <QWheelEvent>
#include <QtTest>

using namespace pinpix;

namespace {

using Kind = SmartSelection::Kind;

// Entire virtual output is top-left of the primary screen; all painting and
// pointer coords are output-local logical coords.
const QRect  output(-1280, -780, 640, 480);
const QRect  screen(QPoint(), output.size());
const QRect  frame(40, 40, 560, 388);
const QRect  client(40, 72, 560, 356);
const QRect  panel(100, 120, 384, 220);
const QRect  button(148, 164, 128, 64);
const QPoint pointer = button.center();

QRectF global(const QRectF& local) {
  return local.translated(output.topLeft());
}

WindowInfo exampleWindow() {
  WindowInfo window;
  window.id             = QStringLiteral("synthetic-editor");
  window.frameGeometry  = global(frame);
  window.clientGeometry = global(client);
  return window;
}

CaptureImage scene(double scale = 1.0) {
  QImage image(output.size() * scale, QImage::Format_ARGB32);
  image.fill(QColor(40, 54, 74));
  QPainter painter(&image);
  painter.scale(scale, scale);
  painter.fillRect(frame, QColor(78, 92, 112));
  painter.fillRect(client, QColor(230, 238, 246));
  painter.fillRect(panel, Qt::white);
  painter.fillRect(button, QColor(28, 96, 191));
  // Asymmetric color blocks ensure physical-pixel crop comparisons catch
  // coordinate offsets even after scaling.
  painter.fillRect(QRect(164, 184, 8, 12), Qt::white);
  painter.end();
  return {image, scale, {}};
}

struct Session {
  QList<SelectionResult> picks;
  Overlay                overlay;

  Session() {
    overlay.setVirtualGeometry(output);
    overlay.setWindows({exampleWindow()});
    overlay.setAnnotationEnabled(true);
    QObject::connect(
        &overlay,
        &Overlay::selectionFinished,
        &overlay,
        [this](const SelectionResult& pick) { picks.append(pick); });
    QObject::connect(&overlay,
                     &Overlay::selectionCancelled,
                     &overlay,
                     &Overlay::stopSelection);
  }

  ~Session() { overlay.stopSelection(); }

  const SmartSelection& smart() const { return overlay.smartSelection(); }

  // Deliver events directly without moving the host cursor or requiring a
  // physical display.
  void mouse(QEvent::Type     type,
             QPoint           pos,
             Qt::MouseButton  key,
             Qt::MouseButtons held) {
    QMouseEvent event(type,
                      QPointF(pos),
                      QPointF(output.topLeft() + pos),
                      key,
                      held,
                      Qt::NoModifier);
    QCoreApplication::sendEvent(&overlay, &event);
  }

  void move(QPoint pos = pointer, Qt::MouseButtons held = Qt::NoButton) {
    mouse(QEvent::MouseMove, pos, Qt::NoButton, held);
  }

  void press(QPoint pos = pointer) {
    mouse(QEvent::MouseButtonPress, pos, Qt::LeftButton, Qt::LeftButton);
  }

  void release(QPoint pos = pointer) {
    mouse(QEvent::MouseButtonRelease, pos, Qt::LeftButton, Qt::NoButton);
  }

  void click(QPoint pos = pointer) {
    press(pos);
    release(pos);
  }

  void drag(QPoint from, QPoint to) {
    press(from);
    move(to, Qt::LeftButton);
    release(to);
  }

  void wheel(int                   angle,
             int                   pixels    = 0,
             Qt::ScrollPhase       phase     = Qt::NoScrollPhase,
             Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
    QWheelEvent event(pointer,
                      output.topLeft() + pointer,
                      QPoint(0, pixels),
                      QPoint(0, angle),
                      Qt::NoButton,
                      modifiers,
                      phase,
                      false);
    QCoreApplication::sendEvent(&overlay, &event);
  }
};

}  // namespace

class TestOverlaySelection : public QObject {
  Q_OBJECT

private slots:
  void detectedCrop_data() {
    QTest::addColumn<double>("scale");
    QTest::addColumn<int>("margin");
    QTest::newRow("native") << 1.0 << 0;
    QTest::newRow("fractional") << 1.25 << 0;
    QTest::newRow("expand") << 1.5 << 3;
    QTest::newRow("inset") << 2.0 << -4;
  }

  void detectedCrop() {
    QFETCH(double, scale);
    QFETCH(int, margin);
    Session     s;
    const auto  frozen   = scene(scale);
    const QRect expected = button.adjusted(-margin, -margin, margin, margin);
    s.overlay.setDetection({2, margin, false});
    s.overlay.startSelection(frozen);
    QCOMPARE(s.overlay.frozenFrame().size(), output.size());
    s.move();
    QTRY_COMPARE(s.smart().current().rect, expected);
    QCOMPARE(s.smart().current().kind, Kind::Element);
    s.click();
    QCOMPARE(s.picks.size(), 1);
    QCOMPARE(s.picks.first().mode, SelectionMode::Rect);
    QCOMPARE(s.picks.first().logicalRect, global(expected));
    QVERIFY(!s.picks.first().window.isValid());

    s.overlay.beginAnnotating(s.picks.first());
    QCOMPARE(s.smart().count(), 0);
    QCOMPARE(s.overlay.localSelectionRect(), QRectF(expected));
    QCOMPARE(s.overlay.frozenSelection().size(), expected.size());
    QTest::keyClick(&s.overlay, Qt::Key_Tab);
    s.wheel(120);
    QTest::keyClick(&s.overlay, Qt::Key_Plus);
    QCOMPARE(s.smart().count(), 0);
    QCOMPARE(s.overlay.localSelectionRect(), QRectF(expected));
    QTest::keyClick(&s.overlay, Qt::Key_2);
    QCOMPARE(s.overlay.currentTool(), ToolKind::Rectangle);
    s.drag(expected.topLeft() + QPoint(16, 12),
           expected.topLeft() + QPoint(80, 40));
    const LayeredImage result = s.overlay.layeredCapture();
    QCOMPARE(result.layers.count(), 1);
    QCOMPARE(result.layers.at(0).points.first(), QPointF(16, 12));
    QCOMPARE(result.scale, scale);
    const QRect pixels(qRound(expected.left() * scale),
                       qRound(expected.top() * scale),
                       qMax(1,
                            qRound((expected.left() + expected.width()) * scale)
                                - qRound(expected.left() * scale)),
                       qMax(1,
                            qRound((expected.top() + expected.height()) * scale)
                                - qRound(expected.top() * scale)));
    QCOMPARE(result.base, frozen.image.copy(pixels));
    QVERIFY(result.render() != result.base);
    QCOMPARE(s.overlay.annotatedCapture().image, result.render());
  }

  void wheelAndKeyboardHierarchy() {
    Session s;
    s.overlay.startSelection(scene());
    s.move();
    QTRY_COMPARE(s.smart().current().rect, button);
    QCOMPARE(s.smart().count(), 5);
    s.wheel(60);
    QCOMPARE(s.smart().index(), 0);
    s.wheel(60);
    QCOMPARE(s.smart().current().rect, panel);
    s.wheel(-120);
    QCOMPARE(s.smart().current().rect, button);
    s.wheel(0, 40, Qt::ScrollUpdate);
    QCOMPARE(s.smart().current().rect, panel);
    s.wheel(120, 0, Qt::NoScrollPhase, Qt::ControlModifier);
    QCOMPARE(s.smart().current().rect, panel);
    QTest::keyClick(&s.overlay, Qt::Key_Plus, Qt::ShiftModifier);
    QCOMPARE(s.smart().current().kind, Kind::Client);
    QCOMPARE(s.smart().current().rect, client);
    QTest::keyClick(&s.overlay, Qt::Key_Equal);
    QCOMPARE(s.smart().current().kind, Kind::Window);
    QCOMPARE(s.smart().current().rect, frame);
    QTest::keyClick(&s.overlay, Qt::Key_Minus);
    QCOMPARE(s.smart().current().rect, client);
    s.wheel(360);
    QCOMPARE(s.smart().current().kind, Kind::Screen);
    QCOMPARE(s.smart().current().rect, screen);
    s.click();
    QCOMPARE(s.picks.size(), 1);
    QCOMPARE(s.picks.first().mode, SelectionMode::Rect);
    QCOMPARE(s.picks.first().logicalRect, QRectF(output));
    QVERIFY(!s.picks.first().window.isValid());
  }

  void wheelRemainderAndTab() {
    Session s;
    s.overlay.startSelection(scene());
    s.move();
    QTRY_COMPARE(s.smart().current().rect, button);
    s.wheel(90);
    s.wheel(0, 0, Qt::ScrollEnd);
    s.wheel(60);
    QCOMPARE(s.smart().index(), 0);
    s.wheel(-60);
    s.wheel(60);
    QCOMPARE(s.smart().index(), 0);
    QTest::keyClick(&s.overlay, Qt::Key_Tab);
    QCOMPARE(s.smart().mode(), 1);
    QCOMPARE(s.smart().count(), 1);
    QCOMPARE(s.smart().current().kind, Kind::Window);
    s.wheel(120);
    QCOMPARE(s.smart().current().rect, frame);
    QTest::keyClick(&s.overlay, Qt::Key_Tab);
    QCOMPARE(s.smart().mode(), 2);
    QTRY_COMPARE(s.smart().current().rect, button);
    s.wheel(60);  // Must not accumulate the half-cell offset from the previous
                  // mode.
    QCOMPARE(s.smart().current().rect, button);
    s.wheel(60);
    QCOMPARE(s.smart().current().rect, panel);
    const QPoint otherChild = panel.bottomRight() - QPoint(20, 20);
    s.move(otherChild);
    QCOMPARE(s.smart().current().rect, panel);
    s.click(otherChild);
    QCOMPARE(s.picks.size(), 1);
    QCOMPARE(s.picks.first().logicalRect, global(panel));
  }

  void windowClickAndClippedWindow() {
    Session s;
    auto    window       = exampleWindow();
    window.frameGeometry = global(QRectF(40.5, 40.25, 560.5, 388.25));
    s.overlay.setWindows({window});
    s.overlay.setDetection({1, 0, false});
    s.overlay.startSelection(scene());
    s.click();
    QCOMPARE(s.picks.size(), 1);
    QCOMPARE(s.picks.first().mode, SelectionMode::Window);
    QCOMPARE(s.picks.first().window.id, window.id);
    QCOMPARE(s.picks.first().logicalRect, window.frameGeometry);
    s.overlay.stopSelection();

    window.frameGeometry  = global(QRect(-64, 40, 420, 320));
    window.clientGeometry = global(QRect(-64, 72, 420, 288));
    s.overlay.setWindows({window});
    s.overlay.startSelection(scene());
    s.click();
    QCOMPARE(s.picks.size(), 2);
    QCOMPARE(s.picks.last().mode, SelectionMode::Rect);
    QCOMPARE(s.picks.last().logicalRect, global(QRect(0, 40, 356, 320)));
    QVERIFY(!s.picks.last().window.isValid());
  }

  void pressFreezesPendingDetection() {
    Session s;
    s.overlay.startSelection(scene());
    // Occupy the single worker thread so visual detection finishes between
    // press and release.
    auto* pool = QThreadPool::globalInstance();
    QVERIFY(pool->waitForDone(3000));
    const int  previous = pool->maxThreadCount();
    QSemaphore started, resume;
    pool->setMaxThreadCount(1);
    const auto restore = qScopeGuard([&] {
      resume.release();
      pool->waitForDone();
      pool->setMaxThreadCount(previous);
    });
    pool->start([&] {
      started.release();
      resume.acquire();
    });
    QVERIFY(started.tryAcquire(1, 3000));
    s.move();
    QTest::qWait(25);  // Let the detection timer queue a task while the worker
                       // thread remains gated.
    QCOMPARE(s.smart().current().kind, Kind::Window);
    s.press();
    resume.release();
    QVERIFY(pool->waitForDone(3000));
    QCoreApplication::processEvents();
    QCOMPARE(s.smart().current().kind, Kind::Window);
    s.release();
    QCOMPARE(s.picks.size(), 1);
    QCOMPARE(s.picks.first().mode, SelectionMode::Window);
    QCOMPARE(s.picks.first().logicalRect, global(frame));
    s.move(pointer + QPoint(1, 0));
    QTRY_COMPARE(s.smart().current().rect, button);
  }

  void dragWinsAndTinySlipKeepsPressedTarget() {
    Session s;
    s.overlay.startSelection(scene());
    s.move();
    QTRY_COMPARE(s.smart().current().rect, button);
    const QPoint edge = button.topLeft() + QPoint(1, 1);
    s.press(edge);
    s.move(edge - QPoint(3, 2), Qt::LeftButton);
    s.release(edge - QPoint(3, 2));
    QCOMPARE(s.picks.size(), 1);
    QCOMPARE(s.picks.first().logicalRect, global(button));
    s.press();
    QTest::keyClick(&s.overlay, Qt::Key_Tab);
    QTest::keyClick(&s.overlay, Qt::Key_Plus);
    s.wheel(120);
    QCOMPARE(s.smart().mode(), 2);
    QCOMPARE(s.smart().current().rect, button);
    const QPoint end(26, 18);
    s.move(end, Qt::LeftButton);
    s.release(end);
    QCOMPARE(s.picks.size(), 2);
    QCOMPARE(s.picks.last().mode, SelectionMode::Rect);
    QCOMPARE(s.picks.last().logicalRect,
             global(QRectF(QPointF(end), QPointF(pointer))));
  }

  void disabledModeAndIntentIsolation() {
    Session s;
    s.overlay.setDetection({0, 0, false});
    s.overlay.startSelection(scene());
    s.move();
    s.click();
    QCOMPARE(s.smart().count(), 0);
    QVERIFY(s.picks.isEmpty());
    QTest::keyClick(&s.overlay, Qt::Key_Tab);
    QTRY_COMPARE(s.smart().current().rect, button);
    s.overlay.stopSelection();

    s.overlay.setDetection({2, 0, false});
    for (bool record : {true, false}) {
      s.overlay.setIntent(record ? Overlay::Intent::Record
                                 : Overlay::Intent::Screenshot);
      s.overlay.startSelection(record ? scene() : CaptureImage{});
      s.move();
      QTest::keyClick(&s.overlay, Qt::Key_Tab);
      QTest::keyClick(&s.overlay, Qt::Key_Plus);
      s.wheel(120);
      QCOMPARE(s.smart().mode(), 1);
      QCOMPARE(s.smart().count(), 1);
      QCOMPARE(s.smart().current().kind, Kind::Window);
      s.click();
      QCOMPARE(s.picks.size(), 1);
      QCOMPARE(s.picks.takeFirst().mode, SelectionMode::Window);
      s.overlay.stopSelection();
    }
  }

  void resumeAfterUnmatchedClick() {
    Session s;
    s.overlay.setWindows({});
    s.overlay.startSelection(scene());
    s.click();  // Neither window nor detection result exists yet; must not
                // commit an empty rect.
    QVERIFY(s.picks.isEmpty());
    // Keep pointer stationary with no further move events.
    QTRY_COMPARE(s.smart().current().rect, button);
    s.click();
    QCOMPARE(s.picks.size(), 1);
    QCOMPARE(s.picks.first().mode, SelectionMode::Rect);
    QCOMPARE(s.picks.first().logicalRect, global(button));
  }

  void degenerateDragClearsStaleHover() {
    Session s;
    s.overlay.setDetection({1, 0, false});
    s.overlay.startSelection(scene());
    s.move();
    QCOMPARE(s.smart().current().kind, Kind::Window);
    const QPoint outside(10, pointer.y());
    s.drag(
        pointer,
        outside);  // Zero-height line; pointer has left the window by release.
    QVERIFY(s.picks.isEmpty());
    QCOMPARE(s.smart().count(), 0);
    s.click(outside);
    QVERIFY(s.picks.isEmpty());
    s.click();
    QCOMPARE(s.picks.size(), 1);
    QCOMPARE(s.picks.first().mode, SelectionMode::Window);
  }

  void cancelAndRestart() {
    Session    s;
    QSignalSpy cancelled(&s.overlay, &Overlay::selectionCancelled);
    s.overlay.startSelection(scene());
    s.move();
    s.press();
    s.move(QPoint(80, 80), Qt::LeftButton);
    QTest::keyClick(&s.overlay, Qt::Key_Escape);
    QCOMPARE(cancelled.count(), 1);
    QVERIFY(!s.overlay.isVisible());
    QVERIFY(!s.overlay.hasFrozenFrame());
    QCOMPARE(s.smart().count(), 0);
    s.release(
        QPoint(80,
               80));  // Pressed before cancellation; releasing must not commit.
    QVERIFY(s.picks.isEmpty());

    s.overlay.startSelection(scene());
    s.move();
    QTRY_COMPARE(s.smart().current().rect, button);
    s.mouse(QEvent::MouseButtonPress,
            pointer,
            Qt::RightButton,
            Qt::RightButton);
    QCOMPARE(cancelled.count(), 2);
    QVERIFY(!s.overlay.isVisible());
    QVERIFY(s.overlay.layeredCapture().isNull());
    QCOMPARE(s.smart().count(), 0);
    QVERIFY(s.picks.isEmpty());
  }

  void enterEventSyncsSamplePixelWithoutMouseMove() {
    // PP19 regression: on Wayland, wl_pointer::enter delivers QEnterEvent
    // before any motion; samplePixel must sync immediately from enterEvent.
    Session s;
    s.overlay.startSelection(scene(1.5));
    const QPointF enterPos(220.0, 228.0);
    QEnterEvent   ev(enterPos, enterPos, QPointF(output.topLeft()) + enterPos);
    QCoreApplication::sendEvent(&s.overlay, &ev);
    QCOMPARE(s.overlay.samplePixel(), QPoint(330, 342));
  }
};

QTEST_MAIN(TestOverlaySelection)
#include "TestOverlaySelection.moc"
