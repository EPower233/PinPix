#include "config/Settings.h"
#include "editor/Annotation.h"
#include "editor/AnnotationCanvas.h"
#include "editor/AnnotationDocument.h"
#include "editor/AnnotationRenderer.h"
#include "editor/ImageSmartTools.h"
#include "editor/ProjectFile.h"
#include "overlay/Overlay.h"
#include "ui/SaveExportDialog.h"

#include <QFileInfo>
#include <QPainter>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtMath>
#include <QtTest>

#include <cmath>

using namespace pinpix;

class TestAnnotationToolsV2 : public QObject {
  Q_OBJECT

private slots:
  void initTestCase() {
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName(QStringLiteral("pinpix-v2tools-test"));
    QCoreApplication::setOrganizationName(
        QStringLiteral("pinpix-v2tools-test"));
  }

  void init() {
    QSettings().clear();
    QSettings().sync();
  }

  void renderAllV2AnnotationToolsAndProjectRoundTrip() {
    QImage base(260, 200, QImage::Format_ARGB32);
    base.fill(QColor(240, 244, 248));
    {
      QPainter p(&base);
      p.fillRect(QRect(20, 20, 40, 40), QColor(20, 120, 220));
      p.fillRect(QRect(140, 80, 30, 30), QColor(220, 40, 40));
    }

    AnnotationDocument doc;
    // S28: Dashed rounded rotated rect + pie ellipse
    Annotation rect;
    rect.kind         = ToolKind::Rectangle;
    rect.points       = {{10, 10}, {90, 70}};
    rect.dashed       = true;
    rect.cornerRadius = 10;
    rect.rotationDeg  = 15.0;
    doc.add(rect);

    Annotation sector;
    sector.kind          = ToolKind::Ellipse;
    sector.points        = {{100, 10}, {160, 70}};
    sector.shapeVariant  = ShapeVariant::Sector;
    sector.startAngleDeg = 30;
    sector.spanAngleDeg  = 210;
    doc.add(sector);

    // S30: Bidirectional dimension arrow + label
    Annotation arrow;
    arrow.kind       = ToolKind::Arrow;
    arrow.points     = {{10, 90}, {120, 90}};
    arrow.arrowStyle = ArrowStyle::Dimension;
    arrow.text       = QStringLiteral("110px");
    doc.add(arrow);

    // S31: Text with background, outline, and callout leader
    Annotation text;
    text.kind           = ToolKind::Text;
    text.points         = {{130, 120}};
    text.text           = QStringLiteral("标注");
    text.fontFamily     = QStringLiteral("Sans");
    text.textBackground = QColor(20, 24, 30, 220);
    text.textOutline    = Qt::black;
    text.hasCallout     = true;
    text.calloutTarget  = QPointF(100, 150);
    doc.add(text);

    // S34: Multi-vertex polyline
    Annotation poly;
    poly.kind         = ToolKind::Polyline;
    poly.points       = {{10, 140}, {40, 170}, {80, 150}};
    poly.smoothStroke = true;
    doc.add(poly);
    QCOMPARE(poly.handles().size(), 3);

    // S35: Spotlight
    Annotation spot;
    spot.kind   = ToolKind::Spotlight;
    spot.points = {{20, 20}, {70, 70}};
    doc.add(spot);

    // S36: Magnifier loupe
    Annotation mag;
    mag.kind          = ToolKind::Magnifier;
    mag.points        = {{40, 40}, {56, 40}, {210, 50}};
    mag.magnifierZoom = 2.0;
    doc.add(mag);

    // S37: Timestamp watermark
    Annotation wm;
    wm.kind    = ToolKind::Watermark;
    wm.points  = {{20, 20}};
    wm.text    = QStringLiteral("PinPix %YYYY%");
    wm.opacity = 0.3;
    doc.add(wm);
    QVERIFY(!expandWatermarkText(wm.text).contains(QStringLiteral("%YYYY%")));

    // S39: Freehand brush mosaic
    Annotation brushMosaic;
    brushMosaic.kind      = ToolKind::Mosaic;
    brushMosaic.brushMode = true;
    brushMosaic.width     = 8;
    brushMosaic.points    = {{140, 90}, {155, 95}, {170, 100}};
    doc.add(brushMosaic);

    // S38: Eraser restores base image
    Annotation eraser;
    eraser.kind   = ToolKind::Eraser;
    eraser.width  = 6;
    eraser.points = {{10, 10}, {30, 10}};
    doc.add(eraser);

    // S41: Smart texture inpaint erase
    Annotation inpaint;
    inpaint.kind   = ToolKind::Inpaint;
    inpaint.filled = true;
    inpaint.points = {{142, 82}, {168, 108}};
    doc.add(inpaint);

    const QImage rendered = renderAnnotations(base, doc.items(), 1.0);
    QVERIFY(!rendered.isNull());
    QVERIFY(rendered != base);
    // Outside the spotlight should be dimmed while inside stays bright;
    // magnifier enlarges the blue sample to (210, 50)
    QVERIFY(qRed(rendered.pixel(250, 190)) < qRed(base.pixel(250, 190)));
    QCOMPARE(rendered.pixelColor(210, 50).blue()
                 > rendered.pixelColor(210, 50).red(),
             true);

    // ProjectFile v2 lossless roundtrip
    LayeredImage layered;
    layered.base   = base;
    layered.layers = doc;
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString projPath = dir.filePath(QStringLiteral("v2.pinpix"));
    QString       err;
    QVERIFY2(saveProject(projPath, layered, &err), qPrintable(err));
    LayeredImage reloaded;
    QVERIFY2(loadProject(projPath, &reloaded, &err), qPrintable(err));
    QCOMPARE(reloaded.layers.items(), layered.layers.items());
  }

  void renumberStylesAndUndo() {
    QCOMPARE(formatNumberLabel(1, NumberStyle::UpperAlpha),
             QStringLiteral("A"));
    QCOMPARE(formatNumberLabel(27, NumberStyle::UpperAlpha),
             QStringLiteral("AA"));
    QCOMPARE(formatNumberLabel(4, NumberStyle::Roman), QStringLiteral("IV"));

    AnnotationDocument doc;
    for (int i : {1, 5, 9}) {
      Annotation n;
      n.kind   = ToolKind::Number;
      n.points = {{double(i * 10), 20}};
      n.text   = QString::number(i);
      doc.add(n);
    }
    QCOMPARE(doc.renumberSequential(NumberStyle::UpperAlpha), 3);
    QCOMPARE(doc.at(0).text, QStringLiteral("A"));
    QCOMPARE(doc.at(1).text, QStringLiteral("B"));
    QCOMPARE(doc.at(2).text, QStringLiteral("C"));
    QVERIFY(doc.undo());
    QCOMPARE(doc.at(1).text, QStringLiteral("5"));
  }

  void privacyDetectionInpaintAndRemoveBackground() {
    // S40: PII detection
    const QVector<OcrWordBox> boxes{
        {QRect(10, 10, 120, 20), QStringLiteral("user@example.com"), 95.0},
        {QRect(10, 40, 100, 20), QStringLiteral("13800138000"), 95.0},
        {QRect(10, 70, 100, 20), QStringLiteral("192.168.1.10"), 95.0},
        {QRect(10, 100, 80, 20), QStringLiteral("normal-word"), 95.0},
    };
    const auto pii = ImageSmartTools::detectPrivacyInBoxes(boxes);
    QCOMPARE(pii.size(), 3);
    const auto layers
        = ImageSmartTools::privacyRegionsToMosaicLayers(pii, 1.0, 10);
    QCOMPARE(layers.size(), 3);
    QCOMPARE(layers.first().kind, ToolKind::Mosaic);

    // S41: Texture inpaint blends a red patch on a solid background back to the
    // background color
    QImage img(64, 64, QImage::Format_ARGB32);
    img.fill(QColor(200, 210, 220));
    {
      QPainter p(&img);
      p.fillRect(QRect(26, 26, 12, 12), Qt::red);
    }
    QImage mask(64, 64, QImage::Format_Grayscale8);
    mask.fill(0);
    {
      QPainter p(&mask);
      p.fillRect(QRect(24, 24, 16, 16), Qt::white);
    }
    const QImage repaired = ImageSmartTools::inpaintMask(img, mask, 48);
    const QColor center   = repaired.pixelColor(32, 32);
    QVERIFY(qAbs(center.red() - 200) < 15);
    QVERIFY(qAbs(center.blue() - 220) < 15);

    // S42: Auto background removal makes outer border transparent while keeping
    // center subject opaque
    QImage subject(64, 64, QImage::Format_ARGB32);
    subject.fill(Qt::white);
    {
      QPainter p(&subject);
      p.fillRect(QRect(20, 20, 24, 24), QColor(20, 60, 180));
    }
    const QImage cutout = ImageSmartTools::removeBackground(subject, 32);
    QCOMPARE(cutout.pixelColor(2, 2).alpha(), 0);
    QCOMPARE(cutout.pixelColor(32, 32).alpha(), 255);
  }

  void exportFormatsResizeAndAutoBackup() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QImage img(100, 50, QImage::Format_ARGB32);
    img.fill(QColor(40, 120, 200));

    // S44: BMP, TIFF, and quality parameter
    QString       err;
    const QString bmpPath = dir.filePath(QStringLiteral("out.bmp"));
    QVERIFY2(Settings::saveImage(bmpPath, img, &err), qPrintable(err));
    QCOMPARE(QImage(bmpPath).size(), img.size());

    const QString jpgPath = dir.filePath(QStringLiteral("out.jpg"));
    QVERIFY2(Settings::saveImage(jpgPath, img, &err, 60), qPrintable(err));
    QVERIFY(QFileInfo(jpgPath).size() > 0);

    // S45: Pixel and percentage scaled export
    ExportResizeOptions pct;
    pct.mode    = ExportResizeOptions::Mode::Percent;
    pct.percent = 50;
    QCOMPARE(scaleImageForExport(img, pct).size(), QSize(50, 25));

    ExportResizeOptions px;
    px.mode       = ExportResizeOptions::Mode::Pixels;
    px.width      = 40;
    px.height     = 40;
    px.keepAspect = false;
    QCOMPARE(scaleImageForExport(img, px).size(), QSize(40, 40));

    // S47: Auto-backup path, trigger types, and retention pruning
    Settings s;
    s.setAutoBackupEnabled(true);
    s.setAutoBackupDir(dir.filePath(QStringLiteral("backups")));
    s.setAutoBackupTriggers({QStringLiteral("copy")});
    s.setAutoBackupMaxFiles(2);
    QString saved1, saved2, saved3;
    QVERIFY(!s.performAutoBackup(img, QStringLiteral("pin"), &saved1));
    QVERIFY(s.performAutoBackup(img, QStringLiteral("copy"), &saved1));
    QVERIFY(s.performAutoBackup(img, QStringLiteral("copy"), &saved2));
    QVERIFY(s.performAutoBackup(img, QStringLiteral("copy"), &saved3));
    const int remaining = QDir(s.autoBackupDir())
                              .entryList({QStringLiteral("*.png")}, QDir::Files)
                              .size();
    QCOMPARE(remaining, 2);
  }

  void pencil45SnapHighlightStraightPolylineAndWatermarkBraces() {
    // S29: Shift+Brush snaps to 45-degree straight lines (2 vertices) on both
    // canvas and overlay
    QImage base(320, 240, QImage::Format_ARGB32);
    base.fill(Qt::white);
    AnnotationCanvas canvas;
    canvas.resize(320, 240);
    canvas.setImage(base);
    canvas.setTool(ToolKind::Pen);
    canvas.handleMousePress(canvas.imageToWidgetForTest({40, 160}),
                            Qt::LeftButton,
                            Qt::ShiftModifier);
    canvas.handleMouseMove(canvas.imageToWidgetForTest({100, 195}),
                           Qt::ShiftModifier);
    canvas.handleMouseRelease(canvas.imageToWidgetForTest({140, 190}),
                              Qt::LeftButton,
                              Qt::ShiftModifier);
    QCOMPARE(canvas.document().count(), 1);
    const auto penPts = canvas.document().at(0).points;
    QCOMPARE(penPts.size(), 2);
    const QPointF dv  = penPts.at(1) - penPts.at(0);
    const double  deg = std::atan2(dv.y(), dv.x()) * 180.0 / M_PI;
    QVERIFY2(qAbs(deg) < 0.5 || qAbs(qAbs(deg) - 45.0) < 0.5,
             qPrintable(QString::number(deg)));

    Overlay overlay;
    overlay.setVirtualGeometry(QRect(0, 0, 400, 300));
    overlay.setAnnotationEnabled(true);
    QImage ovImg(400, 300, QImage::Format_ARGB32);
    ovImg.fill(Qt::white);
    SelectionResult sel;
    sel.mode        = SelectionMode::Rect;
    sel.logicalRect = QRectF(40, 30, 300, 220);
    overlay.beginAnnotating(sel, ovImg, 1.0);
    QTest::keyClick(&overlay, Qt::Key_5);
    QTest::mousePress(&overlay,
                      Qt::LeftButton,
                      Qt::ShiftModifier,
                      QPoint(80, 120));
    QTest::mouseMove(&overlay, QPoint(140, 175));
    QMouseEvent moveEv(QEvent::MouseMove,
                       QPointF(160, 150),
                       QPointF(160, 150),
                       Qt::NoButton,
                       Qt::LeftButton,
                       Qt::ShiftModifier);
    QCoreApplication::sendEvent(&overlay, &moveEv);
    QTest::mouseRelease(&overlay,
                        Qt::LeftButton,
                        Qt::ShiftModifier,
                        QPoint(180, 145));
    QCOMPARE(overlay.document().count(), 1);
    QCOMPARE(overlay.document().at(0).kind, ToolKind::Pen);
    QCOMPARE(overlay.document().at(0).points.size(), 2);
    overlay.stopSelection();

    // S33: Switching an existing V-shaped highlighter to
    // HighlightMode::Straight connects start and end directly
    QImage hlBase(260, 200, QImage::Format_ARGB32);
    hlBase.fill(QColor(100, 140, 180));
    AnnotationCanvas hlCanvas;
    hlCanvas.resize(260, 200);
    hlCanvas.setImage(hlBase);
    hlCanvas.setColor(Qt::yellow);
    hlCanvas.setStrokeWidth(8);
    hlCanvas.setTool(ToolKind::Highlight);
    hlCanvas.handleMousePress(hlCanvas.imageToWidgetForTest({40, 60}),
                              Qt::LeftButton);
    hlCanvas.handleMouseMove(hlCanvas.imageToWidgetForTest({120, 150}));
    hlCanvas.handleMouseRelease(hlCanvas.imageToWidgetForTest({200, 60}),
                                Qt::LeftButton);
    QCOMPARE(hlCanvas.document().count(), 1);
    hlCanvas.setSelectedHighlightMode(HighlightMode::Straight);
    const QImage straightImg = hlCanvas.renderedImage();
    QVERIFY(straightImg.pixel(120, 60) != hlBase.pixel(120, 60));
    QCOMPARE(straightImg.pixel(120, 150), hlBase.pixel(120, 150));

    // S34: Polyline tool with three left-clicks + right-click finishes one
    // 3-vertex polyline layer
    AnnotationCanvas polyCanvas;
    polyCanvas.resize(320, 240);
    polyCanvas.setImage(base);
    polyCanvas.setTool(ToolKind::Polyline);
    const QVector<QPointF> expectedPts{{60, 60}, {160, 160}, {260, 60}};
    for (const QPointF& pt : expectedPts) {
      polyCanvas.handleMousePress(polyCanvas.imageToWidgetForTest(pt),
                                  Qt::LeftButton);
    }
    polyCanvas.handleMousePress(
        polyCanvas.imageToWidgetForTest(expectedPts.last()),
        Qt::RightButton);
    QCOMPARE(polyCanvas.document().count(), 1);
    QCOMPARE(polyCanvas.document().at(0).kind, ToolKind::Polyline);
    QCOMPARE(polyCanvas.document().at(0).points, expectedPts);

    // S37: Watermark supports both %DATE%/%TIME%/%DATETIME% and
    // {date}/{time}/{datetime}
    const QString pct
        = expandWatermarkText(QStringLiteral("%DATE% %TIME% %DATETIME%"));
    const QString brace
        = expandWatermarkText(QStringLiteral("{date} {time} {datetime}"));
    QVERIFY(!pct.contains(u'%'));
    QVERIFY(!brace.contains(u'{'));
    QVERIFY(!brace.contains(u'}'));
    QCOMPARE(brace.size(), pct.size());

    // R09: Overlay polyline tool with three left-clicks + right-click produces
    // one 3-vertex layer without dismissing overlay
    Overlay polyOv;
    polyOv.setVirtualGeometry(QRect(0, 0, 420, 320));
    polyOv.setAnnotationEnabled(true);
    QImage ovBase(420, 320, QImage::Format_ARGB32);
    ovBase.fill(Qt::white);
    SelectionResult polySel;
    polySel.mode        = SelectionMode::Rect;
    polySel.logicalRect = QRectF(20, 20, 360, 260);
    polyOv.beginAnnotating(polySel, ovBase, 1.0);
    QTest::mouseClick(&polyOv,
                      Qt::LeftButton,
                      Qt::NoModifier,
                      polyOv.moreToolsButtonRect().center().toPoint());
    const int polyIdx = Overlay::extraTools().indexOf(ToolKind::Polyline);
    QVERIFY(polyIdx >= 0);
    QCOMPARE(polyOv.openPanel(), Overlay::Panel::MoreTools);
    QTest::mouseClick(&polyOv,
                      Qt::LeftButton,
                      Qt::NoModifier,
                      polyOv.extraToolRect(polyIdx).center().toPoint());
    QCOMPARE(polyOv.currentTool(), ToolKind::Polyline);
    QSignalSpy cancelSpy(&polyOv, &Overlay::annotationCancelled);
    QTest::mouseClick(&polyOv, Qt::LeftButton, Qt::NoModifier, QPoint(60, 60));
    QTest::mouseClick(&polyOv,
                      Qt::LeftButton,
                      Qt::NoModifier,
                      QPoint(180, 200));
    QTest::mouseClick(&polyOv, Qt::LeftButton, Qt::NoModifier, QPoint(300, 60));
    QTest::mouseClick(&polyOv,
                      Qt::RightButton,
                      Qt::NoModifier,
                      QPoint(300, 60));
    QCOMPARE(cancelSpy.count(), 0);
    QCOMPARE(polyOv.document().count(), 1);
    QCOMPARE(polyOv.document().at(0).kind, ToolKind::Polyline);
    QCOMPARE(polyOv.document().at(0).points.size(), 3);
    polyOv.stopSelection();

    // R10: Smooth brush and polyline hit-testing must follow the rendered curve
    // rather than raw sharp corners
    Annotation smoothPoly;
    smoothPoly.kind         = ToolKind::Polyline;
    smoothPoly.width        = 6;
    smoothPoly.smoothStroke = true;
    smoothPoly.points       = {{40, 40}, {200, 280}, {360, 40}};
    QVERIFY(smoothPoly.hitTest(QPointF(180, 190), 5.0));
    QVERIFY(!smoothPoly.hitTest(QPointF(160, 220), 5.0));
  }
};

QTEST_MAIN(TestAnnotationToolsV2)
#include "TestAnnotationToolsV2.moc"
