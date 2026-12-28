#include "editor/AnnotationCanvas.h"
#include "pin/PinTools.h"
#include "pin/PinWindow.h"

#include <QAbstractButton>
#include <QLineEdit>
#include <QLineF>
#include <QRegion>
#include <QWheelEvent>
#include <QWindow>
#include <QtTest>

using namespace pinpix;

namespace {

LayeredImage sample() {
  QImage base(480, 320, QImage::Format_ARGB32);
  base.fill(Qt::white);
  base.setPixelColor(17, 23, Qt::blue);
  base.setDevicePixelRatio(2);
  auto image = LayeredImage::flat(base);
  // Explicit document scale takes precedence over image DPR; logical pin is 300
  // x 200.
  image.scale = 1.6;
  return image;
}

Annotation marker() {
  Annotation layer;
  layer.kind   = ToolKind::Rectangle;
  layer.color  = Qt::green;
  layer.filled = true;
  layer.points = {{10, 10}, {35, 30}};
  return layer;
}

void showPin(PinWindow& pin, const QRect& surface = QRect(0, 0, 900, 600)) {
  pin.setSurfaceForTest(surface);
  pin.showPin();
  QCoreApplication::processEvents();
}

AnnotationCanvas* begin(PinWindow& pin) {
  QTest::keyClick(&pin, Qt::Key_Space);
  if (!pin.isEditing()) { return nullptr; }
  for (auto* canvas : pin.findChildren<AnnotationCanvas*>()) {
    if (canvas->isVisible()) { return canvas; }
  }
  return nullptr;
}

void draw(AnnotationCanvas* canvas,
          QPoint            from = QPoint(60, 40),
          QPoint            to   = QPoint(150, 110)) {
  QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, from);
  QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, to);
}

}  // namespace

class TestPinEditing : public QObject {
  Q_OBJECT

private slots:
  void inputRegionFollowsTools() {
    // Second screen has a non-zero origin; both input region and child widgets
    // must use surface-local coordinates.
    const QRect surface(-900, 35, 900, 600);
    PinWindow   pin(sample(), QPoint(240, 120));
    showPin(pin, surface);
    QVERIFY(pin.windowHandle());
    const QRect   local = pin.pinRect().translated(-surface.topLeft());
    const QRegion original(local);
    QCOMPARE(pin.windowHandle()->mask(), original);
    QSignalSpy editor(&pin, &PinWindow::editRequested);
    QSignalSpy closed(&pin, &PinWindow::closed);
    auto*      canvas = begin(pin);
    QVERIFY(canvas);
    QCOMPARE(canvas->geometry(), local);
    auto* tools = pin.findChild<PinTools*>();
    QVERIFY(tools && tools->isVisible());
    QVERIFY(!tools->geometry().intersects(local));
    const QRect old = tools->geometry();
    QCOMPARE(pin.windowHandle()->mask(), original.united(old));

    const QPoint grip(12, tools->height() / 2);
    QTest::mousePress(tools, Qt::LeftButton, Qt::NoModifier, grip);
    const QPoint global = pin.mapToGlobal(pin.rect().bottomRight());
    QMouseEvent  move(QEvent::MouseMove,
                      tools->mapFromGlobal(global),
                      global,
                      Qt::NoButton,
                      Qt::LeftButton,
                      Qt::NoModifier);
    QCoreApplication::sendEvent(tools, &move);
    QTest::mouseRelease(tools, Qt::LeftButton, Qt::NoModifier, grip);
    QVERIFY(tools->geometry() != old);
    QVERIFY(pin.rect().contains(tools->geometry()));
    QCOMPARE(pin.windowHandle()->mask(), original.united(tools->geometry()));
    QVERIFY(!pin.windowHandle()->mask().contains(old.center()));
    QVERIFY(!pin.windowHandle()->mask().contains(QPoint(5, 5)));

    QTest::keyClick(&pin, Qt::Key_Escape);
    QVERIFY(!pin.isEditing());
    QVERIFY(pin.isVisible());
    QCOMPARE(pin.windowHandle()->mask(), original);
    QCOMPARE(editor.count(), 0);
    QCOMPARE(closed.count(), 0);
  }

  void escapeDiscardsOnlyTheDraft() {
    auto source = sample();
    source.layers.add(marker());
    auto other = marker();
    other.translate(QPointF(90, 60));
    source.layers.add(other);
    QVERIFY(source.layers.undo());
    const QImage original = source.render();
    PinWindow    pin(source, QPoint(180, 120));
    showPin(pin);
    QSignalSpy closed(&pin, &PinWindow::closed);
    auto*      canvas = begin(pin);
    QVERIFY(canvas);
    QVERIFY(canvas->document().canRedo());
    QTest::keyClick(canvas, Qt::Key_4);
    QCOMPARE(canvas->tool(), ToolKind::Arrow);
    draw(canvas);
    QCOMPARE(canvas->document().count(), 2);
    QVERIFY(!canvas->document().canRedo());
    QVERIFY(canvas->renderedImage() != original);
    QCOMPARE(pin.image(), original);
    QVERIFY(pin.layeredImage().layers.items() == source.layers.items());

    // Send key event to the focused canvas with the newly selected arrow to
    // verify event dispatch.
    QTest::keyClick(canvas, Qt::Key_Escape);
    QVERIFY(!pin.isEditing());
    QCOMPARE(closed.count(), 0);
    QCOMPARE(pin.image(), original);
    auto after = pin.layeredImage();
    QCOMPARE(after.base, source.base);
    QCOMPARE(after.layers.revision(), source.layers.revision());
    QVERIFY(after.layers.redo());
    QCOMPARE(after.layers.count(), 2);
    QVERIFY(after.layers.at(1) == other);
    QCOMPARE(pin.windowHandle()->mask(), QRegion(pin.pinRect()));
  }

  void undoAcrossEditSessions() {
    auto source = sample();
    source.layers.add(marker());
    PinWindow pin(source, QPoint(100, 80));
    showPin(pin);
    QSignalSpy  copy(&pin, &PinWindow::copyRequested);
    QSignalSpy  save(&pin, &PinWindow::saveRequested);
    const QRect initial = pin.pinRect();
    auto*       canvas  = begin(pin);
    QVERIFY(canvas);
    QTest::keyClick(canvas, Qt::Key_2);
    QCOMPARE(canvas->tool(), ToolKind::Rectangle);
    draw(canvas);
    QCOMPARE(canvas->document().count(), 2);
    const auto expected = canvas->renderedImage();
    QVERIFY(expected != source.render());
    QCOMPARE(pin.image(), source.render());
    QTest::keyClick(&pin, Qt::Key_Space);
    QVERIFY(!pin.isEditing());
    QCOMPARE(pin.pinRect(), initial);
    QCOMPARE(pin.image(), expected);
    QCOMPARE(pin.windowHandle()->mask(), QRegion(initial));
    const auto committed = pin.layeredImage();
    QCOMPARE(committed.base, source.base);
    QCOMPARE(committed.base.devicePixelRatio(), 2.0);
    QCOMPARE(committed.scale, source.scale);
    QCOMPARE(committed.layers.count(), 2);
    QVERIFY(committed.layers.at(0) == marker());
    QVERIFY(committed.layers.canUndo());
    QCOMPARE(committed.render(), expected);
    QCOMPARE(source.layers.count(), 1);
    QTest::keyClick(&pin, Qt::Key_C, Qt::ControlModifier);
    QTest::keyClick(&pin, Qt::Key_S, Qt::ControlModifier);
    for (const auto* spy : {&copy, &save}) {
      QCOMPARE(spy->count(), 1);
      QCOMPARE(qvariant_cast<QImage>(spy->first().first()), expected);
    }

    canvas = begin(pin);
    QVERIFY(canvas);
    QTest::keyClick(canvas, Qt::Key_Z, Qt::ControlModifier);
    QCOMPARE(canvas->renderedImage(), source.render());
    QCOMPARE(pin.image(), expected);
    QTest::keyClick(&pin, Qt::Key_Return);
    QCOMPARE(pin.image(), source.render());
    QVERIFY(pin.layeredImage().layers.canRedo());

    // Undoing to an empty layer must still preserve two redo steps, including
    // the step existing before the pin opened.
    canvas = begin(pin);
    QVERIFY(canvas);
    QTest::keyClick(canvas, Qt::Key_Z, Qt::ControlModifier);
    QCOMPARE(canvas->document().count(), 0);
    QTest::keyClick(&pin, Qt::Key_Enter);
    QVERIFY(!pin.isEditing());
    QCOMPARE(pin.image(), source.base);
    QVERIFY(pin.layeredImage().layers.canRedo());
    canvas = begin(pin);
    QVERIFY(canvas);
    QTest::keyClick(canvas, Qt::Key_Y, Qt::ControlModifier);
    QCOMPARE(canvas->renderedImage(), source.render());
    QTest::keyClick(canvas, Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
    QCOMPARE(canvas->renderedImage(), expected);
    QTest::keyClick(&pin, Qt::Key_Space);
    QCOMPARE(pin.image(), expected);
  }

  void moveExistingLayerWithoutFlattening() {
    auto source = sample();
    source.layers.add(marker());
    PinWindow pin(source, QPoint(180, 120));
    showPin(pin);
    QCOMPARE(pin.image().pixelColor(25, 23), QColor(Qt::green));
    auto* canvas = begin(pin);
    QVERIFY(canvas);
    QTest::keyClick(canvas, Qt::Key_0);
    QCOMPARE(canvas->tool(), ToolKind::Blur);
    QTest::keyClick(canvas, Qt::Key_1);
    QCOMPARE(canvas->tool(), ToolKind::Select);
    QCOMPARE(canvas->size(), QSize(300, 200));
    draw(canvas, QPoint(24, 20), QPoint(64, 45));
    QCOMPARE(canvas->selectedIndex(), 0);
    QTest::keyClick(&pin, Qt::Key_Return);
    const auto moved = pin.layeredImage();
    QCOMPARE(moved.base, source.base);
    QCOMPARE(moved.layers.count(), 1);
    QCOMPARE(moved.layers.at(0).points.size(), 2);
    // Moving 40 x 25 logical pixels corresponds to a 64 x 40 base-image pixel
    // offset.
    QCOMPARE(moved.layers.at(0).points.first(), QPointF(50, 35));
    QCOMPARE(moved.layers.at(0).points.last(), QPointF(75, 55));
    QCOMPARE(pin.image().pixelColor(25, 23), QColor(Qt::white));
    QCOMPARE(pin.image().pixelColor(89, 63), QColor(Qt::green));
    canvas = begin(pin);
    QVERIFY(canvas);
    QTest::keyClick(canvas, Qt::Key_Z, Qt::ControlModifier);
    QCOMPARE(canvas->renderedImage(), source.render());
    QTest::keyClick(&pin, Qt::Key_Return);
    QCOMPARE(pin.image(), source.render());
  }

  void orientationZoomAndDocumentScale() {
    const auto source = sample();
    PinWindow  pin(source, QPoint(240, 160));
    showPin(pin);
    QTest::keyClick(&pin, Qt::Key_R);
    QTest::keyClick(&pin, Qt::Key_H);
    // Rotating right then flipping horizontally swaps the two axes; verify
    // individual pixels directly on an asymmetric base image.
    QCOMPARE(pin.image().pixelColor(23, 17), QColor(Qt::blue));
    for (bool opacity : {false, true}) {
      const QPoint center = pin.pinRect().center();
      QWheelEvent  wheel(center,
                         pin.mapToGlobal(center),
                         QPoint(),
                         QPoint(0, opacity ? -120 : 120),
                         Qt::NoButton,
                         opacity ? Qt::ControlModifier : Qt::NoModifier,
                         Qt::NoScrollPhase,
                         false);
      QCoreApplication::sendEvent(&pin, &wheel);
    }
    const auto rect = pin.pinRect();
    QCOMPARE(rect.size(), QSize(220, 330));
    auto* canvas = begin(pin);
    QVERIFY(canvas);
    QCOMPARE(canvas->geometry(), rect);
    QTest::keyClick(canvas, Qt::Key_2);
    canvas->setColor(Qt::red);
    canvas->setStrokeWidth(4);
    draw(canvas, QPoint(22, 44), QPoint(110, 220));
    QTest::keyClick(&pin, Qt::Key_Return);
    const auto edited = pin.layeredImage();
    QVERIFY(!pin.isEditing());
    QCOMPARE(edited.base, source.base);
    QCOMPARE(edited.scale, 1.6);
    QCOMPARE(edited.layers.count(), 1);
    const auto& points = edited.layers.at(0).points;
    // Swap view x/y, divide by 1.1 for document coordinates, then multiply
    // by 1.6 for base-image pixels.
    QCOMPARE(points.size(), 2);
    QVERIFY(QLineF(points[0], QPointF(40, 20)).length() < 0.01);
    QVERIFY(QLineF(points[1], QPointF(200, 100)).length() < 0.01);
    QCOMPARE(pin.image().size(), QSize(320, 480));
    QCOMPARE(pin.image().pixelColor(32, 160), QColor(Qt::red));
    QCOMPARE(pin.image().pixelColor(110, 180), QColor(Qt::white));
    QCOMPARE(pin.pinRect(), rect);
    QCOMPARE(pin.zoom(), 1.1);
    QCOMPARE(pin.pinOpacity(), 0.9);
    QTest::keyClick(&pin, Qt::Key_0);
    QCOMPARE(pin.image().size(), QSize(480, 320));
    QCOMPARE(pin.image().pixelColor(17, 23), QColor(Qt::blue));
    QCOMPARE(pin.image().pixelColor(160, 32), QColor(Qt::red));
    QVERIFY(pin.layeredImage().layers.items() == edited.layers.items());
  }

  void textConsumesSpaceDigitsAndEscape() {
    PinWindow pin(sample(), QPoint(180, 120));
    showPin(pin);
    auto* canvas = begin(pin);
    QVERIFY(canvas);
    QTest::keyClick(canvas, Qt::Key_7);
    QCOMPARE(canvas->tool(), ToolKind::Text);
    for (bool cancel : {true, false}) {
      QTest::mouseClick(canvas, Qt::LeftButton, Qt::NoModifier, QPoint(45, 40));
      auto* edit = canvas->findChild<QLineEdit*>();
      QVERIFY(edit && edit->isVisible());
      QTest::keyClicks(edit, QStringLiteral("pin 2 09"));
      QCOMPARE(edit->text(), QStringLiteral("pin 2 09"));
      QCOMPARE(canvas->tool(), ToolKind::Text);
      QVERIFY(pin.isEditing());
      QTest::keyClick(edit, cancel ? Qt::Key_Escape : Qt::Key_Return);
      QVERIFY(!canvas->isEditingText());
      QVERIFY(pin.isEditing());
      QCOMPARE(canvas->document().count(), cancel ? 0 : 1);
    }
    auto* tools = pin.findChild<PinTools*>();
    QVERIFY(tools);
    auto* accept = tools->findChild<QAbstractButton*>(QStringLiteral("accept"));
    QVERIFY(accept);
    QTest::mouseClick(accept, Qt::LeftButton);
    QVERIFY(!pin.isEditing());
    const auto committed = pin.layeredImage();
    QCOMPARE(committed.layers.count(), 1);
    QCOMPARE(committed.layers.at(0).text, QStringLiteral("pin 2 09"));
  }

  void openFullEditor() {
    const auto source = sample();
    PinWindow  pin(source, QPoint(180, 120));
    showPin(pin);
    QSignalSpy editor(&pin, &PinWindow::editRequested);
    QTest::keyClick(&pin, Qt::Key_E, Qt::ControlModifier);
    QCOMPARE(editor.count(), 1);
    QCOMPARE(qvariant_cast<QImage>(editor.takeFirst().first()), source.base);
    auto* canvas = begin(pin);
    QVERIFY(canvas);
    QTest::keyClick(canvas, Qt::Key_3);
    draw(canvas);
    const auto expected = canvas->renderedImage();
    QVERIFY(expected != source.base);
    QCOMPARE(editor.count(), 0);
    QTest::keyClick(&pin, Qt::Key_E, Qt::ControlModifier);
    QCOMPARE(editor.count(), 1);
    QCOMPARE(qvariant_cast<QImage>(editor.first().first()), expected);
    QVERIFY(!pin.isEditing());
    QCOMPARE(pin.image(), expected);
    QCOMPARE(pin.layeredImage().base, source.base);
    QCOMPARE(pin.layeredImage().layers.count(), 1);
  }
};

QTEST_MAIN(TestPinEditing)
#include "TestPinEditing.moc"
