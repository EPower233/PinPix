#include <ZXing/BitMatrix.h>
#include <ZXing/MultiFormatWriter.h>
#include <QPainter>
#include <QtTest>
#include "ocr/QrReader.h"
#include "pin/PinWindow.h"

using namespace pinpix;

class TestQrReader : public QObject {
  Q_OBJECT
  static QImage code(const QString& value) {
    ZXing::MultiFormatWriter writer(ZXing::BarcodeFormat::QRCode);
    writer.setEncoding(ZXing::CharacterSet::UTF8).setMargin(4);
    const auto bits = writer.encode(value.toStdWString(), 251, 251);
    QImage     im(bits.width(), bits.height(), QImage::Format_Grayscale8);
    for (int y = 0; y < im.height(); ++y) {
      for (int x = 0; x < im.width(); ++x) {
        im.scanLine(y)[x] = bits.get(x, y) ? 0 : 255;
      }
    }
    return im;
  }
private slots:
  void textAndStride() {
    const QString text
        = QStringLiteral("贴图测试\nhttps://example.invalid/?v=<b>hello</b>");
    const QImage im = code(text);
    QVERIFY(im.bytesPerLine() > im.width());
    QCOMPARE(decodeQr(im).texts, QStringList{text});
    QImage rotated = im.transformed(QTransform().rotate(90));
    rotated.invertPixels();
    QCOMPARE(decodeQr(rotated).texts, QStringList{text});
    const auto large = im.scaledToWidth(4200, Qt::FastTransformation);
    QCOMPARE(decodeQr(large).texts, QStringList{text});
  }
  void multiple() {
    QImage im(800, 320, QImage::Format_ARGB32_Premultiplied);
    im.fill(Qt::transparent);
    {
      QPainter p(&im);
      p.drawImage(0, 10, code("first"));
      p.drawImage(268, 10, code("second"));
      p.drawImage(536, 10, code("first"));
    }
    auto result = decodeQr(im);
    result.texts.sort();
    QCOMPARE(result.texts, QStringList({"first", "second"}));
  }
  void emptyOrBlank() {
    QVERIFY(!decodeQr({}).error.isEmpty());
    QImage blank(401, 233, QImage::Format_RGB32);
    blank.fill(Qt::white);
    QVERIFY(decodeQr(blank).texts.isEmpty());
    QVERIFY(!decodeQr(blank).error.isEmpty());
  }
  void pinKeyboard() {
    PinWindow  pin(code("pin"), QPoint(30, 40));
    QSignalSpy requests(&pin, &PinWindow::qrRequested);
    QTest::keyClick(&pin, Qt::Key_Q);
    QCOMPARE(requests.count(), 1);
    QCOMPARE(decodeQr(requests.first().first().value<QImage>()).texts,
             QStringList{"pin"});
  }
};
QTEST_MAIN(TestQrReader)
#include "TestQrReader.moc"
