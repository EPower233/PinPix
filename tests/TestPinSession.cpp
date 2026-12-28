#include "pin/PinSession.h"

#include <QDir>
#include <QFile>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest>

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#include <limits>
#include <utility>

using namespace pinpix;

namespace {

PinState sample() {
  QImage image(31, 18, QImage::Format_ARGB32);
  image.fill(qRgba(20, 127, 206, 255));
  image.setPixel(5, 4, qRgb(50, 10, 20));
  PinState pin;
  pin.content       = LayeredImage::flat(image);
  pin.content.scale = 1.25;
  pin.content.reorient(QTransform().rotate(90));
  Annotation layer;
  layer.points  = {QPointF(0, 0), QPointF(12, 10)};
  layer.locked  = true;
  layer.visible = false;
  pin.content.layers.add(layer);
  pin.topLeft    = QPoint(-893, 71);
  pin.outputName = QStringLiteral("DP-左");
  pin.zoom       = 0.075;
  pin.opacity    = 0.55;
  pin.locked     = true;
  pin.border     = false;
  pin.thumbnail  = QRect(1, 10, 17, 21);  // Rotated 18 x 31 pixels
  return pin;
}

QString sessionPath(const QTemporaryDir& dir) {
  return dir.filePath(QStringLiteral("session/pins.pks"));
}

QByteArray bytes(const QString& path) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) { return {}; }
  return file.readAll();
}

bool replaceBytes(const QString& path, const QByteArray& data) {
  QFile file(path);
  return file.open(QIODevice::WriteOnly | QIODevice::Truncate)
         && file.write(data) == data.size() && file.flush();
}

}  // namespace

class TestPinSession : public QObject {
  Q_OBJECT

private slots:
  void preflightAcceptsEmptyAndChecksCount() {
    QString error = QStringLiteral("old");
    QVERIFY(PinSession::fits({}, &error));
    QVERIFY(error.isEmpty());
    const auto pin = sample();
    QVERIFY(!PinSession::fits(QVector<PinState>(17, pin), &error));
    QVERIFY(!error.isEmpty());
    QVERIFY2(PinSession::fits(QVector<PinState>(16, pin), &error),
             qPrintable(error));
    QVERIFY(error.isEmpty());
    QVERIFY(PinSession::fits({pin}));
    QVERIFY(!PinSession::fits({PinState{}}));
  }

  void emptyIsReadOnly() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString root = dir.filePath(QStringLiteral("new/root"));
    PinSession    session(root);
    QString       error = QStringLiteral("old");
    QVERIFY(session.load(&error).isEmpty());
    QVERIFY(error.isEmpty());
    QVERIFY(session.clear(&error));
    QVERIFY(session.save({}, &error));
    QVERIFY(!QFile::exists(root));
    QVERIFY2(session.save({sample()}, &error), qPrintable(error));
    QCOMPARE(session.load(&error).size(), 1);
  }

  void roundTripAndReplace() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    PinSession session(dir.path());
    const auto first = sample();
    PinState   other;
    other.content = LayeredImage::flat(first.content.base);
    QString error;
    QVERIFY2(session.save({first, other}, &error), qPrintable(error));
    struct stat st{};
    QCOMPARE(
        ::lstat(QFile::encodeName(dir.filePath("session")).constData(), &st),
        0);
    QCOMPARE(int(st.st_mode & 0777), 0700);
    QCOMPARE(::lstat(QFile::encodeName(sessionPath(dir)).constData(), &st), 0);
    QCOMPARE(int(st.st_mode & 0777), 0600);
    const auto pins = PinSession(dir.path()).load(&error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(pins.size(), 2);
    const auto& p = pins.at(0);
    QCOMPARE(p.topLeft, first.topLeft);
    QCOMPARE(p.outputName, first.outputName);
    QCOMPARE(p.zoom, first.zoom);
    QCOMPARE(p.opacity, first.opacity);
    QVERIFY(p.locked && !p.border);
    QCOMPARE(p.thumbnail, first.thumbnail);
    QCOMPARE(p.content.base.pixel(5, 4), first.content.base.pixel(5, 4));
    QCOMPARE(p.content.scale, first.content.scale);
    QCOMPARE(p.content.orientation, first.content.orientation);
    QVERIFY(p.content.layers.items() == first.content.layers.items());
    QVERIFY(!p.content.layers.canUndo());
    QVERIFY(!pins.at(1).locked && pins.at(1).border);
    QVERIFY(pins.at(1).thumbnail.isNull());
    QVERIFY(pins.at(1).outputName.isEmpty());
    QVERIFY(session.save({other}, &error));
    QCOMPARE(session.load(&error).size(), 1);
    QVERIFY(session.save({}, &error));
    QVERIFY(!QFile::exists(sessionPath(dir)));
    QVERIFY(session.clear(&error));
  }

  void failedSavePreservesEntirePreviousFile() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    PinSession session(dir.path());
    QString    error;
    const auto good = sample();
    QVERIFY2(session.save({good}, &error), qPrintable(error));
    const auto saved = bytes(sessionPath(dir));
    QVERIFY(!saved.isEmpty());
    QVector<PinState> invalid(9, good);
    invalid[0].zoom    = std::numeric_limits<double>::quiet_NaN();
    invalid[1].opacity = 0;
    invalid[2].topLeft.setY(std::numeric_limits<int>::min());
    invalid[3].thumbnail.setRight(18);
    invalid[4].outputName          = QString(1025, u'A');
    invalid[5].content             = {};
    invalid[6].content.scale       = 0;
    invalid[7].content.orientation = QTransform::fromScale(2, 1);
    Annotation broken              = good.content.layers.at(0);
    broken.width                   = 0;
    invalid[8].content.layers.reset({broken});
    for (const auto& pin : std::as_const(invalid)) {
      QString preflightError;
      QVERIFY(!PinSession::fits({good, pin}, &preflightError));
      QVERIFY(!preflightError.isEmpty());
      QVERIFY(!session.save({good, pin}, &error));
      QCOMPARE(error, preflightError);
      QVERIFY(!error.isEmpty() && !error.contains(good.outputName));
      QCOMPARE(bytes(sessionPath(dir)), saved);
      QVERIFY(!QFile::exists(dir.filePath("session/.pins.pks.pending")));
    }
    QVERIFY(!session.save(QVector<PinState>(17, good), &error));
    QCOMPARE(bytes(sessionPath(dir)), saved);
  }

  void aggregatePixelLimitBeforeEncoding() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QImage image(2049, 2048, QImage::Format_Mono);
    QVERIFY(!image.isNull());
    image.fill(0);
    PinState pin;
    pin.content = LayeredImage::flat(image);
    // 16 instances sharing memory; decoded independently on restore, totaling
    // over 64 Mi pixels.
    QString error;
    QVERIFY2(PinSession::fits(QVector<PinState>(15, pin), &error),
             qPrintable(error));
    QVERIFY(!PinSession::fits(QVector<PinState>(16, pin), &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!PinSession(dir.path()).save(QVector<PinState>(16, pin), &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!QFile::exists(dir.filePath("session")));
  }

  void preflightCountsSharedLayersPerPin() {
    auto       pin = sample();
    Annotation stroke;
    stroke.kind          = ToolKind::Pen;
    stroke.points        = QVector<QPointF>(50000, QPointF(1, 2));
    stroke.points.last() = QPointF(10, 12);
    pin.content.layers.reset(QVector<Annotation>(8, stroke));
    // Each project stays under the per-image limit; on restore, each image has
    // 400,000 double-precision points.
    QString error;
    QVERIFY2(PinSession::fits(QVector<PinState>(7, pin), &error),
             qPrintable(error));
    QVERIFY(!PinSession::fits(QVector<PinState>(8, pin), &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(PinSession::fits({sample()}, &error));
    QVERIFY(error.isEmpty());
  }

  void roundTripExtendedSessionState() {
    // R05: Pin session must preserve hidden state, group, unpinned state, and
    // filter; hidden pins remain hidden after restart
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    PinState p          = sample();
    p.hidden            = true;
    p.topmost           = false;
    p.group             = QStringLiteral("Private");
    p.filter.invert     = true;
    p.filter.grayscale  = true;
    p.filter.brightness = -20;
    p.filter.contrast   = 15;

    QString    error;
    PinSession session(dir.path());
    QVERIFY2(session.save({p}, &error), qPrintable(error));
    const auto loaded = PinSession(dir.path()).load(&error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(loaded.size(), 1);
    const auto& r = loaded.first();
    QVERIFY(r.hidden);
    QVERIFY(!r.topmost);
    QCOMPARE(r.group, QStringLiteral("Private"));
    QCOMPARE(r.filter, p.filter);
  }

  void maliciousMetadataAndBrokenSecondProject() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    PinSession session(dir.path());
    QString    error;
    QVERIFY2(session.save({sample(), sample()}, &error), qPrintable(error));
    const auto path  = sessionPath(dir);
    const auto saved = bytes(path);
    QVERIFY(saved.size() > 55);
    // Fixed-width fields in v2. Reject unknown versions, Inf/NaN, invalid
    // flags, invalid rects, and oversized or malformed UTF-8.
    const QList<QPair<int, QByteArray>> patches{{8, "0003"},
                                                {10, "ffff"},
                                                {12, "80000000"},
                                                {20, "7ff8000000000000"},
                                                {28, "7ff0000000000000"},
                                                {36, "80"},
                                                {37, "80000000"},
                                                {45, "7fffffff"},
                                                {53, "ffff"},
                                                {55, "ff"}};
    for (const auto& [offset, hex] : patches) {
      auto       corrupt = saved;
      const auto patch   = QByteArray::fromHex(hex);
      corrupt.replace(offset, patch.size(), patch);
      QVERIFY(replaceBytes(path, corrupt));
      QVERIFY(session.load(&error).isEmpty());
      QVERIFY(!error.isEmpty());
    }
    for (const auto& data : {saved.left(saved.size() - 1), saved + '!'}) {
      QVERIFY(replaceBytes(path, data));
      QVERIFY(session.load(&error).isEmpty());
      QVERIFY(!error.isEmpty());
    }
    QVERIFY(session.clear(&error));
  }

  void cleanupIsRestrictedToKnownFiles() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    PinSession session(dir.path());
    QString    error;
    QVERIFY(session.save({sample()}, &error));
    const auto path    = sessionPath(dir);
    const auto other   = dir.filePath("session/other.pks");
    const auto pending = dir.filePath("session/.pins.pks.pending");
    QVERIFY(QFile::copy(path, other));
    QVERIFY(QFile::copy(path, pending));
    QVERIFY(replaceBytes(
        pending,
        "PinPix-S"));  // Exited during encoding of the first image last time.
    QCOMPARE(session.load(&error).size(), 1);
    QVERIFY2(session.clear(&error), qPrintable(error));
    QVERIFY(QFile::exists(other));
    QVERIFY(!QFile::exists(path));
    QVERIFY(!QFile::exists(pending));
    QVERIFY(QFile::copy(other, path));
    QVERIFY(replaceBytes(path, "unknown"));
    QVERIFY(!session.clear(&error));
    QVERIFY(!session.save({sample()}, &error));
    QCOMPARE(bytes(path), QByteArray("unknown"));
  }

  void concurrentAccessPreservesBothFiles() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    PinSession session(dir.path());
    QString    error;
    QVERIFY(session.save({sample()}, &error));
    const auto path    = sessionPath(dir);
    const auto pending = dir.filePath("session/.pins.pks.pending");
    QVERIFY(QFile::copy(path, pending));
    const auto original = bytes(path);
    const int  fd
        = ::open(QFile::encodeName(dir.filePath("session")).constData(),
                 O_DIRECTORY | O_RDONLY | O_CLOEXEC);
    QVERIFY(fd >= 0);
    const auto closeDir = qScopeGuard([fd] { ::close(fd); });
    QCOMPARE(::flock(fd, LOCK_EX | LOCK_NB), 0);
    QVERIFY(!session.clear(&error));
    QVERIFY(!session.save({sample()}, &error));
    QVERIFY(session.load(&error).isEmpty());
    QVERIFY(!error.isEmpty());
    QCOMPARE(bytes(path), original);
    QCOMPARE(bytes(pending), original);
    QCOMPARE(::flock(fd, LOCK_UN), 0);
    QVERIFY(session.save({sample()}, &error));
    QVERIFY(!QFile::exists(pending));
  }

  void refuseLinksAndUnsafePermissions() {
    QTemporaryDir dir, external;
    QVERIFY(dir.isValid() && external.isValid());
    PinSession session(dir.path());
    QString    error;
    QVERIFY(PinSession(external.path()).save({sample()}, &error));
    const auto target = sessionPath(external);
    const auto before = bytes(target);
    QVERIFY(!before.isEmpty());
    auto checkRefused = [&] {
      QVERIFY(session.load(&error).isEmpty());
      QVERIFY(!error.isEmpty());
      QVERIFY(!session.save({sample()}, &error));
      QVERIFY(!session.clear(&error));
      QCOMPARE(bytes(target), before);
    };
    const auto folder = dir.filePath("session");
    const auto path   = sessionPath(dir);
    QVERIFY(QFile::link(external.filePath("session"), folder));
    checkRefused();
    QVERIFY(QFile::remove(folder));
    QVERIFY(session.save({sample()}, &error));
    QVERIFY(QFile::remove(path));
    QVERIFY(QFile::link(target, path));
    checkRefused();
    QVERIFY(QFile::remove(path));
    QCOMPARE(::link(QFile::encodeName(target).constData(),
                    QFile::encodeName(path).constData()),
             0);
    checkRefused();
    QVERIFY(QFile::remove(path));
    QVERIFY(session.save({sample()}, &error));
    QCOMPARE(::chmod(QFile::encodeName(folder).constData(), 0755), 0);
    checkRefused();
  }
};

QTEST_GUILESS_MAIN(TestPinSession)
#include "TestPinSession.moc"
