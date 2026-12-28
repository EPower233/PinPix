#include "overlay/Overlay.h"

#include <QCursor>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QtTest>

using namespace pinpix;

namespace {

// Selection and pointer use overlay-local logical coords. Virtual output has a
// non-zero origin with drag room on right/bottom.
const QRect   desktop(-80, -40, 800, 600);
const QRectF  crop(120, 100, 400, 240);
const QPointF first(180, 160);
const QPointF last(300, 240);
const QPointF inside(240, 200);
const QPointF stroke(210, 160);
const QColor  ink(220, 30, 90);

struct Scene {
  Overlay overlay;
  QImage  physical;

  explicit Scene(double scale = 1.0, bool checkerboard = false)
      : physical(desktop.size() * scale, QImage::Format_ARGB32) {
    // Each physical pixel encodes its position to distinguish source cropping
    // from upscaling the preview.
    for (int y = 0; y < physical.height(); ++y) {
      auto* row = reinterpret_cast<QRgb*>(physical.scanLine(y));
      for (int x = 0; x < physical.width(); ++x) {
        if (checkerboard) {
          row[x]
              = ((x / 5 + y / 5) % 2) ? qRgb(230, 230, 230) : qRgb(22, 22, 22);
        } else {
          row[x] = qRgb(x % 173, y % 199, (x + y) % 223);
        }
      }
    }
    overlay.setVirtualGeometry(desktop);
    overlay.setAnnotationEnabled(true);
    SelectionResult pick;
    pick.mode        = SelectionMode::Rect;
    pick.logicalRect = crop.translated(desktop.topLeft());
    overlay.beginAnnotating(pick, physical, scale);
  }

  ~Scene() { overlay.stopSelection(); }

  void mouse(QEvent::Type type, QPointF pos, Qt::KeyboardModifiers modifiers) {
    const auto button
        = type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton;
    const auto held
        = type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton;
    QMouseEvent event(type,
                      pos,
                      pos + desktop.topLeft(),
                      button,
                      held,
                      modifiers);
    QCoreApplication::sendEvent(&overlay, &event);
  }

  void drag(QPointF               from,
            QPointF               to,
            Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
    mouse(QEvent::MouseButtonPress, from, modifiers);
    if (from != to) { mouse(QEvent::MouseMove, to, modifiers); }
    mouse(QEvent::MouseButtonRelease, to, modifiers);
  }

  void rectangle() {
    QTest::keyClick(&overlay, Qt::Key_2);
    overlay.setAnnotationColor(ink);
    overlay.setAnnotationWidth(4);
    drag(first, last);
    QTest::keyClick(&overlay, Qt::Key_1);
  }

  void undo() { QTest::keyClick(&overlay, Qt::Key_Z, Qt::ControlModifier); }

  // Always render to a 1:1 logical-pixel offscreen buffer so host screen DPR is
  // not mistaken for screenshot scaling.
  QImage preview() {
    QImage image(overlay.size(), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    overlay.render(&image);
    return image;
  }
};

class PaintTracker : public QObject {
public:
  QRegion painted;

  bool eventFilter(QObject*, QEvent* event) override {
    if (event->type() == QEvent::Paint) {
      painted += static_cast<QPaintEvent*>(event)->region();
    }
    return false;
  }
};

}  // namespace

class TestOverlayLayers : public QObject {
  Q_OBJECT

private slots:
  void croppedPhysicalSource_data() {
    QTest::addColumn<double>("scale");
    QTest::newRow("native") << 1.0;
    QTest::newRow("fractional") << 1.25;
    QTest::newRow("retina") << 2.0;
  }

  void croppedPhysicalSource() {
    QFETCH(double, scale);
    Scene scene(scale);
    auto& overlay = scene.overlay;
    scene.rectangle();
    const auto original = overlay.layeredCapture();
    QCOMPARE(original.layers.count(), 1);
    QCOMPARE(original.layers.at(0).kind, ToolKind::Rectangle);
    QCOMPARE(original.layers.at(0).points,
             QVector<QPointF>({{60, 60}, {180, 140}}));

    // Crop again; annotations stay anchored at the same screen coords and
    // snapshots remain independently undoable.
    const QRectF next(132, 108, 364, 220);
    overlay.applySelectionLocal(next);
    auto        layers = overlay.layeredCapture();
    const auto  flat   = overlay.annotatedCapture();
    const QRect pixels(qRound(132 * scale),
                       qRound(108 * scale),
                       qRound(364 * scale),
                       qRound(220 * scale));
    QCOMPARE(layers.base, scene.physical.copy(pixels));
    QCOMPARE(layers.scale, scale);
    QCOMPARE(flat.scale, scale);
    QCOMPARE(layers.layers.count(), 1);
    QCOMPARE(layers.layers.at(0).points,
             QVector<QPointF>({{48, 52}, {168, 132}}));
    QCOMPARE(layers.render(), flat.image);
    QCOMPARE(flat.image.pixelColor(qRound(80 * scale), qRound(52 * scale)),
             ink);
    QVERIFY(layers.layers.undo());
    QCOMPARE(layers.render(), layers.base);
    QCOMPARE(overlay.annotatedCapture().image, flat.image);
    QCOMPARE(original.layers.at(0).points.first(), QPointF(60, 60));
  }

  void styleEditsAreSeparateUndoSteps() {
    Scene scene;
    auto& overlay = scene.overlay;
    scene.rectangle();
    QTest::keyClick(&overlay, Qt::Key_3);
    scene.drag({350, 180}, {450, 260});
    QTest::keyClick(&overlay, Qt::Key_1);
    QCOMPARE(overlay.currentTool(), ToolKind::Select);
    scene.drag(stroke, stroke);
    QCOMPARE(overlay.selectedIndex(), 0);
    const auto& doc = overlay.document();
    QCOMPARE(doc.count(), 2);
    const auto before   = doc.items();
    const auto original = overlay.composedSelection();
    overlay.setAnnotationColor(Qt::blue);
    QCOMPARE(doc.at(0).color, QColor(Qt::blue));
    QCOMPARE(doc.at(0).width, 4);
    QCOMPARE(overlay.composedSelection().pixelColor(90, 60), QColor(Qt::blue));
    overlay.setAnnotationWidth(11);
    QCOMPARE(doc.at(0).width, 11);
    QVERIFY(doc.at(1) == before.at(1));
    QCOMPARE(overlay.composedSelection(), overlay.annotatedCapture().image);
    scene.undo();
    QCOMPARE(doc.at(0).width, 4);
    QCOMPARE(doc.at(0).color, QColor(Qt::blue));
    scene.undo();
    QVERIFY(doc.items() == before);
    QCOMPARE(overlay.composedSelection(), original);
  }

  void duplicateAndMoveInStack() {
    Scene scene;
    auto& overlay = scene.overlay;
    scene.rectangle();
    scene.drag(stroke, stroke);
    const auto& doc = overlay.document();
    QCOMPARE(doc.count(), 1);
    const auto source = doc.at(0);
    QTest::keyClick(&overlay, Qt::Key_D, Qt::ControlModifier);
    QCOMPARE(doc.count(), 2);
    QCOMPARE(overlay.selectedIndex(), 1);
    const auto copy  = doc.at(1);
    const auto delta = copy.points.first() - source.points.first();
    QVERIFY(!delta.isNull());
    QCOMPARE(copy.points.last() - source.points.last(), delta);
    QVERIFY(doc.at(0) == source);
    QTest::keyClick(&overlay, Qt::Key_BracketLeft);
    QCOMPARE(overlay.selectedIndex(), 0);
    QVERIFY(doc.at(0) == copy && doc.at(1) == source);
    QTest::keyClick(&overlay, Qt::Key_BracketRight);
    QCOMPARE(overlay.selectedIndex(), 1);
    QVERIFY(doc.at(0) == source && doc.at(1) == copy);
    scene.undo();
    QVERIFY(doc.at(0) == copy && doc.at(1) == source);
    scene.undo();
    QVERIFY(doc.at(0) == source && doc.at(1) == copy);
    scene.undo();
    QCOMPARE(doc.count(), 1);
    QVERIFY(doc.at(0) == source);
  }

  void altDragFromHollowInterior_data() {
    QTest::addColumn<bool>("lockAxis");
    QTest::newRow("free") << false;
    QTest::newRow("horizontal") << true;
  }

  void altDragFromHollowInterior() {
    QFETCH(bool, lockAxis);
    Scene scene;
    auto& overlay = scene.overlay;
    scene.rectangle();
    const auto& doc = overlay.document();
    QCOMPARE(doc.count(), 1);
    const auto source = doc.at(0);
    QVERIFY(!source.filled);
    Qt::KeyboardModifiers modifiers = Qt::AltModifier;
    if (lockAxis) { modifiers |= Qt::ShiftModifier; }
    scene.drag(inside, inside + QPointF(140, 32), modifiers);
    QCOMPARE(overlay.localSelectionRect(), crop);
    QCOMPARE(doc.count(), 2);
    QCOMPARE(overlay.selectedIndex(), 1);
    QVERIFY(doc.at(0) == source);
    auto expected = source;
    expected.translate({140, lockAxis ? 0.0 : 32.0});
    QVERIFY(doc.at(1) == expected);
    QCOMPARE(overlay.layeredCapture().render(),
             overlay.annotatedCapture().image);
    scene.undo();
    QCOMPARE(doc.count(), 1);
    QVERIFY(doc.at(0) == source);
  }

  void altClickAndCancelledDragLeaveNoHistory() {
    Scene scene;
    auto& overlay = scene.overlay;
    scene.rectangle();
    QSignalSpy  cancelled(&overlay, &Overlay::annotationCancelled);
    const auto& doc      = overlay.document();
    const auto  revision = doc.revision();
    const auto  before   = doc.items();
    const auto  preview  = overlay.composedSelection();
    scene.drag(inside, inside, Qt::AltModifier);
    QCOMPARE(doc.revision(), revision);
    const auto to = inside + QPointF(150, 22);
    scene.mouse(QEvent::MouseButtonPress, inside, Qt::AltModifier);
    scene.mouse(QEvent::MouseMove, to, Qt::AltModifier);
    QCOMPARE(overlay.cursor().shape(), Qt::DragCopyCursor);
    QTest::keyClick(&overlay, Qt::Key_Escape);
    scene.mouse(QEvent::MouseButtonRelease, to, Qt::AltModifier);
    QVERIFY(overlay.cursor().shape() != Qt::DragCopyCursor);
    QCOMPARE(cancelled.count(), 0);
    QCOMPARE(overlay.localSelectionRect(), crop);
    QCOMPARE(doc.revision(), revision);
    QVERIFY(doc.items() == before);
    QCOMPARE(overlay.composedSelection(), preview);
    scene.undo();
    QCOMPARE(doc.count(), 0);
  }

  void rightClickCancelsCopyBeforeFirstMove() {
    Scene scene;
    auto& overlay = scene.overlay;
    scene.rectangle();
    const auto revision = overlay.document().revision();
    QSignalSpy cancelled(&overlay, &Overlay::annotationCancelled);
    scene.mouse(QEvent::MouseButtonPress, inside, Qt::AltModifier);
    QCOMPARE(overlay.cursor().shape(), Qt::DragCopyCursor);
    const QPointF global = inside + desktop.topLeft();
    QMouseEvent   press(QEvent::MouseButtonPress,
                        inside,
                        global,
                        Qt::RightButton,
                        Qt::LeftButton | Qt::RightButton,
                        Qt::AltModifier);
    QCoreApplication::sendEvent(&overlay, &press);
    QVERIFY(overlay.cursor().shape() != Qt::DragCopyCursor);
    QMouseEvent release(QEvent::MouseButtonRelease,
                        inside,
                        global,
                        Qt::RightButton,
                        Qt::LeftButton,
                        Qt::AltModifier);
    QCoreApplication::sendEvent(&overlay, &release);
    scene.mouse(QEvent::MouseButtonRelease, inside, Qt::AltModifier);
    QCOMPARE(cancelled.count(), 0);
    QCOMPARE(overlay.document().revision(), revision);
    QCOMPARE(overlay.document().count(), 1);
    QCOMPARE(overlay.localSelectionRect(), crop);
  }

  void constrainedSelection() {
    Scene scene;
    auto& overlay = scene.overlay;
    QTest::keyClick(&overlay, Qt::Key_1);
    scene.drag(crop.bottomRight(),
               crop.bottomRight() + QPointF(20, 12),
               Qt::AltModifier);
    QCOMPARE(overlay.localSelectionRect(), crop.adjusted(-20, -12, 20, 12));
    overlay.applySelectionLocal(crop);
    scene.drag(crop.bottomRight(),
               crop.bottomRight() + QPointF(100, 5),
               Qt::ShiftModifier);
    QCOMPARE(overlay.localSelectionRect(), QRectF(120, 100, 500, 300));
    overlay.applySelectionLocal(crop);
    scene.drag(crop.center(),
               crop.center() + QPointF(70, 20),
               Qt::ShiftModifier);
    QCOMPARE(overlay.localSelectionRect(), crop.translated(70, 0));
    scene.drag(crop.center(),
               crop.center() + QPointF(-10, 45),
               Qt::ShiftModifier);
    QCOMPARE(overlay.localSelectionRect(), crop.translated(70, 45));
  }

  void directConnectionRetainsSelection() {
    for (const Qt::Key key : {Qt::Key_G, Qt::Key_L}) {
      Scene           scene;
      auto&           overlay = scene.overlay;
      SelectionResult after;
      connect(&overlay, &Overlay::annotationConfirmed, &overlay, [&] {
        overlay.stopSelection();
      });
      connect(&overlay,
              &Overlay::annotationConfirmed,
              &overlay,
              [&](const SelectionResult& result) { after = result; });
      const QRectF expected = overlay.localSelectionRect();
      QTest::keyClick(&overlay, key, Qt::ControlModifier);
      QCOMPARE(after.logicalRect.size(), expected.size());
      QCOMPARE(after.logicalRect.topLeft(),
               expected.topLeft() + desktop.topLeft());
    }
  }

  void dragKeepsRedactedPixels_data() {
    QTest::addColumn<double>("scale");
    QTest::addColumn<bool>("mosaic");
    QTest::addColumn<bool>("underEffect");
    for (double scale : {1.0, 1.25, 2.0}) {
      QTest::addRow("mosaic-%g", scale) << scale << true << false;
      QTest::addRow("blur-%g", scale) << scale << false << false;
      QTest::addRow("under-mosaic-%g", scale) << scale << true << true;
      QTest::addRow("under-blur-%g", scale) << scale << false << true;
    }
  }

  void dragKeepsRedactedPixels() {
    QFETCH(double, scale);
    QFETCH(bool, mosaic);
    QFETCH(bool, underEffect);
    Scene scene(scale, true);
    auto& overlay = scene.overlay;
    // Upper effect covers only the right half of the rect; the underlying layer
    // remains selectable via its left stroke.
    if (underEffect) { scene.rectangle(); }
    QTest::keyClick(&overlay, mosaic ? Qt::Key_9 : Qt::Key_0);
    QCOMPARE(overlay.currentTool(), mosaic ? ToolKind::Mosaic : ToolKind::Blur);
    overlay.setAnnotationWidth(12);
    const QPointF a = underEffect ? QPointF(236, 130) : first;
    const QPointF b = underEffect ? QPointF(340, 264) : last;
    scene.drag(a, b);
    QTest::keyClick(&overlay, Qt::Key_1);
    QCOMPARE(overlay.document().count(), underEffect ? 2 : 1);
    QTest::keyClick(&overlay, Qt::Key_Escape);
    QCOMPARE(overlay.selectedIndex(), -1);
    const auto  original = overlay.composedSelection();
    const QRect interior
        = underEffect ? QRect(248, 148, 64, 96) : QRect(192, 172, 96, 56);
    const auto local = interior.translated(-crop.topLeft().toPoint());
    QVERIFY(original.copy(local) != overlay.frozenSelection().copy(local));
    const auto protectedArea = scene.preview().copy(interior);
    const auto press         = underEffect ? stroke : inside;
    const auto moved         = press + QPointF(154, 22);
    scene.mouse(QEvent::MouseButtonPress, press, Qt::NoModifier);
    QCOMPARE(overlay.selectedIndex(), 0);
    QCOMPARE(overlay.composedSelection(), original);
    if (underEffect) {
      // Drawing the underlying draft above all effects would abruptly restore
      // the covered stroke's original color. Sample stroke center to avoid the
      // dashed selection preview on the bounding box.
      const QPoint coveredStroke(272, 160);
      const auto   maskedColor
          = protectedArea.pixelColor(coveredStroke - interior.topLeft());
      QVERIFY(maskedColor != ink);
      QCOMPARE(scene.preview().pixelColor(coveredStroke), maskedColor);
      const QPoint offset(6, 4);
      scene.mouse(QEvent::MouseMove, press + offset, Qt::NoModifier);
      const QPoint shifted = coveredStroke + offset;
      QCOMPARE(scene.preview().pixelColor(shifted),
               protectedArea.pixelColor(shifted - interior.topLeft()));
    }
    scene.mouse(QEvent::MouseMove, moved, Qt::NoModifier);
    // Verify both the composite cache and painted output so dragging never
    // briefly exposes the base image at the old position.
    QCOMPARE(overlay.composedSelection(), original);
    QCOMPARE(scene.preview().copy(interior), protectedArea);
    QTest::keyClick(&overlay, Qt::Key_Escape);
    scene.mouse(QEvent::MouseButtonRelease, moved, Qt::NoModifier);
    QCOMPARE(overlay.composedSelection(), original);
    if (overlay.selectedIndex() >= 0) {
      QTest::keyClick(
          &overlay,
          Qt::Key_Escape);  // Hide selection box and compare against the
                            // unselected baseline render.
    }
    QCOMPARE(scene.preview().copy(interior), protectedArea);
  }

  void selectionDecorationUsesCropOrigin_data() {
    croppedPhysicalSource_data();
  }

  void selectionDecorationUsesCropOrigin() {
    QFETCH(double, scale);
    Scene scene(scale);
    auto& overlay = scene.overlay;
    scene.rectangle();
    overlay.applySelectionLocal(crop.translated(16, 12));
    scene.drag(stroke, stroke);
    QCOMPARE(overlay.selectedIndex(), 0);
    const auto selected = scene.preview();
    QTest::keyClick(&overlay, Qt::Key_Escape);
    QCOMPARE(overlay.selectedIndex(), -1);
    const auto unselected = scene.preview();
    // Diff selected vs unselected renders without relying on palette colors,
    // dash phase, or system theme.
    for (const QPointF point : {first, last}) {
      QVERIFY(selected.pixelColor(point.toPoint())
              != unselected.pixelColor(point.toPoint()));
    }
    const QRect topOutline(196, 153, 84, 6);
    QVERIFY(selected.copy(topOutline) != unselected.copy(topOutline));
    const QPoint stray
        = (last - overlay.localSelectionRect().topLeft()).toPoint();
    QCOMPARE(selected.pixelColor(stray), unselected.pixelColor(stray));
  }

  void dragLeadingEdgesKeepsOppositeCorner_data() {
    QTest::addColumn<QPointF>("from");
    QTest::addColumn<QPointF>("to");
    QTest::addColumn<QPointF>("expectedOrigin");
    const QPointF left(crop.left(), crop.center().y());
    const QPointF top(crop.center().x(), crop.top());
    QTest::newRow("left-outside")
        << left << QPointF(-70, 220) << QPointF(0, 100);
    QTest::newRow("top-outside") << top << QPointF(320, -65) << QPointF(120, 0);
    QTest::newRow("corner-outside")
        << crop.topLeft() << QPointF(-50, -80) << QPointF(0, 0);
    // Pointer is 1px from the opposite edge; selection must clamp at the 16px
    // minimum.
    QTest::newRow("min-width")
        << left << QPointF(519, 220) << QPointF(504, 100);
    QTest::newRow("min-height")
        << top << QPointF(320, 339) << QPointF(120, 324);
    QTest::newRow("min-both")
        << crop.topLeft() << QPointF(519, 339) << QPointF(504, 324);
  }

  void dragLeadingEdgesKeepsOppositeCorner() {
    QFETCH(QPointF, from);
    QFETCH(QPointF, to);
    QFETCH(QPointF, expectedOrigin);
    Scene scene(1.25);
    auto& overlay = scene.overlay;
    scene.mouse(QEvent::MouseButtonPress, from, Qt::NoModifier);
    scene.mouse(QEvent::MouseMove, to, Qt::NoModifier);
    QCOMPARE(overlay.localSelectionRect().bottomRight(), crop.bottomRight());
    QCOMPARE(overlay.localSelectionRect().topLeft(), expectedOrigin);
    scene.mouse(QEvent::MouseButtonRelease, to, Qt::NoModifier);
    QCOMPARE(overlay.localSelectionRect(),
             QRectF(expectedOrigin, crop.bottomRight()));
  }

  void repaintCoversEveryChangedPixel() {
    Scene scene;
    auto& overlay = scene.overlay;
    QCoreApplication::processEvents();
    const QImage oldFrame = overlay.grab().toImage();
    PaintTracker tracker;
    overlay.installEventFilter(&tracker);
    // Test only mid-drag repaints; press and release may trigger extra
    // full-screen updates.
    overlay.applySelectionLocal(crop.translated(72, 64));
    QTRY_VERIFY(!tracker.painted.isEmpty());
    overlay.removeEventFilter(&tracker);
    const QImage newFrame = overlay.grab().toImage();
    QVERIFY(newFrame != oldFrame);

    // grab() forces a full repaint, so composite only regions covered by actual
    // Paint events onto the previous frame. Missing old handles, dimmed strips,
    // newly lit areas, or toolbar will diverge from the full fresh frame.
    QImage   reconstructed = oldFrame;
    QPainter p(&reconstructed);
    p.setCompositionMode(QPainter::CompositionMode_Source);
    p.setClipRegion(tracker.painted);
    p.drawImage(QPoint(0, 0), newFrame);
    p.end();
    QCOMPARE(reconstructed.size(), newFrame.size());
    if (reconstructed != newFrame) {
      QRegion missing;
      QPoint  firstDiff(-1, -1);
      int     count = 0;
      for (int y = 0; y < newFrame.height(); ++y) {
        int start = -1;
        for (int x = 0; x <= newFrame.width(); ++x) {
          if (x < newFrame.width()
              && reconstructed.pixel(x, y) != newFrame.pixel(x, y)) {
            if (!count++) { firstDiff = {x, y}; }
            if (start < 0) { start = x; }
          } else if (start >= 0) {
            missing += QRect(start, y, x - start, 1);
            start = -1;
          }
        }
      }
      qWarning() << "paint region (logical)" << tracker.painted << "DPR"
                 << newFrame.devicePixelRatio() << "different pixels" << count
                 << "bounds" << missing.boundingRect() << "rectangles"
                 << missing.rectCount();
      int shown = 0;
      for (const QRect& area : missing) {
        if (++shown > 12) { break; }
        qWarning() << "uncovered (physical)" << area;
      }
      if (count) {
        qWarning() << "first mismatch" << firstDiff << "old"
                   << oldFrame.pixelColor(firstDiff).name(QColor::HexArgb)
                   << "reconstructed"
                   << reconstructed.pixelColor(firstDiff).name(QColor::HexArgb)
                   << "full"
                   << newFrame.pixelColor(firstDiff).name(QColor::HexArgb);
      }
    }
    QCOMPARE(reconstructed, newFrame);
  }

  void moreToolsPopupSelectsExtraTools() {
    Scene        scene;
    auto&        overlay = scene.overlay;
    const QRectF moreBtn = overlay.moreToolsButtonRect();
    QVERIFY(!moreBtn.isEmpty());
    QVERIFY(overlay.toolbarRect().contains(moreBtn));
    QCOMPARE(overlay.toolButtons().size(), 10);

    scene.drag(moreBtn.center(), moreBtn.center());
    QCOMPARE(overlay.openPanel(), Overlay::Panel::MoreTools);
    const auto extras = Overlay::extraTools();
    QVERIFY(extras.contains(ToolKind::Spotlight));
    QVERIFY(extras.contains(ToolKind::Eraser));
    QVERIFY(extras.contains(ToolKind::Inpaint));

    const int    spotIdx  = extras.indexOf(ToolKind::Spotlight);
    const QRectF spotRect = overlay.extraToolRect(spotIdx);
    QVERIFY(!spotRect.isEmpty());
    QCOMPARE(overlay.extraToolIndexAt(spotRect.center()), spotIdx);

    scene.drag(spotRect.center(), spotRect.center());
    QCOMPARE(overlay.currentTool(), ToolKind::Spotlight);
    QCOMPARE(overlay.openPanel(), Overlay::Panel::None);
  }

  void highDpiPreviewPreservesOnePhysicalPixelStripes() {
    // R1-07 regression: painting the frozen frame on a 200% DPR surface must
    // render m_frozenPhysicalFrame 1:1 without logical downscale averaging
    // (which turns 1px black/white stripes into solid gray 127).
    const QRect logicalRect(0, 0, 600, 400);
    QImage      physical(1200, 800, QImage::Format_ARGB32);
    for (int y = 0; y < physical.height(); ++y) {
      auto* row = reinterpret_cast<QRgb*>(physical.scanLine(y));
      for (int x = 0; x < physical.width(); ++x) {
        row[x] = (x % 2 == 0) ? qRgb(0, 0, 0) : qRgb(255, 255, 255);
      }
    }
    Overlay overlay;
    overlay.setVirtualGeometry(logicalRect);
    overlay.setAnnotationEnabled(true);
    SelectionResult pick;
    pick.mode        = SelectionMode::Rect;
    pick.logicalRect = QRectF(80, 60, 240, 160);
    overlay.beginAnnotating(pick, physical, 2.0);

    QImage surface(1200, 800, QImage::Format_ARGB32_Premultiplied);
    surface.setDevicePixelRatio(2.0);
    surface.fill(Qt::transparent);
    overlay.render(&surface);

    // Inside the un-dimmed selection [160..638, 120..438] physical (well clear
    // of the toolbar below y=440): alternating columns must stay exact 0 and
    // 255 (never averaged to ~127).
    QCOMPARE(qRed(surface.pixel(300, 260)), 0);
    QCOMPARE(qRed(surface.pixel(301, 260)), 255);
    QCOMPARE(qRed(surface.pixel(302, 260)), 0);
    QCOMPARE(qRed(surface.pixel(303, 260)), 255);
    overlay.stopSelection();
  }
};

QTEST_MAIN(TestOverlayLayers)
#include "TestOverlayLayers.moc"
