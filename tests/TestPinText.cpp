#include "ocr/PinText.h"

#include <QFile>
#include <QImage>
#include <QPainter>
#include <QScopeGuard>
#include <QtTest>

#include <cstdio>

using namespace pinpix;

namespace {
const QByteArray kTsv
    = "level\tpage_num\tblock_num\tpar_num\tline_num\tword_"
      "num\tleft\ttop\twidth\theight\tconf\ttext\n"
      "1\t1\t0\t0\t0\t0\t0\t0\t200\t80\t-1\t\n"
      "4\t1\t1\t1\t1\t0\t10\t10\t120\t20\t-1\t\n"
      "5\t1\t1\t1\t1\t1\t10\t10\t50\t20\t95.5\tHello\n"
      "5\t1\t1\t1\t1\t2\t70\t10\t60\t20\t94.1\tWorld\r\n"
      "5\t1\t2\t1\t1\t1\t10\t45\t35\t20\t98\t你\n"
      "5\t1\t2\t1\t1\t2\t30\t45\t20\t20\t91\t好\n"
      "5\t1\t2\t1\t1\t3\t50\t45\t12\t20\t87\t，\n"
      "5\t1\t2\t1\t1\t4\t70\t45\t40\t20\t92\t世界\n"
      "5\t1\t2\t1\t1\t5\t110\t45\t20\t20\t90\t！\n";

// Subprocess receives a real PNG and returns TSV with known coordinates; unit
// test needs no preinstalled language packs or fonts.
int fakeTesseract() {
  QFile input;
  QFile output;
  if (!input.open(stdin, QIODevice::ReadOnly)
      || !output.open(stdout, QIODevice::WriteOnly)) {
    return 1;
  }
  if (!QCoreApplication::arguments().contains(QStringLiteral("tsv"))) {
    return 2;
  }
  const auto image = QImage::fromData(input.readAll(), "PNG");
  if (image.size() != QSize(200, 80)) { return 3; }
  return output.write(kTsv) == kTsv.size() ? 0 : 4;
}
}  // namespace

class TestPinText : public QObject {
  Q_OBJECT

private slots:
  void selectionInImagePixels() {
    PinText    text;
    QSignalSpy changed(&text, &PinText::changed);
    QVERIFY(!text.ready());
    QVERIFY(text.setTsv(kTsv, QSize(200, 80)));
    QVERIFY(text.ready());
    QCOMPARE(changed.size(), 1);
    QCOMPARE(text.allText(), QStringLiteral("Hello World\n你好，世界！"));
    QVERIFY(text.selectedText().isEmpty());

    text.begin({90, 20});
    QCOMPARE(text.selectedText(), QStringLiteral("World"));
    text.extend({25, 20});
    QCOMPARE(text.selectedText(), QStringLiteral("Hello World"));
    text.begin({38, 50});  // Original word box for U+4F60 overlaps with U+597D
    QCOMPARE(text.selectedText(), QStringLiteral("好"));
    text.begin({90, 55});
    text.extend({90, 20});
    QCOMPARE(text.selectedText(), QStringLiteral("World\n世界"));
    text.begin({190, 70});
    QVERIFY(text.selectedText().isEmpty());
    text.extend({-5, -5});
    QCOMPARE(text.selectedText(), text.allText());
    text.clearSelection();
    text.extend({25, 10});
    QVERIFY(text.selectedText().isEmpty());
    QVERIFY(text.ready());
  }

  void spacingAndSeparateBlocks() {
    PinText text;
    QVERIFY(
        text.setTsv("5\t1\t1\t1\t1\t1\t0\t0\t20\t10\t96\t复制\n"
                    "5\t1\t1\t1\t1\t2\t25\t0\t20\t10\t96\tKDE\n"
                    "5\t1\t2\t1\t1\t1\t55\t0\t35\t10\t96\tPlasma\n"
                    "5\t1\t2\t1\t1\t2\t91\t0\t5\t10\t96\t!\n"
                    "5\t1\t2\t2\t1\t1\t0\t20\t30\t10\t96\t第\n"
                    "5\t1\t2\t2\t1\t2\t31\t20\t5\t10\t96\t3\n"
                    "5\t1\t2\t2\t1\t3\t37\t20\t10\t10\t96\t行\n",
                    QSize(100, 40)));
    QCOMPARE(text.allText(), QStringLiteral("复制 KDE Plasma!\n第3行"));
  }

  void rejectsMalformedAndEmptyResults() {
    PinText    text;
    QSignalSpy errors(&text, &PinText::failed);
    QVERIFY(text.setTsv(kTsv, QSize(200, 80)));
    text.begin({20, 20});
    QVERIFY(
        !text.setTsv("5\t1\n"
                     "5\t1\t1\t1\t1\t1\tx\t0\t20\t10\t95\tbad\n"
                     "5\t1\t1\t1\t1\t2\t10\t0\t0\t10\t95\tzero\n"
                     "5\t1\t1\t1\t1\t3\t10\t0\t20\t10\t95\t  \n"
                     "5\t1\t1\t1\t1\t4\t110\t0\t20\t10\t95\toutside\n",
                     QSize(100, 40)));
    QCOMPARE(errors.size(), 1);
    QVERIFY(!text.ready());
    QVERIFY(text.allText().isEmpty());
    QVERIFY(text.selectedText().isEmpty());
    text.recognize({});
    QCOMPARE(errors.size(), 2);
    QVERIFY(!errors.last().first().toString().isEmpty());
  }

  void paintTracksWindowOffsetAndZoom() {
    PinText text;
    QVERIFY(text.setTsv(kTsv, QSize(200, 80)));
    text.begin({20, 20});
    QImage surface(450, 220, QImage::Format_ARGB32_Premultiplied);
    surface.fill(Qt::transparent);
    QPainter   painter(&surface);
    const auto pen = painter.pen();
    text.paint(painter, QRect(25, 30, 400, 160));
    QCOMPARE(painter.pen(), pen);
    QVERIFY(!painter.hasClipping());
    painter.end();
    QVERIFY(qAlpha(surface.pixel(65, 70)) > 0);   // "Hello" highlighted
    QCOMPARE(qAlpha(surface.pixel(205, 70)), 0);  // "World" underlined only
    QVERIFY(qAlpha(surface.pixel(205, 91)) > 0);
    QCOMPARE(qAlpha(surface.pixel(20, 20)), 0);
  }

  void asynchronousProcessAndCancellation() {
    const QByteArray original = qgetenv("PINPIX_TESSERACT");
    const auto       restore  = qScopeGuard([original] {
      if (original.isNull()) {
        qunsetenv("PINPIX_TESSERACT");
      } else {
        qputenv("PINPIX_TESSERACT", original);
      }
    });
    QImage           image(100, 40, QImage::Format_RGB32);
    image.setDevicePixelRatio(2.0);
    image.fill(Qt::white);
    PinText    text;
    QSignalSpy errors(&text, &PinText::failed);
    QSignalSpy changed(&text, &PinText::changed);
    qputenv("PINPIX_TESSERACT",
            QCoreApplication::applicationFilePath().toUtf8());
    text.recognize(image);
    QVERIFY(!text.ready());
    QTRY_VERIFY_WITH_TIMEOUT(text.ready() || !errors.isEmpty(), 5000);
    QVERIFY(errors.isEmpty());
    QCOMPARE(changed.size(), 1);
    text.begin({45, 10});  // Scale word boxes back to source image in physical
                           // pixels without dividing by DPR.
    QCOMPARE(text.selectedText(), QStringLiteral("World"));

    changed.clear();
    text.recognize(image);
    qputenv("PINPIX_TESSERACT", "/missing/pinpix-test-tesseract");
    text.recognize(image);
    QTRY_COMPARE_WITH_TIMEOUT(errors.size(), 1, 5000);
    QVERIFY(!text.ready());
    QVERIFY(changed.isEmpty());
    QVERIFY(!errors.first().first().toString().isEmpty());
  }
};

int main(int argc, char** argv) {
  QCoreApplication app(argc, argv);
  if (argc > 1 && qstrcmp(argv[1], "stdin") == 0) { return fakeTesseract(); }
  TestPinText test;
  return QTest::qExec(&test, argc, argv);
}

#include "TestPinText.moc"
