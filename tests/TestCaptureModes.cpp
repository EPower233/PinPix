#include "app/CaptureHistory.h"
#include "config/CapturePreset.h"
#include "config/Settings.h"
#include "core/CapturePostProcess.h"
#include "overlay/Overlay.h"
#include "ui/CapturePresetDialog.h"
#include "ui/FloatingBall.h"

#include <QMouseEvent>
#include <QPainter>
#include <QSettings>
#include <QStandardPaths>
#include <QtTest>

using namespace pinpix;

class TestCaptureModes : public QObject {
  Q_OBJECT

private slots:
  void initTestCase() {
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName(
        QStringLiteral("pinpix-capturemodes-test"));
    QCoreApplication::setOrganizationName(
        QStringLiteral("pinpix-capturemodes-test"));
  }

  void init() {
    QSettings().clear();
    QSettings().sync();
  }

  void postProcessIrregularAndStyled() {
    QImage src(100, 100, QImage::Format_ARGB32);
    src.fill(QColor(20, 140, 220));

    // 1) Plain undecorated rectangle zero-overhead passthrough
    SelectionResult plain;
    plain.logicalRect = QRectF(0, 0, 100, 100);
    QCOMPARE(applyCapturePostProcess(src, plain, 1.0), src);

    // 2) Rounded corners + shadow + border expand bounds with transparent
    // corners
    SelectionResult styled    = plain;
    styled.style.cornerRadius = 20;
    styled.style.borderWidth  = 2;
    styled.style.borderColor  = Qt::white;
    styled.style.shadowRadius = 8;
    const QImage out          = applyCapturePostProcess(src, styled, 1.0);
    QVERIFY(out.width() > src.width());
    QVERIFY(out.height() > src.height());
    QCOMPARE(out.pixelColor(0, 0).alpha(), 0);
    QCOMPARE(out.pixelColor(out.width() / 2, out.height() / 2),
             QColor(20, 140, 220));

    // 3) Polygon (triangle) alpha crop: top-right corner outside triangle stays
    // transparent
    SelectionResult poly;
    poly.shape           = SelectionShape::Polygon;
    poly.logicalRect     = QRectF(10, 10, 100, 100);
    poly.customRegions   = {QPolygonF{{10, 110}, {110, 110}, {10, 10}}};
    const QImage polyOut = applyCapturePostProcess(src, poly, 1.0);
    QCOMPARE(polyOut.size(), src.size());
    QCOMPARE(polyOut.pixelColor(95, 5).alpha(), 0);
    QCOMPARE(polyOut.pixelColor(10, 90), QColor(20, 140, 220));

    // 4) Multi-region union + center cutout
    SelectionResult multi;
    multi.shape             = SelectionShape::MultiRegion;
    multi.logicalRect       = QRectF(0, 0, 100, 100);
    multi.customRegions     = {QPolygonF(QRectF(0, 0, 100, 100))};
    multi.subtractedRegions = {QPolygonF(QRectF(30, 30, 40, 40))};
    const QImage multiOut   = applyCapturePostProcess(src, multi, 1.0);
    QCOMPARE(multiOut.pixelColor(50, 50).alpha(), 0);
    QCOMPARE(multiOut.pixelColor(10, 10), QColor(20, 140, 220));
  }

  void presetStoreAndDialogRoundTrip() {
    QVERIFY(!CapturePresetStore::load().isEmpty());
    CapturePreset custom;
    custom.name         = QStringLiteral("测试预设");
    custom.usePosition  = true;
    custom.position     = QPoint(120, 80);
    custom.size         = QSize(640, 360);
    custom.delaySeconds = 5;
    custom.lockSizeDrag = false;
    custom.action       = QStringLiteral("pin");
    CapturePresetStore::upsert(custom);

    bool                found = false;
    const CapturePreset loaded
        = CapturePresetStore::findByName(QStringLiteral("测试预设"), &found);
    QVERIFY(found);
    QCOMPARE(loaded, custom);

    CapturePresetDialog dlg;
    dlg.setPreset(custom);
    QCOMPARE(dlg.currentPreset(), custom);

    QVERIFY(CapturePresetStore::remove(QStringLiteral("测试预设")));
    CapturePresetStore::findByName(QStringLiteral("测试预设"), &found);
    QVERIFY(!found);
  }

  void floatingBallClickAndDrag() {
    FloatingBall ball;
    QSignalSpy   clicked(&ball, &FloatingBall::captureRequested);
    QSignalSpy   moved(&ball, &FloatingBall::positionChanged);
    ball.showAt(QPoint(50, 50));

    QTest::mouseClick(&ball, Qt::LeftButton, Qt::NoModifier, QPoint(24, 24));
    QCOMPARE(clicked.count(), 1);
    QCOMPARE(moved.count(), 0);
  }

  void overlayPresetsShapesGuidesRefreshAndColorFormats() {
    // Multi-format color picker and custom format templates
    const QColor color(0x3d, 0xae, 0xff);
    QCOMPARE(Overlay::formatColor(color, Overlay::ColorFormat::Hex),
             QStringLiteral("#3DAEFF"));
    QCOMPARE(Overlay::formatColor(color, Overlay::ColorFormat::Rgb),
             QStringLiteral("rgb(61, 174, 255)"));
    QVERIFY(Overlay::formatColor(color, Overlay::ColorFormat::Hsl)
                .startsWith(QStringLiteral("hsl(")));
    QVERIFY(Overlay::formatColor(color, Overlay::ColorFormat::Hsv)
                .startsWith(QStringLiteral("hsv(")));
    QVERIFY(Overlay::formatColor(color, Overlay::ColorFormat::Cmyk)
                .startsWith(QStringLiteral("cmyk(")));
    QCOMPARE(
        Overlay::formatColor(color,
                             Overlay::ColorFormat::Custom,
                             QStringLiteral("0x%RR%%GG%%BB% @ (%X%,%YPOS%)"),
                             QPoint(12, 34)),
        QStringLiteral("0x3DAEFF @ (12,34)"));

    // Overlay fixed-size presets + edge inset + persistent aspect lock +
    // in-place refresh + guides/grid + keep cursor
    Overlay overlay;
    overlay.setVirtualGeometry(QRect(0, 0, 640, 480));
    overlay.setAnnotationEnabled(true);
    QImage frame1(640, 480, QImage::Format_ARGB32);
    frame1.fill(QColor(30, 40, 50));
    overlay.setPresetSize(QSize(200, 120));
    overlay.startSelection({frame1, 1.0, {}});

    QList<SelectionResult> picks;
    connect(&overlay,
            &Overlay::selectionFinished,
            &overlay,
            [&](const SelectionResult& r) { picks.append(r); });
    QMouseEvent press(QEvent::MouseButtonPress,
                      QPointF(300, 240),
                      QPointF(300, 240),
                      Qt::LeftButton,
                      Qt::LeftButton,
                      Qt::NoModifier);
    QCoreApplication::sendEvent(&overlay, &press);
    QCOMPARE(picks.size(), 1);
    QCOMPARE(picks.first().logicalRect.size(), QSizeF(200, 120));

    // Enter annotation mode and test inset, aspect lock, in-place refresh, and
    // cursor compositing
    overlay.beginAnnotating(picks.first());
    const QRectF initial = overlay.localSelectionRect();
    QTest::keyClick(&overlay,
                    Qt::Key_Right,
                    Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier);
    QCOMPARE(overlay.localSelectionRect().width(), initial.width() - 10.0);

    QTest::keyClick(&overlay, Qt::Key_K);
    QVERIFY(overlay.aspectRatioLocked());

    QSignalSpy refreshSpy(&overlay, &Overlay::refreshFrameRequested);
    QTest::keyClick(&overlay, Qt::Key_F5);
    QCOMPARE(refreshSpy.count(), 1);

    QImage frame2(640, 480, QImage::Format_ARGB32);
    frame2.fill(QColor(180, 90, 40));
    overlay.updateFrozenFrameInPlace(frame2, 1.0);
    QCOMPARE(overlay.annotatedCapture().image.pixelColor(5, 5),
             QColor(180, 90, 40));

    // Guides & grid cycling
    QVERIFY(!overlay.alignmentGuidesEnabled());
    QTest::keyClick(&overlay, Qt::Key_G);
    QVERIFY(overlay.alignmentGuidesEnabled());
    QVERIFY(overlay.ruleOfThirdsEnabled());

    // Keep-cursor toggle
    QSignalSpy cursorSpy(&overlay, &Overlay::includeCursorToggled);
    overlay.setSyntheticCursorPos(overlay.localSelectionRect().center());
    QTest::keyClick(&overlay, Qt::Key_P);
    QCOMPARE(cursorSpy.count(), 1);
    QVERIFY(overlay.includeCursor());
    const QImage withCursor = overlay.annotatedCapture().image;
    QVERIFY(withCursor != overlay.layeredCapture().render());
    overlay.stopSelection();
  }

  void historyLimitsAndSelectionHistoryClear() {
    CaptureHistory history;
    history.setLimits(true, 2, 1024 * 1024);
    QImage img(8, 8, QImage::Format_ARGB32);
    img.fill(Qt::red);
    history.add(img);
    history.add(img);
    history.add(img);
    QCOMPARE(history.count(), 2);

    history.setLimits(false, 2, 1024 * 1024);
    history.add(img);
    QCOMPARE(history.count(), 2);
    history.clear();
    QCOMPARE(history.count(), 0);

    QSettings().setValue(QStringLiteral("capture/selectionHistory"),
                         QVariantList{QVariant(QRectF(10, 10, 100, 100))});
    QCOMPARE(Settings::selectionHistoryCount(), 1);
    Settings::clearSelectionHistory();
    QCOMPARE(Settings::selectionHistoryCount(), 0);
  }

  void formatColorHsvAndHslAccuracy() {
    // S14 regression: HSV must return true saturation and value (#FF8080 ->
    // hsv(0, 50%, 100%), not 0%)
    const QColor coral(QStringLiteral("#FF8080"));
    QCOMPARE(Overlay::formatColor(coral, Overlay::ColorFormat::Hex),
             QStringLiteral("#FF8080"));
    QCOMPARE(Overlay::formatColor(coral, Overlay::ColorFormat::Rgb),
             QStringLiteral("rgb(255, 128, 128)"));
    QCOMPARE(Overlay::formatColor(coral, Overlay::ColorFormat::Hsl),
             QStringLiteral("hsl(0, 100%, 75%)"));
    QCOMPARE(Overlay::formatColor(coral, Overlay::ColorFormat::Hsv),
             QStringLiteral("hsv(0, 50%, 100%)"));

    const QColor  cyan(0, 200, 220);
    const QString cyanHsv
        = Overlay::formatColor(cyan, Overlay::ColorFormat::Hsv);
    QVERIFY2(!cyanHsv.endsWith(QStringLiteral(", 0%)")), qPrintable(cyanHsv));
    QCOMPARE(cyanHsv, QStringLiteral("hsv(185, 100%, 86%)"));
  }

  void blankSurfaceForRefreshKeepsOverlayMappedAndHandlesShiftF5Stop() {
    Overlay overlay;
    overlay.setVirtualGeometry(QRect(0, 0, 640, 480));
    overlay.setAnnotationEnabled(true);
    QImage frame(640, 480, QImage::Format_ARGB32);
    frame.fill(QColor(240, 240, 240));
    SelectionResult sel;
    sel.mode        = SelectionMode::Rect;
    sel.logicalRect = QRectF(80, 60, 280, 180);
    overlay.beginAnnotating(sel, frame, 1.0);
    QVERIFY(overlay.isVisible());

    // Live refresh enters transparent capture state: window stays visible,
    // paints fully transparent, and captures keys
    QTest::keyClick(&overlay, Qt::Key_F5, Qt::ShiftModifier);
    QVERIFY(overlay.autoRefreshEnabled());

    QSignalSpy cancelSpy(&overlay, &Overlay::refreshCancelRequested);
    overlay.blankSurfaceForRefresh();
    QVERIFY(overlay.isVisible());
    QVERIFY(overlay.isBlanked());

    QImage rendered(overlay.size(), QImage::Format_ARGB32_Premultiplied);
    rendered.fill(QColor(12, 34, 56, 255));
    overlay.render(&rendered);
    QCOMPARE(rendered.pixelColor(120, 100).alpha(), 0);
    QCOMPARE(rendered.pixelColor(10, 10).alpha(), 0);

    // Pressing Shift+F5 during live refresh must stop refresh immediately and
    // emit abort signal
    QTest::keyClick(&overlay, Qt::Key_F5, Qt::ShiftModifier);
    QVERIFY(!overlay.autoRefreshEnabled());
    QCOMPARE(cancelSpy.count(), 1);
    overlay.restoreFromBlank();
    QVERIFY(!overlay.isBlanked());
    QVERIFY(overlay.isVisible());

    // Ignore extra mouse clicks during blankSurfaceForHide fade-out to avoid
    // duplicate selectionFinished
    overlay.startSelection({frame, 1.0, {}});
    QSignalSpy pickSpy(&overlay, &Overlay::selectionFinished);
    overlay.blankSurfaceForHide();
    QVERIFY(overlay.isBlanked());
    QTest::mouseClick(&overlay,
                      Qt::LeftButton,
                      Qt::NoModifier,
                      QPoint(200, 160));
    QCOMPARE(pickSpy.count(), 0);
    overlay.stopSelection();
    QVERIFY(!overlay.isBlanked());
  }
};

QTEST_MAIN(TestCaptureModes)
#include "TestCaptureModes.moc"
