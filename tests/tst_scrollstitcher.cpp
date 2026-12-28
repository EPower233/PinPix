// ScrollStitcher (overlap-matching scroll capture stitching) unit tests
//
// Cases adapted from the four scenarios in `probes/scroll-stitch-probe.cpp`
// (verified with synthetic content + ground truth; see
// `docs/acceptance/phaseD-probe.md`):
//   S1 pure scroll / S2 fixed header+footer+scrollbar / S3 pause & rollback /
//   S4 render noise+blinking cursor
// Unlike the probe's end-to-end pixel diff, this feeds ScrollStitcher directly
// and asserts its decisions and output.
#include "scroll/ScrollStitcher.h"
#include "ui/RecordingIndicator.h"

#include <QFile>
#include <QFont>
#include <QFontMetrics>
#include <QImage>
#include <QLinearGradient>
#include <QPainter>
#include <QProcess>
#include <QRandomGenerator>
#include <QTemporaryDir>
#include <QtEndian>
#include <QtTest>

using namespace pinpix;

namespace {

constexpr int kPageWidth      = 900;
constexpr int kPageHeight     = 6000;
constexpr int kViewportHeight = 600;
constexpr int kHeaderHeight   = 48;
constexpr int kFooterHeight   = 32;
constexpr int kScrollbarWidth = 16;

/// Synthesize a long webpage with 42px-pitch list rows (prone to aliasing in
/// row-mean signatures)
QImage makePage(unsigned seed = 20261017u) {
  QImage          page(kPageWidth, kPageHeight, QImage::Format_RGB32);
  QPainter        painter(&page);
  QLinearGradient gradient(0, 0, 0, kPageHeight);
  gradient.setColorAt(0.0, QColor(248, 249, 252));
  gradient.setColorAt(1.0, QColor(232, 236, 244));
  painter.fillRect(page.rect(), gradient);
  painter.setPen(QColor(30, 34, 44));
  QFont font = painter.font();
  font.setPixelSize(15);
  painter.setFont(font);
  QRandomGenerator rng(seed);
  for (int line = 0; line * 42 < kPageHeight; ++line) {
    const int y     = line * 42 + 24;
    const int width = 120 + int(rng.bounded(600));
    QString   text;
    for (int i = 0; i * 9 < width; ++i) {
      text += QChar('a' + int(rng.bounded(26)));
    }
    painter.drawText(24, y, text);
  }
  for (int i = 0; i < 120; ++i) {
    const int x = int(rng.bounded(kPageWidth - 60));
    const int y = int(rng.bounded(kPageHeight - 40));
    painter.fillRect(x,
                     y,
                     20 + int(rng.bounded(120)),
                     8 + int(rng.bounded(30)),
                     QColor(int(rng.bounded(200)),
                            int(rng.bounded(200)),
                            int(rng.bounded(200))));
  }
  return page;
}

struct FrameOptions {
  bool fixedHeader = false;
  bool fixedFooter = false;
  bool scrollbar   = false;
  int  noise       = 0;
  int  caretRow    = -1;
};

QImage frameAt(const QImage&       page,
               int                 offset,
               const FrameOptions& options,
               unsigned            seed) {
  QImage   frame = page.copy(0,
                             qBound(0, offset, kPageHeight - kViewportHeight),
                             kPageWidth,
                             kViewportHeight)
                       .convertToFormat(QImage::Format_RGB32);
  QPainter painter(&frame);
  if (options.fixedHeader) {
    painter.fillRect(0, 0, kPageWidth, kHeaderHeight, QColor(64, 96, 160));
  }
  if (options.fixedFooter) {
    painter.fillRect(0,
                     kViewportHeight - kFooterHeight,
                     kPageWidth,
                     kFooterHeight,
                     QColor(40, 44, 52));
  }
  if (options.scrollbar) {
    const int barHeight = 80;
    const int travel    = kViewportHeight - barHeight - 8;
    const int y = 4
                  + int(double(offset) / double(kPageHeight - kViewportHeight)
                        * travel);
    painter.fillRect(kPageWidth - kScrollbarWidth,
                     0,
                     kScrollbarWidth,
                     kViewportHeight,
                     QColor(226, 229, 235));
    painter.fillRect(kPageWidth - kScrollbarWidth,
                     y,
                     kScrollbarWidth,
                     barHeight,
                     QColor(120, 126, 138));
  }
  if (options.caretRow >= 0) {
    painter.fillRect(kPageWidth / 2 - 40,
                     options.caretRow,
                     3,
                     18,
                     QColor(20, 20, 20));
    painter.fillRect(kPageWidth / 2 + 40,
                     options.caretRow,
                     3,
                     18,
                     QColor(20, 20, 20));
  }
  painter.end();
  if (options.noise > 0) {
    QRandomGenerator rng(seed);
    for (int y = 0; y < frame.height(); ++y) {
      QRgb* line = reinterpret_cast<QRgb*>(frame.scanLine(y));
      for (int x = 0; x < frame.width(); ++x) {
        const int n = int(rng.bounded(2 * options.noise + 1)) - options.noise;
        line[x]     = qRgb(qBound(0, qRed(line[x]) + n, 255),
                           qBound(0, qGreen(line[x]) + n, 255),
                           qBound(0, qBlue(line[x]) + n, 255));
      }
    }
  }
  return frame;
}

/// Pixel-by-pixel comparison within tolerance; returns the count of pixels
/// exceeding tolerance
int countMismatch(const QImage& a, const QImage& b, int tolerance) {
  int mismatched = 0;
  for (int y = 0; y < a.height() && y < b.height(); ++y) {
    const QRgb* pa = reinterpret_cast<const QRgb*>(a.constScanLine(y));
    const QRgb* pb = reinterpret_cast<const QRgb*>(b.constScanLine(y));
    for (int x = 0; x < a.width() && x < b.width(); ++x) {
      const int d = qMax(qMax(qAbs(qRed(pa[x]) - qRed(pb[x])),
                              qAbs(qGreen(pa[x]) - qGreen(pb[x]))),
                         qAbs(qBlue(pa[x]) - qBlue(pb[x])));
      if (d > tolerance) { ++mismatched; }
    }
  }
  return mismatched;
}

}  // namespace

class TestScrollStitcher : public QObject {
  Q_OBJECT

private slots:
  // ---------- Alignment ----------
  void alignRecoversExactOffsets() {
    const QImage page = makePage();
    // Pure scroll: 260 / 520 / 780 / 910
    const QVector<int> offsets{0, 260, 520, 780, 910};
    for (int i = 1; i < offsets.size(); ++i) {
      const QImage prev = frameAt(page, offsets.at(i - 1), FrameOptions(), 1u);
      const QImage next = frameAt(page, offsets.at(i), FrameOptions(), 2u);
      const ScrollAlign aligned = ScrollStitcher::align(prev, next, 520);
      QCOMPARE(aligned.dy, offsets.at(i) - offsets.at(i - 1));
      QVERIFY(aligned.residual < 0.01);
    }
  }

  void alignSurvivesFixedUiAndNoise() {
    const QImage page = makePage();
    FrameOptions options;
    options.fixedHeader = true;
    options.fixedFooter = true;
    options.scrollbar   = true;
    options.noise       = 2;
    options.caretRow    = 300;
    // Fixed header/footer + scrollbar + +/-2 noise (breaks naive subsampled
    // SAD)
    for (int i = 1; i <= 3; ++i) {
      const QImage prev
          = frameAt(page, (i - 1) * 280, options, 100u + unsigned(i));
      const QImage next = frameAt(page, i * 280, options, 200u + unsigned(i));
      const ScrollAlign aligned = ScrollStitcher::align(prev, next, 520);
      QCOMPARE(aligned.dy, 280);
      QVERIFY2(aligned.residual < 6.0,
               qPrintable(QString::number(aligned.residual)));
    }
  }

  // ---------- Accumulation / Decision ----------
  void absorbRecognisesPauseBackAndTall() {
    const QImage   page = makePage();
    ScrollStitcher stitcher;
    stitcher.start(frameAt(page, 0, FrameOptions(), 1u));
    QCOMPARE(stitcher.absorb(frameAt(page, 240, FrameOptions(), 2u)).verdict,
             ScrollStitcher::Verdict::Absorbed);
    QCOMPARE(stitcher.absorb(frameAt(page, 240, FrameOptions(), 3u)).verdict,
             ScrollStitcher::Verdict::NoMovement);  // User pause
    QCOMPARE(stitcher.absorb(frameAt(page, 228, FrameOptions(), 4u)).verdict,
             ScrollStitcher::Verdict::ScrolledBack);  // Slight scroll-back
    QCOMPARE(stitcher.absorb(frameAt(page, 700, FrameOptions(), 5u)).verdict,
             ScrollStitcher::Verdict::Absorbed);
    // Position after scroll-back must be exact: stitched height should reach
    // 700 + viewport height
    QCOMPARE(stitcher.height(), 700 + kViewportHeight);
    QCOMPARE(stitcher.scrolledBackCount(), 1);
    QCOMPARE(stitcher.noMovementCount(), 1);
  }

  void absorbRejectsFrameWithHugeResidual() {
    const QImage   page = makePage();
    ScrollStitcher stitcher;
    stitcher.start(frameAt(page, 0, FrameOptions(), 1u));
    // Completely unrelated frame (simulates smooth-scroll
    // intermediate/animation frame): large residual -> reject
    QImage garbage(kPageWidth, kViewportHeight, QImage::Format_RGB32);
    garbage.fill(QColor(10, 200, 30));
    QCOMPARE(stitcher.absorb(garbage).verdict,
             ScrollStitcher::Verdict::Rejected);
    QCOMPARE(stitcher.rejectedCount(), 1);
    // Rejected frame must not affect subsequent frames: next valid frame still
    // merges cleanly
    QCOMPARE(stitcher.absorb(frameAt(page, 300, FrameOptions(), 2u)).verdict,
             ScrollStitcher::Verdict::Absorbed);
    QCOMPARE(stitcher.totalDy(), 300);
  }

  // ---------- Output: fixed strips / scrollbar columns / content consistency
  // ----------
  void imageCropsFixedBandsAndScrollbarThenMatchesPage() {
    const QImage page = makePage();
    FrameOptions options;
    options.fixedHeader = true;
    options.fixedFooter = true;
    options.scrollbar   = true;
    ScrollStitcher stitcher;
    stitcher.start(frameAt(page, 0, options, 1u));
    for (int i = 1; i <= 4; ++i) {
      stitcher.absorb(frameAt(page, i * 300, options, 100u + unsigned(i)));
    }

    QCOMPARE(stitcher.fixedTopRows(), kHeaderHeight);
    QCOMPARE(stitcher.fixedBottomRows(), kFooterHeight);
    QCOMPARE(stitcher.edgeCropColumns().second, kScrollbarWidth);
    QCOMPARE(stitcher.edgeCropColumns().first, 0);

    const QImage stitched = stitcher.image();
    // After cropping fixed header: stitched row r == source row r+48; width
    // excludes the 16 scrollbar columns
    QCOMPARE(stitched.width(), kPageWidth - kScrollbarWidth);
    QCOMPARE(stitched.height(),
             1200 + kViewportHeight - kHeaderHeight - kFooterHeight);
    const QImage expected = page.copy(0,
                                      kHeaderHeight,
                                      kPageWidth - kScrollbarWidth,
                                      stitched.height());
    QCOMPARE(countMismatch(stitched, expected, 0), 0);  // Pixel-exact match
  }

  void imageKeepsContentWhenNoFixedUi() {
    const QImage   page = makePage();
    ScrollStitcher stitcher;
    stitcher.start(frameAt(page, 0, FrameOptions(), 1u));
    for (int i = 1; i <= 3; ++i) {
      stitcher.absorb(
          frameAt(page, i * 260, FrameOptions(), 100u + unsigned(i)));
    }
    QCOMPARE(stitcher.fixedTopRows(), 0);
    QCOMPARE(stitcher.edgeCropColumns().first, 0);
    QCOMPARE(stitcher.edgeCropColumns().second, 0);
    const QImage stitched = stitcher.image();
    QCOMPARE(stitched.width(), kPageWidth);
    QCOMPARE(stitched.height(), 780 + kViewportHeight);
    const QImage expected = page.copy(0, 0, kPageWidth, stitched.height());
    QCOMPARE(countMismatch(stitched, expected, 0), 0);
  }

  void imageToleratesNoiseButNoMisalignment() {
    const QImage page = makePage();
    FrameOptions options;
    options.fixedHeader = true;
    options.fixedFooter = true;
    options.scrollbar   = true;
    options.noise       = 2;
    options.caretRow    = 200;
    ScrollStitcher stitcher;
    stitcher.start(frameAt(page, 0, options, 1u));
    for (int i = 1; i <= 3; ++i) {
      stitcher.absorb(frameAt(page, i * 280, options, 100u + unsigned(i)));
    }

    const QImage stitched = stitcher.image();
    const QImage expected = page.copy(0,
                                      kHeaderHeight,
                                      kPageWidth - kScrollbarWidth,
                                      stitched.height());
    // Noise +/-2, tolerance 6: should match everywhere except the moving
    // blinking-cursor strips
    const int mismatched = countMismatch(stitched, expected, 6);
    const int caretArea  = 4 * 2 * 3 * 18;  // 4 frames x 2 markers x 3x18
    QVERIFY2(mismatched <= caretArea * 2,
             qPrintable(QStringLiteral("mismatched=%1 caretArea=%2")
                            .arg(mismatched)
                            .arg(caretArea)));
  }

  void heightLimitStopsGrowth() {
    const QImage           page = makePage();
    ScrollStitcher::Config config;
    config.maxHeight = 700;  // Intentionally tiny limit
    ScrollStitcher stitcher(config);
    stitcher.start(frameAt(page, 0, FrameOptions(), 1u));
    stitcher.absorb(frameAt(page, 100, FrameOptions(), 2u));
    const ScrollStitcher::AbsorbResult result
        = stitcher.absorb(frameAt(page, 400, FrameOptions(), 3u));
    QCOMPARE(result.verdict, ScrollStitcher::Verdict::TooTall);
  }

  void tinyStepsKeepBoundedPixelStorage_data() {
    QTest::addColumn<bool>("fixedUi");
    QTest::newRow("plain") << false;
    QTest::newRow("fixed-header-footer-edge") << true;
  }

  void tinyStepsKeepBoundedPixelStorage() {
    QFETCH(bool, fixedUi);
    constexpr int    width = 128, viewport = 160, distance = 640;
    const int        top    = fixedUi ? 16 : 0;
    const int        bottom = fixedUi ? 12 : 0;
    const int        right  = fixedUi ? 4 : 0;
    QImage           page(width, viewport + distance, QImage::Format_RGB32);
    QRandomGenerator rng(4321u);
    for (int y = 0; y < page.height(); ++y) {
      auto* line = reinterpret_cast<QRgb*>(page.scanLine(y));
      for (int x = 0; x < width; ++x) {
        line[x] = rng.generate() | 0xff000000u;
      }
    }
    const auto frameAtOffset = [&](int offset) {
      QImage frame = page.copy(0, offset, width, viewport);
      if (fixedUi) {
        QPainter painter(&frame);
        painter.fillRect(0, 0, width, top, Qt::red);
        painter.fillRect(0, viewport - bottom, width, bottom, Qt::blue);
        painter.fillRect(width - right,
                         0,
                         right,
                         viewport,
                         offset % 4 ? Qt::black : Qt::white);
      }
      frame.setDevicePixelRatio(1.5);
      return frame;
    };
    ScrollStitcher::Config config;
    config.maxDy = 16;
    ScrollStitcher stitcher(config);
    stitcher.start(frameAtOffset(0));
    for (int offset = 2; offset <= distance; offset += 2) {
      const auto step = stitcher.absorb(frameAtOffset(offset));
      QCOMPARE(step.verdict, ScrollStitcher::Verdict::Absorbed);
      QCOMPARE(step.absorbedRows, 2);
      QVERIFY(stitcher.retainedImageBytes()
              <= 4LL * width * (3 * viewport + 2 * offset));
    }
    QCOMPARE(stitcher.frameCount(), 1 + distance / 2);
    QCOMPARE(stitcher.fixedTopRows(), top);
    QCOMPARE(stitcher.fixedBottomRows(), bottom);
    QCOMPARE(stitcher.edgeCropColumns().second, right);
    const QImage expected
        = page.copy(0, top, width - right, page.height() - top - bottom);
    QCOMPARE(stitcher.image(), expected);
    QCOMPARE(stitcher.image(), expected);

    stitcher.start(QImage());
    QCOMPARE(stitcher.frameCount(), 0);
    QCOMPARE(stitcher.retainedImageBytes(), 0);
    QVERIFY(stitcher.image().isNull());
  }

  void partialReturnDoesNotDuplicateRows() {
    const QImage page = makePage();
    const auto   frame
        = [&](int offset) { return frameAt(page, offset, FrameOptions(), 1u); };
    ScrollStitcher stitcher;
    stitcher.start(frame(0));
    QCOMPARE(stitcher.absorb(frame(240)).absorbedRows, 240);
    QCOMPARE(stitcher.absorb(frame(120)).verdict,
             ScrollStitcher::Verdict::ScrolledBack);
    QCOMPARE(stitcher.absorb(frame(180)).absorbedRows, 0);
    QCOMPARE(stitcher.frameCount(), 2);
    QCOMPARE(stitcher.height(), 240 + kViewportHeight);
    QCOMPARE(stitcher.absorb(page.copy(0, 0, kPageWidth, 80)).verdict,
             ScrollStitcher::Verdict::Rejected);
    QCOMPARE(stitcher.absorb(frame(300)).absorbedRows, 60);
    QCOMPARE(stitcher.totalDy(), 300);
    QCOMPARE(stitcher.fixedTopRows(), 0);
    QCOMPARE(stitcher.fixedBottomRows(), 0);
    QCOMPARE(stitcher.image(),
             page.copy(0, 0, kPageWidth, 300 + kViewportHeight));
  }

  void reportMentionsBandsAndCrops() {
    const QImage page = makePage();
    FrameOptions options;
    options.fixedHeader = true;
    options.fixedFooter = true;
    options.scrollbar   = true;
    ScrollStitcher stitcher;
    stitcher.start(frameAt(page, 0, options, 1u));
    for (int i = 1; i <= 2; ++i) {
      stitcher.absorb(frameAt(page, i * 300, options, 100u + unsigned(i)));
    }
    const QString report = stitcher.report();
    QVERIFY(report.contains(QStringLiteral("Header=48")));
    QVERIFY(report.contains(QStringLiteral("Footer=32")));
    QVERIFY(report.contains(QStringLiteral("CropLR=0/16")));
  }

  void repetitiveCardListStitchesWithoutAliasingOrFalseRollback() {
    // Replicate the equidistant card list from board.py (880x755 viewport,
    // 137px card period, heavy white space, 4-color badge cycle, 120px/240px
    // scroll steps; previously triggered false matches at dy=514=+2*137 and
    // dy=-17=120-137)
    constexpr int W     = 880;
    constexpr int H     = 755;
    constexpr int FullH = 3400;
    QImage        board(W, FullH, QImage::Format_RGB32);
    board.fill(Qt::white);
    {
      QPainter p(&board);
      p.setRenderHint(QPainter::Antialiasing, true);
      auto drawText = [&](int            x,
                          int            y,
                          const QString& s,
                          int            px,
                          const QColor&  c,
                          bool           bold) {
        QFont f(QStringLiteral("DejaVu Sans"));
        f.setPixelSize(px);
        f.setBold(bold);
        p.setFont(f);
        p.setPen(c);
        p.drawText(x, y, s);
      };
      drawText(35,
               58,
               QStringLiteral("WEEKEND / ROUTE 08"),
               21,
               QColor("#197b70"),
               true);
      drawText(35,
               128,
               QStringLiteral("COASTAL TRAIL 2026"),
               40,
               QColor("#14272b"),
               true);
      p.fillRect(35, 240, 816, 2, QColor("#cad8cf"));

      const QStringList names{
          QStringLiteral("East Harbor"),
          QStringLiteral("Tide Overlook"),
          QStringLiteral("Pine Ridge"),
          QStringLiteral("White Lighthouse"),
          QStringLiteral("Crescent Bay"),
          QStringLiteral("Sail Embankment"),
          QStringLiteral("Breeze Meadow"),
          QStringLiteral("Cliff Boardwalk"),
          QStringLiteral("Green Isle"),
          QStringLiteral("North Bus Stop"),
          QStringLiteral("Metasequoia Valley"),
          QStringLiteral("Sea Pavilion"),
          QStringLiteral("Red Bridge Marsh"),
          QStringLiteral("Forest Trail"),
          QStringLiteral("Camp Ground"),
          QStringLiteral("Windmill Field"),
          QStringLiteral("Floating Bookshop"),
          QStringLiteral("Final Plaza"),
          QStringLiteral("Stargazing Deck"),
          QStringLiteral("Mountain Relay"),
      };
      const QColor badgeColors[4]{QColor("#116b69"),
                                  QColor("#d07843"),
                                  QColor("#42638f"),
                                  QColor("#74883f")};
      for (int i = 0; i < names.size(); ++i) {
        const int y = 245 + i * 137;
        p.fillRect(38, y + 35, 64, 64, badgeColors[i % 4]);
        drawText(51,
                 y + 78,
                 QStringLiteral("%1").arg(i + 1, 2, 10, QLatin1Char('0')),
                 26,
                 Qt::white,
                 true);
        drawText(135, y + 58, names.at(i), 28, QColor("#1b3c42"), true);
        drawText(135,
                 y + 99,
                 QStringLiteral("Walk %1 min / Elevation %2 m")
                     .arg(12 + (7 * i) % 19)
                     .arg(17 + (i * 17) % 210),
                 20,
                 QColor("#547174"),
                 false);
        drawText(674,
                 y + 77,
                 QStringLiteral("%1 km").arg(0.6 + 1.1 * i, 0, 'f', 1),
                 25,
                 QColor("#1c7062"),
                 true);
        p.fillRect(35, y + 135, 815, 1, QColor("#dce3df"));
      }
    }

    // Trial 1: 240px (2 steps) x 6 = 1440px -> expected height 2195px
    {
      ScrollStitcher stitcher;
      stitcher.start(board.copy(0, 0, W, H));
      for (int step = 1; step <= 6; ++step) {
        const auto res = stitcher.absorb(board.copy(0, step * 240, W, H));
        QCOMPARE(res.verdict, ScrollStitcher::Verdict::Absorbed);
        QCOMPARE(res.dy, 240);
      }
      QCOMPARE(stitcher.totalDy(), 1440);
      QCOMPARE(stitcher.height(), H + 1440);
      QCOMPARE(stitcher.scrolledBackCount(), 0);
      QCOMPARE(
          countMismatch(stitcher.image(), board.copy(0, 0, W, H + 1440), 0),
          0);
    }

    // Trial 2: 120px (1 step) x 6 = 720px -> expected height 1475px (must not
    // misdetect dy=-17 rollback)
    {
      ScrollStitcher stitcher;
      stitcher.start(board.copy(0, 0, W, H));
      for (int step = 1; step <= 6; ++step) {
        const auto res = stitcher.absorb(board.copy(0, step * 120, W, H));
        QCOMPARE(res.verdict, ScrollStitcher::Verdict::Absorbed);
        QCOMPARE(res.dy, 120);
      }
      QCOMPARE(stitcher.totalDy(), 720);
      QCOMPARE(stitcher.height(), H + 720);
      QCOMPARE(stitcher.scrolledBackCount(), 0);
      QCOMPARE(countMismatch(stitcher.image(), board.copy(0, 0, W, H + 720), 0),
               0);
    }
  }

  void scrollPreviewPopupNeverOverlapsCaptureRegion() {
    const QRect screen(0, 0, 1920, 1080);
    const QSize popup(152, 272);

    // 1) Exact reproduction rect (200,205, 880x755): preview window docks on
    // the right with zero overlap
    const QRect region(200, 205, 880, 755);
    const QRect indicator(200, 159, 300, 40);
    const auto  rightPos = RecordingIndicator::computePreviewPosition(region,
                                                                      indicator,
                                                                      popup,
                                                                      screen);
    QVERIFY(rightPos.has_value());
    const QRect rightRect(*rightPos, popup);
    QVERIFY(screen.contains(rightRect));
    QVERIFY(!rightRect.intersects(region));
    QVERIFY(!rightRect.intersects(indicator));

    // 2) Rect near right edge: no room on right -> docks on the left with zero
    // overlap
    const QRect rightEdgeRegion(1000, 205, 910, 755);
    const auto  leftPos
        = RecordingIndicator::computePreviewPosition(rightEdgeRegion,
                                                     indicator,
                                                     popup,
                                                     screen);
    QVERIFY(leftPos.has_value());
    const QRect leftRect(*leftPos, popup);
    QVERIFY(screen.contains(leftRect));
    QVERIFY(!leftRect.intersects(rightEdgeRegion));

    // 3) Fullscreen rect with no outer room -> returns nullopt (hide preview
    // window, never overlap selection)
    const auto nonePos = RecordingIndicator::computePreviewPosition(screen,
                                                                    indicator,
                                                                    popup,
                                                                    screen);
    QVERIFY(!nonePos.has_value());
  }

  void recordingIndicatorStaysOutsideOrHidesOnFullscreen() {
    const QSize bar(300, 40);
    const QRect screen0(0, 0, 1920, 1080);
    const QRect screen1(1920, 0, 1920, 1080);

    // 1) Normal region recording: place above selection with zero overlap
    const QRect partial(200, 200, 800, 600);
    const auto  pPartial
        = RecordingIndicator::computeIndicatorPosition(partial, bar, {screen0});
    QVERIFY(pPartial.has_value());
    QVERIFY(!QRect(*pPartial, bar).intersects(partial));
    QVERIFY(screen0.contains(QRect(*pPartial, bar)));

    // 2) Single-screen fullscreen recording: no space outside selection -> must
    // return nullopt (hide bar, never capture it)
    const auto pFullSingle
        = RecordingIndicator::computeIndicatorPosition(screen0, bar, {screen0});
    QVERIFY(!pFullSingle.has_value());

    // 3) Dual-screen recording of full primary monitor: dock onto secondary
    // monitor, strictly disjoint from recording rect
    const auto pFullDual
        = RecordingIndicator::computeIndicatorPosition(screen0,
                                                       bar,
                                                       {screen0, screen1});
    QVERIFY(pFullDual.has_value());
    QVERIFY(!QRect(*pFullDual, bar).intersects(screen0));
    QVERIFY(screen1.contains(QRect(*pFullDual, bar)));
  }

  void alignRecoversAllFourPhasesOnThinPixelStrokes() {
    // Deterministic pixel-level hairline sample (sparse 1px horizontal stripes
    // + fine digit pattern, font-independent), sweeping dy%4 == 0,1,2,3 offsets
    // (including 130/131/132/133 and maxDy=520) to guarantee zero misses.
    constexpr int W = 640, H = 600, TotalH = 1600;
    QImage        page(W, TotalH, QImage::Format_RGB32);
    page.fill(QColor(246, 248, 251));
    QRandomGenerator rng(20261227u);
    for (int line = 0; line * 42 + 12 < TotalH; ++line) {
      const int baseY = line * 42 + 10;
      // 1px high-contrast strokes (worst case for 4px coarse scan missing at
      // dy%4==2)
      for (int rowOff : {0, 5, 11}) {
        auto* scan = reinterpret_cast<QRgb*>(page.scanLine(baseY + rowOff));
        for (int x = 32; x < W - 32; x += 3) {
          if (rng.bounded(3) == 0) { scan[x] = qRgb(24, 30, 38); }
        }
      }
    }
    const QImage prev = page.copy(0, 780, W, H);
    for (int dy :
         {4, 5, 6, 7, 128, 129, 130, 131, 132, 242, 358, 518, 519, 520}) {
      const QImage      next    = page.copy(0, 780 + dy, W, H);
      const ScrollAlign aligned = ScrollStitcher::align(prev, next, 520);
      QCOMPARE(aligned.dy, dy);
      QVERIFY2(aligned.residual < 0.01,
               qPrintable(QStringLiteral("dy=%1 residual=%2")
                              .arg(dy)
                              .arg(aligned.residual)));
    }
  }

  void ultraLongSavePreservesExactRowsBeyond32767() {
    // Regression check for critical heights 32766 / 32767 / 32768 / 33760:
    // Encode row index uniquely in (r,g,b); after saving PNG, verify IHDR
    // height and first/last row pixels are untruncated.
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    constexpr int W         = 64;
    constexpr int ViewportH = 800;
    constexpr int Step      = 400;

    auto makeCodedFrame = [&](int startRow, int frameH) {
      QImage f(W, frameH, QImage::Format_RGB32);
      for (int y = 0; y < frameH; ++y) {
        const int rowId = startRow + y;
        const int r     = (rowId >> 8) & 0xff;
        const int g     = rowId & 0xff;
        const int b     = ((rowId * 37) ^ (rowId >> 4)) & 0xff;
        auto*     scan  = reinterpret_cast<QRgb*>(f.scanLine(y));
        for (int x = 0; x < W; ++x) {
          scan[x] = qRgb(r, g, (b + (x & 7) * 19) & 0xff);
        }
      }
      return f;
    };

    for (const int targetH : {32766, 32767, 32768, 33760}) {
      ScrollStitcher::Config cfg;
      cfg.cropFixedBands    = false;
      cfg.cropEdgeScrollbar = false;
      cfg.maxDy             = 520;
      ScrollStitcher stitcher(cfg);
      stitcher.start(makeCodedFrame(0, ViewportH));
      int cur = 0;
      while (cur + ViewportH < targetH) {
        const int  nextOff = qMin(cur + Step, targetH - ViewportH);
        const auto res = stitcher.absorb(makeCodedFrame(nextOff, ViewportH));
        QCOMPARE(res.verdict, ScrollStitcher::Verdict::Absorbed);
        cur = nextOff;
      }
      QCOMPARE(stitcher.outputSize(), QSize(W, targetH));

      const QString outPath
          = tmp.filePath(QStringLiteral("tall_%1.png").arg(targetH));
      QString err;
      QVERIFY2(stitcher.saveLongImage(outPath, &err), qPrintable(err));

      // 1) Verify PNG IHDR height bytes equal targetH exactly (no 32767
      // truncation)
      QFile f(outPath);
      QVERIFY(f.open(QIODevice::ReadOnly));
      const QByteArray head = f.read(32);
      f.close();
      QCOMPARE(head.left(8), QByteArray::fromHex("89504e470d0a1a0a"));
      QCOMPARE(head.mid(12, 4), QByteArray("IHDR"));
      QCOMPARE(int(qFromBigEndian<quint32>(head.constData() + 16)), W);
      QCOMPARE(int(qFromBigEndian<quint32>(head.constData() + 20)), targetH);

      // 2) Independently crop and decode the last row with ffmpeg to confirm
      // bit-exact RGB at row targetH-1
      if (!QStandardPaths::findExecutable(QStringLiteral("ffmpeg")).isEmpty()) {
        const QString tailPath
            = tmp.filePath(QStringLiteral("tail_%1.png").arg(targetH));
        QProcess proc;
        proc.start(QStringLiteral("ffmpeg"),
                   {QStringLiteral("-hide_banner"),
                    QStringLiteral("-loglevel"),
                    QStringLiteral("error"),
                    QStringLiteral("-i"),
                    outPath,
                    QStringLiteral("-vf"),
                    QStringLiteral("crop=%1:1:0:%2").arg(W).arg(targetH - 1),
                    QStringLiteral("-y"),
                    tailPath});
        QVERIFY(proc.waitForFinished(15000));
        QCOMPARE(proc.exitCode(), 0);
        const QImage tailRow(tailPath);
        QCOMPARE(tailRow.size(), QSize(W, 1));
        const int    lastId = targetH - 1;
        const QColor expected((lastId >> 8) & 0xff,
                              lastId & 0xff,
                              (((lastId * 37) ^ (lastId >> 4)) & 0xff));
        QCOMPARE(tailRow.pixelColor(0, 0), expected);
      }
    }
  }
};

QTEST_MAIN(TestScrollStitcher)
#include "tst_scrollstitcher.moc"
