#include "pin/PinState.h"
#include "pin/PinWindow.h"

#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>
#include <QWindow>
#include <QtTest>
#include <limits>

using namespace pinpix;

namespace {

const QRect  kSurface(0, 0, 800, 600);
const QPoint kStart(160, 120);

LayeredImage sample() {
  QImage image(480, 320, QImage::Format_ARGB32_Premultiplied);
  image.fill(QColor(20, 30, 40));
  {
    QPainter painter(&image);
    painter.fillRect(QRect(76, 50, 84, 64), QColor(40, 220, 60));
  }
  image.setDevicePixelRatio(2);
  return LayeredImage::flat(image);
}

void wheel(PinWindow&            pin,
           QPoint                pos,
           int                   delta,
           Qt::KeyboardModifiers modifiers = {}) {
  QWheelEvent event(pos,
                    pin.mapToGlobal(pos),
                    {},
                    QPoint(0, delta),
                    Qt::NoButton,
                    modifiers,
                    Qt::NoScrollPhase,
                    false);
  QCoreApplication::sendEvent(&pin, &event);
}

void drag(PinWindow&            pin,
          Qt::MouseButton       button,
          QPoint                from,
          QPoint                to,
          Qt::KeyboardModifiers modifiers = {}) {
  // Simulate mouse grab after press so leaving the surface edge still delivers
  // the final move and release.
  auto send = [&](QEvent::Type     type,
                  QPoint           point,
                  Qt::MouseButton  changed,
                  Qt::MouseButtons held) {
    QMouseEvent event(type,
                      point,
                      pin.mapToGlobal(point),
                      changed,
                      held,
                      modifiers);
    QCoreApplication::sendEvent(&pin, &event);
  };
  send(QEvent::MouseButtonPress, from, button, button);
  send(QEvent::MouseMove, to, Qt::NoButton, button);
  send(QEvent::MouseButtonRelease, to, button, Qt::NoButton);
}

QColor paintedPixel(PinWindow& pin, QPoint local) {
  QImage canvas(pin.size(), QImage::Format_ARGB32_Premultiplied);
  canvas.fill(Qt::transparent);
  pin.render(&canvas);
  return canvas.pixelColor(local);
}

QPoint menuPoint(const PinWindow& pin, PinWindow::MenuItem item) {
  const QRegion mask   = pin.windowHandle()->mask();
  const QRect   bounds = mask.boundingRect();
  // Locate menu items by actual clickable geometry without relying on fonts,
  // translations, or row height.
  for (int y = bounds.top(); y <= bounds.bottom(); ++y) {
    const QPoint point(bounds.center().x(), y);
    if (mask.contains(point) && pin.menuItemAt(point) == item) { return point; }
  }
  return {};
}

}  // namespace

class TestPinView : public QObject {
  Q_OBJECT

private slots:
  void zoomAnchors_data() {
    QTest::addColumn<int>("anchor");
    QTest::addColumn<QPoint>("expected");
    QTest::newRow("pointer") << 0 << QPoint(150, 113);
    QTest::newRow("top-left") << 1 << kStart;
    QTest::newRow("centre") << 2 << QPoint(130, 100);
  }

  void zoomAnchors() {
    QFETCH(int, anchor);
    QFETCH(QPoint, expected);
    PinWindow pin(sample(), kStart);
    pin.setSurfaceForTest(kSurface);
    PinPreferences prefs;
    prefs.zoomAnchor = anchor;
    prefs.zoomStep   = 25;
    pin.setPreferences(prefs, true);
    const QRect original(kStart, QSize(240, 160));
    QCOMPARE(pin.pinRect(), original);
    const QPoint pointer = kStart + QPoint(40, 28);
    wheel(pin, pointer, 120);
    QCOMPARE(pin.zoom(), 1.25);
    QCOMPARE(pin.pinRect(), QRect(expected, QSize(300, 200)));
    wheel(pin, pointer, -120);
    QCOMPARE(pin.zoom(), 1.0);
    QCOMPARE(pin.pinRect(), original);
  }

  void preferencesFineStepsAndMiddleReset() {
    PinWindow pin(sample(), kStart);
    pin.setSurfaceForTest(kSurface);
    PinPreferences prefs;
    prefs.defaultOpacity = 75;
    prefs.border         = false;
    pin.setPreferences(prefs, true);
    QCOMPARE(pin.pinOpacity(), 0.75);
    QVERIFY(!pin.snapshot().border);
    const QPoint centre = pin.pinRect().center();
    wheel(pin, centre, -120, Qt::ControlModifier);
    QCOMPARE(pin.pinOpacity(), 0.65);
    wheel(pin, centre, 120, Qt::ControlModifier | Qt::AltModifier);
    QCOMPARE(pin.pinOpacity(), 0.66);
    QCOMPARE(pin.zoom(), 1.0);
    prefs.defaultOpacity = 95;
    prefs.zoomStep       = 20;
    pin.setPreferences(prefs);
    QCOMPARE(pin.pinOpacity(), 0.66);
    wheel(pin, centre, 120);
    QCOMPARE(pin.zoom(), 1.2);
    wheel(pin, centre, 120, Qt::AltModifier);
    QCOMPARE(pin.zoom(), 1.2 * 1.01);
    QCOMPARE(pin.pinOpacity(), 0.66);
    QTest::mouseClick(&pin, Qt::MiddleButton, Qt::NoModifier, centre);
    QCOMPARE(pin.zoom(), 1.0);
    QCOMPARE(pin.pinOpacity(), 1.0);
    QCOMPARE(pin.pinRect().size(), QSize(240, 160));
  }

  void replacingContentKeepsTheSameLogicalScaleAsConstruction() {
    auto content  = sample();
    content.scale = 1.25;  // Annotation document scale takes precedence over
                           // source image DPR 2.
    PinWindow fresh(content, kStart);
    fresh.setSurfaceForTest(kSurface);
    QCOMPARE(fresh.pinRect(), QRect(kStart, QSize(384, 256)));
    PinWindow existing(sample(), kStart);
    existing.setSurfaceForTest(kSurface);
    existing.setLayeredImage(content);
    QCOMPARE(existing.pinRect(), fresh.pinRect());
    existing.setLayeredImage(sample());
    QCOMPARE(existing.pinRect(), QRect(kStart, QSize(240, 160)));
  }

  void rightDragAndPanUseSourcePixels() {
    const auto source = sample();
    PinWindow  pin(source, kStart);
    pin.setSurfaceForTest(kSurface);
    pin.showPin();
    QVERIFY(pin.windowHandle());
    QSignalSpy copy(&pin, &PinWindow::copyRequested);
    drag(pin,
         Qt::RightButton,
         kStart + QPoint(90, 70),
         kStart + QPoint(30, 15));
    QVERIFY(!pin.menuOpen());
    const auto crop = pin.thumbnail();
    QVERIFY(crop.isValid());
    QCOMPARE(crop.topLeft(), QPoint(60, 30));
    // Mouse endpoint inclusion rules differ by at most one logical pixel.
    QVERIFY(qAbs(crop.width() - 120) <= 2 && qAbs(crop.height() - 110) <= 2);
    QCOMPARE(pin.snapshot().thumbnail, crop);
    QCOMPARE(pin.windowHandle()->mask(), QRegion(pin.pinRect()));
    QCOMPARE(paintedPixel(pin, pin.pinRect().center()), QColor(40, 220, 60));

    const auto before = pin.pinRect();
    drag(pin,
         Qt::LeftButton,
         before.center(),
         before.center() + QPoint(34, -12));
    QCOMPARE(pin.pinRect(), before.translated(34, -12));
    QCOMPARE(pin.thumbnail(), crop);
    const auto frame = pin.pinRect();
    drag(pin,
         Qt::LeftButton,
         frame.center(),
         frame.center() - QPoint(24, 10),
         Qt::ShiftModifier);
    QCOMPARE(pin.pinRect(), frame);
    QCOMPARE(pin.thumbnail(), crop.translated(48, 20));
    QCOMPARE(paintedPixel(pin, frame.center()), QColor(20, 30, 40));
    drag(pin,
         Qt::LeftButton,
         frame.center(),
         QPoint(-900, -900),
         Qt::ShiftModifier);
    QCOMPARE(pin.thumbnail().size(), crop.size());
    QCOMPARE(pin.thumbnail().bottomRight(), source.base.rect().bottomRight());
    QCOMPARE(pin.pinRect(), frame);
    QCOMPARE(pin.windowHandle()->mask(), QRegion(frame));
    QCOMPARE(pin.image(), source.base);
    QTest::keyClick(&pin, Qt::Key_C, Qt::ControlModifier);
    QCOMPARE(copy.size(), 1);
    QCOMPARE(qvariant_cast<QImage>(copy.first().first()), source.base);
    QTest::keyClick(&pin, Qt::Key_M);
    QVERIFY(pin.thumbnail().isEmpty());
    QCOMPARE(pin.pinRect().size(), QSize(240, 160));
    QCOMPARE(pin.windowHandle()->mask(),
             QRegion(pin.pinRect().intersected(pin.rect())));
  }

  void thumbnailShortcutsAndLock() {
    PinWindow pin(sample(), kStart);
    pin.setSurfaceForTest(kSurface);
    pin.showPin();
    QSignalSpy closed(&pin, &PinWindow::closed);
    QTest::keyClick(&pin, Qt::Key_M);
    QVERIFY(pin.thumbnail().isValid());
    QVERIFY(pin.image().rect().contains(pin.thumbnail()));
    QTest::mouseDClick(&pin,
                       Qt::LeftButton,
                       Qt::ShiftModifier,
                       pin.pinRect().center());
    QVERIFY(pin.thumbnail().isEmpty());
    QTest::mouseDClick(&pin,
                       Qt::LeftButton,
                       Qt::ShiftModifier,
                       pin.pinRect().center());
    QVERIFY(pin.thumbnail().isValid());
    QTest::keyClick(&pin, Qt::Key_M);
    QVERIFY(pin.thumbnail().isEmpty());
    QTest::keyClick(&pin, Qt::Key_L);
    QVERIFY(pin.isLocked());
    QTest::mouseDClick(&pin,
                       Qt::LeftButton,
                       Qt::NoModifier,
                       pin.pinRect().center());
    QTest::keyClick(&pin, Qt::Key_Escape);
    QCOMPARE(closed.count(), 0);
    QVERIFY(pin.isVisible());
    QTest::keyClick(&pin, Qt::Key_L);
    QTest::keyClick(&pin, Qt::Key_Escape);
    QCOMPARE(closed.count(), 1);
    QVERIFY(!pin.isVisible());
    pin.closePin();
    QCOMPARE(closed.count(), 1);
  }

  void clickThroughAndRecoveryAtEdges_data() {
    QTest::addColumn<QPoint>("destination");
    QTest::newRow("inside") << QPoint(280, 220);
    QTest::newRow("top-left") << QPoint(-500, -500);
    QTest::newRow("top-right") << QPoint(1300, -500);
    QTest::newRow("bottom-left") << QPoint(-500, 920);
    QTest::newRow("bottom-right") << QPoint(1300, 920);
  }

  void clickThroughAndRecoveryAtEdges() {
    QFETCH(QPoint, destination);
    const QRect surface(-800, -100, 800, 600);
    PinWindow   pin(sample(), kStart);
    pin.setSurfaceForTest(surface);
    pin.showPin();
    QVERIFY(pin.windowHandle());
    const auto local
        = [&] { return pin.pinRect().translated(-surface.topLeft()); };
    drag(pin, Qt::LeftButton, local().center(), destination);
    const QRect visible = local().intersected(pin.rect());
    QVERIFY(!visible.isEmpty());
    QCOMPARE(pin.windowHandle()->mask(), QRegion(visible));
    QTest::mouseClick(&pin, Qt::RightButton, Qt::NoModifier, visible.center());
    QVERIFY(pin.menuOpen());
    const QRegion menuAndPin = pin.windowHandle()->mask();
    QVERIFY(!menuAndPin.subtracted(visible).isEmpty());
    QVERIFY(pin.rect().contains(menuAndPin.boundingRect()));
    QVERIFY(!menuPoint(pin, PinWindow::MenuItem::Copy).isNull());
    QVERIFY(!menuPoint(pin, PinWindow::MenuItem::Close).isNull());
    QTest::keyClick(&pin, Qt::Key_Escape);
    QVERIFY(!pin.menuOpen());
    QCOMPARE(pin.windowHandle()->mask(), QRegion(visible));

    QTest::keyClick(&pin, Qt::Key_P);
    QVERIFY(pin.isClickThrough());
    const auto recovery = pin.recoveryRect();
    QVERIFY(recovery.isValid() && pin.rect().contains(recovery));
    QCOMPARE(pin.windowHandle()->mask(), QRegion(recovery));
    QVERIFY(pin.mask().isEmpty());  // Restrict only the platform input region
                                    // while keeping full-frame painting.
    QTest::mouseClick(&pin, Qt::LeftButton, Qt::NoModifier, recovery.center());
    QVERIFY(!pin.isClickThrough());
    QCOMPARE(pin.windowHandle()->mask(), QRegion(visible));
    pin.setClickThrough(true);
    QCOMPARE(pin.windowHandle()->mask(), QRegion(pin.recoveryRect()));
    QTest::keyClick(&pin, Qt::Key_P);
    QVERIFY(!pin.isClickThrough());
    QCOMPARE(pin.windowHandle()->mask(), QRegion(visible));
  }

  void deliberateCloseFromLockedMenu() {
    PinWindow pin(sample(), kStart);
    pin.setSurfaceForTest(kSurface);
    pin.showPin();
    QVERIFY(pin.windowHandle());
    QSignalSpy closed(&pin, &PinWindow::closed);
    QTest::keyClick(&pin, Qt::Key_L);
    QVERIFY(pin.isLocked());
    QTest::mouseClick(&pin,
                      Qt::RightButton,
                      Qt::NoModifier,
                      pin.pinRect().center());
    const QPoint close = menuPoint(pin, PinWindow::MenuItem::Close);
    QVERIFY(!close.isNull());
    QTest::mouseClick(&pin, Qt::LeftButton, Qt::NoModifier, close);
    QCOMPARE(closed.count(), 1);
    QVERIFY(!pin.isVisible());
  }

  void layeredSnapshotExcludesTransientState() {
    auto content  = sample();
    content.scale = 1.25;
    Annotation layer;
    layer.points = {QPointF(12, 24), QPointF(80, 60)};
    layer.locked = true;
    content.layers.add(layer);
    layer.visible = false;
    content.layers.add(layer);
    const QRect surface(-800, 0, 800, 600);
    PinWindow   pin(content, kStart);
    pin.setSurfaceForTest(surface);
    PinPreferences prefs;
    prefs.border         = false;
    prefs.defaultOpacity = 65;
    prefs.zoomStep       = 25;
    pin.setPreferences(prefs, true);
    QTest::keyClick(&pin, Qt::Key_R);
    wheel(pin, pin.pinRect().center() - surface.topLeft(), 120);
    QTest::keyClick(&pin, Qt::Key_M);
    QTest::keyClick(&pin, Qt::Key_L);
    pin.setClickThrough(true);
    QVERIFY(pin.isClickThrough());
    const auto saved = pin.snapshot();
    QCOMPARE(saved.content.base, content.base);
    QCOMPARE(saved.content.base.devicePixelRatio(), 2.0);
    QCOMPARE(saved.content.scale, content.scale);
    QCOMPARE(saved.content.orientation, QTransform().rotate(90));
    QVERIFY(saved.content.layers.items() == content.layers.items());
    QCOMPARE(saved.content.render(), pin.image());
    QCOMPARE(saved.topLeft, pin.pinRect().topLeft());
    QVERIFY(saved.topLeft.x() < 0);
    QVERIFY(saved.locked && !saved.border);
    QVERIFY(saved.thumbnail.isValid());
    QCOMPARE(saved.zoom, 1.25);
    QCOMPARE(saved.opacity, 0.65);

    PinWindow restored(saved.content, saved.topLeft);
    restored.setSurfaceForTest(surface);
    restored.restoreState(saved);
    restored.showPin();
    QVERIFY(!restored.isClickThrough() && !restored.menuOpen()
            && !restored.textMode());
    QVERIFY(restored.isLocked());
    QCOMPARE(restored.pinRect(), pin.pinRect());
    QCOMPARE(restored.thumbnail(), saved.thumbnail);
    QCOMPARE(restored.zoom(), saved.zoom);
    QCOMPARE(restored.pinOpacity(), saved.opacity);
    QCOMPARE(restored.image(), pin.image());
    QVERIFY(!restored.snapshot().border);
    QCOMPARE(restored.snapshot().content.base.devicePixelRatio(), 2.0);
    QVERIFY(restored.snapshot().content.layers.items()
            == content.layers.items());
    QVERIFY(restored.windowHandle());
    const QRect local = restored.pinRect().translated(-surface.topLeft());
    QCOMPARE(restored.windowHandle()->mask(),
             QRegion(local.intersected(restored.rect())));
  }

  void restoreKeepsAPartOfThePinReachable() {
    PinWindow pin(sample(), kStart);
    pin.setSurfaceForTest(kSurface);
    pin.showPin();
    QVERIFY(pin.windowHandle());
    pin.setClickThrough(true);
    auto state    = pin.snapshot();
    state.topLeft = QPoint(-25000, 50000);  // Original output has disconnected.
    state.thumbnail = QRect(400, 280, 200, 100);
    state.zoom      = std::numeric_limits<double>::quiet_NaN();
    state.opacity   = std::numeric_limits<double>::infinity();
    pin.restoreState(state);
    QVERIFY(!pin.isClickThrough());
    QVERIFY(pin.thumbnail().isEmpty());
    QCOMPARE(pin.zoom(), 1.0);
    QCOMPARE(pin.pinOpacity(), 1.0);
    const QRect visible = kSurface.intersected(pin.pinRect());
    QVERIFY(visible.width() >= 24 && visible.height() >= 24);
    QCOMPARE(pin.windowHandle()->mask(), QRegion(visible));
  }

  void programmaticCloseAlwaysExits() {
    // R2-04 regression: non-spontaneous QCloseEvent (such as
    // QApplication::quit() / closeAllWindows()) and markClosingForQuit() must
    // always accept and close cleanly rather than triggering screen migration.
    PinWindow pin(sample(), kStart);
    pin.setSurfaceForTest(kSurface);
    pin.showPin();
    QSignalSpy closed(&pin, &PinWindow::closed);
    pin.markClosingForQuit();
    QCloseEvent ev;
    QCoreApplication::sendEvent(&pin, &ev);
    QVERIFY(ev.isAccepted());
    QCOMPARE(closed.count(), 1);
    QVERIFY(!pin.isVisible());
  }
};

QTEST_MAIN(TestPinView)
#include "TestPinView.moc"
