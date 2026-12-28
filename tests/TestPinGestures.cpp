#include "ocr/PinText.h"
#include "pin/PinWindow.h"

#include <QClipboard>
#include <QPointer>
#include <QScopeGuard>
#include <QWheelEvent>
#include <QWindow>
#include <QtTest>

using pinpix::PinWindow;

namespace {
QImage sample() {
  QImage image(320, 200, QImage::Format_ARGB32_Premultiplied);
  image.fill(QColor(32, 110, 224));
  image.setDevicePixelRatio(2.0);
  return image;
}

void wheel(PinWindow&            pin,
           QPoint                pos,
           int                   delta,
           Qt::KeyboardModifiers modifiers = {}) {
  QWheelEvent event(pos,
                    pin.mapToGlobal(pos),
                    QPoint(),
                    QPoint(0, delta),
                    Qt::NoButton,
                    modifiers,
                    Qt::NoScrollPhase,
                    false);
  QCoreApplication::sendEvent(&pin, &event);
}

void drag(PinWindow& pin, QPoint by) {
  const QPoint from = pin.pinRect().center();
  QTest::mousePress(&pin, Qt::LeftButton, Qt::NoModifier, from);
  QMouseEvent move(QEvent::MouseMove,
                   from + by,
                   pin.mapToGlobal(from + by),
                   Qt::NoButton,
                   Qt::LeftButton,
                   Qt::NoModifier);
  QCoreApplication::sendEvent(&pin, &move);
  QTest::mouseRelease(&pin, Qt::LeftButton, Qt::NoModifier, from + by);
}

QPoint menuPoint(const PinWindow& pin, PinWindow::MenuItem item) {
  for (int y = 0; y < pin.height(); ++y) {
    const QPoint point(pin.pinRect().center().x() + 120, y);
    if (pin.menuItemAt(point) == item) { return point; }
  }
  return {};
}
}  // namespace

class TestPinGestures : public QObject {
  Q_OBJECT

private slots:
  void logicalSizeAndPointerAnchor() {
    PinWindow pin(sample(), QPoint(50, 60));
    pin.setSurfaceForTest(QRect(0, 0, 800, 600));
    QCOMPARE(pin.pinRect(), QRect(50, 60, 160, 100));
    wheel(pin, QPoint(90, 90), 120);
    QCOMPARE(pin.pinRect(), QRect(46, 57, 176, 110));
    QCOMPARE(pin.pinOpacity(), 1.0);
    QTest::keyClick(&pin, Qt::Key_1);
    QCOMPARE(pin.pinRect().size(), QSize(160, 100));
    wheel(pin, pin.pinRect().center(), -120);
    QTest::keyClick(&pin, Qt::Key_0, Qt::ControlModifier);
    QCOMPARE(pin.zoom(), 1.0);
  }

  void oversizedClipboardImage() {
    QImage image(200, 12000, QImage::Format_RGB32);
    image.fill(Qt::red);
    image.setDevicePixelRatio(2);
    PinWindow   pin(image, QPoint(620, 460));
    const QRect surface(0, 0, 640, 480);
    pin.setSurfaceForTest(surface);
    QVERIFY(surface.contains(pin.pinRect()));
    QVERIFY(pin.zoom() < PinWindow::kMinZoom);
    const double initial = pin.zoom();
    wheel(pin, pin.pinRect().center(), 120);
    QVERIFY(pin.zoom() > initial && pin.zoom() < PinWindow::kMinZoom);
    QTest::keyClick(&pin, Qt::Key_1);
    QCOMPARE(pin.pinRect().size(), QSize(100, 6000));
    QTest::keyClick(&pin, Qt::Key_F);
    QCOMPARE(pin.zoom(), initial);
    QVERIFY(surface.contains(pin.pinRect()));
    QCOMPARE(pin.image(), image);
  }

  void lockAndOpacity() {
    PinWindow pin(sample(), QPoint(50, 60));
    pin.setSurfaceForTest(QRect(0, 0, 800, 600));
    const QRect original = pin.pinRect();
    QTest::keyClick(&pin, Qt::Key_L);
    QVERIFY(pin.isLocked());
    drag(pin, QPoint(20, 15));
    wheel(pin, original.center(), 120);
    QTest::keyClick(&pin, Qt::Key_F);
    QCOMPARE(pin.pinRect(), original);
    wheel(pin, original.center(), -120, Qt::ControlModifier);
    QCOMPARE(pin.pinOpacity(), 0.9);
    wheel(pin, original.center(), -2400, Qt::ControlModifier);
    QCOMPARE(pin.pinOpacity(), PinWindow::kMinOpacity);
    wheel(pin, original.center(), 2400, Qt::ControlModifier);
    QCOMPARE(pin.pinOpacity(), 1.0);
    QCOMPARE(pin.pinRect(), original);
    QTest::keyClick(&pin, Qt::Key_L);
    QVERIFY(!pin.isLocked());
    drag(pin, QPoint(20, 15));
    QCOMPARE(pin.pinRect(), original.translated(20, 15));
  }

  void shortcutsDeliverOriginal() {
    const QImage image = sample();
    PinWindow    pin(image, QPoint(10, 20));
    QSignalSpy   copy(&pin, &PinWindow::copyRequested);
    QSignalSpy   save(&pin, &PinWindow::saveRequested);
    QSignalSpy   edit(&pin, &PinWindow::editRequested);
    QSignalSpy   ocr(&pin, &PinWindow::ocrRequested);
    wheel(pin, pin.pinRect().center(), 240);
    wheel(pin, pin.pinRect().center(), -480, Qt::ControlModifier);
    QTest::keyClick(&pin, Qt::Key_L);
    QTest::keyClick(&pin, Qt::Key_C, Qt::ControlModifier);
    QTest::keyClick(&pin, Qt::Key_S, Qt::ControlModifier);
    QTest::keyClick(&pin, Qt::Key_E, Qt::ControlModifier);
    QTest::keyClick(&pin, Qt::Key_O);
    for (const auto* spy : {&copy, &save, &edit, &ocr}) {
      QCOMPARE(spy->count(), 1);
      QCOMPARE(qvariant_cast<QImage>(spy->first().first()), image);
    }
  }

  void orientationPreservesViewAndExportsFullPixels() {
    QImage source = sample();
    source.setPixelColor(17, 23, Qt::red);
    source.setPixelColor(0, 0, Qt::transparent);
    PinWindow pin(source, QPoint(100, 100));
    pin.setSurfaceForTest(QRect(0, 0, 800, 600));
    wheel(pin, pin.pinRect().center(), 120);
    wheel(pin, pin.pinRect().center(), -120, Qt::ControlModifier);
    const QRect before = pin.pinRect();
    QTest::keyClick(&pin, Qt::Key_R);
    QCOMPARE(pin.image().size(), QSize(200, 320));
    QCOMPARE(pin.image().pixelColor(176, 17), QColor(Qt::red));
    QCOMPARE(pin.image().pixelColor(199, 0), QColor(Qt::transparent));
    QCOMPARE(pin.image().devicePixelRatio(), 2.0);
    QCOMPARE(pin.pinRect().size(), before.size().transposed());
    QCOMPARE(pin.pinRect().center(), before.center());
    QTest::keyClick(&pin, Qt::Key_R, Qt::ShiftModifier);
    QCOMPARE(pin.image(), source);
    QCOMPARE(pin.pinRect(), before);
    QTest::keyClick(&pin, Qt::Key_R);
    QTest::keyClick(&pin, Qt::Key_H);
    QCOMPARE(pin.image().pixelColor(23, 17), QColor(Qt::red));
    QTest::keyClick(&pin, Qt::Key_V);
    QCOMPARE(pin.image().pixelColor(23, 302), QColor(Qt::red));
    const QImage transformed = pin.image();
    QSignalSpy   copy(&pin, &PinWindow::copyRequested);
    QSignalSpy   save(&pin, &PinWindow::saveRequested);
    QSignalSpy   edit(&pin, &PinWindow::editRequested);
    QSignalSpy   ocr(&pin, &PinWindow::ocrRequested);
    QTest::keyClick(&pin, Qt::Key_C, Qt::ControlModifier);
    QTest::keyClick(&pin, Qt::Key_S, Qt::ControlModifier);
    QTest::keyClick(&pin, Qt::Key_E, Qt::ControlModifier);
    QTest::keyClick(&pin, Qt::Key_O);
    for (const auto* spy : {&copy, &save, &edit, &ocr}) {
      QCOMPARE(spy->count(), 1);
      QCOMPARE(qvariant_cast<QImage>(spy->first().first()), transformed);
    }
    QTest::keyClick(&pin, Qt::Key_L);
    QTest::keyClick(&pin, Qt::Key_0);
    QTest::keyClick(&pin, Qt::Key_R);
    QCOMPARE(pin.image(), transformed);
    QTest::keyClick(&pin, Qt::Key_L);
    QTest::keyClick(&pin, Qt::Key_0);
    QCOMPARE(pin.image(), source);
    QCOMPARE(source.pixelColor(17, 23), QColor(Qt::red));
    QCOMPARE(pin.pinRect(), before);
    QCOMPARE(pin.zoom(), 1.1);
    QCOMPARE(pin.pinOpacity(), 0.9);
  }

  void orientationReplacesTextLayer() {
    PinWindow pin(sample(), QPoint(100, 100));
    pin.setSurfaceForTest(QRect(0, 0, 800, 600));
    QPointer<pinpix::PinText> old = pin.findChild<pinpix::PinText*>();
    QVERIFY(old);
    QVERIFY(old->setTsv("5\t1\t1\t1\t1\t1\t20\t10\t60\t40\t99\tOld\n",
                        pin.image().size()));
    QTest::keyClick(&pin, Qt::Key_T);
    QVERIFY(pin.textMode());
    QTest::keyClick(&pin, Qt::Key_R);
    QVERIFY(old.isNull());
    QVERIFY(!pin.textMode());
    auto* text = pin.findChild<pinpix::PinText*>();
    QVERIFY(text && !text->ready());
    QVERIFY(text->setTsv("5\t1\t1\t1\t1\t1\t80\t240\t40\t60\t99\tNew\n",
                         pin.image().size()));
    QTest::keyClick(&pin, Qt::Key_T);
    QTest::mouseClick(&pin,
                      Qt::LeftButton,
                      Qt::NoModifier,
                      pin.pinRect().topLeft() + QPoint(50, 135));
    QCOMPARE(text->selectedText(), QStringLiteral("New"));
    QTest::keyClick(&pin, Qt::Key_T);
    QTest::keyClick(&pin, Qt::Key_H);
    auto* flipped = pin.findChild<pinpix::PinText*>();
    QVERIFY(flipped && !flipped->ready());
  }

  void textSelectionUsesSourcePixels() {
    // Use only the offscreen clipboard to prevent the test process from
    // invoking the desktop session's wl-copy.
    if (QGuiApplication::platformName() != QStringLiteral("offscreen")) {
      QSKIP("This clipboard test requires the offscreen platform.");
    }
    const QByteArray oldPath = qgetenv("PATH");
    const auto       restorePath
        = qScopeGuard([oldPath] { qputenv("PATH", oldPath); });
    qputenv("PATH", QByteArrayLiteral("/nonexistent"));
    auto* clipboard = QGuiApplication::clipboard();
    clipboard->setText(QStringLiteral("unchanged"));
    PinWindow pin(sample(), QPoint(50, 60));
    pin.setSurfaceForTest(QRect(0, 0, 800, 600));
    QSignalSpy copiedImage(&pin, &PinWindow::copyRequested);
    QSignalSpy closed(&pin, &PinWindow::closed);
    auto*      text = pin.findChild<pinpix::PinText*>();
    QVERIFY(text);
    const QByteArray words
        = "level\tpage_num\tblock_num\tpar_num\tline_num\tword_"
          "num\tleft\ttop\twidth\theight\tconf\ttext\n"
          "5\t1\t1\t1\t1\t1\t40\t80\t60\t40\t99\tother\n"
          "5\t1\t1\t1\t1\t2\t130\t80\t60\t40\t99\tHello\n"
          "5\t1\t1\t1\t1\t3\t210\t80\t60\t40\t99\tWorld\n";
    QVERIFY(text->setTsv(words, pin.image().size()));
    wheel(pin, pin.pinRect().center(), 120);
    const QRect before = pin.pinRect();
    QTest::keyClick(&pin, Qt::Key_T);
    QVERIFY(pin.textMode());
    QCOMPARE(pin.cursor().shape(), Qt::IBeamCursor);
    QTest::keyClick(&pin, Qt::Key_C, Qt::ControlModifier);
    QCOMPARE(clipboard->text(), QStringLiteral("unchanged"));
    QCOMPARE(copiedImage.count(), 0);
    drag(pin, QPoint(44, 0));
    QCOMPARE(pin.pinRect(), before);
    QCOMPARE(text->selectedText(), QStringLiteral("Hello World"));
    QTest::keyClick(&pin, Qt::Key_C, Qt::ControlModifier);
    QCOMPARE(clipboard->text(), text->selectedText());
    QCOMPARE(copiedImage.count(), 0);
    QTest::keyClick(&pin, Qt::Key_Escape);
    QCOMPARE(closed.count(), 0);
    QVERIFY(!pin.textMode());
    QVERIFY(text->selectedText().isEmpty());
    QCOMPARE(pin.cursor().shape(), Qt::OpenHandCursor);
    QTest::keyClick(&pin, Qt::Key_C, Qt::ControlModifier);
    QCOMPARE(copiedImage.count(), 1);
    QTest::keyClick(&pin, Qt::Key_L);
    QTest::mouseClick(&pin, Qt::RightButton, Qt::NoModifier, before.center());
    const QPoint textPos = menuPoint(pin, PinWindow::MenuItem::ToggleText);
    QVERIFY(!textPos.isNull());
    QTest::mouseClick(&pin, Qt::LeftButton, Qt::NoModifier, textPos);
    QVERIFY(pin.textMode());
    QVERIFY(text->ready());
    QTest::mouseDClick(&pin, Qt::LeftButton, Qt::NoModifier, before.center());
    QCOMPARE(closed.count(), 0);
    QTest::keyClick(&pin, Qt::Key_T);
    QVERIFY(!pin.textMode());
    QVERIFY(pin.isLocked());
    QCOMPARE(pin.cursor().shape(), Qt::ArrowCursor);
    QTest::keyClick(&pin, Qt::Key_L);
    drag(pin, QPoint(20, 15));
    QCOMPARE(pin.pinRect(), before.translated(20, 15));
  }

  void transformMenuAndSystemClose() {
    using Item = PinWindow::MenuItem;
    PinWindow pin(sample(), QPoint(100, 100));
    pin.setSurfaceForTest(QRect(0, 0, 640, 480));
    pin.showPin();
    QSignalSpy closed(&pin, &PinWindow::closed);
    QTest::mouseClick(&pin,
                      Qt::RightButton,
                      Qt::NoModifier,
                      pin.pinRect().center());
    const QPoint transforms = menuPoint(pin, Item::TransformMenu);
    QVERIFY(!transforms.isNull());
    QTest::mouseClick(&pin, Qt::LeftButton, Qt::NoModifier, transforms);
    for (Item item : {Item::Back,
                      Item::RotateLeft,
                      Item::RotateRight,
                      Item::FlipHorizontal,
                      Item::FlipVertical,
                      Item::ResetOrientation}) {
      const QPoint pos = menuPoint(pin, item);
      QVERIFY(!pos.isNull());
      QVERIFY(pin.windowHandle()->mask().contains(pos));
    }
    QTest::keyClick(&pin, Qt::Key_Escape);
    QCOMPARE(menuPoint(pin, Item::TransformMenu), transforms);
    QTest::mouseClick(&pin, Qt::LeftButton, Qt::NoModifier, transforms);
    QTest::mouseClick(&pin,
                      Qt::LeftButton,
                      Qt::NoModifier,
                      menuPoint(pin, Item::RotateLeft));
    QVERIFY(!pin.menuOpen());
    QCOMPARE(pin.pinRect().size(), QSize(100, 160));
    QCOMPARE(pin.windowHandle()->mask(), QRegion(pin.pinRect()));
    pin.hide();
    QCOMPARE(closed.count(), 0);
    pin.showPin();
    QVERIFY(pin.close());
    QVERIFY(!pin.isVisible());
    QCOMPARE(closed.count(), 1);
    pin.closePin();
    QCOMPARE(closed.count(), 1);
  }

  void menuMaskAndClose() {
    PinWindow pin(sample(), QPoint(30, 30));
    pin.setSurfaceForTest(QRect(0, 0, 800, 600));
    pin.showPin();
    QSignalSpy   closed(&pin, &PinWindow::closed);
    const QPoint center = pin.pinRect().center();
    QVERIFY(pin.windowHandle());
    const QRegion original(pin.pinRect());
    QCOMPARE(pin.windowHandle()->mask(), original);
    QTest::mouseClick(&pin, Qt::RightButton, Qt::NoModifier, center);
    QVERIFY(pin.menuOpen());
    const QRegion expanded = pin.windowHandle()->mask();
    QVERIFY(!expanded.subtracted(original).isEmpty());
    QVERIFY(!expanded.contains(QPoint(2, 2)));
    const QPoint lockPos = menuPoint(pin, PinWindow::MenuItem::ToggleLock);
    QVERIFY(!lockPos.isNull());
    QVERIFY(expanded.contains(lockPos));
    QTest::mouseClick(&pin, Qt::LeftButton, Qt::NoModifier, lockPos);
    QVERIFY(pin.isLocked());
    QVERIFY(!pin.menuOpen());
    QCOMPARE(pin.windowHandle()->mask(), original);
    QTest::mouseClick(&pin, Qt::RightButton, Qt::NoModifier, center);
    QTest::keyClick(&pin, Qt::Key_Escape);
    QVERIFY(!pin.menuOpen());
    QCOMPARE(closed.count(), 0);
    QTest::mouseDClick(&pin, Qt::LeftButton, Qt::NoModifier, center);
    QCOMPARE(closed.count(), 0);
    QTest::keyClick(&pin, Qt::Key_L);
    QTest::mouseDClick(&pin, Qt::LeftButton, Qt::NoModifier, center);
    QCOMPARE(closed.count(), 1);
    QVERIFY(!pin.isVisible());
  }
};

QTEST_MAIN(TestPinGestures)
#include "TestPinGestures.moc"
