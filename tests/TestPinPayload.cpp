#include "pin/PinContent.h"

#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QImageReader>
#include <QMimeData>
#include <QTemporaryDir>
#include <QtEndian>
#include <QtTest>

#include <sys/stat.h>
#include <unistd.h>

namespace pinpix::pin_detail {
PinPayload readWaylandPayload(const QString& program, QString* error);
}

using namespace pinpix;

namespace {

bool save(const QString& path, const QByteArray& bytes) {
  QFile file(path);
  return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QByteArray png() {
  QImage image(31, 19, QImage::Format_ARGB32);
  image.fill(Qt::green);
  image.setText(QStringLiteral("Comment"), QStringLiteral("not an acTL chunk"));
  QBuffer buffer;
  buffer.open(QIODevice::WriteOnly);
  image.save(&buffer, "PNG");
  return buffer.data();
}

// Construct a tiny RIFF container from two independently encoded WebP frames.
QByteArray webp() {
  auto chunk = [](const QByteArray& name, const QByteArray& data) {
    QByteArray size(4, 0);
    qToLittleEndian<quint32>(data.size(), size.data());
    return name + size + data + QByteArray(data.size() % 2, 0);
  };
  QByteArray body = "WEBP";
  body += chunk("VP8X", QByteArray::fromHex("02000000070000070000"));
  body += chunk("ANIM", QByteArray(6, 0));
  for (auto color : {Qt::red, Qt::blue}) {
    QImage image(8, 8, QImage::Format_RGB32);
    image.fill(color);
    QBuffer buffer;
    if (!buffer.open(QIODevice::WriteOnly)
        || !image.save(&buffer, "WEBP", 90)) {
      return {};
    }
    const auto frame = buffer.data().mid(12);
    if (!frame.startsWith("VP8 ") && !frame.startsWith("VP8L")) { return {}; }
    body += chunk(
        "ANMF",
        QByteArray::fromHex("00000000000007000007000064000000") + frame);
  }
  return chunk("RIFF", body);
}

}  // namespace

class TestPinPayload : public QObject {
  Q_OBJECT

private slots:
  void textAndHtml() {
    QMimeData     data;
    const QString text = QStringLiteral("  中文\r\n\t原文  ");
    const QString html = QStringLiteral("<p><b>中文</b> &amp; abc</p>");
    data.setText(text);
    data.setHtml(html);
    QString error  = QStringLiteral("stale");
    auto    result = pinPayload(&data, &error);
    QVERIFY2(!result.isNull(), qPrintable(error));
    QVERIFY(error.isEmpty());
    QCOMPARE(result.text, text);
    QCOMPARE(result.html, html);
    QVERIFY(!result.color.isValid());
    QVERIFY(result.files.isEmpty());
    QVERIFY(result.animation.isEmpty());

    data.clear();
    data.setHtml(html);
    result = pinPayload(&data, &error);
    QVERIFY2(!result.isNull(), qPrintable(error));
    QCOMPARE(result.html, html);
    QVERIFY(result.text.contains(QStringLiteral("中文")));
    QVERIFY(result.text.contains(QStringLiteral("& abc")));
    QVERIFY(!result.text.contains(u'<'));
    QVERIFY(pinContent(&data).isNull());
    data.setHtml(QString(65537, u'x'));
    QVERIFY(pinPayload(&data).isNull());
    data.setText(text);
    result = pinPayload(&data);
    QCOMPARE(result.text, text);
    QVERIFY(result.html.isEmpty());
    data.clear();
    data.setText(QString(16385, u'x'));
    QVERIFY(pinPayload(&data).isNull());
    data.clear();
    data.setData(QStringLiteral("UTF8_STRING"), text.toUtf8());
    data.setData(QStringLiteral("Text/Html; charset=UTF-8"), html.toUtf8());
    result = pinPayload(&data);
    QCOMPARE(result.text, text);
    QCOMPARE(result.html, html);
    QVERIFY(pinPayload(nullptr).isNull());
  }

  void css() {
    QMimeData  data;
    const auto check = [&](const QString& input, QColor color) {
      data.setText(input);
      const auto result = pinPayload(&data);
      QVERIFY(!result.isNull());
      QCOMPARE(result.text, input);
      QCOMPARE(result.color, color);
    };
    check(QStringLiteral(" #a3f8 \n"), QColor(170, 51, 255, 136));
    check(QStringLiteral("#aa33ff88"), QColor(170, 51, 255, 136));
    check(QStringLiteral("RGB(255, 0, 127)"), QColor(255, 0, 127));
    check(QStringLiteral("rgba(100%, 0%, 50%, .5)"), QColor(255, 0, 128, 128));
    check(QStringLiteral("rgb(255 12 25 / 20%)"), QColor(255, 12, 25, 51));
    check(QStringLiteral("hsl(120deg, 100%, 50%)"), QColor(Qt::green));
    check(QStringLiteral("hsl(-120 100% 50% / .5)"), QColor(0, 0, 255, 128));
    check(QStringLiteral("hsla(.5turn,100%,50%,1)"), QColor(Qt::cyan));
    for (const auto* bad : {"rgb(256,1,2)",
                            "rgba(3,2,1,2)",
                            "hsl(nan, 50%, 50%)",
                            "hsl(30,50,50)",
                            "rgb(0 0 0 1)",
                            "rgb(1e999,2,3)",
                            "#12xy"}) {
      check(QString::fromLatin1(bad), QColor());
    }
    data.clear();
    data.setColorData(QColor(0, 12, 19, 20));
    QCOMPARE(pinPayload(&data).color, QColor(0, 12, 19, 20));
  }

  void filesAndImages() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto photo = dir.filePath(QStringLiteral("空 格 #1.png"));
    const auto note  = dir.filePath(QStringLiteral("记录.txt"));
    QVERIFY(save(photo, png()));
    QVERIFY(save(note, "private content"));
    const auto single = localPinPayload(photo);
    QCOMPARE(single.preview.size(), QSize(31, 19));
    QVERIFY(single.animation.isEmpty());
    QVERIFY(single.files.isEmpty());
    auto result = localPinPayload(note);
    QVERIFY(!result.isNull());
    QVERIFY(result.text.isEmpty());
    QCOMPARE(result.files, QList<QUrl>{QUrl::fromLocalFile(note)});

    QMimeData         data;
    const QList<QUrl> files{QUrl::fromLocalFile(photo),
                            QUrl::fromLocalFile(note)};
    data.setUrls(files);
    data.setText(QStringLiteral("fallback"));
    result = pinPayload(&data);
    QVERIFY(!result.isNull());
    QCOMPARE(result.files, files);
    QVERIFY(result.text.isEmpty());
    QVERIFY(pinContent(&data).isNull());
    QMimeData raw;
    raw.setData(QStringLiteral("Text/URI-List"),
                "# header\r\n" + files.at(0).toEncoded() + "\r\n"
                    + files.at(1).toEncoded() + "\r\n");
    QCOMPARE(pinPayload(&raw).files, files);
    data.setUrls(QList<QUrl>(64, files.last()));
    QCOMPARE(pinPayload(&data).files.size(), 64);
    data.setUrls(QList<QUrl>(65, files.last()));
    QVERIFY(pinPayload(&data).isNull());
    data.setUrls(
        {files.last(), QUrl(QStringLiteral("https://example.invalid/a"))});
    QVERIFY(pinPayload(&data).isNull());
    data.setUrls({files.first()});
    QVERIFY(save(photo, "truncated"));
    QVERIFY(pinPayload(&data).isNull());
    QVERIFY(localPinPayload(photo).isNull());
    QVERIFY(localPinPayload(dir.path()).isNull());
  }

  void unsafeFiles() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto image      = dir.filePath("good.png");
    const auto link       = dir.filePath("link.png");
    const auto folderLink = dir.filePath("other");
    const auto fifo       = dir.filePath("pipe.png");
    QVERIFY(save(image, png()));
    QVERIFY(::symlink(QFile::encodeName(image).constData(),
                      QFile::encodeName(link).constData())
            == 0);
    QVERIFY(::symlink(QFile::encodeName(dir.path()).constData(),
                      QFile::encodeName(folderLink).constData())
            == 0);
    QVERIFY(::mkfifo(QFile::encodeName(fifo).constData(), 0600) == 0);
    for (const auto& path :
         {link, folderLink + QStringLiteral("/good.png"), fifo}) {
      QString error;
      QVERIFY(localPinPayload(path, &error).isNull());
      QVERIFY(!error.isEmpty());
      QMimeData data;
      data.setUrls({QUrl::fromLocalFile(image), QUrl::fromLocalFile(path)});
      QVERIFY(pinPayload(&data).isNull());
    }
  }

  void animations_data() {
    QTest::addColumn<QString>("mime");
    QTest::addColumn<QByteArray>("bytes");
    QTest::newRow("gif") << QStringLiteral("image/gif")
                         << QByteArray::fromHex(
                                "47494638396101000100800000000000ffffff2c000000"
                                "00010001000002024401003b");
    // 1x1 red/blue APNG with two 100 ms frames.
    QTest::newRow("apng")
        << QStringLiteral("image/apng")
        << QByteArray::fromHex(
               "89504e470d0a1a0a0000000d49484452000000010000000108060000001f15c"
               "489"
               "000000086163544c0000000200000000f38d93700000001a6663544c0000000"
               "0"
               "000000010000000100000000000000000001000a00005a7f30d00000000d494"
               "44154"
               "789c63f8cfc0f01f00050001ff89993d1d0000001a6663544c0000000100000"
               "001"
               "0000000100000000000000000001000a0000c10cda040000001166644154000"
               "00002"
               "789c636060f8ff1f00030201fff57ba5d70000000049454e44ae426082");
    QTest::newRow("webp") << QStringLiteral("image/webp") << webp();
  }

  void animations() {
    QFETCH(QString, mime);
    QFETCH(QByteArray, bytes);
    if (mime == QLatin1String("image/webp")
        && (bytes.isEmpty()
            || !QImageReader::supportedImageFormats().contains("webp"))) {
      QSKIP("WebP codec unavailable");
    }
    QMimeData data;
    data.setText(QStringLiteral("irrelevant"));
    data.setData(QStringLiteral("image/png"), png());
    data.setData(mime, bytes);
    QString error;
    auto    result = pinPayload(&data, &error);
    QVERIFY2(!result.isNull(), qPrintable(error));
    QCOMPARE(result.animationMime, mime);
    QCOMPARE(result.animation, bytes);
    QVERIFY(result.text.isEmpty());
    if (mime == QLatin1String("image/apng")) {
      data.clear();
      data.setData(QStringLiteral("image/png"), bytes);
      QCOMPARE(pinPayload(&data).animationMime, mime);
    }
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto path = dir.filePath(QStringLiteral("anim.") + mime.mid(6));
    QVERIFY(save(path, bytes));
    QCOMPARE(localPinPayload(path).animation, bytes);
  }

  void waylandUsesOneRepresentation() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QFile fake(dir.filePath("fake"));
    QVERIFY(save(fake.fileName(),
                 "#!/bin/sh\n"
                 "if [ \"$1\" = '--list-types' ]; then printf "
                 "'text/plain\\ntext/html; charset=UTF-8\\n'; exit; fi\n"
                 "printf '1' >> \"$0.calls\"\n"
                 "[ \"$3\" = 'text/html; charset=UTF-8' ] || exit 1\n"
                 "printf '<b>original</b>'\n"));
    QVERIFY(fake.setPermissions(QFile::ReadOwner | QFile::WriteOwner
                                | QFile::ExeOwner));
    QString    error;
    const auto result = pin_detail::readWaylandPayload(fake.fileName(), &error);
    QVERIFY2(!result.isNull(), qPrintable(error));
    QCOMPARE(result.text.trimmed(), QStringLiteral("original"));
    QCOMPARE(result.html, QStringLiteral("<b>original</b>"));
    QCOMPARE(QFile(dir.filePath("fake.calls")).size(), 1);
  }
};

QTEST_MAIN(TestPinPayload)
#include "TestPinPayload.moc"
