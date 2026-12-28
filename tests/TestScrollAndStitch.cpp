#include "scroll/ScrollCapturer.h"
#include "scroll/ScrollStitcher.h"
#include "stitch/StitchWindow.h"

#include <QComboBox>
#include <QImage>
#include <QPainter>
#include <QRandomGenerator>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

using namespace pinpix;

namespace {

QImage makeTexture(int w, int h, unsigned seed) {
  QImage           img(w, h, QImage::Format_RGB32);
  QRandomGenerator rng(seed);
  for (int y = 0; y < h; ++y) {
    auto* row = reinterpret_cast<QRgb*>(img.scanLine(y));
    for (int x = 0; x < w; ++x) { row[x] = rng.generate() | 0xff000000u; }
  }
  return img;
}

}  // namespace

class TestScrollAndStitch : public QObject {
  Q_OBJECT

private slots:
  void horizontalScrollStitchingAndManualTrim() {
    // M02: Horizontal scroll stitch + M04 live thumbnail + M06 manual head/tail
    // trim
    const QImage           wide = makeTexture(1000, 220, 777u);
    ScrollStitcher::Config cfg;
    cfg.direction         = ScrollStitcher::Direction::Horizontal;
    cfg.maxDy             = 240;
    cfg.cropFixedBands    = false;
    cfg.cropEdgeScrollbar = false;
    ScrollStitcher stitcher(cfg);
    stitcher.start(wide.copy(0, 0, 320, 220));
    QCOMPARE(stitcher.absorb(wide.copy(180, 0, 320, 220)).verdict,
             ScrollStitcher::Verdict::Absorbed);
    QCOMPARE(stitcher.absorb(wide.copy(360, 0, 320, 220)).verdict,
             ScrollStitcher::Verdict::Absorbed);

    const QImage stitched = stitcher.image();
    QCOMPARE(stitched.size(), QSize(680, 220));
    QCOMPARE(stitched, wide.copy(0, 0, 680, 220));

    // M04: Live thumbnail is non-empty and preserves landscape aspect ratio
    const QImage thumb = stitcher.previewThumbnail(140, 240);
    QVERIFY(!thumb.isNull());
    QVERIFY(thumb.width() > thumb.height());

    // M06: Manual head/tail trim (left/right trim in horizontal mode)
    stitcher.setManualTrim(40, 60);
    const QImage trimmed = stitcher.image();
    QCOMPARE(trimmed.size(), QSize(580, 220));
    QCOMPARE(trimmed, wide.copy(40, 0, 580, 220));
  }

  void reverseAutoTrimAndUltraLongChunks() {
    // M07: Reverse scroll automatically trims the tail
    const QImage           tall = makeTexture(200, 1200, 999u);
    ScrollStitcher::Config cfg;
    cfg.reverseAutoTrim   = true;
    cfg.cropFixedBands    = false;
    cfg.cropEdgeScrollbar = false;
    cfg.maxDy             = 300;
    ScrollStitcher stitcher(cfg);
    stitcher.start(tall.copy(0, 0, 240 > 200 ? 200 : 200, 300));
    QCOMPARE(stitcher.absorb(tall.copy(0, 200, 200, 300)).verdict,
             ScrollStitcher::Verdict::Absorbed);
    QCOMPARE(stitcher.absorb(tall.copy(0, 400, 200, 300)).verdict,
             ScrollStitcher::Verdict::Absorbed);
    QCOMPARE(stitcher.height(), 700);
    QCOMPARE(stitcher.absorb(tall.copy(0, 200, 200, 300)).verdict,
             ScrollStitcher::Verdict::ScrolledBack);
    QCOMPARE(stitcher.height(), 500);

    // M08: Chunked export and default ultra-long height support (>29000px)
    ScrollStitcher::Config ultraCfg;
    QVERIFY(ultraCfg.maxHeight >= 30000);
    const auto chunks = stitcher.exportTiledChunks(256);
    QCOMPARE(chunks.size(), 2);
    QCOMPARE(chunks.at(0).height() + chunks.at(1).height(), 500);
  }

  void stitchDocumentModesTransformAndDraftRecovery() {
    // M10-M15: Vertical/horizontal/freeform collage, scale/rotation/z-order,
    // spacing/background, and draft restore
    QImage red(100, 60, QImage::Format_ARGB32);
    red.fill(Qt::red);
    QImage blue(60, 80, QImage::Format_ARGB32);
    blue.fill(Qt::blue);

    StitchDocument doc;
    doc.spacing    = 10;
    doc.padding    = 20;
    doc.background = Qt::white;
    doc.addImage(red, QStringLiteral("红"));
    doc.addImage(blue, QStringLiteral("蓝"));

    // M11: Vertical mode
    doc.mode          = StitchMode::Vertical;
    const QImage vImg = doc.render();
    QCOMPARE(vImg.size(), QSize(100 + 40, 60 + 80 + 10 + 40));

    // M11: Horizontal mode
    doc.mode          = StitchMode::Horizontal;
    const QImage hImg = doc.render();
    QCOMPARE(hImg.size(), QSize(100 + 60 + 10 + 40, 80 + 40));

    // M12 & M13: Freeform canvas + scale + rotation + z-order + transparent
    // background
    doc.mode                 = StitchMode::Freeform;
    doc.background           = Qt::transparent;
    doc.items[0].pos         = QPointF(0, 0);
    doc.items[1].pos         = QPointF(20, 10);
    doc.items[1].scale       = 0.5;
    doc.items[1].rotationDeg = 90.0;
    doc.bringForward(0);  // Red overlays blue
    const QImage fImg = doc.render();
    QVERIFY(!fImg.isNull());
    QCOMPARE(fImg.pixelColor(2, 2).alpha(),
             0);  // Edge padding remains transparent

    // M15: Draft save and restore
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString err;
    QVERIFY2(doc.saveDraft(dir.path(), &err), qPrintable(err));
    QVERIFY(StitchDocument::hasDraft(dir.path()));
    StitchDocument loaded;
    QVERIFY2(StitchDocument::loadDraft(&loaded, dir.path(), &err),
             qPrintable(err));
    QCOMPARE(loaded.items.size(), 2);
    QCOMPARE(loaded.mode, StitchMode::Freeform);
    QCOMPARE(loaded.items.at(1).scale, 0.5);
    QCOMPARE(loaded.items.at(1).rotationDeg, 90.0);
    StitchDocument::clearDraft(dir.path());
    QVERIFY(!StitchDocument::hasDraft(dir.path()));
  }

  void stitchWindowDraftRestoreSyncsModeAndSpinControls() {
    QStandardPaths::setTestModeEnabled(true);
    StitchDocument::clearDraft();

    QImage red(80, 50, QImage::Format_ARGB32);
    red.fill(Qt::red);
    StitchDocument doc;
    doc.mode       = StitchMode::Freeform;
    doc.align      = StitchAlign::End;
    doc.spacing    = 24;
    doc.padding    = 32;
    doc.background = Qt::transparent;
    doc.addImage(red, QStringLiteral("item1"));
    QString err;
    QVERIFY2(doc.saveDraft({}, &err), qPrintable(err));

    StitchWindow win;
    const auto   combos = win.findChildren<QComboBox*>();
    QVERIFY(combos.size() >= 2);
    QCOMPARE(combos.at(0)->currentData().toInt(), int(StitchMode::Freeform));
    QCOMPARE(combos.at(1)->currentData().toInt(), int(StitchAlign::End));
    const auto spins = win.findChildren<QSpinBox*>();
    QVERIFY(spins.size() >= 2);
    QCOMPARE(spins.at(0)->value(), 24);
    QCOMPARE(spins.at(1)->value(), 32);

    StitchDocument::clearDraft();
  }
};

QTEST_MAIN(TestScrollAndStitch)
#include "TestScrollAndStitch.moc"
