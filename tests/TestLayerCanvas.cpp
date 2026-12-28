#include "editor/AnnotationCanvas.h"

#include <QAction>
#include <QInputMethodEvent>
#include <QLineEdit>
#include <QWheelEvent>
#include <QtTest>

using namespace pinpix;

namespace {
QImage background(QSize size = QSize(200, 120), QColor color = Qt::white) {
  QImage pixels(size, QImage::Format_ARGB32);
  pixels.fill(color);
  return pixels;
}

Annotation box(QPointF a, QPointF b, QColor color = Qt::red) {
  Annotation item;
  item.kind   = ToolKind::Rectangle;
  item.points = {a, b};
  item.color  = color;
  item.filled = true;
  return item;
}

QImage preview(AnnotationCanvas& canvas) {
  auto pixels = background(canvas.size(), Qt::transparent);
  canvas.render(&pixels, QPoint(), QRegion(), QWidget::DrawChildren);
  return pixels;
}

void drag(AnnotationCanvas& canvas, QPointF from, QPointF to) {
  // Intentionally omit move events to simulate window-system coalesced pointer
  // events.
  canvas.handleMousePress(from, Qt::LeftButton);
  canvas.handleMouseRelease(to, Qt::LeftButton);
}
}  // namespace

class TestLayerCanvas : public QObject {
  Q_OBJECT

private slots:
  void embeddedKeepsGeometryAndTransparency() {
    AnnotationCanvas canvas;
    canvas.setEmbedded(true);
    canvas.resize(400, 300);
    auto pixels = background({200, 100}, Qt::transparent);
    pixels.setDevicePixelRatio(2);
    for (int y = 40; y <= 60; ++y) {
      for (int x = 90; x <= 110; ++x) { pixels.setPixelColor(x, y, Qt::green); }
    }
    canvas.setImage(pixels);
    QCOMPARE(canvas.minimumSize(), QSize(0, 0));
    QCOMPARE(canvas.zoom(), 2.0);
    QCOMPARE(canvas.imageToWidgetForTest({0, 0}), QPointF(0, 50));
    const auto rendered = preview(canvas);
    QCOMPARE(rendered.pixelColor(200, 150), QColor(Qt::green));
    QCOMPARE(rendered.pixelColor(0, 0).alpha(), 0);
    QCOMPARE(rendered.pixelColor(25, 90).alpha(), 0);
    drag(canvas,
         {10, 10},
         {50, 80});  // Blank area outside the image creates no new layer
    QCOMPARE(canvas.document().count(), 0);

    canvas.resize(50, 25);
    canvas.setZoom(3);
    QCOMPARE(canvas.zoom(), 0.25);
    QCOMPARE(canvas.size(), QSize(50, 25));
    QWheelEvent wheel({15, 15},
                      {15, 15},
                      {},
                      {0, 120},
                      Qt::NoButton,
                      Qt::ControlModifier,
                      Qt::NoScrollPhase,
                      false);
    QCoreApplication::sendEvent(&canvas, &wheel);
    QVERIFY(!wheel.isAccepted());
    QCOMPARE(canvas.zoom(), 0.25);
    canvas.setEmbedded(false);
    canvas.setZoom(2);
    QCOMPARE(canvas.minimumSize(), QSize(400, 200));
    canvas.zoomToFit();
    canvas.resize(50, 25);
    QCOMPARE(canvas.zoom(), 0.25);
  }

  void transform_data() {
    QTest::addColumn<int>("turns");
    QTest::addColumn<bool>("mirror");
    for (int i = 0; i < 4; ++i) {
      QTest::addRow("turn-%d", i) << i << false;
      QTest::addRow("turn-%d-mirrored", i) << i << true;
    }
  }

  void transform() {
    QFETCH(int, turns);
    QFETCH(bool, mirror);
    LayeredImage image
        = LayeredImage::flat(background({300, 180}, Qt::transparent));
    image.base.setDevicePixelRatio(2);
    image.scale = 1.5;
    QVERIFY(image.reorient(QTransform().rotate(turns * 90)));
    if (mirror) { QVERIFY(image.reorient(QTransform::fromScale(-1, 1))); }

    AnnotationCanvas canvas;
    canvas.setEmbedded(true);
    canvas.setLayeredImage(image);
    const QSize size = turns % 2 ? QSize(180, 300) : QSize(300, 180);
    canvas.resize(size / 2);
    QCOMPARE(canvas.image().size(), size);

    // Compute display position manually from document coords instead of testing
    // the transform against itself.
    const auto screen = [&](QPointF pos) {
      const double  x = pos.x() * 1.5;
      const double  y = pos.y() * 1.5;
      const QPointF pixels[]
          = {{x, y}, {180 - y, x}, {300 - x, 180 - y}, {y, 300 - x}};
      QPointF oriented = pixels[turns];
      if (mirror) { oriented.rx() = size.width() - oriented.x(); }
      return oriented / 2;
    };
    QCOMPARE(canvas.imageToWidgetForTest({50, 40}), screen({50, 40}));
    canvas.setColor(Qt::blue);
    drag(canvas, screen({20, 20}), screen({100, 70}));
    QCOMPARE(canvas.document().count(), 1);
    QCOMPARE(canvas.document().at(0).points.at(0), QPointF(20, 20));
    QCOMPARE(canvas.document().at(0).points.at(1), QPointF(100, 70));
    canvas.setSelectedFilled(true);
    canvas.setTool(ToolKind::Select);
    canvas.selectAnnotation(-1);
    drag(canvas, screen({60, 40}), screen({80, 60}));
    QCOMPARE(canvas.selectedIndex(), 0);
    QCOMPARE(canvas.document().at(0).points.at(0), QPointF(40, 40));
    drag(canvas, screen({120, 90}), screen({160, 100}));
    QCOMPARE(canvas.document().at(0).points.at(1), QPointF(160, 100));

    const auto saved = canvas.layeredImage();
    QCOMPARE(saved.base.cacheKey(), image.base.cacheKey());
    QCOMPARE(saved.scale, image.scale);
    QCOMPARE(saved.orientation, image.orientation);
    QVERIFY(image.layers.items().isEmpty());
    const auto output = canvas.renderedImage();
    QCOMPARE(output, saved.render());
    QCOMPARE(output.size(), size);
    QCOMPARE(output.pixelColor((screen({80, 60}) * 2).toPoint()),
             QColor(Qt::blue));
    QCOMPARE(output.pixelColor((screen({10, 10}) * 2).toPoint()).alpha(), 0);
    QCOMPARE(preview(canvas).pixelColor(screen({80, 60}).toPoint()),
             QColor(Qt::blue));
    canvas.setLayeredImage(saved);
    canvas.undo();
    QCOMPARE(canvas.document().at(0).points.at(1), QPointF(120, 90));
  }

  void styleAndLayerShortcuts() {
    AnnotationCanvas canvas;
    canvas.setEmbedded(true);
    canvas.resize(200, 120);
    auto image = LayeredImage::flat(background());
    image.layers.reset(
        {box({10, 10}, {60, 60}), box({70, 10}, {120, 60}, Qt::blue)});
    canvas.setLayeredImage(image);
    QSignalSpy changes(&canvas, &AnnotationCanvas::documentChanged);
    QSignalSpy selection(&canvas, &AnnotationCanvas::selectionChanged);
    canvas.selectAnnotation(0);
    canvas.setColor(Qt::green);
    canvas.setStrokeWidth(8);
    canvas.setSelectedOpacity(0.5);
    canvas.setSelectedFilled(false);
    canvas.setSelectedFilled(false);
    canvas.moveSelectedLayer(-1);
    QCOMPARE(changes.count(), 4);
    QCOMPARE(canvas.document().at(0).color, QColor(Qt::green));
    QCOMPARE(canvas.document().at(0).width, 8);
    QCOMPARE(canvas.document().at(0).opacity, 0.5);
    QVERIFY(!canvas.document().at(0).filled);
    for (int i = 0; i < 4; ++i) {
      QTest::keyClick(&canvas, Qt::Key_Z, Qt::ControlModifier);
    }
    QCOMPARE(canvas.selectedIndex(), 0);
    QVERIFY(canvas.document().at(0) == image.layers.at(0));
    QTest::keyClick(&canvas, Qt::Key_Y, Qt::ControlModifier);
    QTest::keyClick(&canvas,
                    Qt::Key_Z,
                    Qt::ControlModifier | Qt::ShiftModifier);
    QCOMPARE(canvas.document().at(0).color, QColor(Qt::green));
    QCOMPARE(canvas.document().at(0).width, 8);

    QTest::keyClick(&canvas, Qt::Key_BracketRight);
    QCOMPARE(canvas.selectedIndex(), 1);
    QCOMPARE(canvas.document().at(1).color, QColor(Qt::green));
    canvas.undo();
    QCOMPARE(canvas.selectedIndex(), 0);
    canvas.redo();
    QCOMPARE(canvas.selectedIndex(), 1);
    QTest::keyClick(&canvas, Qt::Key_BracketLeft);
    QCOMPARE(canvas.selectedIndex(), 0);
    QTest::keyClick(&canvas, Qt::Key_D, Qt::ControlModifier);
    QCOMPARE(canvas.selectedIndex(), 1);
    QCOMPARE(canvas.document().count(), 3);
    QCOMPARE(canvas.document().at(1).points.first(), QPointF(22, 22));
    QTest::keyClick(&canvas, Qt::Key_Delete);
    QCOMPARE(canvas.document().count(), 2);
    QCOMPARE(canvas.selectedIndex(), -1);
    QCOMPARE(selection.last().at(0).toInt(), -1);
    canvas.undo();
    QCOMPARE(canvas.document().count(), 3);
  }

  void lockAndVisibility() {
    AnnotationCanvas canvas;
    canvas.setEmbedded(true);
    canvas.resize(200, 120);
    auto image = LayeredImage::flat(background());
    image.layers.reset(
        {box({20, 20}, {100, 100}), box({20, 20}, {100, 100}, Qt::blue)});
    canvas.setLayeredImage(image);
    canvas.setTool(ToolKind::Select);
    canvas.selectAnnotation(1);
    canvas.setSelectedLocked(true);
    const auto revision = canvas.document().revision();
    canvas.setSelectedOpacity(0.3);
    canvas.setSelectedFilled(false);
    canvas.setColor(Qt::green);
    canvas.setStrokeWidth(10);
    canvas.deleteSelected();
    QCOMPARE(canvas.document().revision(), revision);
    drag(canvas, {50, 50}, {50, 50});
    QCOMPARE(canvas.document().revision(), revision);
    QCOMPARE(canvas.selectedIndex(), 0);
    canvas.selectAnnotation(1);
    canvas.setSelectedVisible(false);
    QCOMPARE(canvas.renderedImage().pixelColor(50, 50), QColor(Qt::red));
    canvas.setSelectedLocked(false);
    drag(canvas, {50, 50}, {50, 50});
    QCOMPARE(canvas.selectedIndex(), 0);
    canvas.selectAnnotation(1);
    canvas.setSelectedVisible(true);
    canvas.setSelectedLocked(true);
    canvas.duplicateSelected();
    QCOMPARE(canvas.selectedIndex(), 2);
    QVERIFY(!canvas.document().at(2).locked);
    QCOMPARE(canvas.renderedImage().pixelColor(50, 50), QColor(Qt::blue));
  }

  void tracksIdenticalLayersAcrossUndo() {
    AnnotationCanvas canvas;
    auto             image = LayeredImage::flat(background());
    const auto       same  = box({20, 20}, {40, 40});
    image.layers.reset({same, same, same});
    canvas.setLayeredImage(image);
    canvas.selectAnnotation(1);
    canvas.moveSelectedLayer(1);
    QCOMPARE(canvas.selectedIndex(), 2);
    canvas.undo();
    QCOMPARE(canvas.selectedIndex(), 1);
    canvas.redo();
    QCOMPARE(canvas.selectedIndex(), 2);
    canvas.setColor(Qt::blue);
    canvas.undo();
    canvas.redo();
    QCOMPARE(canvas.selectedIndex(), 2);
    QCOMPARE(canvas.document().at(2).color, QColor(Qt::blue));
  }

  void textInputAndReedit() {
    AnnotationCanvas canvas;
    canvas.setEmbedded(true);
    auto image  = LayeredImage::flat(background({480, 300}));
    image.scale = 1.5;
    QVERIFY(image.reorient(QTransform().rotate(90)));
    Annotation label;
    label.kind    = ToolKind::Text;
    label.text    = QStringLiteral("existing");
    label.points  = {{20, 40}};
    label.opacity = 0.6;
    label.color   = Qt::green;
    label.width   = 5;
    image.layers.reset({label});
    canvas.resize(150, 240);
    canvas.setLayeredImage(image);
    canvas.setTool(ToolKind::Select);
    canvas.show();
    QCoreApplication::processEvents();
    QSignalSpy changes(&canvas, &AnnotationCanvas::documentChanged);
    QSignalSpy editing(&canvas, &AnnotationCanvas::textEditingChanged);
    const auto center = canvas.imageToWidgetForTest(label.bounds().center());
    drag(canvas, center, center + QPointF(-15, 30));
    QCOMPARE(canvas.document().at(0).points.first(), QPointF(60, 60));
    canvas.undo();
    changes.clear();

    canvas.handleDoubleClick(center);
    auto* editor = canvas.findChild<QLineEdit*>();
    QVERIFY(editor && canvas.isEditingText());
    QCOMPARE(editor->text(), label.text);
    QCOMPARE(canvas.color(), label.color);
    QCOMPARE(canvas.strokeWidth(), label.width);
    canvas.resize(100, 160);
    QVERIFY(canvas.isEditingText());
    QVERIFY(canvas.rect().contains(editor->geometry()));
    auto* action = new QAction(&canvas);
    action->setShortcut(QKeySequence(QStringLiteral("Ctrl+D")));
    canvas.addAction(action);
    QSignalSpy conflict(action, &QAction::triggered);
    QTest::keyClick(editor, Qt::Key_D, Qt::ControlModifier);
    QTest::keyClick(editor, Qt::Key_BracketLeft);
    QTest::keyClick(editor, Qt::Key_Z, Qt::ControlModifier);
    QTest::keyClick(editor, Qt::Key_Delete);
    QCOMPARE(conflict.count(), 0);
    QCOMPARE(changes.count(), 0);
    QTest::keyClick(editor, Qt::Key_Escape);
    QVERIFY(!canvas.isEditingText());
    QCOMPARE(changes.count(), 0);
    QVERIFY(canvas.document().at(0) == label);

    canvas.handleDoubleClick(
        canvas.imageToWidgetForTest(label.bounds().center()));
    editor->selectAll();
    QInputMethodEvent ime;
    ime.setCommitString(QStringLiteral("中文"));
    QCoreApplication::sendEvent(editor, &ime);
    canvas.finishTextEditing();
    canvas.finishTextEditing();
    QCOMPARE(changes.count(), 1);
    QCOMPARE(editing.count(), 4);
    QCOMPARE(canvas.document().at(0).text, QStringLiteral("中文"));
    QCOMPARE(canvas.document().at(0).color, label.color);
    QCOMPARE(canvas.document().at(0).width, label.width);
    QCOMPARE(canvas.document().at(0).opacity, label.opacity);
    canvas.undo();
    QVERIFY(canvas.document().at(0) == label);

    canvas.setTool(ToolKind::Text);
    canvas.handleMousePress({80, 100}, Qt::LeftButton);
    editor->setText(QStringLiteral("new"));
    canvas.setColor(Qt::cyan);
    canvas.setStrokeWidth(11);
    QVERIFY(canvas.isEditingText());
    canvas.setTool(ToolKind::Select);
    QCOMPARE(canvas.document().count(), 2);
    QCOMPARE(canvas.document().at(1).color, QColor(Qt::cyan));
    QCOMPARE(canvas.document().at(1).width, 11);
    canvas.undo();
    QCOMPARE(canvas.document().count(), 1);
  }

  void standaloneTextShortcutsAndCentering() {
    auto image  = LayeredImage::flat(background({300, 180}));
    image.scale = 1.5;
    QVERIFY(image.reorient(QTransform().rotate(90)));
    AnnotationCanvas canvas;
    canvas.resize(720, 540);
    canvas.setLayeredImage(image);
    canvas.setZoom(1.5);
    canvas.setTool(ToolKind::Text);
    canvas.show();
    QCoreApplication::processEvents();
    canvas.handleMousePress({405, 90}, Qt::LeftButton);
    auto* editor = canvas.findChild<QLineEdit*>();
    QVERIFY(editor && canvas.isEditingText());
    const auto reservedForText = [editor](Qt::Key key) {
      QKeyEvent event(QEvent::ShortcutOverride, key, Qt::ControlModifier);
      QCoreApplication::sendEvent(editor, &event);
      return event.isAccepted();
    };
    QVERIFY(reservedForText(Qt::Key_D));
    QVERIFY(reservedForText(Qt::Key_C));
    QVERIFY(reservedForText(Qt::Key_Z));
    QVERIFY(!reservedForText(Qt::Key_S));
    QVERIFY(!reservedForText(Qt::Key_Return));
    editor->setText(QStringLiteral("draft"));
    canvas.setFocus(Qt::MouseFocusReason);
    QVERIFY(!canvas.isEditingText());
    QCOMPARE(canvas.document().count(), 1);
    QCOMPARE(canvas.document().at(0).points.first(), QPointF(20, 40));

    canvas.setEmbedded(true);
    canvas.handleMousePress({360, 270}, Qt::LeftButton);
    QVERIFY(reservedForText(Qt::Key_S));
    QVERIFY(reservedForText(Qt::Key_Return));
    editor->setText(QStringLiteral("discard this"));
    canvas.setImage(background());
    QVERIFY(!canvas.isEditingText());
    QVERIFY(!canvas.document().canUndo());
    QCOMPARE(canvas.document().count(), 0);
  }

  void masksCacheAndDraft() {
    auto       image  = LayeredImage::flat(background());
    const auto secret = box({20, 20}, {40, 40});
    auto       mask   = box({0, 0}, {200, 120});
    mask.kind         = ToolKind::Mosaic;
    mask.locked       = true;
    mask.width        = 40;
    image.layers.reset({secret, mask});

    AnnotationCanvas canvas;
    canvas.setEmbedded(true);
    canvas.resize(200, 120);
    canvas.setLayeredImage(image);
    canvas.setTool(ToolKind::Select);
    const auto saved = canvas.renderedImage();
    QCOMPARE(preview(canvas), saved);
    QVERIFY(saved.pixelColor(30, 30) != QColor(Qt::red));
    canvas.handleMousePress({30, 30}, Qt::LeftButton);
    canvas.handleMouseMove({140, 60});
    const auto moving = preview(canvas);
    QCOMPARE(moving.pixelColor(30, 30), saved.pixelColor(30, 30));
    QCOMPARE(moving.pixelColor(140, 60), saved.pixelColor(140, 60));
    QCOMPARE(canvas.renderedImage().cacheKey(), saved.cacheKey());
    canvas.handleMouseRelease({140, 60}, Qt::LeftButton);
    canvas.selectAnnotation(-1);
    QVERIFY(canvas.renderedImage() != saved);
    QCOMPARE(preview(canvas), canvas.renderedImage());
    QVERIFY(canvas.document().undo());  // Compatibility for legacy callers
                                        // mutating the document directly
    QCOMPARE(canvas.renderedImage(), saved);

    canvas.selectAnnotation(1);
    canvas.setSelectedVisible(false);
    QVERIFY(!canvas.documentHasRegionEffect());
    canvas.selectAnnotation(-1);
    canvas.handleMousePress({30, 30}, Qt::LeftButton);
    canvas.handleMouseMove({140, 60});
    const auto clear = preview(canvas);
    QCOMPARE(clear.pixelColor(30, 30), QColor(Qt::white));
    QCOMPARE(clear.pixelColor(140, 60), QColor(Qt::red));
    QTest::keyClick(&canvas, Qt::Key_Escape);
    canvas.handleMouseRelease({140, 60}, Qt::LeftButton);
    QCOMPARE(canvas.document().at(0).points.first(), QPointF(20, 20));
    QCOMPARE(canvas.renderedImage().pixelColor(30, 30), QColor(Qt::red));
  }

  void scaledArrowAndNoOpGestures() {
    auto image  = LayeredImage::flat(background({800, 480}));
    image.scale = 2;
    QVERIFY(image.reorient(QTransform::fromScale(-1, 1)));
    AnnotationCanvas canvas;
    canvas.setEmbedded(true);
    canvas.resize(200, 120);
    canvas.setLayeredImage(image);
    canvas.setTool(ToolKind::Arrow);
    drag(canvas, {180, 20}, {60, 20});
    canvas.setTool(ToolKind::Select);
    QSignalSpy changes(&canvas, &AnnotationCanvas::documentChanged);
    drag(canvas, {120, 20}, {120, 20});
    QCOMPARE(changes.count(), 0);
    QCOMPARE(canvas.document().at(0).points.size(), 2);
    // Midpoint handle should hit within 4 widget pixels without snapping to the
    // pointer on press.
    drag(canvas, {120, 24}, {120, 84});
    QCOMPARE(changes.count(), 1);
    QCOMPARE(canvas.document().at(0).points.size(), 3);
    QCOMPARE(canvas.document().at(0).points.at(2), QPointF(160, 160));
    canvas.selectAnnotation(-1);
    drag(canvas, {120, 84}, {120, 84});
    QCOMPARE(canvas.selectedIndex(), 0);
    QCOMPARE(changes.count(), 1);
    canvas.undo();
    QCOMPARE(canvas.document().at(0).points.size(), 2);
    canvas.setImage(background());
    QCOMPARE(canvas.selectedIndex(), -1);
    QVERIFY(!canvas.document().canUndo());
    QVERIFY(!canvas.document().canRedo());
    QCOMPARE(canvas.document().count(), 0);
  }

  void longStrokeDragPreservesStackAndPoints() {
    auto       image = LayeredImage::flat(background());
    Annotation pen;
    pen.kind  = ToolKind::Pen;
    pen.color = Qt::green;
    for (int i = 0; i <= 256; ++i) { pen.points.append({10 + i / 4.0, 20}); }
    image.layers.reset({pen, box({90, 50}, {110, 70}, Qt::blue)});
    AnnotationCanvas canvas;
    canvas.setEmbedded(true);
    canvas.resize(200, 120);
    canvas.setLayeredImage(image);
    canvas.setTool(ToolKind::Select);
    canvas.handleMousePress({40, 20}, Qt::LeftButton);
    for (int i = 0; i < 200; ++i) {
      canvas.handleMouseMove({40 + i * 0.3, 20 + i * 0.2});
    }
    canvas.handleMouseMove({100, 60});
    const auto moving = preview(canvas);
    QCOMPARE(moving.pixelColor(40, 20), QColor(Qt::white));
    QCOMPARE(moving.pixelColor(80, 60), QColor(Qt::green));
    QCOMPARE(moving.pixelColor(100, 60), QColor(Qt::blue));
    QCOMPARE(canvas.document().at(0).points, pen.points);
    canvas.handleMouseRelease({100, 60}, Qt::LeftButton);
    Annotation expected = pen;
    expected.translate({60, 40});
    QCOMPARE(canvas.document().at(0).points, expected.points);
    canvas.undo();
    QCOMPARE(canvas.document().at(0).points, pen.points);
  }

  void altCopy_data() {
    QTest::addColumn<int>("kind");
    QTest::addColumn<bool>("select");
    for (const auto tool : {ToolKind::Rectangle,
                            ToolKind::Ellipse,
                            ToolKind::Arrow,
                            ToolKind::Text}) {
      QTest::addRow("select-%d", int(tool)) << int(tool) << true;
      QTest::addRow("same-tool-%d", int(tool)) << int(tool) << false;
    }
  }

  void altCopy() {
    QFETCH(int, kind);
    QFETCH(bool, select);
    Annotation item = box({10, 10}, {70, 50});
    item.filled     = false;
    item.kind       = ToolKind(kind);
    item.opacity    = 0.7;
    QPointF from(40, 30);
    if (item.kind == ToolKind::Arrow) {
      item.points = {{10, 20}, {70, 20}, from};
    } else if (item.kind == ToolKind::Text) {
      item.points = {{10, 20}};
      item.text   = QStringLiteral("Copy");
      from        = item.bounds().center();
    }
    const auto top   = box({100, 10}, {140, 60}, Qt::blue);
    auto       image = LayeredImage::flat(background());
    image.layers.reset({item, top});
    AnnotationCanvas canvas;
    canvas.setEmbedded(true);
    canvas.resize(image.displaySize());
    canvas.setLayeredImage(image);
    canvas.setTool(select ? ToolKind::Select : item.kind);
    canvas.selectAnnotation(0);  // Alt-drag from the bend handle should also
                                 // duplicate the whole arrow
    QSignalSpy changes(&canvas, &AnnotationCanvas::documentChanged);
    const auto send
        = [&](QEvent::Type type, QPointF pos, Qt::KeyboardModifiers mods) {
            QMouseEvent event(
                type,
                pos,
                canvas.mapToGlobal(pos),
                type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                type == QEvent::MouseButtonRelease ? Qt::NoButton
                                                   : Qt::LeftButton,
                mods);
            QCoreApplication::sendEvent(&canvas, &event);
          };
    const QPointF to = from + QPointF(82, 17);
    send(QEvent::MouseButtonPress, from, Qt::AltModifier);
    send(QEvent::MouseMove, to, Qt::AltModifier | Qt::ShiftModifier);
    QCOMPARE(changes.count(), 0);
    QVERIFY(!canvas.document().canUndo());
    QCOMPARE(canvas.document().count(), 2);
    QVERIFY(!canvas.isEditingText());
    send(QEvent::MouseButtonRelease, to, Qt::AltModifier | Qt::ShiftModifier);
    QCOMPARE(changes.count(), 1);
    QCOMPARE(canvas.document().count(), 3);
    QCOMPARE(canvas.selectedIndex(), 1);
    Annotation expected = item;
    expected.translate({82, 0});
    QVERIFY(canvas.document().at(0) == item);
    QVERIFY(canvas.document().at(1) == expected);
    QVERIFY(canvas.document().at(2) == top);
    canvas.undo();
    QVERIFY(!canvas.document().canUndo());
    QVERIFY(canvas.document().items() == image.layers.items());
    canvas.redo();
    QCOMPARE(canvas.document().count(), 3);
    QVERIFY(canvas.document().at(1) == expected);
  }

  void altCopyCancellationAndMisses() {
    auto image     = LayeredImage::flat(background());
    auto ellipse   = box({10, 10}, {100, 100});
    ellipse.kind   = ToolKind::Ellipse;
    ellipse.filled = false;
    auto locked    = box({120, 10}, {170, 50});
    locked.locked  = true;
    auto hidden    = box({120, 70}, {170, 110});
    hidden.visible = false;
    image.layers.reset({ellipse, locked, hidden});
    AnnotationCanvas canvas;
    canvas.setEmbedded(true);
    canvas.resize(image.displaySize());
    canvas.setLayeredImage(image);
    canvas.setTool(ToolKind::Select);
    QSignalSpy changes(&canvas, &AnnotationCanvas::documentChanged);
    const auto press = [&](QPointF point) {
      canvas.handleMousePress(point, Qt::LeftButton, Qt::AltModifier);
    };
    const auto release = [&](QPointF point) {
      canvas.handleMouseRelease(point, Qt::LeftButton, Qt::AltModifier);
    };
    const QPointF center(55, 55);
    press(center);
    release(center);
    press(center);
    canvas.handleMouseMove({94, 75}, Qt::AltModifier);
    release(center);
    press(center);
    canvas.handleMouseMove({94, 75}, Qt::AltModifier);
    QTest::keyClick(&canvas, Qt::Key_Escape, Qt::AltModifier);
    release({94, 75});
    press({12, 12});  // Corner of the ellipse bounding box
    release({100, 30});
    press({140, 30});  // Locked
    release({130, 90});
    press({140, 90});  // Hidden
    release({130, 30});
    canvas.setTool(ToolKind::Rectangle);
    press(center);  // Different tool
    release({100, 60});
    QCOMPARE(changes.count(), 0);
    QVERIFY(!canvas.document().canUndo());
    QVERIFY(canvas.document().items() == image.layers.items());
  }

  void shiftDragAfterRotation() {
    auto image  = LayeredImage::flat(background({400, 240}));
    image.scale = 2;
    QVERIFY(image.reorient(QTransform().rotate(90)));
    image.layers.reset({box({20, 20}, {60, 60})});
    AnnotationCanvas canvas;
    canvas.setEmbedded(true);
    canvas.resize(120, 200);
    canvas.setLayeredImage(image);
    canvas.setTool(ToolKind::Select);
    canvas.handleMousePress({80, 40}, Qt::LeftButton);
    canvas.handleMouseMove({73, 100});
    canvas.handleMouseRelease({73, 100}, Qt::LeftButton, Qt::ShiftModifier);
    QCOMPARE(canvas.document().at(0).points.first(), QPointF(80, 20));
    canvas.undo();
    canvas.handleMousePress({80, 40}, Qt::LeftButton, Qt::AltModifier);
    canvas.handleMouseRelease({45, 47},
                              Qt::LeftButton,
                              Qt::AltModifier | Qt::ShiftModifier);
    QCOMPARE(canvas.document().count(), 2);
    QCOMPARE(canvas.document().at(1).points.first(), QPointF(20, 55));
  }

  void altPreviewPreservesLayerOrderAndMasks() {
    auto             image  = LayeredImage::flat(background());
    const auto       source = box({20, 20}, {60, 60});
    const auto       front  = box({115, 10}, {135, 70}, Qt::blue);
    AnnotationCanvas canvas;
    canvas.setEmbedded(true);
    canvas.resize(image.displaySize());
    const auto start = [&] {
      canvas.setLayeredImage(image);
      canvas.handleMousePress({40, 40}, Qt::LeftButton, Qt::AltModifier);
      canvas.handleMouseMove({120, 40}, Qt::AltModifier);
    };
    image.layers.reset({source, front});
    start();
    const auto visible = preview(canvas);
    QCOMPARE(visible.pixelColor(40, 40), QColor(Qt::red));
    QCOMPARE(visible.pixelColor(105, 40), QColor(Qt::red));
    QCOMPARE(visible.pixelColor(120, 40), QColor(Qt::blue));
    auto mask   = box({0, 0}, {200, 120});
    mask.kind   = ToolKind::Mosaic;
    mask.locked = true;
    mask.width  = 60;
    image.layers.reset({source, mask});
    start();
    const auto covered = preview(canvas);
    const auto before  = image.render();
    QCOMPARE(covered.pixelColor(40, 40), before.pixelColor(40, 40));
    QCOMPARE(covered.pixelColor(120, 40), before.pixelColor(120, 40));
    canvas.handleMouseRelease({120, 40}, Qt::LeftButton, Qt::AltModifier);
    QCOMPARE(canvas.document().at(2).kind, ToolKind::Mosaic);
    canvas.selectAnnotation(-1);
    QCOMPARE(preview(canvas), canvas.renderedImage());
  }

  void badgesContinueAfterDeletingMiddle() {
    AnnotationCanvas canvas;
    canvas.setEmbedded(true);
    canvas.resize(200, 120);
    canvas.setImage(background());
    canvas.setTool(ToolKind::Number);
    for (int x : {20, 60, 100}) {
      canvas.handleMousePress(QPointF(x, 40), Qt::LeftButton);
    }
    canvas.selectAnnotation(1);
    canvas.deleteSelected();
    canvas.selectAnnotation(1);
    canvas.setSelectedVisible(false);
    canvas.handleMousePress({140, 40}, Qt::LeftButton);
    QCOMPARE(canvas.document().count(), 3);
    QCOMPARE(canvas.document().at(2).text, QStringLiteral("4"));
    canvas.undo();
    QCOMPARE(canvas.document().count(), 2);
    canvas.redo();
    QCOMPARE(canvas.document().at(2).text, QStringLiteral("4"));
  }

  void maskGestureCoversBothPositions_data() {
    QTest::addColumn<int>("kind");
    QTest::newRow("mosaic") << int(ToolKind::Mosaic);
    QTest::newRow("blur") << int(ToolKind::Blur);
  }

  void maskGestureCoversBothPositions() {
    QFETCH(int, kind);
    auto base = background();
    for (int y = 0; y < base.height(); ++y) {
      for (int x = 0; x < base.width(); ++x) {
        base.setPixelColor(x, y, x % 2 ? Qt::blue : Qt::yellow);
      }
    }
    AnnotationCanvas canvas;
    canvas.setEmbedded(true);
    canvas.resize(base.size());
    canvas.setImage(base);
    canvas.setTool(ToolKind(kind));
    QSignalSpy changes(&canvas, &AnnotationCanvas::documentChanged);
    canvas.handleMousePress({20, 20}, Qt::LeftButton);
    QVERIFY(canvas.isGestureActive());
    canvas.handleMouseMove({80, 80});
    QString reason;
    QVERIFY(!canvas.requireIdleGesture(&reason));
    QVERIFY(reason.contains(QStringLiteral("Esc")));
    canvas.setTool(ToolKind::Pen);
    canvas.undo();
    canvas.redo();
    QCOMPARE(canvas.tool(), ToolKind(kind));
    QCOMPARE(changes.count(), 0);
    QVERIFY(canvas.isGestureActive());
    const auto first = preview(canvas);
    QVERIFY(first.pixel(50, 50) != base.pixel(50, 50));
    QCOMPARE(first.pixel(50, 50), first.pixel(51, 50));
    QCOMPARE(first.pixel(150, 50), base.pixel(150, 50));
    canvas.handleMouseRelease({80, 80}, Qt::LeftButton);
    QVERIFY(!canvas.isGestureActive());
    QCOMPARE(changes.count(), 1);
    const auto saved = canvas.renderedImage();
    QVERIFY(saved.pixel(50, 50) != base.pixel(50, 50));

    canvas.setTool(ToolKind::Select);
    canvas.handleMousePress({50, 50}, Qt::LeftButton);
    canvas.handleMouseMove({150, 50});
    QVERIFY(canvas.isGestureActive());
    canvas.setSelectedVisible(false);
    canvas.setSelectedOpacity(0);
    canvas.duplicateSelected();
    canvas.deleteSelected();
    canvas.selectAnnotation(-1);
    QCOMPARE(canvas.selectedIndex(), 0);
    QCOMPARE(changes.count(), 1);
    const auto moving = preview(canvas);
    QCOMPARE(moving.pixel(50, 50), saved.pixel(50, 50));
    QVERIFY(moving.pixel(150, 50) != base.pixel(150, 50));
    QCOMPARE(moving.pixel(150, 50), moving.pixel(151, 50));
    QVERIFY(canvas.isGestureActive());
    QTest::keyClick(&canvas, Qt::Key_Escape);
    QVERIFY(!canvas.isGestureActive());
    canvas.handleMouseRelease({150, 50}, Qt::LeftButton);
    QCOMPARE(changes.count(), 1);
    QCOMPARE(preview(canvas), saved);

    // Dragging a handle to zero width or outside the image must never silently
    // drop the redaction.
    canvas.selectAnnotation(0);
    drag(canvas, {80, 80}, {20, 80});
    drag(canvas, {50, 50}, {350, 50});
    QCOMPARE(changes.count(), 1);
    QCOMPARE(canvas.renderedImage(), saved);
    drag(canvas, {50, 50}, {150, 50});
    QCOMPARE(changes.count(), 2);
    QCOMPARE(canvas.renderedImage().pixel(50, 50), base.pixel(50, 50));
    QVERIFY(canvas.renderedImage().pixel(150, 50) != base.pixel(150, 50));
    canvas.undo();
    QCOMPARE(canvas.renderedImage(), saved);
  }

  void maskedTextCannotSurfaceThroughEditor() {
    Annotation text;
    text.kind   = ToolKind::Text;
    text.text   = QStringLiteral("masked");
    text.points = {{20, 25}};
    auto mask   = box({10, 10}, {180, 100});
    mask.kind   = ToolKind::Mosaic;
    mask.locked = true;
    auto image  = LayeredImage::flat(background());
    image.layers.reset({text, mask});
    AnnotationCanvas canvas;
    canvas.setEmbedded(true);
    canvas.resize(image.displaySize());
    canvas.setLayeredImage(image);
    canvas.setTool(ToolKind::Select);
    const auto at = text.bounds().center();
    QSignalSpy status(&canvas, &AnnotationCanvas::statusMessage);
    canvas.handleDoubleClick(at);
    QVERIFY(!canvas.isEditingText());
    QVERIFY(!canvas.findChild<QLineEdit*>());
    QVERIFY(!status.isEmpty());
    QCOMPARE(preview(canvas), image.render());
    canvas.selectAnnotation(1);
    canvas.setSelectedVisible(false);
    canvas.handleDoubleClick(at);
    QVERIFY(canvas.isEditingText());
    canvas.finishTextEditing();
  }

  void middleButtonPanHasGestureLifetime() {
    AnnotationCanvas canvas;
    canvas.setImage(background());
    canvas.handleMousePress({25, 25}, Qt::MiddleButton);
    QVERIFY(canvas.isGestureActive());
    canvas.handleMouseRelease({25, 25}, Qt::MiddleButton);
    QVERIFY(!canvas.isGestureActive());
  }
};

QTEST_MAIN(TestLayerCanvas)
#include "TestLayerCanvas.moc"
