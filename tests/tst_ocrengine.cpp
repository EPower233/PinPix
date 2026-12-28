// OcrEngine (Phase E) unit tests
//
// Note: requires external dependencies (tesseract + language packs); QSKIP
// instead of failing if absent, so ctest stays green elsewhere while still
// verifying real recognition when installed.
#include "ocr/OcrEngine.h"
#include "ocr/PinText.h"

#include <QApplication>
#include <QFile>
#include <QFont>
#include <QImage>
#include <QPainter>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest>

#include <cstdio>
#include <memory>

using namespace pinpix;

namespace {

auto setTestVariable(const char* name, const QByteArray& value) {
  const auto original = qgetenv(name);
  qputenv(name, value);
  return qScopeGuard([name, original] {
    if (original.isNull()) {
      qunsetenv(name);
    } else {
      qputenv(name, original);
    }
  });
}

/// Render black text on a white background: ideal OCR input to verify
/// recognition accuracy
QImage renderText(const QString& text,
                  int            pointsize = 64,
                  const QString& family    = QString()) {
  QImage image(1400, 200, QImage::Format_RGB32);
  image.fill(Qt::white);
  QPainter painter(&image);
  QFont    font;
  if (!family.isEmpty()) { font.setFamily(family); }
  font.setPixelSize(pointsize);
  painter.setFont(font);
  painter.setPen(Qt::black);
  painter.drawText(QRect(30, 0, 1340, 200),
                   Qt::AlignLeft | Qt::AlignVCenter,
                   text);
  painter.end();
  return image;
}

/// Strip whitespace and common punctuation: Chinese OCR inserts spaces between
/// characters, so normalize before comparing
QString normalize(const QString& text) {
  QString out;
  for (const QChar& c : text) {
    if (!c.isSpace() && !QStringLiteral("，。！？、,.!?;:").contains(c)) {
      out += c;
    }
  }
  return out;
}

}  // namespace

class TestOcrEngine : public QObject {
  Q_OBJECT

private slots:
  void reportsAvailability() {
    QStringList languages;
    QString     error;
    const bool  ok = OcrEngine::available(&languages, &error);
    if (!ok) {
      QSKIP(
          "tesseract not available on this host; skipping (install to verify "
          "OCR results)");
    }
    QVERIFY2(!languages.isEmpty(), qPrintable(error));
    qInfo() << "OCR languages:" << languages.join(QLatin1Char(','));
    QVERIFY(languages.contains(QLatin1String(
        "eng")));  // English language pack is the baseline requirement
  }

  void recognizesEnglishText() {
    QStringList languages;
    if (!OcrEngine::available(&languages, nullptr)
        || !languages.contains(QLatin1String("eng"))) {
      QSKIP("tesseract/eng not available; skipping");
    }
    const QImage image
        = renderText(QStringLiteral("Hello World OCR test 12345"));
    const OcrResult result
        = OcrEngine::recognize(image, {QStringLiteral("eng")});
    QVERIFY2(result.ok, qPrintable(result.error));
    QVERIFY2(normalize(result.text).contains(QLatin1String("HelloWorld")),
             qPrintable(result.text));
    QVERIFY2(result.text.contains(QLatin1String("12345")),
             qPrintable(result.text));
    QVERIFY(result.elapsedMs >= 0);
    QCOMPARE(result.lines.size(), 1);
  }

  void recognizesChineseWhenAvailable() {
    QStringList languages;
    if (!OcrEngine::available(&languages, nullptr)
        || !languages.contains(QLatin1String("chi_sim"))) {
      QSKIP("chi_sim language pack not available; skipping");
    }
    const QImage image = renderText(QStringLiteral("你好世界这是识别测试"), 72);
    const OcrResult result
        = OcrEngine::recognize(image, {QStringLiteral("chi_sim")});
    QVERIFY2(result.ok, qPrintable(result.error));
    const QString got = normalize(result.text);
    // Tolerate occasional character errors, but require at least a clear
    // majority match (synthetic images usually match 100%)
    int hits = 0;
    for (const QChar& c : QStringLiteral("你好世界这是识别测试")) {
      if (got.contains(c)) { ++hits; }
    }
    QVERIFY2(
        hits >= 7,
        qPrintable(
            QStringLiteral("recognized=%1 hits=%2/10").arg(got).arg(hits)));
  }

  void selectsTextFromRealTesseractBoxes() {
    QStringList languages;
    if (!OcrEngine::available(&languages)
        || !languages.contains(QStringLiteral("eng"))) {
      QSKIP("tesseract/eng not available; skipping");
    }
    const auto image = renderText(QStringLiteral("Hello World OCR test 12345"));
    PinText    layer;
    QSignalSpy errors(&layer, &PinText::failed);
    layer.recognize(image);
    QTRY_VERIFY_WITH_TIMEOUT(layer.ready() || !errors.isEmpty(), 10000);
    QVERIFY2(layer.ready(),
             errors.isEmpty() ? "No result"
                              : qPrintable(errors.first().first().toString()));
    layer.begin({0, 0});
    layer.extend({double(image.width()), double(image.height())});
    QCOMPARE(layer.selectedText(), layer.allText());
    QVERIFY2(
        normalize(layer.selectedText()).contains(QStringLiteral("HelloWorld")),
        qPrintable(layer.selectedText()));
    QVERIFY2(layer.selectedText().contains(QStringLiteral("12345")),
             qPrintable(layer.selectedText()));
  }

  void emptyImageFailsWithMessage() {
    const OcrResult result
        = OcrEngine::recognize(QImage(), {QStringLiteral("eng")});
    QVERIFY(!result.ok);
    QVERIFY(result.error.contains(QStringLiteral("Empty image")));
  }

  void retriesOnlyAnEmptyAutomaticSingleLine() {
    const auto restore
        = setTestVariable("PINPIX_TESSERACT",
                          QCoreApplication::applicationFilePath().toUtf8());
    const QStringList languages{QStringLiteral("chi_sim")};
    const QImage      line      = renderText(QStringLiteral("Hello World"));
    const auto        automatic = OcrEngine::recognize(line, languages);
    QVERIFY2(automatic.ok, qPrintable(automatic.error));
    QCOMPARE(automatic.languages, QStringLiteral("chi_sim"));
    QCOMPARE(automatic.psm, 7);
    QCOMPARE(automatic.lines, QStringList{QStringLiteral("single line")});

    const auto explicitMode = OcrEngine::recognize(line, languages, 6);
    QVERIFY(explicitMode.ok);
    QCOMPARE(explicitMode.psm, 6);
    QVERIFY(explicitMode.lines.isEmpty());

    QImage blank(line.size(), QImage::Format_RGB32);
    blank.fill(Qt::white);
    const auto empty = OcrEngine::recognize(blank, languages);
    QVERIFY(empty.ok);
    QCOMPARE(empty.psm, 3);
    QVERIFY(empty.lines.isEmpty());

    QList<OcrResult> replies;
    QObject          owner;
    OcrEngine::recognizeAsync(
        line,
        languages,
        3,
        &owner,
        [&replies](const OcrResult& result) { replies.append(result); });
    QTRY_COMPARE_WITH_TIMEOUT(replies.size(), 1, 5000);
    QCOMPARE(replies.first().psm, 7);
    QCOMPARE(replies.first().lines, automatic.lines);
  }

  void englishOnlyStillWorksWhenChineseMissing() {
    // Language resolution: explicit eng should not fail when chi_sim is missing
    QStringList languages;
    if (!OcrEngine::available(&languages, nullptr)
        || !languages.contains(QLatin1String("eng"))) {
      QSKIP("tesseract/eng not available; skipping");
    }
    const QImage    image = renderText(QStringLiteral("PinPix"), 72);
    const OcrResult result
        = OcrEngine::recognize(image, {QStringLiteral("eng")});
    QVERIFY2(result.ok, qPrintable(result.error));
    QCOMPARE(result.languages, QStringLiteral("eng"));
  }

  void asyncProbeKeepsUiResponsiveAndBoundsWork() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QFile      gate(dir.filePath(QStringLiteral("ready")));
    const auto binary
        = setTestVariable("PINPIX_TESSERACT",
                          QCoreApplication::applicationFilePath().toUtf8());
    const auto gatePath
        = setTestVariable("PINPIX_TEST_OCR_GATE", gate.fileName().toUtf8());
    const auto       line = renderText(QStringLiteral("Hello World"));
    QList<OcrResult> replies;
    int              cancelledReplies = 0;
    QObject          owner;
    auto             closing = std::make_unique<QObject>();
    const auto       receive = [&](const OcrResult& result) {
      QCOMPARE(QThread::currentThread(), owner.thread());
      replies.append(result);
    };
    OcrEngine::recognizeAsync(line, {}, 3, &owner, receive);
    OcrEngine::recognizeAsync(line,
                              {},
                              3,
                              closing.get(),
                              [&](const OcrResult&) { ++cancelledReplies; });
    OcrEngine::recognizeAsync(line, {}, 3, &owner, receive);
    // Both language probes are blocked on the file below; UI thread must
    // receive the busy error for the third item first.
    QTRY_COMPARE_WITH_TIMEOUT(replies.size(), 1, 2000);
    QVERIFY(!replies.first().ok);
    QVERIFY(replies.first().error.contains(QStringLiteral("try again")));
    closing.reset();
    QVERIFY(gate.open(QIODevice::WriteOnly));
    gate.close();
    QTRY_COMPARE_WITH_TIMEOUT(replies.size(), 2, 5000);
    QVERIFY2(replies.last().ok, qPrintable(replies.last().error));
    QCOMPARE(replies.last().languages, QStringLiteral("chi_sim"));
    QCOMPARE(replies.last().psm, 7);
    QCOMPARE(replies.last().text.trimmed(), QStringLiteral("single line"));
    QCOMPARE(cancelledReplies, 0);
  }

  void stalledRecognitionTimesOut() {
    const auto binary
        = setTestVariable("PINPIX_TESSERACT",
                          QCoreApplication::applicationFilePath().toUtf8());
    QImage small(32, 32, QImage::Format_RGB32);
    small.fill(Qt::white);
    const auto result
        = OcrEngine::recognize(small, {QStringLiteral("chi_sim")}, 8, 500);
    QVERIFY(!result.ok);
    QVERIFY2(result.error.contains(QStringLiteral("timed out")),
             qPrintable(result.error));
  }
};

int main(int argc, char** argv) {
  if (argc == 2 && qstrcmp(argv[1], "--list-langs") == 0) {
    const QString gate = qEnvironmentVariable("PINPIX_TEST_OCR_GATE");
    for (int i = 0; i < 500 && !QFile::exists(gate); ++i) {
      QThread::msleep(10);
    }
    if (!QFile::exists(gate)) { return 1; }
    std::puts("chi_sim");
    return 0;
  }
  // Mock Tesseract returning empty results except in single-line mode; real
  // CJK/English tests still invoke the system binary.
  if (argc == 7 && qstrcmp(argv[1], "-") == 0 && qstrcmp(argv[2], "-") == 0) {
    QFile input;
    if (!input.open(stdin, QIODevice::ReadOnly) || input.readAll().isEmpty()
        || qstrcmp(argv[3], "-l") != 0 || qstrcmp(argv[4], "chi_sim") != 0
        || qstrcmp(argv[5], "--psm") != 0) {
      return 1;
    }
    if (qstrcmp(argv[6], "7") == 0) { std::puts("single line"); }
    if (qstrcmp(argv[6], "8") == 0) { QThread::msleep(5000); }
    return 0;
  }
  QApplication  app(argc, argv);
  TestOcrEngine test;
  return QTest::qExec(&test, argc, argv);
}
#include "tst_ocrengine.moc"
