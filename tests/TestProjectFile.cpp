#include "editor/ProjectFile.h"

#include <QBuffer>
#include <QCryptographicHash>
#include <QFile>
#include <QRandomGenerator>
#include <QTemporaryDir>
#include <QtEndian>
#include <QtTest>

#include <limits>

using namespace pinpix;

namespace {

LayeredImage sample() {
  LayeredImage image;
  image.base = QImage(70, 42, QImage::Format_ARGB32);
  image.base.fill(QColor(4, 17, 203, 149));
  image.base.setPixelColor(5, 7, QColor(10, 20, 30, 0));
  image.base.setDevicePixelRatio(2.0);
  image.base.setText(QStringLiteral("Source"),
                     QStringLiteral("private-original.png"));
  image.scale       = 1.25;
  image.orientation = QTransform(0, -1, -1, 0, 0, 0);

  for (auto kind : {ToolKind::Arrow,
                    ToolKind::Rectangle,
                    ToolKind::Ellipse,
                    ToolKind::Pen,
                    ToolKind::Text,
                    ToolKind::Highlight,
                    ToolKind::Blur,
                    ToolKind::Mosaic,
                    ToolKind::Number}) {
    Annotation a;
    a.kind    = kind;
    a.width   = image.layers.count() + 1;
    a.opacity = 0.125 * (image.layers.count() % 9);
    a.visible = kind != ToolKind::Text;
    a.locked  = kind == ToolKind::Text || kind == ToolKind::Mosaic;
    a.filled  = kind == ToolKind::Ellipse;
    a.color   = QColor::fromRgba64(11234, 37211, 887, 60771);
    a.points  = {{-1.125, 0.25}, {36, 31.5}};
    if (kind == ToolKind::Pen || kind == ToolKind::Highlight
        || kind == ToolKind::Arrow) {
      a.points.append(QPointF(25, -3.5));
    }
    if (kind == ToolKind::Text || kind == ToolKind::Number) {
      a.points.resize(1);
      a.text = kind == ToolKind::Text ? QStringLiteral("\uFEFF文字\n🌱  abc")
                                      : QStringLiteral("42");
    }
    image.layers.add(a);
  }
  return image;
}

QByteArray contents(const QString& path) {
  QFile file(path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

}  // namespace

class TestProjectFile : public QObject {
  Q_OBJECT

private slots:
  void preflightLimits() {
    static_assert(kMaxAnnotationTextLength == 32768);
    auto       image    = sample();
    QString    error    = QStringLiteral("stale");
    const auto key      = image.base.cacheKey();
    const auto revision = image.layers.revision();
    QVERIFY(canSaveProject(image, &error));
    QVERIFY(error.isEmpty());
    QCOMPARE(image.base.cacheKey(), key);
    QCOMPARE(image.layers.revision(), revision);
    QVERIFY(image.layers.canUndo());
    image.scale = 1.0 / 16;
    image.base.setDevicePixelRatio(16);
    QVERIFY(canSaveProject(image));
    image.base.setDevicePixelRatio(17);
    QVERIFY(!canSaveProject(image));
    image.base.setDevicePixelRatio(1);
    image.scale = 16;
    QVERIFY(canSaveProject(image));
    image.scale = 16.01;
    QVERIFY(!canSaveProject(image));
    image.scale = 1;
    image.base  = QImage(65535, 1, QImage::Format_Mono);
    QVERIFY(canSaveProject(image));
    // Pixel count and side length have separate limits. No need to fill
    // or encode the test images for this metadata-only check.
    image.base = QImage(8192, 8192, QImage::Format_Mono);
    QVERIFY(canSaveProject(image));
    image.base = QImage(8192, 8193, QImage::Format_Mono);
    QVERIFY(!image.base.isNull());
    QVERIFY(!canSaveProject(image));

    image       = sample();
    auto a      = image.layers.at(0);
    a.width     = 128;
    a.points[0] = QPointF(-1'000'000, 1'000'000);
    image.layers.reset(QVector<Annotation>(4096, a));
    QVERIFY(canSaveProject(image));
    a.kind = ToolKind::Pen;
    a.points.resize(1000);
    image.layers.reset(QVector<Annotation>(1000, a));
    QVERIFY(canSaveProject(image));
    a.kind = ToolKind::Text;
    a.points.resize(1);
    a.text = QString(kMaxAnnotationTextLength - 2, u'x') + QStringLiteral("🌱");
    QCOMPARE(a.text.size(), kMaxAnnotationTextLength);
    image.layers.reset(QVector<Annotation>(8, a));
    QVERIFY(canSaveProject(image));
    QBuffer buffer;
    QVERIFY(buffer.open(QIODevice::WriteOnly));
    QVERIFY(writeProject(buffer, image));
    a.text = QStringLiteral("x");
    image.layers.add(a);
    QVERIFY(!canSaveProject(image, &error));
    QVERIFY(!error.isEmpty());
    const auto size = buffer.size();
    QVERIFY(!writeProject(buffer, image));
    QCOMPARE(buffer.size(), size);
    QVERIFY(image.layers.undo());
    QVERIFY(canSaveProject(image, &error));
    QVERIFY(error.isEmpty());
  }

  void roundTrip() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path     = dir.filePath(QStringLiteral("中文 工程.pinpix"));
    const auto    original = sample();
    auto          current  = original;
    QString       error    = QStringLiteral("old");
    for (int i = 0; i < 3; ++i) {
      QVERIFY2(saveProject(path, current, &error), qPrintable(error));
      QVERIFY(error.isEmpty());
      QVERIFY(!contents(path).contains("private-original.png"));
      current.layers.clear();
      QVERIFY(current.layers.canUndo());
      QVERIFY2(loadProject(path, &current, &error), qPrintable(error));
      QVERIFY(error.isEmpty());
      QCOMPARE(current.base.convertToFormat(QImage::Format_ARGB32),
               original.base);
      QCOMPARE(current.base.devicePixelRatio(),
               original.base.devicePixelRatio());
      QVERIFY(current.base.textKeys().isEmpty());
      QCOMPARE(current.scale, original.scale);
      QCOMPARE(current.orientation, original.orientation);
      QVERIFY(current.layers.items() == original.layers.items());
      QVERIFY(!current.layers.canUndo());
      QVERIFY(!current.layers.canRedo());
    }
    current.layers.removeAt(0);
    QVERIFY(current.layers.undo());
    QVERIFY(current.layers.items() == original.layers.items());
  }

  void sessionRecords() {
    QBuffer buffer;
    QVERIFY(buffer.open(QIODevice::ReadWrite));
    auto image = sample();
    image.layers.clear();
    for (int k = 0; k < 8; ++k) {
      image.orientation
          = QTransform().rotate(90 * (k % 4)).scale(k >= 4 ? -1 : 1, 1);
      image.scale = 1.0 + k * 0.25;
      QVERIFY(writeProject(buffer, image));
    }
    QVERIFY(buffer.seek(0));
    LayeredImage result;
    QVERIFY(!readProject(buffer, &result, nullptr, 70 * 42 - 1));
    QVERIFY(result.isNull());
    QVERIFY(buffer.seek(0));
    for (int k = 0; k < 8; ++k) {
      QVERIFY(readProject(buffer, &result, nullptr, 70 * 42));
      QCOMPARE(result.orientation,
               QTransform().rotate(90 * (k % 4)).scale(k >= 4 ? -1 : 1, 1));
      QCOMPARE(result.scale, 1.0 + k * 0.25);
      QVERIFY(!result.hasLayers());
    }
    QVERIFY(buffer.atEnd());
    QVERIFY(!readProject(buffer, &result));
    QCOMPARE(result.scale, 2.75);
  }

  void multiChunkPng() {
    QRandomGenerator random(42);
    LayeredImage     image;
    image.base = QImage(319, 127, QImage::Format_RGB32);
    for (int y = 0; y < image.base.height(); ++y) {
      auto* line = reinterpret_cast<QRgb*>(image.base.scanLine(y));
      for (int x = 0; x < image.base.width(); ++x) {
        line[x] = random.generate() | 0xff000000u;
      }
    }
    QBuffer buffer;
    QVERIFY(buffer.open(QIODevice::ReadWrite));
    QVERIFY(writeProject(buffer, image));
    QVERIFY(buffer.size() > 65536);
    QVERIFY(buffer.seek(0));
    LayeredImage restored;
    QVERIFY(readProject(buffer, &restored));
    QCOMPARE(restored.base.convertToFormat(QImage::Format_RGB32), image.base);
  }

  void badSaveKeepsOriginal() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("original.pinpix"));
    const auto    good = sample();
    QVERIFY(saveProject(path, good));
    const QByteArray before = contents(path);
    QVERIFY(!before.isEmpty());
    const auto reject = [&](const LayeredImage& bad) {
      QString error;
      QVERIFY(!canSaveProject(bad, &error));
      QVERIFY(!error.isEmpty());
      const QString reason = error;
      QVERIFY(!saveProject(path, bad, &error));
      QCOMPARE(error, reason);
      QCOMPARE(contents(path), before);
    };
    reject({});
    auto bad  = good;
    bad.scale = std::numeric_limits<double>::infinity();
    reject(bad);
    bad = good;
    bad.orientation.translate(3, 4);
    reject(bad);
    bad      = good;
    bad.base = QImage(65536, 1, QImage::Format_RGB32);
    reject(bad);
    auto a = good.layers.at(0);
    bad    = good;
    bad.layers.reset(QVector<Annotation>(4097, a));
    reject(bad);
    a.width = 129;
    bad.layers.reset({a});
    reject(bad);
    a.width = 1;
    a.kind  = ToolKind::Rectangle;  // three control points
    bad.layers.reset({a});
    reject(bad);
    a.kind = ToolKind::Select;
    bad.layers.reset({a});
    reject(bad);
    a.kind = ToolKind::Arrow;
    a.points[0].setX(1'000'001);
    bad.layers.reset({a});
    reject(bad);
    a.points[0].setX(std::numeric_limits<double>::quiet_NaN());
    bad.layers.reset({a});
    reject(bad);
    a      = good.layers.at(0);
    a.kind = ToolKind::Pen;
    a.points.resize(1001);
    bad.layers.reset(QVector<Annotation>(1000, a));
    reject(bad);
    a.kind = ToolKind::Text;
    a.points.resize(1);
    a.text = QString(kMaxAnnotationTextLength + 1, QChar('x'));
    bad.layers.reset({a});
    reject(bad);
    a.text = QString(1, QChar(0xd800));
    bad.layers.reset({a});
    reject(bad);
    a.text    = QStringLiteral("bad");
    a.opacity = -0.001;
    bad.layers.reset({a});
    reject(bad);
  }

  void badReadKeepsDocument() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("broken.pinpix"));
    QVERIFY(saveProject(path, sample()));
    const auto bytes = contents(path);
    QVERIFY(bytes.size() > 120);
    auto target = sample();
    target.layers.removeAt(1);
    const auto original = target;
    const auto reject   = [&](const QByteArray& bad) {
      QFile out(path);
      QVERIFY(out.open(QIODevice::WriteOnly));
      QCOMPARE(out.write(bad), bad.size());
      out.close();
      QString error;
      QVERIFY(!loadProject(path, &target, &error));
      QVERIFY(!error.isEmpty());
      QCOMPARE(target.base.cacheKey(), original.base.cacheKey());
      QVERIFY(target.layers.items() == original.layers.items());
      QVERIFY(target.layers.canUndo());
    };
    reject({});
    reject(bytes.left(19));
    reject(bytes.chopped(1));
    reject(bytes + "x");
    auto corrupt = bytes;
    corrupt.back() ^= 1;
    reject(corrupt);

    // Recompute the checksum so that each malformed record exercises
    // structural validation even if the producer controls the digest.
    const auto patch = [&](qsizetype offset, QByteArray value) {
      auto data = bytes;
      data.replace(offset, value.size(), value);
      data.chop(32);
      data
          += QCryptographicHash::hash(data.mid(20), QCryptographicHash::Sha256);
      reject(data);
    };
    patch(0, "X");
    patch(11, "\x02");
    patch(12, QByteArray(4, '\xff'));  // layer length
    patch(16, QByteArray(4, '\xff'));  // PNG length
    patch(20, QByteArray(8, '\0'));    // zero scale
    patch(20, QByteArray(8, '\xff'));  // NaN scale
    patch(28, QByteArray(8, '\0'));    // zero pixel ratio
    patch(36, QByteArray(4, '\1'));    // non-orthogonal transform
    patch(40, QByteArray(4, '\xff'));  // count
    constexpr int first = 44;
    patch(first, "\x7f");      // unknown tool
    patch(first, "\x01");      // rectangle with three points
    patch(first + 1, "\x08");  // unknown flags
    patch(first + 2, QByteArray(2, '\0'));
    patch(first + 4, QByteArray::fromHex("4000000000000000"));  // opacity 2
    patch(first + 20, QByteArray(4, '\xff'));                   // point count
    patch(first + 24, QByteArray(4, '\xff'));                   // text units
    patch(first + 28,
          QByteArray::fromHex("7ff0000000000000"));  // coordinate infinity
    patch(first + 28,
          QByteArray::fromHex("4130000000000000"));  // finite but too large
    const auto text = bytes.indexOf(QByteArray::fromHex("feff65875b57"));
    QVERIFY(text > first);
    patch(text, QByteArray::fromHex("d800"));  // lone high surrogate
    const auto png = 20 + qFromBigEndian<quint32>(bytes.constData() + 12);
    QVERIFY(png + 45 < bytes.size());
    patch(png, "GIF89a");
    patch(png + 16, QByteArray::fromHex("0000800000008000"));  // 32768² pixels
    patch(png + 24, "\x10");  // wrong bit depth
    patch(png + 33, QByteArray(4, '\xff'));
    patch(png + 37, "zTXt");                        // compressed metadata
    patch(bytes.size() - 33, QByteArray(1, '\0'));  // invalid IEND
  }

  void loadsLegacyPinKDEProjectMagic() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path     = dir.filePath(QStringLiteral("legacy.pinkde"));
    const auto    original = sample();
    QString       err;
    QVERIFY2(saveProject(path, original, &err), qPrintable(err));
    QByteArray data = contents(path);
    QCOMPARE(data.left(8), QByteArray("PINPIX\r\n", 8));
    // Replace magic header with legacy PINKDE\r\n (digest covers bytes from
    // offset 20 onward)
    data.replace(0, 8, QByteArray("PINKDE\r\n", 8));
    QFile out(path);
    QVERIFY(out.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QCOMPARE(out.write(data), data.size());
    out.close();
    LayeredImage loaded;
    QVERIFY2(loadProject(path, &loaded, &err), qPrintable(err));
    QCOMPARE(loaded.base.size(), original.base.size());
    QCOMPARE(loaded.layers.count(), original.layers.count());
  }
};

QTEST_GUILESS_MAIN(TestProjectFile)
#include "TestProjectFile.moc"
