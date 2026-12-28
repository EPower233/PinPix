// Phase 2 editor: annotation model / undo stack / rendering / canvas
// interaction
#include "editor/AnnotationCanvas.h"
#include "editor/AnnotationDocument.h"
#include "editor/AnnotationRenderer.h"
#include "overlay/Overlay.h"

#include <QClipboard>
#include <QInputMethodEvent>
#include <QLineEdit>
#include <QScopeGuard>
#include <QSettings>
#include <QTemporaryDir>
#include <QWheelEvent>
#include <QtTest>

using namespace pinpix;

namespace {
Annotation makeRect(const QPointF& a, const QPointF& b, int width = 4) {
  Annotation annotation;
  annotation.kind   = ToolKind::Rectangle;
  annotation.points = {a, b};
  annotation.width  = width;
  return annotation;
}

CaptureImage overlayFrame(double scale = 1.0, QColor color = Qt::white) {
  CaptureImage frame;
  frame.scale = scale;
  frame.image
      = QImage(qRound(800 * scale), qRound(600 * scale), QImage::Format_ARGB32);
  frame.image.fill(color);
  return frame;
}

void movePointer(Overlay& overlay, const QPointF& position) {
  QMouseEvent move(QEvent::MouseMove,
                   position,
                   overlay.mapToGlobal(position),
                   Qt::NoButton,
                   Qt::NoButton,
                   Qt::NoModifier);
  QCoreApplication::sendEvent(&overlay, &move);
}
}  // namespace

class TestAnnotation : public QObject {
  Q_OBJECT

  QTemporaryDir m_settingsDir;

private slots:
  void initTestCase() {
    QVERIFY(m_settingsDir.isValid());
    QCoreApplication::setOrganizationName(QStringLiteral("overlay-test"));
    QCoreApplication::setApplicationName(QStringLiteral("overlay-test"));
    QSettings::setPath(QSettings::NativeFormat,
                       QSettings::UserScope,
                       m_settingsDir.path());
  }

  void init() {
    QSettings().remove(QStringLiteral("capture/selectionHistory"));
  }

  void overlayConfirmShortcutsAndMouse() {
    Overlay overlay;
    overlay.setVirtualGeometry(QRect(0, 0, 800, 600));
    overlay.setAnnotationEnabled(true);
    SelectionResult selection;
    selection.logicalRect = QRectF(110, 90, 300, 180);
    overlay.beginAnnotating(selection, overlayFrame().image);
    using Action = Overlay::ConfirmAction;
    QVector<Action> events;
    connect(
        &overlay,
        &Overlay::annotationConfirmed,
        this,
        [&](const SelectionResult&, Action action) { events.append(action); });
    QSignalSpy   cancelled(&overlay, &Overlay::annotationCancelled);
    const QPoint inside = selection.logicalRect.center().toPoint();

    QTest::mouseClick(&overlay,
                      Qt::MiddleButton,
                      Qt::NoModifier,
                      QPoint(10, 10));
    QTest::mouseDClick(&overlay,
                       Qt::LeftButton,
                       Qt::NoModifier,
                       QPoint(10, 10));
    QTest::mouseClick(&overlay,
                      Qt::MiddleButton,
                      Qt::NoModifier,
                      overlay.toolbarRect().center().toPoint());
    QVERIFY(events.isEmpty());
    QTest::mouseClick(&overlay, Qt::MiddleButton, Qt::NoModifier, inside);
    QTest::keyClick(&overlay, Qt::Key_T, Qt::ControlModifier);
    QTest::mouseDClick(&overlay, Qt::LeftButton, Qt::NoModifier, inside);
    QTest::keyClick(&overlay, Qt::Key_C, Qt::ControlModifier);
    QTest::keyClick(&overlay, Qt::Key_Return);
    QTest::keyClick(&overlay, Qt::Key_S, Qt::ControlModifier);
    QTest::keyClick(&overlay,
                    Qt::Key_S,
                    Qt::ControlModifier | Qt::ShiftModifier);
    QTest::keyClick(&overlay, Qt::Key_C, Qt::ShiftModifier);
    QTest::keyClick(&overlay, Qt::Key_Q);
    QTest::keyClick(&overlay,
                    Qt::Key_C,
                    Qt::ControlModifier | Qt::ShiftModifier);
    QTest::keyClick(&overlay, Qt::Key_Escape);
    const QVector<Action> expected{Action::Pin,
                                   Action::Pin,
                                   Action::Copy,
                                   Action::Copy,
                                   Action::Plain,
                                   Action::Save,
                                   Action::QuickSave,
                                   Action::Ocr,
                                   Action::Qr,
                                   Action::CopyOcr};
    QCOMPARE(events, expected);
    QCOMPARE(cancelled.count(), 1);
    QCOMPARE(QSettings()
                 .value(QStringLiteral("capture/selectionHistory"))
                 .toList()
                 .size(),
             1);
  }

  void annotatedLiveCaptureNeedsConfirmation() {
    Overlay overlay;
    overlay.setVirtualGeometry(QRect(0, 0, 800, 600));
    overlay.setAnnotationEnabled(true);
    SelectionResult selection;
    selection.logicalRect = QRectF(100, 80, 420, 280);
    overlay.beginAnnotating(selection, overlayFrame().image);
    QTest::keyClick(&overlay, Qt::Key_7);
    QTest::mouseClick(&overlay,
                      Qt::LeftButton,
                      Qt::NoModifier,
                      QPoint(150, 120));
    QTest::keyClicks(&overlay, "test");
    QTest::keyClick(&overlay, Qt::Key_Return);
    QCOMPARE(overlay.document().count(), 1);
    QVector<Overlay::ConfirmAction> actions;
    connect(&overlay,
            &Overlay::annotationConfirmed,
            this,
            [&](const SelectionResult&, Overlay::ConfirmAction action) {
              actions << action;
            });
    QTest::keyClick(&overlay, Qt::Key_G, Qt::ControlModifier);
    QVERIFY(actions.isEmpty());
    const auto warning = overlay.grab().toImage();
    QTest::keyClick(&overlay, Qt::Key_Escape);
    QVERIFY(actions.isEmpty());
    QCOMPARE(overlay.document().count(), 1);
    QVERIFY(overlay.grab().toImage() != warning);
    QTest::keyClick(&overlay, Qt::Key_L, Qt::ControlModifier);
    QVERIFY(actions.isEmpty());
    QTest::keyClick(&overlay, Qt::Key_Return);
    QCOMPARE(actions,
             QVector<Overlay::ConfirmAction>{Overlay::ConfirmAction::Scroll});
  }

  void overlayRecordFromCurrentRegion_data() {
    QTest::addColumn<int>("width");
    QTest::newRow("desktop") << 1440;
    QTest::newRow("compact") << 640;
    QTest::newRow("wrapped") << 480;
    QTest::newRow("portrait") << 320;
  }

  void overlayRecordFromCurrentRegion() {
    QFETCH(int, width);
    Overlay     overlay;
    const QRect surface(0, 0, width, 500);
    overlay.setVirtualGeometry(surface);
    overlay.setAnnotationEnabled(true);
    SelectionResult selection;
    selection.logicalRect = QRectF(width - 210, 320, 180, 120);
    QImage frame(surface.size(), QImage::Format_ARGB32);
    frame.fill(Qt::white);
    overlay.beginAnnotating(selection, frame);
    QTest::keyClick(&overlay, Qt::Key_Left);
    const QRectF adjusted = selection.logicalRect.translated(-1, 0);
    const QRectF bar      = overlay.toolbarRect();
    const QRectF record   = overlay.recordButtonRect();
    QVERIFY(QRectF(surface).contains(bar));
    QVERIFY(!bar.intersects(adjusted));
    QVERIFY(record.isValid() && bar.contains(record));
    QCOMPARE(overlay.toolButtons().size(), 10);
    QCOMPARE(overlay.actionButtons().size(), 2);
    for (const auto& button : overlay.actionButtons()) {
      QVERIFY(bar.contains(button.rect));
      QVERIFY(!record.intersects(button.rect));
    }
    QVector<QRectF> regions;
    connect(&overlay,
            &Overlay::annotationConfirmed,
            this,
            [&](const SelectionResult& result, Overlay::ConfirmAction action) {
              QCOMPARE(action, Overlay::ConfirmAction::Record);
              regions.append(result.logicalRect);
            });
    QTest::keyClick(&overlay, Qt::Key_G, Qt::ControlModifier);
    QTest::mouseClick(&overlay,
                      Qt::LeftButton,
                      Qt::NoModifier,
                      record.center().toPoint());
    QCOMPARE(regions, QVector<QRectF>({adjusted, adjusted}));
  }

  void overlaySamplesOriginalPhysicalPixels() {
    if (QGuiApplication::platformName() != QLatin1String("offscreen")) {
      QSKIP("Avoid changing the desktop clipboard");
    }
    // Disable external wl-copy and use the offscreen Qt clipboard to avoid
    // mutating the user's desktop clipboard.
    const QByteArray oldPath = qgetenv("PATH");
    const auto       restorePath
        = qScopeGuard([oldPath] { qputenv("PATH", oldPath); });
    qputenv("PATH", m_settingsDir.path().toUtf8());
    auto         frame = overlayFrame(1.25);
    const QColor color(0x04, 0x85, 0xf7);
    frame.image.setPixelColor(32, 38, color);
    frame.image.setPixelColor(33, 38, QColor(7, 8, 9));
    Overlay overlay;
    overlay.setVirtualGeometry(QRect(0, 0, 800, 600));
    overlay.setAnnotationEnabled(true);
    overlay.startSelection(frame);
    QSignalSpy cancelled(&overlay, &Overlay::selectionCancelled);
    movePointer(overlay, QPointF(25.8, 31.1));
    const auto plain = overlay.grab().toImage();
    QTest::keyPress(&overlay, Qt::Key_Alt);
    QVERIFY(overlay.grab().toImage() != plain);
    QTest::keyClick(&overlay, Qt::Key_C);
    QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("#0485F7"));
    QCOMPARE(cancelled.count(), 1);
    QTest::keyClick(&overlay, Qt::Key_D);
    QTest::keyClick(&overlay, Qt::Key_Shift);
    QTest::keyClick(&overlay, Qt::Key_C);
    QCOMPARE(QGuiApplication::clipboard()->text(),
             QStringLiteral("rgb(7, 8, 9)"));
    QTest::keyRelease(&overlay, Qt::Key_Alt);
    QVERIFY(!QSettings().contains(QStringLiteral("capture/selectionHistory")));

    SelectionResult selection;
    selection.logicalRect = QRectF(20, 20, 250, 180);
    overlay.beginAnnotating(selection);
    QSignalSpy closed(&overlay, &Overlay::annotationCancelled);
    QTest::keyClick(&overlay, Qt::Key_5, Qt::ShiftModifier);
    QCOMPARE(overlay.currentTool(), ToolKind::Pen);
    movePointer(overlay, QPointF(25.8, 31.1));
    QTest::keyClick(&overlay, Qt::Key_C);
    QCOMPARE(overlay.annotationColor(), color);
    QCOMPARE(closed.count(), 0);
    QCOMPARE(QGuiApplication::clipboard()->text(),
             QStringLiteral("rgb(7, 8, 9)"));
    QCOMPARE(overlay.annotatedCapture().image.pixelColor(7, 13), color);
    overlay.stopSelection();
    QVERIFY(!overlay.hasFrozenFrame());
    QVERIFY(overlay.frozenSelection().isNull());
    QVERIFY(overlay.composedSelection().isNull());
  }

  void overlayReusesGeometryOnCurrentFrame() {
    const QRect  desktop(-200, 50, 800, 600);
    const QRectF first(100, 80, 280, 180);
    const QRectF second(210, 130, 190, 120);
    const auto   global = [&](const QRectF& local) {
      return local.translated(desktop.topLeft());
    };
    {
      Overlay earlier;
      earlier.setVirtualGeometry(desktop);
      earlier.setAnnotationEnabled(true);
      SelectionResult result;
      result.logicalRect = global(first);
      earlier.beginAnnotating(result, overlayFrame(1.0, Qt::red).image);
      QTest::keyClick(&earlier, Qt::Key_Return);
      earlier.applySelectionLocal(second);
      QTest::keyClick(&earlier, Qt::Key_T, Qt::ControlModifier);
      earlier.applySelectionLocal(QRectF(30, 20, 70, 80));
      QTest::keyClick(&earlier, Qt::Key_Escape);
      earlier.stopSelection();
    }
    const auto history = QSettings()
                             .value(QStringLiteral("capture/selectionHistory"))
                             .toList();
    QCOMPARE(history.size(), 2);
    QCOMPARE(history.at(0).toRectF(), global(second));
    QCOMPARE(history.at(1).toRectF(), global(first));

    Overlay overlay;
    overlay.setVirtualGeometry(desktop);
    overlay.setAnnotationEnabled(true);
    overlay.startSelection(overlayFrame(1.0, Qt::blue));
    connect(&overlay,
            &Overlay::selectionFinished,
            this,
            [&](const SelectionResult& result) {
              overlay.beginAnnotating(result);
            });
    QTest::keyClick(&overlay, Qt::Key_R);
    QVERIFY(overlay.isAnnotating());
    QCOMPARE(overlay.localSelectionRect(), second);
    QCOMPARE(overlay.frozenSelection().pixelColor(0, 0), QColor(Qt::blue));
    QTest::keyClick(&overlay, Qt::Key_4, Qt::ShiftModifier);
    QTest::mouseClick(&overlay,
                      Qt::LeftButton,
                      Qt::NoModifier,
                      QPoint(250, 180));
    QCOMPARE(overlay.document().count(), 1);
    QTest::keyClick(&overlay, Qt::Key_R);
    QCOMPARE(overlay.localSelectionRect(), first);
    QCOMPARE(overlay.document().at(0).points.at(0),
             QPointF(250, 180) - first.topLeft());
    QTest::keyClick(&overlay, Qt::Key_R, Qt::ShiftModifier);
    QCOMPARE(overlay.localSelectionRect(), second);
    QCOMPARE(overlay.document().at(0).points.at(0),
             QPointF(250, 180) - second.topLeft());
    QTest::keyClick(&overlay, Qt::Key_Z, Qt::ControlModifier);
    QCOMPARE(overlay.document().count(), 0);
  }

  void overlayTextAndSelectionKeysDoNotConflict() {
    Overlay overlay;
    overlay.setVirtualGeometry(QRect(0, 0, 800, 600));
    overlay.setAnnotationEnabled(true);
    overlay.startSelection(overlayFrame());
    connect(&overlay,
            &Overlay::selectionFinished,
            this,
            [&](const SelectionResult& result) {
              overlay.beginAnnotating(result);
            });
    QTest::keyClick(&overlay, Qt::Key_A, Qt::ControlModifier);
    QCOMPARE(overlay.localSelectionRect(), QRectF(0, 0, 800, 600));
    overlay.applySelectionLocal(QRectF(600, 450, 200, 150));
    QTest::keyClick(&overlay, Qt::Key_Right);
    QTest::keyClick(&overlay, Qt::Key_Down, Qt::ShiftModifier);
    QCOMPARE(overlay.localSelectionRect(), QRectF(600, 450, 200, 150));
    QTest::keyClick(&overlay, Qt::Key_Left, Qt::ControlModifier);
    QCOMPARE(overlay.localSelectionRect(), QRectF(599, 450, 201, 150));
    QTest::keyClick(&overlay, Qt::Key_8, Qt::ShiftModifier);
    QCOMPARE(overlay.currentTool(), ToolKind::Text);
    QTest::mouseClick(&overlay,
                      Qt::LeftButton,
                      Qt::NoModifier,
                      QPoint(630, 480));
    QTest::keyClicks(&overlay, "crwasd");
    QTest::keyClick(&overlay, Qt::Key_Return);
    QCOMPARE(overlay.document().count(), 1);
    QCOMPARE(overlay.document().at(0).text, QStringLiteral("crwasd"));
    QCOMPARE(overlay.localSelectionRect(), QRectF(599, 450, 201, 150));
  }

  void overlayChineseInputAndReediting() {
    Overlay overlay;
    overlay.setVirtualGeometry(QRect(-200, 50, 800, 600));
    overlay.setAnnotationEnabled(true);
    SelectionResult selection;
    selection.logicalRect = QRectF(-100, 130, 420, 280);
    overlay.beginAnnotating(selection, overlayFrame(1.25).image, 1.25);
    const QPoint anchor(140, 120);
    QSignalSpy   confirmed(&overlay, &Overlay::annotationConfirmed);
    QTest::keyClick(&overlay, Qt::Key_7);
    QVERIFY(!overlay.testAttribute(Qt::WA_InputMethodEnabled));
    QTest::mouseClick(&overlay, Qt::LeftButton, Qt::NoModifier, anchor);
    QVERIFY(overlay.testAttribute(Qt::WA_InputMethodEnabled));
    QVERIFY(overlay.inputMethodQuery(Qt::ImEnabled).toBool());
    const auto cursor = [&] {
      return overlay.inputMethodQuery(Qt::ImCursorRectangle).toRectF();
    };
    QCOMPARE(cursor().topLeft(), QPointF(anchor) + QPointF(1, 0));
    const auto        empty = overlay.grab().toImage();
    QInputMethodEvent preedit(QStringLiteral("zhong"),
                              {{QInputMethodEvent::Cursor, 2, 1, {}}});
    QCoreApplication::sendEvent(&overlay, &preedit);
    QVERIFY(preedit.isAccepted());
    QVERIFY(overlay.grab().toImage() != empty);
    QVERIFY(cursor().left() > anchor.x() + 1);
    const auto        middle = cursor();
    QInputMethodEvent atEnd(QStringLiteral("zhong"), {});
    QCoreApplication::sendEvent(&overlay, &atEnd);
    QVERIFY(cursor().left() > middle.left());
    QTest::keyClick(&overlay, Qt::Key_1);
    QTest::keyClick(&overlay, Qt::Key_Return);
    QVERIFY(
        overlay.inputMethodQuery(Qt::ImSurroundingText).toString().isEmpty());
    QCOMPARE(overlay.currentTool(), ToolKind::Text);
    QCOMPARE(overlay.document().count(), 0);

    QInputMethodEvent partial(QStringLiteral("wen"), {});
    partial.setCommitString(QStringLiteral("中"));
    QCoreApplication::sendEvent(&overlay, &partial);
    QCOMPARE(overlay.inputMethodQuery(Qt::ImSurroundingText).toString(),
             QStringLiteral("中"));
    QCOMPARE(overlay.inputMethodQuery(Qt::ImCursorPosition).toInt(), 1);
    QInputMethodEvent commit;
    commit.setCommitString(QStringLiteral("闻"));
    QCoreApplication::sendEvent(&overlay, &commit);
    QInputMethodEvent correction;
    correction.setCommitString(QStringLiteral("文"), -1, 1);
    QCoreApplication::sendEvent(&overlay, &correction);
    QTest::keyClick(&overlay, Qt::Key_S, Qt::ControlModifier);
    QTest::keyClick(&overlay, Qt::Key_Return);
    QVERIFY(!overlay.testAttribute(Qt::WA_InputMethodEnabled));
    QCOMPARE(overlay.document().count(), 1);
    QCOMPARE(overlay.document().at(0).text, QStringLiteral("中文"));

    QTest::keyClick(&overlay, Qt::Key_1);
    QTest::mouseDClick(&overlay,
                       Qt::LeftButton,
                       Qt::NoModifier,
                       anchor + QPoint(5, 5));
    QCOMPARE(overlay.inputMethodQuery(Qt::ImCursorPosition).toInt(), 2);
    QTest::keyClick(&overlay, Qt::Key_Left);
    QCOMPARE(overlay.inputMethodQuery(Qt::ImTextAfterCursor).toString(),
             QStringLiteral("文"));
    QInputMethodEvent insert;
    insert.setCommitString(QStringLiteral("英"));
    QCoreApplication::sendEvent(&overlay, &insert);
    QTest::keyClick(&overlay, Qt::Key_Return);
    QCOMPARE(overlay.document().count(), 1);
    QCOMPARE(overlay.document().at(0).text, QStringLiteral("中英文"));
    QTest::keyClick(&overlay, Qt::Key_Z, Qt::ControlModifier);
    QCOMPARE(overlay.document().at(0).text, QStringLiteral("中文"));
    QCOMPARE(confirmed.count(), 0);
  }

  void overlayChinesePasteAndCancel() {
    if (QGuiApplication::platformName() != QLatin1String("offscreen")) {
      QSKIP("Avoid changing the desktop clipboard");
    }
    Overlay overlay;
    overlay.setVirtualGeometry(QRect(0, 0, 800, 600));
    overlay.setAnnotationEnabled(true);
    SelectionResult selection;
    selection.logicalRect = QRectF(100, 80, 420, 280);
    overlay.beginAnnotating(selection, overlayFrame().image);
    QTest::keyClick(&overlay, Qt::Key_7);
    QTest::mouseClick(&overlay,
                      Qt::LeftButton,
                      Qt::NoModifier,
                      QPoint(140, 120));
    QInputMethodEvent preedit(QStringLiteral("ni"), {});
    QCoreApplication::sendEvent(&overlay, &preedit);
    QTest::keyClick(&overlay, Qt::Key_Escape);
    QVERIFY(overlay.inputMethodQuery(Qt::ImEnabled).toBool());
    QGuiApplication::clipboard()->setText(QStringLiteral("你好\r\n世界😀"));
    QTest::keyClick(&overlay, Qt::Key_V, Qt::ControlModifier);
    QTest::keyClick(&overlay, Qt::Key_Backspace);
    QTest::keyClick(&overlay, Qt::Key_Return);
    QCOMPARE(overlay.document().count(), 1);
    QCOMPARE(overlay.document().at(0).text, QStringLiteral("你好 世界"));
    QTest::mouseClick(&overlay,
                      Qt::LeftButton,
                      Qt::NoModifier,
                      QPoint(140, 180));
    QCoreApplication::sendEvent(&overlay, &preedit);
    overlay.stopSelection();
    QVERIFY(!overlay.testAttribute(Qt::WA_InputMethodEnabled));
    QInputMethodEvent lateCommit;
    lateCommit.setCommitString(QStringLiteral("你"));
    QCoreApplication::sendEvent(&overlay, &lateCommit);
    QVERIFY(!lateCommit.isAccepted());
    QCOMPARE(overlay.document().count(), 1);
  }

  // ---------- Model ----------
  void boundsFollowsPointsAndWidth() {
    const Annotation rect = makeRect(QPointF(100, 80), QPointF(20, 30), 4);
    // Normalized: (20,30)-(100,80), expanded by stroke width
    QCOMPARE(rect.bounds(), QRectF(16, 26, 88, 58));
  }

  void hitTestFindsStrokeButNotHole() {
    const Annotation rect = makeRect(QPointF(0, 0), QPointF(100, 100), 4);
    QVERIFY(rect.hitTest(QPointF(50, 0)));    // Top edge
    QVERIFY(rect.hitTest(QPointF(0, 50)));    // Left edge
    QVERIFY(!rect.hitTest(QPointF(50, 50)));  // Empty interior
    QVERIFY(!rect.hitTest(QPointF(300, 300)));
  }

  void hitTestWorksForEllipseArrowPenText() {
    Annotation ellipse;
    ellipse.kind   = ToolKind::Ellipse;
    ellipse.points = {QPointF(0, 0), QPointF(100, 60)};
    ellipse.width  = 3;
    QVERIFY(ellipse.hitTest(QPointF(50, 0)));    // Top vertex of ellipse
    QVERIFY(!ellipse.hitTest(QPointF(50, 30)));  // Hollow near center

    Annotation arrow;
    arrow.kind   = ToolKind::Arrow;
    arrow.points = {QPointF(0, 0), QPointF(100, 0)};
    arrow.width  = 4;
    QVERIFY(arrow.hitTest(QPointF(50, 1)));
    QVERIFY(!arrow.hitTest(QPointF(50, 40)));

    Annotation pen;
    pen.kind   = ToolKind::Pen;
    pen.points = {QPointF(0, 0), QPointF(50, 50), QPointF(100, 0)};
    pen.width  = 2;
    QVERIFY(pen.hitTest(QPointF(25, 25)));
    QVERIFY(!pen.hitTest(QPointF(50, 0)));

    Annotation text;
    text.kind   = ToolKind::Text;
    text.text   = QStringLiteral("hello");
    text.width  = 6;
    text.points = {QPointF(10, 10)};
    QVERIFY(text.hitTest(QPointF(20, 20)));
    QVERIFY(!text.hitTest(QPointF(20, 400)));
  }

  void translateMovesAllPoints() {
    Annotation pen;
    pen.kind   = ToolKind::Pen;
    pen.points = {QPointF(0, 0), QPointF(10, 10)};
    pen.translate(QPointF(5, -3));
    QCOMPARE(pen.points.at(0), QPointF(5, -3));
    QCOMPARE(pen.points.at(1), QPointF(15, 7));
  }

  void handlesOnlyForShapeTools() {
    QCOMPARE(makeRect(QPointF(0, 0), QPointF(10, 10)).handles().size(), 2);
    Annotation pen;
    pen.kind   = ToolKind::Pen;
    pen.points = {QPointF(0, 0), QPointF(1, 1)};
    QVERIFY(pen.handles().isEmpty());

    Annotation rect = makeRect(QPointF(0, 0), QPointF(10, 10));
    rect.moveHandle(1, QPointF(30, 40));
    QCOMPARE(rect.points.at(1), QPointF(30, 40));
  }

  void validityRules() {
    QVERIFY(!makeRect(QPointF(5, 5), QPointF(5, 5)).isValid());  // Too small
    QVERIFY(makeRect(QPointF(0, 0), QPointF(20, 0))
                .isValid());  // Thin lines still count
    Annotation empty;
    empty.kind = ToolKind::Text;
    QVERIFY(!empty.isValid());  // No text
    empty.text   = QStringLiteral("x");
    empty.points = {QPointF(1, 1)};
    QVERIFY(empty.isValid());
  }

  // ---------- Undo stack ----------
  void undoRedoRoundTrip() {
    AnnotationDocument document;
    QCOMPARE(document.count(), 0);
    QVERIFY(!document.canUndo());
    document.add(makeRect(QPointF(0, 0), QPointF(10, 10)));
    document.add(makeRect(QPointF(20, 20), QPointF(30, 30)));
    QCOMPARE(document.count(), 2);
    QVERIFY(document.canUndo());

    QVERIFY(document.undo());
    QCOMPARE(document.count(), 1);
    QVERIFY(document.undo());
    QCOMPARE(document.count(), 0);
    QVERIFY(!document.canUndo());

    QVERIFY(document.redo());
    QCOMPARE(document.count(), 1);
    QVERIFY(document.redo());
    QCOMPARE(document.count(), 2);
    QVERIFY(!document.canRedo());
  }

  void newActionClearsRedoStack() {
    AnnotationDocument document;
    document.add(makeRect(QPointF(0, 0), QPointF(10, 10)));
    document.undo();
    QVERIFY(document.canRedo());
    document.add(makeRect(QPointF(5, 5), QPointF(25, 25)));
    QVERIFY(!document.canRedo());
    QCOMPARE(document.count(), 1);
  }

  void updateAndRemoveAreUndoable() {
    AnnotationDocument document;
    const Annotation   original = makeRect(QPointF(0, 0), QPointF(10, 10));
    document.add(original);
    Annotation moved = original;
    moved.translate(QPointF(50, 50));
    document.update(0, moved);
    QCOMPARE(document.at(0).points.at(0), QPointF(50, 50));
    document.undo();
    QCOMPARE(document.at(0).points.at(0), QPointF(0, 0));

    document.removeAt(0);
    QCOMPARE(document.count(), 0);
    document.undo();
    QCOMPARE(document.count(), 1);

    document.clear();
    QCOMPARE(document.count(), 0);
    document.undo();
    QCOMPARE(document.count(), 1);
  }

  void undoStackIsCapped() {
    AnnotationDocument document;
    for (int i = 0; i < AnnotationDocument::kMaxUndoDepth + 20; ++i) {
      document.add(makeRect(QPointF(i, i), QPointF(i + 5, i + 5)));
    }
    int undoCount = 0;
    while (document.undo()) { ++undoCount; }
    QCOMPARE(undoCount, AnnotationDocument::kMaxUndoDepth);
  }

  // ---------- Rendering ----------
  void renderKeepsSourceSizeAndAlpha() {
    QImage source(120, 90, QImage::Format_ARGB32);
    source.fill(QColor(10, 20, 30, 255));
    const QImage rendered
        = renderAnnotations(source,
                            {makeRect(QPointF(10, 10), QPointF(60, 60))});
    QCOMPARE(rendered.size(), source.size());
    QCOMPARE(rendered.pixel(110, 80),
             source.pixel(110, 80));  // Distant pixels untouched
    QVERIFY(rendered.pixel(10, 10)
            != source.pixel(10, 10));  // Stroke pixels painted
  }

  void renderDrawsEveryToolKind() {
    QImage source(200, 120, QImage::Format_ARGB32);
    source.fill(Qt::black);

    Annotation arrow;
    arrow.kind   = ToolKind::Arrow;
    arrow.color  = Qt::red;
    arrow.width  = 4;
    arrow.points = {QPointF(10, 10), QPointF(110, 10)};

    Annotation ellipse;
    ellipse.kind   = ToolKind::Ellipse;
    ellipse.color  = Qt::green;
    ellipse.width  = 4;
    ellipse.points = {QPointF(10, 40), QPointF(110, 100)};

    Annotation pen;
    pen.kind   = ToolKind::Pen;
    pen.color  = Qt::yellow;
    pen.width  = 4;
    pen.points = {QPointF(120, 10), QPointF(140, 60), QPointF(190, 90)};

    Annotation text;
    text.kind   = ToolKind::Text;
    text.color  = Qt::white;
    text.width  = 6;
    text.text   = QStringLiteral("PinPix");
    text.points = {QPointF(10, 20)};

    const QImage rendered
        = renderAnnotations(source, {arrow, ellipse, pen, text});
    QCOMPARE(rendered.size(), source.size());
    QVERIFY(rendered.pixel(60, 10) != source.pixel(60, 10));  // Arrow shaft
    QVERIFY(rendered.pixel(60, 40)
            != source.pixel(60, 40));  // Top vertex of ellipse
    QVERIFY(rendered.pixel(140, 60) != source.pixel(140, 60));  // Brush corner
    // Text: at least one non-black pixel inside its bounding box
    bool         textDrawn = false;
    const QRectF box       = text.bounds();
    for (int y = qMax(0, int(box.top()));
         y < qMin(rendered.height(), int(box.bottom()));
         ++y) {
      for (int x = qMax(0, int(box.left()));
           x < qMin(rendered.width(), int(box.right()));
           ++x) {
        if (rendered.pixel(x, y) != source.pixel(x, y)) {
          textDrawn = true;
          break;
        }
      }
      if (textDrawn) { break; }
    }
    QVERIFY(textDrawn);
  }

  void renderWithNoAnnotationsOnlyConvertsFormat() {
    QImage source(30, 30, QImage::Format_RGB32);
    source.fill(Qt::blue);
    const QImage rendered = renderAnnotations(source, {});
    QCOMPARE(rendered.size(), source.size());
    QCOMPARE(rendered.pixel(15, 15), QColor(Qt::blue).rgb());
  }

  // ---------- Canvas interaction (calls interaction entry points directly
  // without real mouse events) ----------
  void canvasDrawsAndKeepsImageCoordinates() {
    AnnotationCanvas canvas;
    canvas.resize(400, 400);
    QImage image(200, 200, QImage::Format_ARGB32);
    image.fill(Qt::black);
    canvas.setImage(image);
    canvas.setStrokeWidth(4);
    canvas.setTool(ToolKind::Rectangle);
    canvas.selectAnnotation(-1);

    const QPointF from = canvas.imageToWidgetForTest(QPointF(20, 30));
    const QPointF to   = canvas.imageToWidgetForTest(QPointF(120, 130));
    canvas.handleMousePress(from, Qt::LeftButton);
    canvas.handleMouseMove(to);
    canvas.handleMouseRelease(to, Qt::LeftButton);

    QCOMPARE(canvas.document().count(), 1);
    QCOMPARE(canvas.document().at(0).kind, ToolKind::Rectangle);
    QCOMPARE(canvas.document().at(0).points.at(0), QPointF(20, 30));
    // Mapped release point should land near (120,130) (1px rounding tolerance)
    QVERIFY(qAbs(canvas.document().at(0).points.at(1).x() - 120) <= 1.0);
    QVERIFY(qAbs(canvas.document().at(0).points.at(1).y() - 130) <= 1.0);
  }

  void canvasPenCollectsPolyline() {
    AnnotationCanvas canvas;
    canvas.resize(400, 400);
    canvas.setImage(QImage(200, 200, QImage::Format_ARGB32));
    canvas.setTool(ToolKind::Pen);
    canvas.handleMousePress(canvas.imageToWidgetForTest(QPointF(10, 10)),
                            Qt::LeftButton);
    for (int i = 1; i <= 10; ++i) {
      canvas.handleMouseMove(
          canvas.imageToWidgetForTest(QPointF(10 + i * 8, 10 + i * 4)));
    }
    canvas.handleMouseRelease(canvas.imageToWidgetForTest(QPointF(90, 50)),
                              Qt::LeftButton);
    QCOMPARE(canvas.document().count(), 1);
    QCOMPARE(canvas.document().at(0).kind, ToolKind::Pen);
    QVERIFY(canvas.document().at(0).points.size() >= 5);
  }

  void canvasSelectMovesAndResizes() {
    AnnotationCanvas canvas;
    canvas.resize(400, 400);
    canvas.setImage(QImage(200, 200, QImage::Format_ARGB32));
    canvas.setTool(ToolKind::Rectangle);
    const QPointF a = canvas.imageToWidgetForTest(QPointF(40, 40));
    const QPointF b = canvas.imageToWidgetForTest(QPointF(120, 120));
    canvas.handleMousePress(a, Qt::LeftButton);
    canvas.handleMouseRelease(b, Qt::LeftButton);
    QCOMPARE(canvas.document().count(), 1);

    // Select tool: click top edge to select -> drag to move
    canvas.setTool(ToolKind::Select);
    canvas.handleMousePress(canvas.imageToWidgetForTest(QPointF(80, 40)),
                            Qt::LeftButton);
    QCOMPARE(canvas.selectedIndex(), 0);
    const QPointF delta(20, 10);
    canvas.handleMouseMove(
        canvas.imageToWidgetForTest(QPointF(80, 40) + delta));
    canvas.handleMouseRelease(
        canvas.imageToWidgetForTest(QPointF(80, 40) + delta),
        Qt::LeftButton);
    QCOMPARE(canvas.document().at(0).points.at(0), QPointF(60, 50));

    // Drag corner handle to resize
    const QPointF handle = canvas.imageToWidgetForTest(QPointF(140, 130));
    canvas.handleMousePress(handle, Qt::LeftButton);
    canvas.handleMouseMove(canvas.imageToWidgetForTest(QPointF(180, 170)));
    canvas.handleMouseRelease(canvas.imageToWidgetForTest(QPointF(180, 170)),
                              Qt::LeftButton);
    QCOMPARE(canvas.document().at(0).points.at(1), QPointF(180, 170));

    // Delete + undo
    canvas.deleteSelected();
    QCOMPARE(canvas.document().count(), 0);
    QVERIFY(canvas.document().undo());
    QCOMPARE(canvas.document().count(), 1);
  }

  void canvasTextEditingCommitsAndEdits() {
    AnnotationCanvas canvas;
    canvas.resize(400, 400);
    canvas.show();  // Exercise the real show path even on offscreen platform
                    // for accurate child widget visibility
    canvas.setImage(QImage(200, 200, QImage::Format_ARGB32));
    canvas.setTool(ToolKind::Text);
    canvas.handleMousePress(canvas.imageToWidgetForTest(QPointF(30, 50)),
                            Qt::LeftButton);

    auto* editor = canvas.findChild<QLineEdit*>();
    QVERIFY(editor);
    QVERIFY(editor->isVisible());
    editor->setText(QStringLiteral("标注文字"));
    QMetaObject::invokeMethod(editor, "returnPressed");

    QCOMPARE(canvas.document().count(), 1);
    QCOMPARE(canvas.document().at(0).kind, ToolKind::Text);
    QCOMPARE(canvas.document().at(0).text, QStringLiteral("标注文字"));
    QCOMPARE(canvas.document().at(0).points.at(0), QPointF(30, 50));

    // Double-click (select tool) to edit text -> goes through update, undoable
    canvas.setTool(ToolKind::Select);
    canvas.handleDoubleClick(canvas.imageToWidgetForTest(QPointF(35, 55)));
    QVERIFY(editor->isVisible());
    editor->setText(QStringLiteral("改过的文字"));
    QMetaObject::invokeMethod(editor, "returnPressed");
    QCOMPARE(canvas.document().count(), 1);
    QCOMPARE(canvas.document().at(0).text, QStringLiteral("改过的文字"));
    QVERIFY(canvas.document().undo());
    QCOMPARE(canvas.document().at(0).text, QStringLiteral("标注文字"));
  }

  void canvasZoomScalesCoordinateMapping() {
    AnnotationCanvas canvas;
    canvas.resize(400, 400);
    canvas.setImage(QImage(200, 200, QImage::Format_ARGB32));
    QVERIFY(canvas.fitToWindow());  // New image fits window by default

    canvas.setZoom(2.0);
    QVERIFY(!canvas.fitToWindow());
    QCOMPARE(canvas.zoom(), 2.0);
    const QPointF origin = canvas.imageToWidgetForTest(QPointF(0, 0));
    const QPointF ten    = canvas.imageToWidgetForTest(QPointF(10, 10));
    QCOMPARE(ten.x() - origin.x(), 20.0);  // 1 image pixel = 2 widget pixels
    QCOMPARE(ten.y() - origin.y(), 20.0);

    // After zooming, annotation coordinates remain image coordinates (export
    // and hit-testing unaffected)
    canvas.setTool(ToolKind::Rectangle);
    canvas.handleMousePress(canvas.imageToWidgetForTest(QPointF(20, 30)),
                            Qt::LeftButton);
    canvas.handleMouseRelease(canvas.imageToWidgetForTest(QPointF(120, 130)),
                              Qt::LeftButton);
    QCOMPARE(canvas.document().count(), 1);
    QCOMPARE(canvas.document().at(0).points.at(0), QPointF(20, 30));
    QVERIFY(qAbs(canvas.document().at(0).points.at(1).x() - 120) <= 1.0);

    canvas.zoomTo100();
    QCOMPARE(canvas.zoom(), 1.0);
    canvas.zoomToFit();
    QVERIFY(canvas.fitToWindow());
  }

  void canvasWheelZoomNeedsControl() {
    AnnotationCanvas canvas;
    canvas.resize(400, 400);
    canvas.setImage(QImage(200, 200, QImage::Format_ARGB32));
    const double before = canvas.zoom();

    QWheelEvent plain(QPointF(100, 100),
                      QPointF(100, 100),
                      QPoint(0, 0),
                      QPoint(0, 120),
                      Qt::NoButton,
                      Qt::NoModifier,
                      Qt::NoScrollPhase,
                      false);
    QCoreApplication::sendEvent(&canvas, &plain);
    QCOMPARE(
        canvas.zoom(),
        before);  // Wheel without Ctrl does not zoom (delegated to scroll area)

    QWheelEvent withCtrl(QPointF(100, 100),
                         QPointF(100, 100),
                         QPoint(0, 0),
                         QPoint(0, 120),
                         Qt::NoButton,
                         Qt::ControlModifier,
                         Qt::NoScrollPhase,
                         false);
    QCoreApplication::sendEvent(&canvas, &withCtrl);
    QVERIFY(canvas.zoom() > before);
    QVERIFY(!canvas.fitToWindow());
  }

  void canvasMiddleDragRequestsPan() {
    AnnotationCanvas canvas;
    canvas.resize(400, 400);
    canvas.setImage(QImage(200, 200, QImage::Format_ARGB32));
    QSignalSpy panSpy(&canvas, &AnnotationCanvas::panRequested);

    canvas.handleMousePress(QPointF(100, 100), Qt::MiddleButton);
    canvas.handleMouseMove(QPointF(130, 90));
    canvas.handleMouseRelease(QPointF(130, 90), Qt::MiddleButton);

    QCOMPARE(panSpy.count(), 1);
    const QPoint delta = panSpy.first().at(0).toPoint();
    QCOMPARE(delta, QPoint(30, -10));
    QCOMPARE(canvas.document().count(),
             0);  // Panning does not draw an annotation
  }

  void canvasRenderedImageHasAnnotations() {
    AnnotationCanvas canvas;
    canvas.resize(400, 400);
    canvas.show();
    QImage image(200, 200, QImage::Format_ARGB32);
    image.fill(Qt::black);
    canvas.setImage(image);
    canvas.setColor(QColor(255, 0, 0));
    canvas.setStrokeWidth(6);
    canvas.setTool(ToolKind::Arrow);
    canvas.handleMousePress(canvas.imageToWidgetForTest(QPointF(20, 20)),
                            Qt::LeftButton);
    canvas.handleMouseRelease(canvas.imageToWidgetForTest(QPointF(150, 150)),
                              Qt::LeftButton);

    const QImage rendered = canvas.renderedImage();
    QCOMPARE(rendered.size(),
             image.size());  // Export dimensions == source image dimensions
    QVERIFY(rendered.pixel(85, 85) != image.pixel(85, 85));
  }

  /// Model and rendering behavior for the four new tools
  /// (highlighter/blur/mosaic/counter)
  void newToolsModel() {
    // Highlighter: polyline like brush, but wider and filled rather than
    // outlined
    Annotation highlight;
    highlight.kind   = ToolKind::Highlight;
    highlight.width  = 6;
    highlight.points = {QPointF(0, 50), QPointF(200, 50)};
    QVERIFY(highlight.isValid());
    QVERIFY(highlight.hitTest(QPointF(100, 50)));  // On stroke
    QVERIFY(highlight.hitTest(
        QPointF(100, 56)));  // Tolerance widened by width * 1.5
    QVERIFY(!highlight.hitTest(QPointF(100, 200)));

    // Counter: valid on single click (single point), hit-tested as a centered
    // circle; no resize handles
    Annotation number;
    number.kind   = ToolKind::Number;
    number.text   = QStringLiteral("1");
    number.width  = 4;
    number.points = {QPointF(100, 100)};
    QVERIFY(number.isValid());
    QVERIFY(number.hitTest(QPointF(100, 100)));
    QVERIFY(number.hitTest(QPointF(100 + number.numberRadius() - 1, 100)));
    QVERIFY(!number.hitTest(QPointF(100 + number.numberRadius() + 20, 100)));
    QVERIFY(number.handles().isEmpty());
    QVERIFY(number.bounds().contains(QPointF(100, 100)));

    // Blur/mosaic: region semantics; draggable, hit-testable inside (not
    // stroke-only), and not expanded outward
    Annotation blur;
    blur.kind   = ToolKind::Blur;
    blur.width  = 8;
    blur.points = {QPointF(20, 20), QPointF(120, 90)};
    QVERIFY(blur.isValid());
    QVERIFY(blur.hitTest(QPointF(70, 55)));  // Interior also counts as a hit
    QVERIFY(!blur.hitTest(QPointF(300, 300)));
    QCOMPARE(blur.handles().size(), 2);  // Resizable via corner handles
    QCOMPARE(blur.bounds(), QRectF(20, 20, 100, 70));
    blur.moveHandle(1, QPointF(200, 150));
    QCOMPARE(blur.bounds(), QRectF(20, 20, 180, 130));
  }

  /// Region effects mutate pixels and share the same implementation for preview
  /// and export (WYSIWYG)
  void regionEffectChangesPixels() {
    QImage source(160, 120, QImage::Format_ARGB32);
    // Paint alternating black/white thin stripes; blur/mosaic must smooth them
    // out
    for (int y = 0; y < source.height(); ++y) {
      for (int x = 0; x < source.width(); ++x) {
        source.setPixelColor(x, y, (x % 2 == 0) ? Qt::white : Qt::black);
      }
    }

    Annotation blur;
    blur.kind   = ToolKind::Blur;
    blur.width  = 10;
    blur.points = {QPointF(40, 30), QPointF(120, 90)};

    const QImage rendered = renderAnnotations(source, {blur});
    QCOMPARE(rendered.size(), source.size());  // Dimensions unchanged
    QCOMPARE(rendered.pixel(10, 10),
             source.pixel(10, 10));  // Outside rect untouched
    // Stripes inside rect smoothed -> no longer pure black or white
    const QColor inside = QColor::fromRgba(rendered.pixel(80, 60));
    QVERIFY(inside.red() > 20 && inside.red() < 235);

    // Mosaic: pixels within each block collapse to the same value (downsample
    // then upscale)
    Annotation mosaic = blur;
    mosaic.kind       = ToolKind::Mosaic;
    mosaic.width      = 12;
    const QImage mos  = renderAnnotations(source, {mosaic});
    QCOMPARE(mos.pixel(60, 50), mos.pixel(62, 50));
    QCOMPARE(mos.size(), source.size());

    // Empty / out-of-bounds rect: no crash, pixels untouched
    Annotation outside;
    outside.kind   = ToolKind::Blur;
    outside.points = {QPointF(500, 500), QPointF(600, 600)};
    QCOMPARE(renderAnnotations(source, {outside}).pixel(5, 5),
             source.pixel(5, 5));
    QVERIFY(regionEffectPatch(source, QRectF(0, 0, 0, 0), ToolKind::Blur, 5)
                .isNull());
  }

  /// Counter tool places on single click and auto-increments
  void numberToolPlacesIncrementingBadges() {
    AnnotationCanvas canvas;
    canvas.resize(400, 400);
    canvas.show();
    QImage image(200, 200, QImage::Format_ARGB32);
    image.fill(Qt::white);
    canvas.setImage(image);
    canvas.setColor(QColor(255, 0, 0));
    canvas.setStrokeWidth(6);
    canvas.setTool(ToolKind::Number);

    canvas.handleMousePress(canvas.imageToWidgetForTest(QPointF(40, 40)),
                            Qt::LeftButton);
    canvas.handleMouseRelease(canvas.imageToWidgetForTest(QPointF(40, 40)),
                              Qt::LeftButton);
    canvas.handleMousePress(canvas.imageToWidgetForTest(QPointF(120, 80)),
                            Qt::LeftButton);
    canvas.handleMouseRelease(canvas.imageToWidgetForTest(QPointF(120, 80)),
                              Qt::LeftButton);

    QCOMPARE(canvas.document().count(), 2);
    QCOMPARE(canvas.document().at(0).kind, ToolKind::Number);
    QCOMPARE(canvas.document().at(0).text, QStringLiteral("1"));
    QCOMPARE(canvas.document().at(1).text, QStringLiteral("2"));
    // Drawn on image: near badge center (avoiding centered white digit) should
    // be red fill
    const double r          = canvas.document().at(0).numberRadius();
    const QColor badgePixel = QColor::fromRgba(
        canvas.renderedImage().pixel(40, int(40 - r * 0.75)));
    QVERIFY(badgePixel.red() > 200 && badgePixel.green() < 80);
    // Pixels outside canvas must remain untouched
    QCOMPARE(canvas.renderedImage().pixel(199, 199), image.pixel(199, 199));
  }

  /// Region effects dragged on canvas match preview dimensions and pixels on
  /// export
  void regionEffectViaCanvasDrag() {
    AnnotationCanvas canvas;
    canvas.resize(400, 400);
    canvas.show();
    QImage image(160, 120, QImage::Format_ARGB32);
    for (int y = 0; y < image.height(); ++y) {
      for (int x = 0; x < image.width(); ++x) {
        image.setPixelColor(x, y, (x % 2 == 0) ? Qt::white : Qt::black);
      }
    }
    canvas.setImage(image);
    canvas.setStrokeWidth(10);
    canvas.setTool(ToolKind::Mosaic);

    canvas.handleMousePress(canvas.imageToWidgetForTest(QPointF(30, 30)),
                            Qt::LeftButton);
    canvas.handleMouseMove(canvas.imageToWidgetForTest(QPointF(130, 90)));
    canvas.handleMouseRelease(canvas.imageToWidgetForTest(QPointF(130, 90)),
                              Qt::LeftButton);

    QCOMPARE(canvas.document().count(), 1);
    QVERIFY(isRegionEffect(canvas.document().at(0).kind));
    QVERIFY(canvas.documentHasRegionEffect());
    const QImage rendered = canvas.renderedImage();
    QCOMPARE(rendered.size(), image.size());
    QCOMPARE(rendered.pixel(80, 60),
             rendered.pixel(82, 60));  // Uniform color within mosaic block
    QCOMPARE(rendered.pixel(5, 5),
             image.pixel(5, 5));  // Outside rect unchanged
    // Undo restores original image (region effects must be undoable)
    QVERIFY(canvas.document().undo());
    QCOMPARE(canvas.document().count(), 0);
  }

  // ---------- Phase B: coordinate frame translation on selection resize
  // ----------
  void translateAllMovesItemsAndUndoSnapshots() {
    AnnotationDocument document;
    document.add(makeRect(QPointF(10, 20), QPointF(60, 70), 4));
    document.add(makeRect(QPointF(100, 120), QPointF(160, 170), 4));
    QCOMPARE(document.count(), 2);

    // When selection origin shifts (e.g. expanding top-left handle), translate
    // annotations inversely to stay anchored to screen content
    const QPointF delta(-40, -30);
    document.translateAll(delta);
    QCOMPARE(document.at(0).points.at(0), QPointF(10 - 40, 20 - 30));
    QCOMPARE(document.at(1).points.at(1), QPointF(160 - 40, 170 - 30));

    // Snapshots restored by undo must also be translated; otherwise annotations
    // would jump to another coordinate frame
    QVERIFY(document.undo());  // Back to 1 item
    QCOMPARE(document.count(), 1);
    QCOMPARE(document.at(0).points.at(0), QPointF(10 - 40, 20 - 30));

    document.translateAll(QPointF(15, 5));
    QVERIFY(document.redo());  // Snapshots in redo stack are also translated
    QCOMPARE(document.count(), 2);
    QCOMPARE(document.at(1).points.at(0), QPointF(100 - 40 + 15, 120 - 30 + 5));

    // Translation is not an undoable edit
    QVERIFY(document.undo());
    QVERIFY(document.undo());  // Undo both items (translation pushed no extra
                               // undo entry)
    QCOMPARE(document.count(), 0);
  }
};

QTEST_MAIN(TestAnnotation)
#include "tst_annotation.moc"
