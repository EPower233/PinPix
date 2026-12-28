#include "pin/PinContent.h"

#include <QBuffer>
#include <QFile>
#include <QMimeData>
#include <QPixmap>
#include <QTemporaryDir>
#include <QUrl>
#include <QtTest>

namespace pinpix::pin_detail {
QImage readWayland(const QString& program, QString* error);
}

using namespace pinpix;

class TestPinContent : public QObject {
  Q_OBJECT

private slots:
  void nativeImageAndPixmap() {
    QImage image(12, 6, QImage::Format_RGB32);
    image.fill(Qt::blue);
    QMimeData data;
    data.setImageData(image);
    data.setText(QStringLiteral("#fff"));
    data.setUrls({QUrl(QStringLiteral("https://example.invalid/a.png"))});
    QString error = QStringLiteral("old error");
    QCOMPARE(pinContent(&data, &error), image);
    QVERIFY(error.isEmpty());
    data.setImageData(QPixmap::fromImage(image));
    QCOMPARE(pinContent(&data).pixelColor(0, 0), QColor(Qt::blue));
  }

  void encodedImage() {
    QImage image(6, 3, QImage::Format_ARGB32);
    image.fill(QColor(10, 20, 30, 40));
    QBuffer buffer;
    QVERIFY(buffer.open(QIODevice::WriteOnly));
    QVERIFY(image.save(&buffer, "PNG"));
    QMimeData data;
    data.setData(QStringLiteral("image/png"), buffer.data());
    data.setText(QStringLiteral("fallback"));
    const QImage result = pinContent(&data);
    QCOMPARE(result.size(), image.size());
    QCOMPARE(result.pixelColor(0, 0), image.pixelColor(0, 0));
    data.setData(QStringLiteral("image/png"), QByteArray("not a PNG"));
    QString error;
    QVERIFY(pinContent(&data, &error).isNull());
    QVERIFY(!error.isEmpty());
  }

  void oneLocalImage() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("有 空格 #1.png"));
    QImage        image(9, 11, QImage::Format_RGB32);
    image.fill(Qt::green);
    QVERIFY(image.save(path));
    QMimeData  data;
    const QUrl url = QUrl::fromLocalFile(path);
    data.setData(QStringLiteral("text/uri-list"), url.toEncoded() + "\r\n");
    data.setText(QStringLiteral("filename"));
    QCOMPARE(pinContent(&data).size(), image.size());
    data.setUrls({url, url});
    QVERIFY(pinContent(&data).isNull());
    data.setUrls({QUrl::fromLocalFile(dir.path())});
    QVERIFY(pinContent(&data).isNull());
    data.setUrls({url});
    QVERIFY(QFile::remove(path));
    QVERIFY(pinContent(&data).isNull());
  }

  void rejectUrls() {
    for (const char* url : {"https://example.invalid/a.png",
                            "file://example.invalid/a.png",
                            "file:relative.png",
                            "file:////example.invalid/a.png",
                            "file:///example.png?x",
                            "file:///tmp/a%00.png",
                            "data:,test"}) {
      QMimeData data;
      data.setUrls({QUrl(QString::fromLatin1(url))});
      QString error;
      QVERIFY(pinContent(&data, &error).isNull());
      QVERIFY2(error.contains(QStringLiteral("link")), url);
    }
  }

  void plainText() {
    QMimeData data;
    data.setText(QStringLiteral("你好，PinPix"));
    const QImage one = pinContent(&data);
    QVERIFY(!one.isNull());
    QMimeData utf8;
    utf8.setData(QStringLiteral("text/plain;charset=UTF-8"),
                 data.text().toUtf8());
    QCOMPARE(pinContent(&utf8), one);
    data.setText(QStringLiteral("你好，PinPix\r\n\r\n第二段"));
    QVERIFY(pinContent(&data).height() > one.height() * 1.5);
    data.setText(QString(240, QLatin1Char('W')));
    const QImage wrapped = pinContent(&data);
    QVERIFY(wrapped.height() > one.height());
    QVERIFY(wrapped.width() <= 730);
    data.setText(QStringLiteral("https://example.invalid/image.png"));
    QVERIFY(!pinContent(&data).isNull());
  }

  void colorCard() {
    QMimeData data;
    data.setText(QStringLiteral("  #a3F\n"));
    const QImage color = pinContent(&data);
    QVERIFY(!color.isNull());
    QCOMPARE(color.pixelColor(10, 10), QColor(170, 51, 255));
    data.setText(QStringLiteral("#Aa33ff"));
    QCOMPARE(pinContent(&data), color);
    data.setText(QStringLiteral("#a3f8"));
    const QImage alpha = pinContent(&data);
    QVERIFY(alpha.pixelColor(4, 4) != alpha.pixelColor(16, 4));
    data.setText(QStringLiteral("#aa33ff88"));
    QCOMPARE(pinContent(&data), alpha);
    data.setText(QStringLiteral("#ggg"));
    QVERIFY(pinContent(&data).size() != color.size());
  }

  void rejectEmptyAndOversize() {
    QString error;
    QVERIFY(pinContent(nullptr, &error).isNull());
    QVERIFY(!error.isEmpty());
    QMimeData data;
    QVERIFY(pinContent(&data).isNull());
    data.setHtml(QStringLiteral("<img src='https://example.invalid/a.png'>"));
    QVERIFY(pinContent(&data).isNull());
    data.setText(QStringLiteral("\r\n   \t"));
    QVERIFY(pinContent(&data).isNull());
    data.setText(QString(16385, QLatin1Char('x')));
    QVERIFY(pinContent(&data).isNull());
    data.setText(QStringLiteral("x\n").repeated(1000));
    QVERIFY(pinContent(&data).isNull());
    data.setImageData(QImage(32769, 1, QImage::Format_RGB32));
    QVERIFY(pinContent(&data).isNull());
  }

  void mockWayland_data() {
    QTest::addColumn<QByteArray>("body");
    QTest::addColumn<QString>("expectedError");
    QTest::newRow("utf8") << QByteArray(
        "if [ \"$1\" = '--list-types' ]; then printf "
        "'text/plain\\ntext/plain;charset=UTF-8\\n'; exit 0; fi\n"
        "[ \"$1\" = '--no-newline' ] && [ \"$2\" = '--type' ] && "
        "[ \"$3\" = 'text/plain;charset=UTF-8' ] || exit 2\n"
        "printf '#123456'\n")
                          << QString();
    QTest::newRow("raster-priority") << QByteArray(
        "if [ \"$1\" = '--list-types' ]; then printf "
        "'text/plain\\nimage/png\\n'; exit 0; fi\n"
        "[ \"$3\" = 'image/png' ] || exit 2\nprintf 'bad png'\n")
                                     << QStringLiteral("image format");
    QTest::newRow("exit-error")
        << QByteArray("exit 1\n") << QStringLiteral("Failed to read");
    QTest::newRow("oversize")
        << QByteArray("exec /usr/bin/head -c 70000 /dev/zero\n")
        << QStringLiteral("too large");
    QTest::newRow("timeout")
        << QByteArray("exec /bin/sleep 8\n") << QStringLiteral("Timed out");
  }

  void mockWayland() {
    QFETCH(QByteArray, body);
    QFETCH(QString, expectedError);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QFile fake(dir.filePath(QStringLiteral("wl-paste")));
    QVERIFY(fake.open(QIODevice::WriteOnly));
    const QByteArray script = QByteArray("#!/bin/sh\n") + body;
    QCOMPARE(fake.write(script), script.size());
    fake.close();
    QVERIFY(fake.setPermissions(QFile::ReadOwner | QFile::WriteOwner
                                | QFile::ExeOwner));
    QString      error;
    const QImage result = pin_detail::readWayland(fake.fileName(), &error);
    if (expectedError.isEmpty()) {
      QVERIFY2(!result.isNull(), qPrintable(error));
      QCOMPARE(result.pixelColor(10, 10), QColor(0x12, 0x34, 0x56));
    } else {
      QVERIFY(result.isNull());
      QVERIFY2(error.contains(expectedError), qPrintable(error));
    }
  }
};

QTEST_MAIN(TestPinContent)
#include "TestPinContent.moc"
