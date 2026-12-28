#include "pin/AnimatedPin.h"

#include <QImageReader>
#include <QtEndian>
#include <QtTest>

using pinpix::AnimatedPin;

namespace {

// 1x1, global color table: red, green, blue, white. Each frame's LZW stream has
// only clear, index, and EOI.
QByteArray gif(int count = 3, int hundredths = 10) {
  QByteArray bytes = QByteArray::fromHex(
      "47494638396101000100810000ff000000ff000000ffffffff");
  for (int i = 0; i < count; ++i) {
    bytes += QByteArray::fromHex("21f90404");
    bytes += char(hundredths & 255);
    bytes += char(hundredths >> 8);
    bytes += QByteArray::fromHex("00002c0000000001000100000202");
    bytes += char(0x44 | ((i % 3) << 3));
    bytes += QByteArray::fromHex("0100");
  }
  bytes += char(0x3b);
  return bytes;
}

// Two synthetic solid-color animations encoded with libwebp_anim and apng, 2x2
// per frame, 200 ms.
QByteArray webp() {
  return QByteArray::fromHex(
      "524946468400000057454250565038580a00000002000000010000010000414e494d0600"
      "0000ffffffff0000"
      "414e4d4628000000000000000000010000010000c80000025650384c0f0000002f014000"
      "000710fd8ffe0722"
      "a2ff0100414e4d4628000000000000000000010000010000c80000005650384c0f000000"
      "2f014000000710d1"
      "fffe0722a2ff0100");
}

QByteArray apng() {
  return QByteArray::fromHex(
      "89504e470d0a1a0a0000000d494844520000000200000002080600000072b60d24000000"
      "0970485973000000"
      "00000000010084791773000000086163544c0000000200000000f38d93700000001a6663"
      "544c000000000000"
      "0002000000020000000000000000000100050000e3089b3d0000001549444154789c63fc"
      "cfc0f09f81818181"
      "05448030001f29020423e52daf0000001a6663544c000000010000000200000002000000"
      "0000000000000100"
      "050000787b71e9000000196664415400000002789c636460f8ff9f818181810544803000"
      "1d2b02046dd6f988"
      "0000000049454e44ae426082");
}

QByteArray be32(quint32 value) {
  QByteArray out(4, Qt::Uninitialized);
  qToBigEndian(value, out.data());
  return out;
}

QByteArray chunk(const QByteArray& name, const QByteArray& body) {
  const auto raw = name + body;
  quint32    crc = 0xffffffffu;
  for (const char byte : raw) {
    crc ^= quint8(byte);
    for (int bit = 0; bit < 8; ++bit) {
      crc = (crc & 1) ? (crc >> 1) ^ 0xedb88320u : crc >> 1;
    }
  }
  return be32(body.size()) + raw + be32(~crc);
}

QByteArray pngStart(int width, int frames, bool indexed = false) {
  const auto header
      = be32(width) + be32(1)
        + QByteArray::fromHex(indexed ? "0103000000" : "0806000000");
  return QByteArray::fromHex("89504e470d0a1a0a") + chunk("IHDR", header)
         + chunk("acTL", be32(frames) + be32(0));
}

QByteArray control(int sequence, int width, int x, int dispose, int blend) {
  const auto body = be32(sequence) + be32(width) + be32(1) + be32(x) + be32(0)
                    + QByteArray::fromHex("000a0000") + char(dispose)
                    + char(blend);
  return chunk("fcTL", body);
}

QByteArray row(const QByteArray& pixels) {
  // Single PNG scanline, filter 0. Strip the 4-byte Qt length header prepended
  // by qCompress.
  return qCompress(QByteArray(1, '\0') + pixels).sliced(4);
}

QByteArray partialFrames(int firstDispose = 0) {
  const auto green = QByteArray::fromHex("00ff00ff");
  QByteArray data  = pngStart(3, 5);
  data += chunk("IDAT",
                row(green.repeated(
                    3)));  // Cover image is excluded from animation playback
  data += control(0, 2, 0, firstDispose, 0);
  const auto red = row(QByteArray::fromHex("ff0000ff").repeated(2));
  data += chunk("fdAT", be32(1) + red.first(4));
  data += chunk("fdAT", be32(2) + red.sliced(4));
  data += control(3, 1, 0, 2, 1);  // Semi-transparent blue overlay then restore
  data += chunk("fdAT", be32(4) + row(QByteArray::fromHex("0000ff80")));
  data += control(5, 1, 1, 1, 0);  // Green overlay then clear region
  data += chunk("fdAT", be32(6) + row(green));
  data += control(7, 1, 2, 0, 1);
  data += chunk("fdAT", be32(8) + row(QByteArray::fromHex("ffff00ff")));
  data += control(
      9,
      1,
      0,
      0,
      0);  // Fully transparent SOURCE blend should also clear previous pixels
  data += chunk("fdAT", be32(10) + row(QByteArray(4, '\0')));
  return data + chunk("IEND", {});
}

}  // namespace

class TestAnimatedPin : public QObject {
  Q_OBJECT

private slots:
  void firstFrameAndStepping() {
    AnimatedPin player;
    QSignalSpy  changes(&player, &AnimatedPin::frameChanged);
    QSignalSpy  errors(&player, &AnimatedPin::failed);
    QString     error;
    QByteArray  data = gif();
    QVERIFY2(player.open(QByteArray::fromRawData(data.constData(), data.size()),
                         &error),
             qPrintable(error));
    data.fill(0);
    QVERIFY(error.isEmpty());
    QCOMPARE(player.frameCount(), 3);
    QCOMPARE(player.frameIndex(), 0);
    QCOMPARE(player.speed(), 100);
    QVERIFY(!player.paused());
    QCOMPARE(changes.count(), 1);
    const QImage first = player.frame();
    QCOMPARE(first.pixelColor(0, 0), QColor(Qt::red));
    player.step(-1);
    QVERIFY(player.paused());
    QTRY_COMPARE(player.frameIndex(), 2);
    QCOMPARE(player.frame().pixelColor(0, 0), QColor(Qt::blue));
    player.step(1);
    QTRY_COMPARE(player.frameIndex(), 0);
    QCOMPARE(player.frame(), first);
    player.step(1);
    QTRY_COMPARE(player.frameIndex(), 1);
    QCOMPARE(player.frame().pixelColor(0, 0), QColor(Qt::green));
    player.step(0);
    QTest::qWait(150);
    QCOMPARE(player.frameIndex(), 1);
    QCOMPARE(changes.count(), 4);
    QCOMPARE(errors.count(), 0);
    QCOMPARE(first.pixelColor(0, 0), QColor(Qt::red));
  }

  void speedPauseVisibilityAndLoop() {
    AnimatedPin  player;
    QVector<int> indexes;
    connect(&player, &AnimatedPin::frameChanged, this, [&] {
      indexes.append(player.frameIndex());
      if (indexes.size() == 5) { player.setPaused(true); }
    });
    player.setVisible(false);
    QVERIFY(player.open(gif(3, 8)));
    QVERIFY(!player.paused());
    QTest::qWait(120);
    QCOMPARE(indexes.size(), 1);
    player.setSpeed(-1);
    QCOMPARE(player.speed(), 10);
    player.setVisible(true);
    QTest::qWait(140);
    QCOMPARE(indexes.size(), 1);
    player.setSpeed(999);
    QCOMPARE(player.speed(), 800);
    QTRY_COMPARE_WITH_TIMEOUT(indexes.size(), 5, 1500);
    QCOMPARE(indexes, QVector<int>({0, 1, 2, 0, 1}));
    QVERIFY(player.paused());
    player.setVisible(false);
    player.setVisible(true);
    player.setSpeed(150);
    QTest::qWait(120);
    QCOMPARE(indexes.size(), 5);
    player.setPaused(false);
    QTRY_VERIFY(indexes.size() > 5);
    player.setVisible(false);
    const auto hidden = indexes.size();
    QTest::qWait(120);
    QCOMPARE(indexes.size(), hidden);
    player.setVisible(true);
    QTRY_VERIFY(indexes.size() > hidden);
  }

  void seekBeyondCacheAndReopen() {
    AnimatedPin player;
    QString     error;
    auto        bytes = gif(80);
    QVERIFY2(
        player.open(QByteArray::fromRawData(bytes.constData(), bytes.size()),
                    &error),
        qPrintable(error));
    bytes.fill(0);
    player.step(-1);
    QTRY_COMPARE(player.frameIndex(), 79);
    QCOMPARE(player.frame().pixelColor(0, 0), QColor(Qt::green));
    for (int i = 0; i < 35; ++i) { player.step(-1); }
    QTRY_COMPARE(player.frameIndex(), 44);
    QCOMPARE(player.frame().pixelColor(0, 0), QColor(Qt::blue));
    for (int i = 0; i < 36; ++i) { player.step(1); }
    QTRY_COMPARE(player.frameIndex(), 0);
    QCOMPARE(player.frame().pixelColor(0, 0), QColor(Qt::red));

    player.step(-1);
    QVERIFY(player.open(gif(2, 200)));
    player.setPaused(true);
    QTest::qWait(50);
    QCOMPARE(player.frameIndex(), 0);
    QCOMPARE(player.frameCount(), 2);
    QSignalSpy updates(&player, &AnimatedPin::frameChanged);
    player.step(1);
    player.stop();
    player.stop();
    const int count = updates.count();
    QTest::qWait(50);
    QCOMPARE(updates.count(), count);
    QVERIFY(player.frame().isNull());
    QVERIFY(player.paused());
    QCOMPARE(player.frameIndex(), -1);
    QCOMPARE(player.frameCount(), 0);
  }

  void rejectInvalidOrOversized() {
    AnimatedPin player;
    QSignalSpy  errors(&player, &AnimatedPin::failed);
    QSignalSpy  frames(&player, &AnimatedPin::frameChanged);
    auto        oversized = gif();
    oversized.replace(6, 4, QByteArray::fromHex("00100010"));  // 4096²
    auto wide = gif();
    wide.replace(6, 2, QByteArray::fromHex("0110"));
    auto badRect                                 = gif();
    badRect[badRect.lastIndexOf(char(0x2c)) + 5] = 2;
    auto webpLength                              = webp();
    webpLength.replace(48, 4, QByteArray::fromHex("ffffffff"));
    auto pngLength = apng();
    pngLength.replace(33, 4, QByteArray::fromHex("ffffffff"));
    const QList<QByteArray> invalid{
        {},
        "broken",
        "https://invalid.example/a.gif",
        "<svg/>",
        gif(1),
        gif().chopped(1),
        gif().first(25),
        gif(4097),
        wide,
        oversized,
        badRect,
        webpLength,
        pngLength,
        QByteArray(64 * 1024 * 1024 + 1, Qt::Uninitialized)};
    for (const auto& input : invalid) {
      QString error;
      QVERIFY(!player.open(input, &error));
      QVERIFY(!error.isEmpty());
      QVERIFY(player.frame().isNull());
      QCOMPARE(player.frameCount(), 0);
      QCOMPARE(errors.count(), 1);
      QCOMPARE(errors.takeFirst().first().toString(), error);
    }
    QCOMPARE(frames.count(), 0);
  }

  void animatedWebP() {
    if (!QImageReader::supportedImageFormats().contains("webp")) {
      QSKIP("Qt WebP plugin unavailable");
    }
    AnimatedPin player;
    QString     error;
    QVERIFY2(player.open(webp(), &error), qPrintable(error));
    QCOMPARE(player.frameCount(), 2);
    QCOMPARE(player.frame().pixelColor(0, 0), QColor(Qt::red));
    player.step(1);
    QTRY_COMPARE(player.frameIndex(), 1);
    QCOMPARE(player.frame().pixelColor(1, 1), QColor(Qt::blue));
  }

  void damagedSecondFrame() {
    if (!QImageReader::supportedImageFormats().contains("webp")) {
      QSKIP("Qt WebP plugin unavailable");
    }
    // Keep frame 2's VP8L header and chunk size, corrupt compressed pixels.
    // Different plugin versions may reject early while reading metadata or
    // report an error when pre-decoding frame 2.
    auto       bytes = webp();
    const auto start = bytes.lastIndexOf("VP8L") + 8 + 5;
    bytes.replace(start, 10, QByteArray(10, char(0xff)));
    AnimatedPin player;
    QSignalSpy  errors(&player, &AnimatedPin::failed);
    QSignalSpy  frames(&player, &AnimatedPin::frameChanged);
    if (player.open(bytes)) { QCOMPARE(player.frameIndex(), 0); }
    QTRY_COMPARE(errors.count(), 1);
    QVERIFY(frames.count() <= 1);
    QCOMPARE(player.frameCount(), 0);
    QVERIFY(player.frame().isNull());
    QVERIFY(player.paused());
  }

  void stopFromFrameHandler() {
    AnimatedPin     player;
    QVector<QColor> received;
    connect(&player,
            &AnimatedPin::frameChanged,
            this,
            [&](const QImage& pixels) {
              if (player.frameIndex() == 1) { player.stop(); }
              received.append(pixels.pixelColor(0, 0));
            });
    QVERIFY(player.open(gif(3, 3)));
    QTRY_COMPARE(received.size(), 2);
    QCOMPARE(received.first(), QColor(Qt::red));
    QCOMPARE(received.last(), QColor(Qt::green));
    QCOMPARE(player.frameIndex(), -1);
    QTest::qWait(80);
    QCOMPARE(received.size(), 2);
  }

  void apngUsingStaticPng() {
    AnimatedPin player;
    QString     error;
    QVERIFY2(player.open(apng(), &error), qPrintable(error));
    QCOMPARE(player.frameCount(), 2);
    QCOMPARE(player.frame().pixelColor(0, 0), QColor(Qt::red));
    player.step(1);
    QTRY_COMPARE(player.frameIndex(), 1);
    QCOMPARE(player.frame().pixelColor(1, 1), QColor(Qt::blue));
    player.step(-1);
    QTRY_COMPARE(player.frameIndex(), 0);
    QCOMPARE(player.frame().pixelColor(1, 1), QColor(Qt::red));
  }

  void apngPartialBlendAndDisposal() {
    AnimatedPin player;
    QString     error;
    QVERIFY2(player.open(partialFrames(), &error), qPrintable(error));
    QCOMPARE(player.frameCount(), 5);
    const auto first = player.frame();
    QCOMPARE(first.size(), QSize(3, 1));
    QCOMPARE(first.pixelColor(0, 0), QColor(Qt::red));
    QCOMPARE(first.pixelColor(1, 0), QColor(Qt::red));
    QCOMPARE(first.pixelColor(2, 0).alpha(), 0);
    player.step(1);
    QTRY_COMPARE(player.frameIndex(), 1);
    const auto blended = player.frame().pixelColor(0, 0);
    QCOMPARE(blended.alpha(), 255);
    QVERIFY(qAbs(blended.red() - 127) <= 1 && qAbs(blended.blue() - 128) <= 1);
    QCOMPARE(blended.green(), 0);
    player.step(1);
    QTRY_COMPARE(player.frameIndex(), 2);
    QCOMPARE(player.frame().pixelColor(0, 0), QColor(Qt::red));
    QCOMPARE(player.frame().pixelColor(1, 0), QColor(Qt::green));
    player.step(1);
    QTRY_COMPARE(player.frameIndex(), 3);
    QCOMPARE(player.frame().pixelColor(0, 0), QColor(Qt::red));
    QCOMPARE(player.frame().pixelColor(1, 0).alpha(), 0);
    QCOMPARE(player.frame().pixelColor(2, 0), QColor(Qt::yellow));
    player.step(1);
    QTRY_COMPARE(player.frameIndex(), 4);
    QCOMPARE(player.frame().pixelColor(0, 0).alpha(), 0);
    QCOMPARE(player.frame().pixelColor(2, 0), QColor(Qt::yellow));
    player.step(1);
    QTRY_COMPARE(player.frameIndex(), 0);
    QCOMPARE(player.frame(), first);

    QVERIFY2(player.open(partialFrames(2), &error), qPrintable(error));
    player.step(1);
    QTRY_COMPARE(player.frameIndex(), 1);
    QCOMPARE(player.frame().pixelColor(0, 0).alpha(), 128);
    QCOMPARE(player.frame().pixelColor(1, 0).alpha(), 0);
  }

  void apngIndexedTransparency() {
    QByteArray bytes = pngStart(2, 2, true);
    bytes += chunk("PLTE", QByteArray::fromHex("ff000000ff00"));
    bytes += chunk("tRNS", QByteArray::fromHex("ff00"));
    bytes += control(0, 2, 0, 0, 0);
    const auto first = row(QByteArray::fromHex("40"));
    bytes += chunk("IDAT", first.first(3)) + chunk("IDAT", first.sliced(3));
    bytes += control(1, 2, 0, 0, 0);
    bytes += chunk("fdAT", be32(2) + row(QByteArray::fromHex("80")));
    bytes += chunk("IEND", {});
    AnimatedPin player;
    QString     error;
    QVERIFY2(player.open(bytes, &error), qPrintable(error));
    QCOMPARE(player.frame().pixelColor(0, 0), QColor(Qt::red));
    QCOMPARE(player.frame().pixelColor(1, 0).alpha(), 0);
    player.step(1);
    QTRY_COMPARE(player.frameIndex(), 1);
    QCOMPARE(player.frame().pixelColor(0, 0).alpha(), 0);
    QCOMPARE(player.frame().pixelColor(1, 0), QColor(Qt::red));
  }

  void apngRestartsFromTransparentCanvasAfterCacheMiss() {
    auto bytes = pngStart(2, 16);
    bytes += chunk("IDAT", row(QByteArray(8, char(0xff))));
    for (int i = 0; i < 16; ++i) {
      const auto pixel = QByteArray::fromHex(i ? "00ff00ff" : "ff0000ff");
      bytes += control(i * 2, 1, i ? 1 : 0, 0, 0);
      bytes += chunk("fdAT", be32(i * 2 + 1) + row(pixel));
    }
    bytes += chunk("IEND", {});
    AnimatedPin player;
    QVERIFY(player.open(bytes));
    player.step(-1);
    QTRY_COMPARE(player.frameIndex(), 15);
    QCOMPARE(player.frame().pixelColor(0, 0), QColor(Qt::red));
    QCOMPARE(player.frame().pixelColor(1, 0), QColor(Qt::green));
    player.step(1);
    QTRY_COMPARE(player.frameIndex(), 0);
    QCOMPARE(player.frame().pixelColor(0, 0), QColor(Qt::red));
    QCOMPARE(player.frame().pixelColor(1, 0).alpha(), 0);
  }

  void apngRejectBadContainer() {
    const auto good = partialFrames();
    const auto replace
        = [&](const QByteArray& oldPart, const QByteArray& newPart) {
            auto bytes = good;
            bytes.replace(oldPart, newPart);
            return bytes;
          };
    const auto first     = control(0, 2, 0, 0, 0);
    const auto last      = control(9, 1, 0, 0, 0);
    const auto animation = chunk("acTL", be32(5) + be32(0));
    const auto finalData = chunk("fdAT", be32(10) + row(QByteArray(4, '\0')));
    const QList<QByteArray> invalid{
        good + char(0),
        good.chopped(1),
        replace(first, {}),
        replace(first, control(1, 2, 0, 0, 0)),
        replace(first, control(0, 0, 0, 0, 0)),
        replace(first, control(0, 2, -1, 0, 0)),
        replace(first, control(0, 2, 2, 0, 0)),
        replace(first, control(0, 2, 0, 3, 0)),
        replace(first, control(0, 2, 0, 0, 2)),
        replace(first, chunk("ABCD", {}) + first),
        replace(last, last + chunk("IDAT", row(QByteArray(4, '\0')))),
        replace(animation, animation + animation),
        replace(animation, chunk("acTL", be32(4) + be32(0))),
        replace(animation, chunk("acTL", be32(4097) + be32(0))),
        replace(finalData, {}),
        replace(finalData, chunk("fdAT", be32(10))),
        replace(finalData, chunk("fdAT", be32(11) + row(QByteArray(4, '\0')))),
        replace(pngStart(3, 5), pngStart(4097, 5)),
        pngStart(3, 5) + first + good.sliced(pngStart(3, 5).size())};
    AnimatedPin player;
    QSignalSpy  frames(&player, &AnimatedPin::frameChanged);
    for (const auto& bytes : invalid) {
      QVERIFY(bytes != good);
      QVERIFY(!player.open(bytes));
    }
    for (const auto* name : {"IHDR", "acTL", "fcTL", "IDAT", "fdAT", "IEND"}) {
      auto       corrupt = good;
      const auto start   = corrupt.lastIndexOf(name);
      QVERIFY(start >= 4);
      const auto length
          = qFromBigEndian<quint32>(corrupt.constData() + start - 4);
      const auto check = start + 4 + length;
      QVERIFY(check < corrupt.size());
      corrupt[check] = char(corrupt.at(check) ^ 1);
      QVERIFY(!player.open(corrupt));
    }
    QCOMPARE(frames.count(), 0);
  }

  void apngRejectCorruptCompressedFrame() {
    auto data = partialFrames();
    data.replace(chunk("fdAT", be32(4) + row(QByteArray::fromHex("0000ff80"))),
                 chunk("fdAT", be32(4) + QByteArrayLiteral("damaged")));
    AnimatedPin player;
    QSignalSpy  errors(&player, &AnimatedPin::failed);
    QVERIFY(player.open(data));
    QTRY_COMPARE(errors.count(), 1);
    QVERIFY(player.frame().isNull());
    QCOMPARE(player.frameCount(), 0);
  }
};

QTEST_GUILESS_MAIN(TestAnimatedPin)
#include "TestAnimatedPin.moc"
