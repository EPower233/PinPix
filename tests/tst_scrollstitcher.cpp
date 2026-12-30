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

#include <algorithm>

using namespace pinpix;

namespace {

constexpr int kPageWidth      = 900;
constexpr int kPageHeight     = 6000;
constexpr int kViewportHeight = 600;
constexpr int kHeaderHeight   = 48;
constexpr int kFooterHeight   = 32;
constexpr int kScrollbarWidth = 16;

// Font-independent, nonperiodic content for pixel-exact checks on both axes.
QImage makeTexture(int width, int height, unsigned seed = 4321u) {
  QImage           page(width, height, QImage::Format_RGB32);
  QRandomGenerator rng(seed);
  for (int y = 0; y < height; ++y) {
    auto* line = reinterpret_cast<QRgb*>(page.scanLine(y));
    for (int x = 0; x < width; ++x) { line[x] = rng.generate() | 0xff000000u; }
  }
  return page;
}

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

// The local chat board repeats its layout every three cards and its messages
// every six. Only the note number and reference line identify a given record.
struct NumberedChat {
  static constexpr int width = 882, height = 647, top = 52, bottom = 40;
  static constexpr int body = height - top - bottom;
  QImage               page;

  // Draw decimal digits on a 3x5 grid so the strokes are identical on all OSes.
  static void number(QPainter& p, int x, int y, int value, QColor ink) {
    static constexpr int digits[][5] = {{7, 5, 5, 5, 7},
                                        {2, 6, 2, 2, 7},
                                        {7, 1, 7, 4, 7},
                                        {7, 1, 7, 1, 7},
                                        {5, 5, 7, 1, 1},
                                        {7, 4, 7, 1, 7},
                                        {7, 4, 7, 5, 7},
                                        {7, 1, 1, 1, 1},
                                        {7, 5, 7, 5, 7},
                                        {7, 5, 7, 1, 7}};
    for (QChar digit : QString::number(value)) {
      for (int row = 0; row < 5; ++row) {
        for (int col = 0; col < 3; ++col) {
          if (digits[digit.digitValue()][row] & (4 >> col)) {
            p.fillRect(x + col * 2, y + row * 2, 2, 2, ink);
          }
        }
      }
      x += 8;
    }
  }

  NumberedChat(int lastOffset, bool marker)
      : page(width, height + lastOffset, QImage::Format_RGB32) {
    page.fill(QColor(233, 240, 246));
    QPainter p(&page);
    if (marker) { p.drawImage(0, top, makeTexture(28, page.height() - top)); }
    for (int i = 0, y = top; y < page.height(); ++i, y += 104) {
      const bool   right = i % 3 == 1;
      const int    x     = right ? width / 6 : 48;
      const QColor navy(22, 42, 67), muted(82, 106, 130);
      const QColor ink = right ? QColor(0, 111, 109) : navy;
      p.fillRect(x,
                 y + 7,
                 width - width / 6 - 72,
                 90,
                 right ? QColor(209, 243, 232) : QColor(Qt::white));
      p.fillRect(x, y + 7, 6, 90, ink);
      const auto text
          = [&](int dx, int dy, int length, unsigned seed, QColor c) {
              QRandomGenerator strokes(seed);
              for (int j = 0; j < length; j += 3) {
                if (strokes.bounded(3)) {
                  p.fillRect(x + dx + j, y + dy, 2, 11, c);
                }
              }
            };
      text(18, 16, 186, 1u, ink);
      number(p, x + 210, y + 16, 1000 + i, ink);
      text(18, 43, 228, 10u + unsigned(i % 6), navy);
      text(18, 68, 114, 2u, muted);
      number(p, x + 138, y + 68, y, muted);
      text(180, 68, 126, 3u, muted);
    }
  }

  QImage view(int pos) const {
    QImage   frame = page.copy(0, pos, width, height);
    QPainter p(&frame);
    p.fillRect(0, 0, width, top, QColor(22, 42, 67));
    p.fillRect(0, height - bottom, width, bottom, QColor(0, 111, 109));
    const int x = width - 86 - (pos / 8) % 24;
    const int y = top + 16 + (pos / 4) % (body - 66);
    p.fillRect(x, y, 72, 28, QColor(253, 192, 81));
    number(p, x + 8, y + 8, pos, QColor(22, 42, 67));
    p.end();
    return frame;
  }
};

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

  void rejectsOverlapSupportedOnlyByBlankBars() {
    constexpr int width = 256, h = 600, bar = 80, step = 60;
    const auto    withBars = [](QImage view) {
      QPainter painter(&view);
      painter.fillRect(0, 0, width, bar, Qt::white);
      painter.fillRect(0, h - bar, width, bar, Qt::white);
      painter.end();
      return view;
    };
    const QImage   page  = makeTexture(width, h + step, 11u);
    const QImage   first = withBars(page.copy(0, 0, width, h));
    ScrollStitcher stitcher;
    stitcher.start(first);

    // At +/-510 px, the apparent overlap consists almost entirely of
    // identical white bars. The two unrelated bodies share no content.
    const auto bad = stitcher.absorb(withBars(makeTexture(width, h, 13u)));
    QCOMPARE(bad.verdict, ScrollStitcher::Verdict::Rejected);
    QCOMPARE(bad.absorbedRows, 0);
    QCOMPARE(stitcher.viewportOffset(), 0);
    QCOMPARE(stitcher.image(), first);

    const auto resumed
        = stitcher.absorb(withBars(page.copy(0, step, width, h)));
    QCOMPARE(resumed.dy, step);
    QCOMPARE(resumed.absorbedRows, step);
    QCOMPARE(stitcher.image(), page.copy(0, bar, width, h + step - 2 * bar));
  }

  void blankPagePointerDoesNotInventMotion() {
    QImage blank(512, 600, QImage::Format_RGB32);
    blank.fill(Qt::white);
    QImage cursor = blank;
    {
      QPainter p(&cursor);
      p.fillRect(210, 292, 15, 19, Qt::black);
    }
    // +108 can match 92 completely blank rows on only one side of
    // the changed area. Neither showing nor hiding a cursor is a scroll.
    for (bool hide : {false, true}) {
      const auto&    initial = hide ? cursor : blank;
      ScrollStitcher stitcher;
      stitcher.start(initial);
      const auto result = stitcher.absorb(hide ? blank : cursor);
      QCOMPARE(result.absorbedRows, 0);
      QCOMPARE(stitcher.viewportOffset(), 0);
      QCOMPARE(stitcher.trustedViewport(), initial);
      QCOMPARE(stitcher.image(), initial);
    }
    QImage moved = blank;
    {
      QPainter p(&moved);
      p.fillRect(210, 234, 15, 19, Qt::black);
    }
    ScrollStitcher stitcher;
    stitcher.start(cursor);
    QCOMPARE(stitcher.absorb(moved).absorbedRows, 0);
    QCOMPARE(stitcher.viewportOffset(), 0);
    QCOMPARE(stitcher.image(), cursor);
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

  void changingToolbarBadgesKeepBodyContinuous_data() {
    QTest::addColumn<bool>("upward");
    QTest::newRow("down") << false;
    QTest::newRow("up") << true;
  }

  void changingToolbarBadgesKeepBodyContinuous() {
    QFETCH(bool, upward);
    constexpr int step = 60, distance = 3 * step;
    const QImage  page = makeTexture(kPageWidth, kViewportHeight + distance);
    FrameOptions  options;
    options.fixedHeader = true;
    options.fixedFooter = true;

    const auto frame = [&](int offset) {
      QImage view = frameAt(page, offset, options, 1u);
      // A single transient change must not invalidate earlier seams.
      if (offset == 2 * step) {
        QPainter painter(&view);
        painter.fillRect(kPageWidth / 2, 4, 40, 12, Qt::yellow);
        painter.fillRect(kPageWidth / 2,
                         kViewportHeight - 16,
                         40,
                         12,
                         Qt::yellow);
      }
      return view;
    };
    ScrollStitcher stitcher;
    stitcher.start(frame(upward ? distance : 0));
    for (int d = step; d <= distance; d += step) {
      const auto result = stitcher.absorb(frame(upward ? distance - d : d));
      QCOMPARE(result.verdict, ScrollStitcher::Verdict::Absorbed);
      QCOMPARE(result.dy, upward ? -step : step);
      QCOMPARE(result.absorbedRows, step);
    }

    // Allow the outer bars to be retained or cropped. Every visible body
    // row must occur exactly once, in order, with no toolbar at a seam.
    const QImage stitched = stitcher.image();
    const QImage body
        = page.copy(0,
                    kHeaderHeight,
                    kPageWidth,
                    page.height() - kHeaderHeight - kFooterHeight);
    QCOMPARE(stitched.width(), kPageWidth);
    QVERIFY(stitched.height() >= body.height());
    const QImage firstRow = body.copy(0, 0, kPageWidth, 1);
    int          head     = 0;
    while (head < kHeaderHeight
           && stitched.copy(0, head, kPageWidth, 1) != firstRow) {
      ++head;
    }
    const int tail = stitched.height() - head - body.height();
    QVERIFY(head == 0 || head == kHeaderHeight);
    QVERIFY(tail == 0 || tail == kFooterHeight);
    QCOMPARE(stitched.copy(0, head, kPageWidth, body.height()), body);

    int        y      = 0;
    const auto chunks = stitcher.exportTiledChunks(256);
    for (const auto& chunk : chunks) {
      QCOMPARE(chunk, stitched.copy(0, y, kPageWidth, chunk.height()));
      y += chunk.height();
    }
    QCOMPARE(y, stitched.height());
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

  void heightLimitCountsBothEndsAndPreservesLastTrustedView() {
    constexpr int width = 128, viewport = 240;
    const QImage  page = makeTexture(width, 600);
    const auto    frame
        = [&](int offset) { return page.copy(0, offset, width, viewport); };
    ScrollStitcher::Config config;
    config.maxHeight = viewport + 140;
    ScrollStitcher stitcher(config);
    stitcher.start(frame(240));
    QCOMPARE(stitcher.absorb(frame(320)).absorbedRows, 80);
    const auto over = stitcher.absorb(frame(160));
    QCOMPARE(over.verdict, ScrollStitcher::Verdict::TooTall);
    QCOMPARE(over.absorbedRows, 0);
    QCOMPARE(stitcher.image(), page.copy(0, 240, width, viewport + 80));

    // The 80 rows already appended leave room for exactly 60 at the top.
    const auto fits = stitcher.absorb(frame(180));
    QCOMPARE(fits.verdict, ScrollStitcher::Verdict::Absorbed);
    QCOMPARE(fits.dy, -140);
    QCOMPARE(fits.absorbedRows, 60);
    QCOMPARE(stitcher.height(), config.maxHeight);
    QCOMPARE(stitcher.image(), page.copy(0, 180, width, config.maxHeight));
  }

  void tinyStepsKeepBoundedPixelStorage_data() {
    QTest::addColumn<bool>("fixedUi");
    QTest::addColumn<bool>("upward");
    QTest::newRow("plain") << false << false;
    QTest::newRow("fixed-header-footer-edge") << true << false;
    QTest::newRow("upward") << false << true;
    QTest::newRow("upward-fixed-ui") << true << true;
  }

  void tinyStepsKeepBoundedPixelStorage() {
    QFETCH(bool, fixedUi);
    QFETCH(bool, upward);
    constexpr int width = 128, viewport = 160, distance = 640;
    const int     top           = fixedUi ? 16 : 0;
    const int     bottom        = fixedUi ? 12 : 0;
    const int     right         = fixedUi ? 4 : 0;
    const QImage  page          = makeTexture(width, viewport + distance);
    const auto    frameAtOffset = [&](int offset) {
      QImage frame
          = page.copy(0, upward ? distance - offset : offset, width, viewport);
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

  void growsAtBothEndsWithoutDuplicatingRevisits_data() {
    QTest::addColumn<bool>("horizontal");
    QTest::addColumn<bool>("fixedUi");
    QTest::newRow("up-then-down") << false << false;
    QTest::newRow("header-footer") << false << true;
    QTest::newRow("left-then-right") << true << false;
    QTest::newRow("fixed-left-right") << true << true;
  }

  void growsAtBothEndsWithoutDuplicatingRevisits() {
    QFETCH(bool, horizontal);
    QFETCH(bool, fixedUi);
    constexpr int viewport = 240, breadth = 128;
    const int     head = fixedUi ? 15 : 0;
    const int     tail = fixedUi ? 9 : 0;
    const QImage  page
        = horizontal ? makeTexture(800, breadth) : makeTexture(breadth, 800);
    const auto strip = [&](int start, int length) {
      return horizontal ? QRect(start, 0, length, breadth)
                        : QRect(0, start, breadth, length);
    };
    const auto frame = [&](int offset) {
      QImage view = page.copy(strip(offset, viewport));
      if (fixedUi) {
        QPainter painter(&view);
        painter.fillRect(strip(0, head), Qt::red);
        painter.fillRect(strip(viewport - tail, tail), Qt::blue);
      }
      return view;
    };

    ScrollStitcher::Config config;
    if (horizontal) {
      config.direction = ScrollStitcher::Direction::Horizontal;
    }
    ScrollStitcher stitcher(config);
    int            previous = 360, first = previous, last = previous;
    int            frames = 1;
    stitcher.start(frame(previous));
    // Cross the starting position, then revisit both ends. The last two
    // extensions overlap already captured pixels by different amounts.
    for (int offset : {281,
                       201,
                       257,
                       329,
                       421,
                       504,
                       412,
                       345,
                       255,
                       188,
                       284,
                       390,
                       480,
                       532,
                       532}) {
      const int oldSpan = last - first;
      first             = qMin(first, offset);
      last              = qMax(last, offset);
      const int  added  = last - first - oldSpan;
      const auto step   = stitcher.absorb(frame(offset));
      QCOMPARE(step.dy, offset - previous);
      QCOMPARE(step.absorbedRows, added);
      if (added > 0) {
        QCOMPARE(step.verdict, ScrollStitcher::Verdict::Absorbed);
        ++frames;
      } else {
        QVERIFY(step.verdict == ScrollStitcher::Verdict::ScrolledBack
                || step.verdict == ScrollStitcher::Verdict::NoMovement);
      }
      QCOMPARE(stitcher.frameCount(), frames);
      QCOMPARE(stitcher.totalDy(), last - first);
      QCOMPARE(stitcher.height(), viewport + last - first);
      QCOMPARE(stitcher.fixedTopRows(), head);
      QCOMPARE(stitcher.fixedBottomRows(), tail);
      const int   length   = viewport + last - first - head - tail;
      const QRect expected = strip(first + head, length);
      QCOMPARE(stitcher.outputSize(), expected.size());
      QCOMPARE(stitcher.image(), page.copy(expected));
      previous = offset;
    }
  }

  void oddSearchLimitIncludesBothOddExtremes() {
    const QImage page = makeTexture(120, 1800);
    const auto   a    = page.copy(0, 0, 120, 1002);
    for (int step : {601, 651}) {
      const auto b = page.copy(0, step, 120, 1002);
      QCOMPARE(ScrollStitcher::align(a, b, 651).dy, step);
      QCOMPARE(ScrollStitcher::align(b, a, 651).dy, -step);
    }
  }

  void reverseTrimCanExposeACompactedStrip() {
    constexpr int width = 128, h = 240, top = 16;
    const auto    page = makeTexture(width, 600);
    auto          at   = [&](int offset) {
      auto     image = page.copy(0, offset, width, h);
      QPainter painter(&image);
      painter.fillRect(0, 0, width, top, Qt::blue);
      painter.end();
      return image;
    };
    for (int rewind : {60, 70}) {
      ScrollStitcher::Config cfg;
      cfg.reverseAutoTrim = true;
      ScrollStitcher stitcher(cfg);
      stitcher.start(at(0));
      for (int pos : {60, 120, 180}) {
        QCOMPARE(stitcher.absorb(at(pos)).absorbedRows, 60);
      }
      QCOMPARE(stitcher.absorb(at(rewind)).verdict,
               ScrollStitcher::Verdict::ScrolledBack);
      QCOMPARE(stitcher.image(), page.copy(0, top, width, h + rewind - top));
      QCOMPARE(stitcher.absorb(at(150)).absorbedRows, 150 - rewind);
      QCOMPARE(stitcher.image(), page.copy(0, top, width, h + 150 - top));
    }
  }

  void rejectsSparseLookalikeDuringRecovery() {
    constexpr int  width = 128, h = 256;
    const auto     page = makeTexture(width, 1024);
    ScrollStitcher stitcher;
    stitcher.start(page.copy(0, 0, width, h));
    for (int pos = 80; pos <= 640; pos += 80) {
      stitcher.absorb(page.copy(0, pos, width, h));
    }
    QImage changed = page.copy(0, 0, width, h);
    for (int y = 0; y < h; ++y) {
      if (y % 4 != 0) {
        std::fill_n(reinterpret_cast<QRgb*>(changed.scanLine(y)),
                    width,
                    qRgb(128, 128, 128));
      }
    }
    QCOMPARE(stitcher.absorb(changed).verdict,
             ScrollStitcher::Verdict::Rejected);
    QCOMPARE(stitcher.viewportOffset(), 640);
    QCOMPARE(stitcher.recoveredCount(), 0);
  }

  void relocatesToOldContentAfterRejection() {
    constexpr int width = 128, viewport = 240;
    const QImage  page = makeTexture(width, 1200);
    const auto    frame
        = [&](int offset) { return page.copy(0, offset, width, viewport); };
    ScrollStitcher stitcher;
    stitcher.start(frame(120));
    for (int offset : {200, 280, 360, 440, 520, 600, 680, 760, 840}) {
      QCOMPARE(stitcher.absorb(frame(offset)).verdict,
               ScrollStitcher::Verdict::Absorbed);
    }
    const QImage before = page.copy(0, 120, width, viewport + 840 - 120);
    QCOMPARE(stitcher.image(), before);
    QCOMPARE(stitcher.absorb(makeTexture(width, viewport, 9876u)).verdict,
             ScrollStitcher::Verdict::Rejected);
    QCOMPARE(stitcher.image(), before);

    // The frame at 200 has long since been reduced to a prefix and has no
    // overlap with the last trusted view at 840. Revisit it, then cross the
    // original top edge in one step, adding only the unseen 40 rows.
    const auto revisit = stitcher.absorb(frame(200));
    QVERIFY(revisit.verdict == ScrollStitcher::Verdict::ScrolledBack
            || revisit.verdict == ScrollStitcher::Verdict::NoMovement);
    QCOMPARE(revisit.absorbedRows, 0);
    QCOMPARE(stitcher.recoveredCount(), 1);
    QCOMPARE(stitcher.rejectedCount(), 1);
    QCOMPARE(stitcher.frameCount(), 10);
    QCOMPARE(stitcher.image(), before);
    const auto resumed = stitcher.absorb(frame(80));
    QCOMPARE(resumed.verdict, ScrollStitcher::Verdict::Absorbed);
    QCOMPARE(resumed.dy, -120);
    QCOMPARE(resumed.absorbedRows, 40);
    QCOMPARE(stitcher.image(), page.copy(0, 80, width, viewport + 840 - 80));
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

  void exactTranslationsNeedUniqueOverlap_data() {
    QTest::addColumn<int>("period");
    QTest::addColumn<int>("step");
    QTest::addColumn<int>("limit");
    QTest::newRow("anchor-at-start") << 400 << 120 << 520;
    QTest::newRow("anchor-at-end") << 400 << -120 << 520;
    QTest::newRow("odd-offset-hidden-by-even-match") << 401 << 121 << 301;
    QTest::newRow("odd-search-limit") << 401 << -121 << 301;
    QTest::newRow("second-match-beyond-fast-radius") << 550 << 120 << 430;
    QTest::newRow("within-one-coarse-basin") << 9 << 5 << 8;
  }

  void exactTranslationsNeedUniqueOverlap() {
    QFETCH(int, period);
    QFETCH(int, step);
    QFETCH(int, limit);
    constexpr int w = 512, h = 600;
    QImage        tile = makeTexture(w, period);
    // Maximal horizontal edge count near the old first anchor. That row
    // can disappear off the top of the next view even as the body overlaps.
    auto* row = reinterpret_cast<QRgb*>(tile.scanLine(75 % period));
    for (int x = 0; x < w; ++x) {
      row[x] = (x & 2) ? qRgb(255, 255, 255) : qRgb(0, 0, 0);
    }
    QImage page(w, h + qAbs(step), QImage::Format_RGB32);
    {
      QPainter p(&page);
      for (int y = 0; y < page.height(); y += period) {
        p.drawImage(0, y, tile);
      }
    }
    const QImage a       = page.copy(0, qMax(0, -step), w, h);
    const QImage b       = page.copy(0, qMax(0, step), w, h);
    const auto   aligned = ScrollStitcher::align(a, b, limit);
    const auto   detail  = QStringLiteral("dy=%1, residual=%2")
                               .arg(aligned.dy)
                               .arg(aligned.residual);
    QVERIFY2(aligned.ambiguous, qPrintable(detail));
    QCOMPARE(aligned.confidence, 0.0);
    ScrollStitcher::Config config;
    config.maxDy = limit;
    ScrollStitcher stitcher(config);
    stitcher.start(a);
    QCOMPARE(stitcher.absorb(b).verdict, ScrollStitcher::Verdict::Rejected);
    QCOMPARE(stitcher.frameCount(), 1);
    QCOMPARE(stitcher.viewportOffset(), 0);
    QCOMPARE(stitcher.image(), a);
  }

  void ambiguousMotionMustNotReanchorHistory() {
    constexpr int w = 512, h = 600;
    const QImage  tile = makeTexture(w, 200);
    QImage        page(w, 800, QImage::Format_RGB32);
    {
      QPainter p(&page);
      for (int y = 0; y < page.height(); y += 200) { p.drawImage(0, y, tile); }
    }
    const auto             at = [&](int y) { return page.copy(0, y, w, h); };
    ScrollStitcher::Config cfg;
    cfg.maxDy = 125;
    ScrollStitcher stitcher(cfg);
    stitcher.start(at(0));
    QCOMPARE(stitcher.absorb(at(50)).absorbedRows, 50);
    QCOMPARE(stitcher.absorb(at(100)).absorbedRows, 50);
    const QImage before = stitcher.image();
    // +100 and -100 both explain this frame. Only one appears in the saved
    // history, but a new unseen section may be identical to the old one.
    QCOMPARE(stitcher.absorb(at(0)).verdict, ScrollStitcher::Verdict::Rejected);
    QCOMPARE(stitcher.viewportOffset(), 100);
    QCOMPARE(stitcher.frameCount(), 3);
    QCOMPARE(stitcher.recoveredCount(), 0);
    QCOMPARE(stitcher.image(), before);
    QCOMPARE(stitcher.absorb(at(150)).absorbedRows, 50);
    QCOMPARE(stitcher.image(), page.copy(0, 0, w, 750));
  }

  void uniqueLowContrastTranslation() {
    constexpr int    w = 256, h = 600, step = 251;
    QImage           page(w, h + step, QImage::Format_RGB32);
    QRandomGenerator rng(239u);
    for (int y = 0; y < page.height(); ++y) {
      auto* row = reinterpret_cast<QRgb*>(page.scanLine(y));
      for (int x = 0; x < w; ++x) {
        const int v = 120 + rng.bounded(6);
        row[x]      = qRgb(v, v, v);
      }
    }
    const QImage a = page.copy(0, 0, w, h);
    const QImage b = page.copy(0, step, w, h);
    for (bool reverse : {false, true}) {
      ScrollStitcher stitcher;
      stitcher.start(reverse ? b : a);
      const auto res = stitcher.absorb(reverse ? a : b);
      QCOMPARE(res.dy, reverse ? -step : step);
      QCOMPARE(res.absorbedRows, step);
      QCOMPARE(stitcher.image(), page);
    }
  }

  void edgeMarkerResolvesRepeatedBody() {
    constexpr int w = 512, h = 600;
    const auto    tile = makeTexture(w, 100);
    QImage        page(w, h + 80, QImage::Format_RGB32);
    {
      QPainter p(&page);
      for (int y = 0; y < page.height(); y += 100) { p.drawImage(0, y, tile); }
      // The only evidence against -20 lies outside the old central 80%.
      p.fillRect(3, 12, 16, 1, Qt::white);
    }
    const auto a       = page.copy(0, 0, w, h);
    const auto b       = page.copy(0, 80, w, h);
    const auto aligned = ScrollStitcher::align(a, b, 90);
    QVERIFY(!aligned.ambiguous);
    QCOMPARE(aligned.dy, 80);
    QCOMPARE(ScrollStitcher::align(b, a, 90).dy, -80);
  }

  void alignNormalizesPackedInput() {
    const QImage page = makeTexture(257, 840);
    for (const auto format :
         {QImage::Format_Grayscale8, QImage::Format_RGB888}) {
      const auto a = page.copy(0, 0, 257, 600).convertToFormat(format);
      const auto b = page.copy(0, 139, 257, 600).convertToFormat(format);
      QCOMPARE(ScrollStitcher::align(a, b, 300).dy, 139);
      QCOMPARE(ScrollStitcher::align(b, a, 300).dy, -139);
    }
  }

  void chatCardsWithPointerHighlight() {
    // Replay the 125% desktop test's scroll positions. The template repeats
    // every six rows. A moving hover highlight must not win over the IDs.
    constexpr int w = 882, h = 647, top = 52, bottom = 40;
    QImage        page(w, h + 704, QImage::Format_RGB32);
    page.fill(QColor(233, 240, 246));
    {
      QPainter         p(&page);
      QRandomGenerator rnd(321u);
      for (int i = 0, y = top; y < page.height(); ++i, y += 104) {
        const bool right = i % 3 == 1;
        const int  x     = right ? w / 6 : 48;
        p.fillRect(x,
                   y + 7,
                   w - w / 6 - 72,
                   90,
                   right ? QColor(209, 243, 232) : QColor(Qt::white));
        const QColor ink = right ? QColor(0, 111, 109) : QColor(22, 42, 67);
        p.fillRect(x, y + 7, 6, 90, ink);
        // Font-independent bars represent repeated text and small row IDs.
        QRandomGenerator text(123u + unsigned(i % 6));
        for (int yOff : {16, 43, 68}) {
          for (int j = 0; j < 85; ++j) {
            if (text.bounded(3)) {
              p.fillRect(x + 18 + 3 * j, y + yOff, 2, 12, ink);
            }
          }
          for (int j = 0; j < 11; ++j) {
            if (rnd.bounded(2)) {
              p.fillRect(x + 282 + 3 * j, y + yOff, 2, 12, ink);
            }
          }
        }
      }
    }
    auto view = [&](int pos, QPoint pointer) {
      QImage   image = page.copy(0, pos, w, h);
      QPainter p(&image);
      p.fillRect(0, 0, w, top, QColor(22, 42, 67));
      p.fillRect(0, h - bottom, w, bottom, QColor(0, 111, 109));
      p.fillRect(w - 86 - (pos / 8) % 24,
                 top + 16 + pos / 4,
                 72,
                 28,
                 QColor(253, 192, 81));
      if (!pointer.isNull()) {
        QRadialGradient glow(pointer, 74);
        glow.setColorAt(0, QColor(76, 170, 254, 113));
        glow.setColorAt(1, QColor(76, 170, 254, 0));
        p.fillRect(image.rect(), glow);
        p.fillRect(QRect(pointer, QSize(15, 19)), Qt::black);
      }
      p.end();
      return image;
    };
    ScrollStitcher stitcher;
    stitcher.start(view(384, {}));
    QCOMPARE(stitcher.absorb(view(256, {355, 335})).dy, -128);
    QCOMPARE(stitcher.absorb(view(512, {407, 371})).dy, 256);
    QCOMPARE(stitcher.absorb(view(704, {282, 209})).dy, 192);
    QCOMPARE(stitcher.totalDy(), 448);
    const QImage out = stitcher.image();
    QCOMPARE(out.size(), QSize(w, h + 448 - top - bottom));
    // The left column has no moving pointer or badge.
    QCOMPARE(out.copy(0, 0, 170, out.height()),
             page.copy(0, top + 256, 170, out.height()));
  }

  void repeatedCardsDoNotBecomeToolbars_data() {
    QTest::addColumn<bool>("marker");
    QTest::addColumn<bool>("pointer");
    QTest::newRow("with-gutter") << true << false;
    QTest::newRow("no-gutter") << false << false;
    QTest::newRow("no-gutter-and-pointer") << false << true;
  }

  void repeatedCardsDoNotBecomeToolbars() {
    QFETCH(bool, marker);
    QFETCH(bool, pointer);
    const NumberedChat chat(1008, marker);
    const auto         view = [&](int offset) {
      QImage frame = chat.view(offset);
      if (pointer) {
        QPainter p(&frame);
        p.fillRect(500, 450, 15, 19, Qt::black);
      }
      return frame;
    };
    ScrollStitcher stitcher;
    stitcher.start(view(384));
    for (int pos : {696, 1008}) {
      const auto result = stitcher.absorb(view(pos));
      QCOMPARE(result.verdict, ScrollStitcher::Verdict::Absorbed);
      QCOMPARE(result.dy, 312);
      QCOMPARE(stitcher.fixedTopRows(), chat.top);
      QCOMPARE(stitcher.fixedBottomRows(), chat.bottom);
      const QImage image = stitcher.image();
      const int    h     = chat.body + pos - 384;
      QCOMPARE(image.size(), QSize(chat.width, h));
      // The left half includes all IDs and references but no pointer or badge.
      QCOMPARE(image.copy(0, 0, 480, h),
               chat.page.copy(0, 384 + chat.top, 480, h));
    }
  }

  void wideSelectionKeepsBodyAndMovingEdges() {
    constexpr int w = 3440, h = 1380, top = 52, bottom = 40, step = 192;
    QImage        page = makeTexture(w, h + step);
    {
      // The first 25 rows and the last 21 rows of the two viewports
      // coincide by accident. Only the outermost bands are pinned.
      QPainter p(&page);
      for (int x : {0, w - 36}) {
        p.fillRect(x, 0, 36, page.height(), Qt::lightGray);
      }
      for (int pos : {0, step}) {
        p.fillRect(0, pos + top, w, 25, Qt::white);
        p.fillRect(0, pos + h - bottom - 21, w, 21, Qt::white);
      }
    }
    const auto view = [&](int pos) {
      QImage   frame = page.copy(0, pos, w, h);
      QPainter p(&frame);
      p.fillRect(0, 0, w, top, Qt::darkBlue);
      p.fillRect(0, h - bottom, w, bottom, Qt::darkGreen);
      // Two changing side objects wider than the 24 px crop cap.
      for (int x : {0, w - 36}) { p.fillRect(x, 340, 36, 150, Qt::yellow); }
      p.end();
      return frame;
    };
    ScrollStitcher stitcher;
    stitcher.start(view(0));
    QCOMPARE(stitcher.absorb(view(step)).absorbedRows, step);
    QCOMPARE(stitcher.fixedTopRows(), top);
    QCOMPARE(stitcher.fixedBottomRows(), bottom);
    const QImage out  = stitcher.image();
    const int    rows = h + step - top - bottom;
    QCOMPARE(out.size(), QSize(w, rows));
    QCOMPARE(out.copy(36, 0, w - 72, rows), page.copy(36, top, w - 72, rows));
  }

  void genuineShortOverlapKeepsBothDirections() {
    const NumberedChat chat(576, false);
    // An actual 504 px scroll has the same 51-row overlap as the false
    // reverse match from 576 to 1632, but the reference digits agree.
    for (bool reverse : {false, true}) {
      ScrollStitcher stitcher;
      stitcher.start(chat.view(reverse ? 576 : 72));
      const auto result = stitcher.absorb(chat.view(reverse ? 72 : 576));
      QCOMPARE(result.verdict, ScrollStitcher::Verdict::Absorbed);
      QCOMPARE(result.dy, reverse ? -504 : 504);
      QCOMPARE(stitcher.totalDy(), 504);
    }
  }

  void distantCardsDoNotCreateShortReverseOverlaps() {
    const NumberedChat chat(2400, false);
    // Short apparent overlaps can show a shared heading and a single
    // differing reference. Exercise both directions at different card phases.
    for (int start : {384, 408, 448, 480, 544, 576}) {
      const QImage nearView = chat.view(start);
      for (int jump : {576,
                       624,
                       672,
                       728,
                       768,
                       832,
                       936,
                       1024,
                       1056,
                       1068,
                       1088,
                       1120,
                       1152,
                       1200,
                       1248,
                       1344,
                       1440,
                       1536}) {
        const QImage farView = chat.view(start + jump);
        for (bool reverse : {false, true}) {
          const auto&    a = reverse ? farView : nearView;
          const auto&    b = reverse ? nearView : farView;
          ScrollStitcher stitcher;
          stitcher.start(a);
          const auto result = stitcher.absorb(b);
          const auto context
              = QStringLiteral("start=%1 jump=%2 reverse=%3 dy=%4")
                    .arg(start)
                    .arg(jump)
                    .arg(reverse)
                    .arg(result.dy);
          QVERIFY2(result.verdict == ScrollStitcher::Verdict::Rejected,
                   qPrintable(context));
          QCOMPARE(stitcher.image(), a);
        }
      }
    }
  }

  void numberedChatKeepsReferences_data() {
    QTest::addColumn<QList<int>>("positions");
    QTest::addColumn<int>("resetAfter");
    QTest::addColumn<bool>("marker");
    // All paths start at 384. Reset after absorbing the indicated position.
    QTest::newRow("C-unmatched-tail") << QList<int>{576, 1344} << -1 << true;
    QTest::newRow("D-recover-then-reset")
        << QList<int>{1344, 1216, 1024, 448, 576, 832} << 576 << true;
    QTest::newRow("F-revisit-top")
        << QList<int>{192, 0, 0, 192, 384, 640} << -1 << true;
    QTest::newRow("G-multiple-pages") << QList<int>{2880, 2944} << -1 << true;
    QTest::newRow("H-false-recovery")
        << QList<int>{960, 1008, 1072} << -1 << true;
    QTest::newRow("I-back-one-notch")
        << QList<int>{1024, 1008, 1024, 1216} << -1 << true;
    QTest::newRow("J-same-end-in-steps")
        << QList<int>{576, 768, 1024, 1216} << -1 << true;
    QTest::newRow("K-return-to-first")
        << QList<int>{696, 1008, 384} << -1 << true;
    QTest::newRow("L-two-half-pages") << QList<int>{696, 1008} << -1 << true;
    QTest::newRow("M-neighboring-step") << QList<int>{704, 1024} << -1 << true;
    QTest::newRow("R-one-card-at-a-time")
        << QList<int>{488, 592, 696} << -1 << true;
    QTest::newRow("S-three-cards-down") << QList<int>{696} << -1 << true;
    QTest::newRow("T-three-cards-up") << QList<int>{576, 264} << 576 << true;
    const QList<int> retrace{696, 592, 384, 488, 592, 696};
    QTest::newRow("U-retrace") << retrace << -1 << true;
    QTest::newRow("V-reset-and-retrace") << retrace << 384 << true;
    QTest::newRow("W-real-recovery")
        << QList<int>{960, 640, 832, 960} << -1 << true;
    // The outer registration strip is absent on ordinary chat pages.
    QTest::newRow("no-strip-half-pages")
        << QList<int>{696, 1008} << -1 << false;
    // 1632 resembles the first saved frame two message cycles later.
    QTest::newRow("no-strip-false-history")
        << QList<int>{576, 1632, 768} << -1 << false;
  }

  void numberedChatKeepsReferences() {
    QFETCH(QList<int>, positions);
    QFETCH(int, resetAfter);
    QFETCH(bool, marker);
    const NumberedChat chat(
        *std::max_element(positions.cbegin(), positions.cend()),
        marker);
    // Keep output coordinates independent of the automatic crop decisions.
    ScrollStitcher::Config cfg;
    cfg.cropFixedBands    = false;
    cfg.cropEdgeScrollbar = false;
    ScrollStitcher stitcher(cfg);
    int            previous = 384, first = previous, last = previous;
    stitcher.start(chat.view(previous));
    for (const int pos : positions) {
      const QImage frame = chat.view(pos);
      const int    dy    = pos - previous;
      if (qAbs(dy) >= chat.body && (pos < first || pos > last)) {
        // No local overlap and no previously captured viewport here.
        // A false NoMovement here would replace the last trusted reference.
        const QImage before = stitcher.image();
        const auto   result = stitcher.absorb(frame);
        QCOMPARE(result.verdict, ScrollStitcher::Verdict::Rejected);
        QCOMPARE(result.absorbedRows, 0);
        QCOMPARE(stitcher.viewportOffset(), previous - first);
        QCOMPARE(stitcher.recoveredCount(), 0);
        QCOMPARE(stitcher.image(), before);
        continue;
      }
      const int oldSpan = last - first;
      first             = qMin(first, pos);
      last              = qMax(last, pos);
      const int  added  = last - first - oldSpan;
      const auto result = stitcher.absorb(frame);
      QCOMPARE(result.dy, dy);
      QCOMPARE(result.absorbedRows, added);
      if (added) {
        QCOMPARE(result.verdict, ScrollStitcher::Verdict::Absorbed);
      } else {
        QVERIFY(result.verdict == ScrollStitcher::Verdict::ScrolledBack
                || result.verdict == ScrollStitcher::Verdict::NoMovement);
      }
      QCOMPARE(stitcher.viewportOffset(), pos - first);
      QCOMPARE(stitcher.totalDy(), last - first);
      // Check every note, message and reference across every seam. Only the
      // rightmost 110 px can contain the independently moving position badge.
      const int w = chat.width - 110, h = chat.body + last - first;
      QCOMPARE(stitcher.image().copy(0, chat.top, w, h),
               chat.page.copy(0, first + chat.top, w, h));
      previous = pos;
      if (pos == resetAfter) {
        stitcher.start(frame);
        first = last = pos;
        QCOMPARE(stitcher.viewportOffset(), 0);
        QCOMPARE(stitcher.image(), frame);
      }
    }
  }

  void periodicRowsNeedUniqueEvidence_data() {
    QTest::addColumn<int>("step");
    QTest::addColumn<bool>("distinct");
    QTest::newRow("80-vs-minus-20") << 80 << true;
    QTest::newRow("120-vs-20") << 120 << true;
    QTest::newRow("indistinguishable-periods") << 80 << false;
  }

  void periodicRowsNeedUniqueEvidence() {
    QFETCH(int, step);
    QFETCH(bool, distinct);
    constexpr int width = 256, h = 420, period = 100;
    const QImage  tile = makeTexture(width, period);
    QImage        page(width, 6 * period, QImage::Format_RGB32);
    {
      QPainter painter(&page);
      for (int y = 0; y < page.height(); y += period) {
        painter.drawImage(0, y, tile);
        // A trimmed mean can discard all six rows that identify each tile.
        if (distinct) {
          painter.drawImage(0, y + 5, makeTexture(width, 6, unsigned(y + 23)));
        }
      }
    }
    const auto first = page.copy(0, 0, width, h);
    const auto next  = page.copy(0, step, width, h);
    QVERIFY(first != next);
    ScrollStitcher stitcher;
    stitcher.start(first);
    const auto result = stitcher.absorb(next);
    if (!distinct) {
      // Both directions fit perfectly. Do not invent an extension.
      QVERIFY(result.verdict == ScrollStitcher::Verdict::Rejected
              || result.verdict == ScrollStitcher::Verdict::NoMovement);
      QCOMPARE(result.absorbedRows, 0);
      QCOMPARE(stitcher.viewportOffset(), 0);
      QCOMPARE(stitcher.image(), first);
      return;
    }
    QCOMPARE(result.verdict, ScrollStitcher::Verdict::Absorbed);
    QCOMPARE(result.dy, step);
    QCOMPARE(result.absorbedRows, step);
    QCOMPARE(stitcher.image(), page.copy(0, 0, width, h + step));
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

  void scrollBorderHonoursWorkAreaAndScreenEdges() {
    const QRect screen(0, 0, 1600, 1000);
    const QRect work(0, 0, 1600, 952);
    const QRect partial(257, 46, 1342, 906);
    const auto  outside
        = RecordingIndicator::computeScrollBorderRects(partial, screen, false);
    QVERIFY(!outside.isEmpty());
    for (const auto& r : outside) {
      QVERIFY(screen.contains(r));
      QVERIFY(!partial.intersects(r));
    }
    for (const auto& selection : {work, screen, partial}) {
      const auto edges = RecordingIndicator::computeScrollBorderRects(selection,
                                                                      screen,
                                                                      true);
      QCOMPARE(edges.size(), 4);
      for (const auto& r : edges) {
        QVERIFY(screen.contains(r));
        QVERIFY(qMin(r.width(), r.height()) <= 4);
      }
    }
    QVERIFY(RecordingIndicator::computeScrollBorderRects(screen, screen, false)
                .isEmpty());
    const auto negative = RecordingIndicator::computeScrollBorderRects(
        QRect(-1180, 30, 900, 700),
        QRect(-1200, 0, 1200, 800),
        false);
    QCOMPARE(negative.size(), 4);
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
