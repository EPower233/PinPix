#include "backend/CaptureBackend.h"
#include "pin/LiveWindowFeed.h"

#include <QSignalSpy>
#include <QtTest>

#include <limits>
#include <memory>
#include <utility>

using namespace pinpix;

namespace {

WindowInfo target() {
  WindowInfo w;
  w.id             = QStringLiteral("isolated-client-A");
  w.pid            = 317;
  w.appId          = QStringLiteral("org.example.Test");
  w.frameGeometry  = QRectF(94.25, -78.5, 92, 70);
  w.clientGeometry = QRectF(100.25, -60.5, 80, 48);
  return w;
}

QRectF selection() {
  return QRectF(5, 3, 11, 9).translated(target().clientGeometry.topLeft());
}

CaptureImage pixels(double scale = 1.5, QSize size = {120, 72}) {
  QImage image(size, QImage::Format_ARGB32);
  for (int y = 0; y < image.height(); ++y) {
    for (int x = 0; x < image.width(); ++x) {
      image.setPixel(x, y, qRgb(x, y, 19));
    }
  }
  return {image, scale, {}};
}

class FakeBackend final : public CaptureBackend {
public:
  FakeBackend() { clock.start(); }
  QString name() const override { return QStringLiteral("synthetic"); }
  bool    initialize(QString*) override { return true; }
  QVector<OutputInfo> outputs() const override { return {}; }
  QVector<WindowInfo> windows() const override { return snapshot; }
  bool supportsIsolatedWindowCapture() const override { return isolated; }
  void captureRect(const QRectF&, ImageCallback) override {
    QFAIL("desktop capture attempted");
  }
  void captureWindow(const WindowInfo&, ImageCallback) override {
    QFAIL("unsafe window path attempted");
  }

  void captureWindowClient(const WindowInfo& w,
                           ImageCallback     callback) override {
    QVERIFY(isolated);
    QVERIFY(!pending);
    times.append(clock.elapsed());
    last = w;
    if (sync) {
      callback(pixels());
    } else {
      pending = std::move(callback);
    }
  }

  void deliver(const CaptureImage& image) {
    QVERIFY(pending);
    auto callback = std::exchange(pending, ImageCallback{});
    callback(image);
  }

  QVector<WindowInfo> snapshot{target()};
  WindowInfo          last;
  ImageCallback       pending;
  QElapsedTimer       clock;
  QVector<qint64>     times;
  bool                isolated = true;
  bool                sync     = false;
};

}  // namespace

class TestLiveWindowFeed : public QObject {
  Q_OBJECT

private slots:
  void rejectsUnsafeStart() {
    FakeBackend    backend;
    LiveWindowFeed feed(&backend);
    QSignalSpy     stopped(&feed, &LiveWindowFeed::stopped);
    const auto     check = [&](const WindowInfo& w, const QRectF& r) {
      stopped.clear();
      QVERIFY(!feed.start(w, r));
      QCOMPARE(stopped.size(), 1);
      QVERIFY(!stopped.first().first().toString().isEmpty());
      QVERIFY(backend.times.isEmpty());
    };
    backend.isolated = false;
    check(target(), selection());
    backend.isolated = true;
    check(target(),
          target().frameGeometry);  // Title bar is not part of the client area
    check(target(), selection().translated(-5.01, 0));
    check(target(), {});
    check(target(),
          QRectF(std::numeric_limits<double>::quiet_NaN(), 0, 10, 10));
    for (int i = 0; i < 9; ++i) {
      auto w = target();
      switch (i) {
        case 0:
          w.pid = 0;
          break;
        case 1:
          w.appId.clear();
          break;
        case 2:
          w.id.clear();
          break;
        case 3:
          w.clientGeometry = {};
          break;
        case 4:
          w.frameGeometry = w.clientGeometry = QRectF(0, 0, 8192, 8192);
          break;
        case 5:
          w.captureOverlay = true;
          break;
        case 6:
          w.excludedFromCapture = true;
          break;
        case 7:
          w.clientGeometry.setRight(std::numeric_limits<double>::infinity());
          break;
        case 8:
          w.id.append(QChar::Null);
          break;
      }
      backend.snapshot = {w};
      check(w, i == 4 ? QRectF(1, 1, 10, 10) : selection());
    }
    LiveWindowFeed noBackend(nullptr);
    QVERIFY(!noBackend.start(target(), selection()));
  }

  void inwardCropFollowsWindow() {
    FakeBackend    backend;
    LiveWindowFeed feed(&backend);
    QSignalSpy     frames(&feed, &LiveWindowFeed::frameReady);
    QSignalSpy     stopped(&feed, &LiveWindowFeed::stopped);
    QVERIFY(feed.start(target(), selection()));
    QTRY_VERIFY(backend.pending);
    // Translating and renaming during an in-flight request preserves window
    // identity and client-relative rect.
    auto& moved = backend.snapshot.first();
    moved.frameGeometry.translate(-920, 511);
    moved.clientGeometry.translate(-920, 511);
    moved.title      = QStringLiteral("changed");
    const auto first = pixels();
    backend.deliver(first);
    QCOMPARE(frames.size(), 1);
    QCOMPARE(qvariant_cast<QImage>(frames[0][0]),
             first.image.copy(8, 5, 16, 13));
    QCOMPARE(frames[0][1].toDouble(), 1.5);
    QTRY_VERIFY(backend.pending);
    QCOMPARE(backend.last.clientGeometry, moved.clientGeometry);
    const auto second = pixels(2, {160, 96});
    backend.deliver(second);
    QCOMPARE(frames.size(), 2);
    QCOMPARE(qvariant_cast<QImage>(frames[1][0]),
             second.image.copy(10, 6, 22, 18));
    QCOMPARE(frames[1][1].toDouble(), 2.0);
    feed.stop();
    QVERIFY(stopped.isEmpty());
  }

  void fractionalSize() {
    FakeBackend backend;
    auto&       w = backend.snapshot.first();
    w.clientGeometry.setSize({79, 47});
    LiveWindowFeed feed(&backend);
    QSignalSpy     frames(&feed, &LiveWindowFeed::frameReady);
    QVERIFY(feed.start(
        w,
        QRectF(10, 8, 40, 24).translated(w.clientGeometry.topLeft())));
    QTRY_VERIFY(backend.pending);
    const auto frame = pixels(1.5, {118, 71});
    backend.deliver(frame);
    QCOMPARE(frames.size(), 1);
    QCOMPARE(qvariant_cast<QImage>(frames[0][0]),
             frame.image.copy(15, 13, 59, 35));
  }

  void revalidateBeforeRequest() {
    FakeBackend    backend;
    LiveWindowFeed feed(&backend);
    QSignalSpy     stopped(&feed, &LiveWindowFeed::stopped);
    QVERIFY(feed.start(target(), selection()));
    backend.snapshot.clear();
    QTRY_COMPARE(stopped.size(), 1);
    QVERIFY(backend.times.isEmpty());
  }

  void revalidateBeforeDelivery() {
    for (int i = 0; i < 14; ++i) {
      FakeBackend    backend;
      LiveWindowFeed feed(&backend);
      QSignalSpy     frames(&feed, &LiveWindowFeed::frameReady);
      QSignalSpy     stopped(&feed, &LiveWindowFeed::stopped);
      QVERIFY(feed.start(target(), selection()));
      QTRY_VERIFY(backend.pending);
      auto& w = backend.snapshot.first();
      switch (i) {
        case 0:
          w.id.append('b');
          break;
        case 1:
          ++w.pid;
          break;
        case 2:
          w.appId.append('b');
          break;
        case 3:
          w.minimized = true;
          break;
        case 4:
          w.visible = false;
          break;
        case 5:
          w.normal = false;
          break;
        case 6:
          w.excludedFromCapture = true;
          break;
        case 7:
          w.captureOverlay = true;
          break;
        case 8:
          w.frameGeometry.setWidth(95);
          break;
        case 9:
          w.clientGeometry.setWidth(81);
          break;
        case 10:
          w.clientGeometry.translate(1, 0);
          break;
        case 11:
          backend.snapshot.append(target());
          break;
        case 12:
          backend.snapshot.clear();
          break;
        case 13:
          backend.isolated = false;
          break;
      }
      const auto late = backend.pending;
      backend.deliver(pixels());
      late(pixels());
      QVERIFY2(frames.isEmpty(), qPrintable(QString::number(i)));
      QCOMPARE(stopped.size(), 1);
      QCOMPARE(backend.times.size(), 1);
    }
  }

  void rejectsUnreliableFrames() {
    for (int i = 0; i < 7; ++i) {
      FakeBackend    backend;
      LiveWindowFeed feed(&backend);
      QSignalSpy     frames(&feed, &LiveWindowFeed::frameReady);
      QSignalSpy     stopped(&feed, &LiveWindowFeed::stopped);
      auto           result = pixels();
      auto           rect   = selection();
      switch (i) {
        case 0:
          result.error = QStringLiteral("denied");
          break;
        case 1:
          result.image = {};
          break;
        case 2:
          result.scale = std::numeric_limits<double>::quiet_NaN();
          break;
        case 3:
          result.scale = 0;
          break;
        case 4:
          result = pixels(1.5, {121, 72});
          break;
        case 5:
          result = pixels(1.5, {120, 71});
          break;
        case 6:
          rect.setSize({0.1, 0.1});
          break;  // Empty crop must not return the full image
      }
      QVERIFY(feed.start(target(), rect));
      QTRY_VERIFY(backend.pending);
      backend.deliver(result);
      QVERIFY(frames.isEmpty());
      QCOMPARE(stopped.size(), 1);
    }
  }

  void pauseRestartAndLateReplies() {
    FakeBackend    backend;
    LiveWindowFeed feed(&backend);
    QSignalSpy     frames(&feed, &LiveWindowFeed::frameReady);
    QSignalSpy     stopped(&feed, &LiveWindowFeed::stopped);
    QVERIFY(feed.start(target(), selection(), 15));
    QTRY_VERIFY(backend.pending);
    QTest::qWait(160);
    QCOMPARE(backend.times.size(), 1);
    feed.setPaused(true);
    QVERIFY(feed.isPaused());
    backend.deliver(pixels());
    QTest::qWait(100);
    QCOMPARE(backend.times.size(), 1);
    QVERIFY(frames.isEmpty());
    feed.setPaused(false);
    QTRY_VERIFY(backend.pending);
    feed.setPaused(true);
    feed.setPaused(false);
    backend.deliver(pixels());
    QVERIFY(frames.isEmpty());
    QTRY_VERIFY(backend.pending);
    const auto duplicate = backend.pending;
    feed.stop();
    auto& w = backend.snapshot.first();
    w.id    = QStringLiteral("isolated-client-B");
    QVERIFY(feed.start(w, selection(), 15));
    QTest::qWait(100);
    QCOMPARE(backend.times.size(), 3);
    backend.deliver(pixels());
    QTRY_VERIFY(backend.pending);
    QCOMPARE(backend.last.id, w.id);
    duplicate(pixels());
    QVERIFY(frames.isEmpty());
    backend.deliver(pixels());
    QCOMPARE(frames.size(), 1);
    QVERIFY(stopped.isEmpty());
  }

  void synchronousRateLimit() {
    FakeBackend backend;
    backend.sync = true;
    LiveWindowFeed feed(&backend);
    QVERIFY(feed.start(target(), selection(), 1000));
    QTRY_VERIFY(backend.times.size() >= 3);
    feed.stop();
    for (qsizetype i = 1; i < backend.times.size(); ++i) {
      QVERIFY(backend.times[i] - backend.times[i - 1] >= 60);
    }
  }

  void destruction() {
    auto backend = std::make_unique<FakeBackend>();
    auto first   = std::make_unique<LiveWindowFeed>(backend.get());
    QVERIFY(first->start(target(), selection()));
    QTRY_VERIFY(backend->pending);
    first.reset();
    backend->deliver(pixels());

    LiveWindowFeed second(backend.get());
    QSignalSpy     stopped(&second, &LiveWindowFeed::stopped);
    QSignalSpy     frames(&second, &LiveWindowFeed::frameReady);
    QVERIFY(second.start(target(), selection()));
    QTRY_VERIFY(backend->pending);
    const auto late = backend->pending;
    backend.reset();
    late(pixels());
    QCOMPARE(stopped.size(), 1);
    QVERIFY(frames.isEmpty());
  }
};

QTEST_GUILESS_MAIN(TestLiveWindowFeed)
#include "TestLiveWindowFeed.moc"
