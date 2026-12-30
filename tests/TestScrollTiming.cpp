#include "backend/CaptureBackend.h"
#include "scroll/ScrollCapturer.h"

#include <QtTest>

#include <limits>
#include <utility>

namespace pinpix {
namespace {

class DeferredBackend final : public CaptureBackend {
public:
  QString name() const override { return QStringLiteral("deferred"); }
  bool    initialize(QString*) override { return true; }
  QVector<OutputInfo> outputs() const override { return {}; }
  QVector<WindowInfo> windows() const override { return {}; }
  void                captureWindow(const WindowInfo&, ImageCallback) override {
    QFAIL("Unexpected window capture");
  }
  void captureRect(const QRectF&, ImageCallback callback) override {
    QVERIFY(!pending);
    ++requests;
    pending = std::move(callback);
  }
  void deliver(QSize size = {120, 160}, double scale = 1.0) {
    QVERIFY(pending);
    QImage image(size, QImage::Format_ARGB32);
    image.fill(Qt::blue);
    auto callback = std::exchange(pending, ImageCallback{});
    callback({image, scale, {}});
  }

  ImageCallback pending;
  int           requests = 0;
};

ScrollCapturer::Config config() {
  ScrollCapturer::Config cfg;
  cfg.region = QRectF(0, 0, 120, 160);
  return cfg;
}

QImage texturedPage(int width, int height) {
  QImage           page(width, height, QImage::Format_RGB32);
  QRandomGenerator random(9273u);
  for (int y = 0; y < page.height(); ++y) {
    auto* line = reinterpret_cast<QRgb*>(page.scanLine(y));
    for (int x = 0; x < width; ++x) {
      line[x] = random.generate() | 0xff000000;
    }
  }
  return page;
}

}  // namespace

class TestScrollTiming : public QObject {
  Q_OBJECT

private slots:
  void adaptiveRateAndCachedPreview() {
    DeferredBackend backend;
    ScrollCapturer  capture(&backend);
    QSignalSpy      previews(&capture, &ScrollCapturer::previewUpdated);
    capture.start(config());
    QCOMPARE(backend.requests, 1);
    QVERIFY(!capture.m_timer.isActive());
    backend.deliver();
    QVERIFY(capture.m_timer.isActive());
    QVERIFY(capture.m_timer.isSingleShot());
    QCOMPARE(capture.targetIntervalMs(capture.m_lastMotionMs), 67);
    QCOMPARE(capture.targetIntervalMs(capture.m_lastMotionMs + 1100), 200);
    capture.m_lastMotionMs = -1100;
    capture.tick();
    backend.deliver();
    QCOMPARE(previews.size(), 2);
    QCOMPARE(previews.at(1).at(1).toInt(), 1);
    const QImage first = qvariant_cast<QImage>(previews.at(0).at(0));
    QVERIFY(!first.isNull());
    QCOMPARE(qvariant_cast<QImage>(previews.at(1).at(0)).cacheKey(),
             first.cacheKey());
    for (int i = 1; i <= 4; ++i) {
      capture.tick();
      backend.deliver({120, 161});
      QCOMPARE(previews.last().at(1).toInt(), 2);
      QCOMPARE(capture.targetIntervalMs(capture.m_elapsed.elapsed()),
               i < 4 ? 67 : 200);
    }
    capture.reset();
    backend.deliver();
    QCOMPARE(capture.targetIntervalMs(capture.m_lastMotionMs), 67);
    capture.scheduleNext(capture.m_elapsed.elapsed() - 240);
    QCOMPARE(capture.m_timer.interval(), 50);
  }

  void fixedInterval() {
    DeferredBackend backend;
    ScrollCapturer  capture(&backend);
    auto            cfg = config();
    cfg.intervalMs      = 250;
    capture.start(cfg);
    backend.deliver();
    QCOMPARE(capture.targetIntervalMs(0), 250);
    QCOMPARE(capture.targetIntervalMs(2000), 250);
    capture.stop();
    cfg.intervalMs = 20;
    capture.start(cfg);
    QCOMPARE(capture.targetIntervalMs(0), 80);
  }

  void scaledSearchResetsOnEveryFirstFrame() {
    DeferredBackend backend;
    ScrollCapturer  capture(&backend);
    auto            cfg = config();
    capture.start(cfg);
    backend.deliver({100, 2000}, 1.5);
    QCOMPARE(capture.stitcher().config().maxDy, 780);
    capture.reset();
    backend.deliver({100, 1000}, 2.0);
    QCOMPARE(capture.stitcher().config().maxDy, 650);
    capture.reset();
    backend.deliver({100, 400}, 2.0);
    QCOMPARE(capture.stitcher().config().maxDy, 520);
    capture.setDirection(ScrollStitcher::Direction::Horizontal);
    backend.deliver({3000, 100}, 4.0);
    QCOMPARE(capture.stitcher().config().maxDy, 1560);
    capture.reset();
    backend.deliver({3000, 100}, std::numeric_limits<double>::infinity());
    QCOMPARE(capture.stitcher().config().maxDy, 520);
    capture.stop();
    cfg.stitcher.maxDy = 250;
    capture.start(cfg);
    backend.deliver({100, 2000}, 2.0);
    QCOMPARE(capture.stitcher().config().maxDy, 250);
  }

  void recoversBothWaysAtTwoHundredPercent() {
    DeferredBackend backend;
    ScrollCapturer  capture(&backend);
    QSignalSpy      previews(&capture, &ScrollCapturer::previewUpdated);
    QSignalSpy      done(&capture, &ScrollCapturer::finished);
    // Same height and DPI as the 2684 x 1812 report, using a narrower
    // texture so the deterministic test stays cheap on CI.
    constexpr int width = 192, height = 1812;
    const QImage  page = texturedPage(width, 4700);
    auto          cfg  = config();
    cfg.region         = QRectF(0, 0, width / 2, height / 2);
    capture.start(cfg);
    auto at = [&](int y) {
      if (!backend.pending) { capture.tick(); }
      auto callback = std::exchange(backend.pending, {});
      callback({page.copy(0, y, width, height), 2., {}});
      return previews.last().at(1).toInt();
    };
    QCOMPARE(at(1240), 0);
    QCOMPARE(capture.stitcher().config().maxDy, 1040);
    QCOMPARE(at(480), 0);   // Beyond the previous 520 px limit.
    QCOMPARE(at(2640), 2);  // Lost the overlap entirely.
    QCOMPARE(at(480), 1);
    QCOMPARE(at(120), 0);
    QCOMPARE(at(820), 1);
    QCOMPARE(at(1670), 0);
    capture.stop();
    QCOMPARE(done.count(), 1);
    QCOMPARE(capture.stitcher().retainedImageBytes(), 0);
    QVERIFY(!capture.report().isEmpty());
    QCOMPARE(qvariant_cast<QImage>(done.first().first()),
             page.copy(0, 120, width, height + 1670 - 120));
  }

  void repeatedRejectionRechecksAndRecovers() {
    DeferredBackend backend;
    ScrollCapturer  capture(&backend);
    QSignalSpy      previews(&capture, &ScrollCapturer::previewUpdated);
    QSignalSpy      progress(&capture, &ScrollCapturer::progress);
    QSignalSpy      prompts(&capture, &ScrollCapturer::partialStopRequested);
    constexpr int   width = 192, height = 320;
    const QImage    page = texturedPage(width, 1500);
    auto            cfg  = config();
    cfg.region           = QRectF(0, 0, width, height);
    cfg.stitcher.maxDy   = 100;
    capture.start(cfg);
    auto at = [&](int y, bool edit = false) {
      if (!backend.pending) { capture.tick(); }
      auto   callback = std::exchange(backend.pending, {});
      QImage frame    = page.copy(0, y, width, height);
      if (edit) { frame.setPixel(13, 317, frame.pixel(13, 317) ^ 1u); }
      callback({frame, 1., {}});
      return previews.last().at(1).toInt();
    };
    QCOMPARE(at(160), 0);
    QCOMPARE(at(240), 0);
    QCOMPARE(at(320), 0);
    QCOMPARE(progress.last().at(1).toInt(), 3);
    QCOMPARE(progress.last().at(0).toInt(),
             capture.stitcher().outputSize().height());
    const qint64 bytes   = capture.stitcher().retainedImageBytes();
    capture.m_previewMs  = -1;  // Flush any deferred update on the first retry.
    const int firstRetry = previews.size();
    for (int i = 0; i < 10; ++i) {
      QCOMPARE(at(1080), 2);
      QCOMPARE(capture.m_reusedRejections, sizeof(size_t) >= 8 ? i % 8 : 0);
      QCOMPARE(capture.stitcher().rejectedCount(), i + 1);
      QCOMPARE(capture.stitcher().retainedImageBytes(), bytes);
      QCOMPARE(capture.stitcher().viewportOffset(), 160);
      QCOMPARE(progress.last().at(1).toInt(), 3);
      QCOMPARE(capture.m_preview.cacheKey(),
               qvariant_cast<QImage>(previews.at(firstRetry).at(0)).cacheKey());
    }
    QCOMPARE(
        capture.m_preview,
        page.copy(0, 320, width, height)
            .scaled(140, 260, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    QCOMPARE(at(1080, true), 2);
    QCOMPARE(capture.m_reusedRejections, 0);
    QCOMPARE(capture.targetIntervalMs(capture.m_elapsed.elapsed()), 200);
    capture.m_lastMotionMs = -1100;
    QCOMPARE(at(320), 1);  // Returned to the last trusted viewport.
    QCOMPARE(progress.last().at(1).toInt(), 3);
    QCOMPARE(capture.m_preview, capture.stitcher().previewThumbnail(140, 260));
    QVERIFY(!capture.m_rejectedFingerprint);
    QVERIFY(capture.m_lastMotionMs >= 0);
    QCOMPARE(capture.targetIntervalMs(capture.m_lastMotionMs), 67);
    QCOMPARE(at(1080), 2);
    QCOMPARE(at(1080), 2);
    QCOMPARE(at(160), 1);  // Outside the local window, inside the canvas.
    QCOMPARE(capture.stitcher().viewportOffset(), 0);
    QVERIFY(!capture.m_rejectedFingerprint);
    QCOMPARE(at(240), 1);
    QCOMPARE(at(320), 1);
    QCOMPARE(at(400), 0);
    QCOMPARE(progress.last().at(1).toInt(), 4);
    QCOMPARE(capture.stitcher().image(),
             page.copy(0, 160, width, height + 240));

    QCOMPARE(at(1080), 2);
    capture.reset();
    QVERIFY(!capture.m_rejectedFingerprint);
    QCOMPARE(at(1080), 0);
    QCOMPARE(capture.stitcher().rejectedCount(), 0);
    capture.stop();

    cfg.rejectedFramesToStop = 3;
    cfg.confirmPartialStop   = true;
    capture.start(cfg);
    QCOMPARE(at(160), 0);
    QCOMPARE(at(1080), 2);
    QCOMPARE(at(1080), 2);
    QVERIFY(capture.isRunning());
    QCOMPARE(at(1080), 2);
    QVERIFY(!capture.isRunning());
    QVERIFY(capture.isPartial());
    QVERIFY(prompts.isEmpty());
  }

  void partialStopCanResumeWithoutLosingTheWarning() {
    DeferredBackend backend;
    ScrollCapturer  capture(&backend);
    QSignalSpy      prompts(&capture, &ScrollCapturer::partialStopRequested);
    QSignalSpy      finished(&capture, &ScrollCapturer::finished);
    QSignalSpy      previews(&capture, &ScrollCapturer::previewUpdated);
    auto            cfg    = config();
    cfg.confirmPartialStop = true;
    capture.start(cfg);
    backend.deliver();
    capture.tick();
    backend.deliver({120, 161});
    QCOMPARE(previews.last().at(1).toInt(), 2);

    capture.tick();  // In-flight result might contain the prompt.
    capture.stop();
    capture.stop();
    capture.reset();
    backend.deliver();
    QCOMPARE(prompts.size(), 1);
    QCOMPARE(previews.size(), 2);
    QVERIFY(finished.isEmpty());
    QVERIFY(capture.isRunning());
    QVERIFY(!capture.m_timer.isActive());
    QVERIFY(capture.m_deadline.isActive());
    capture.resolvePartialStop(false);
    QVERIFY(!backend.pending);
    QTRY_VERIFY_WITH_TIMEOUT(backend.pending, 1000);
    backend.deliver({120, 161});
    QCOMPARE(previews.last().at(1).toInt(), 2);
    capture.tick();
    backend.deliver();
    QCOMPARE(previews.last().at(1).toInt(), 1);
    capture.stop();
    QVERIFY(!capture.isPartial());
    QCOMPARE(finished.size(), 1);
    QCOMPARE(prompts.size(), 1);
    QVERIFY(capture.report().contains(QStringLiteral("Samples=4 Partial=0")));
  }

  void partialStopConfirmationAndDeadline() {
    DeferredBackend backend;
    ScrollCapturer  capture(&backend);
    QSignalSpy      prompts(&capture, &ScrollCapturer::partialStopRequested);
    QSignalSpy      finished(&capture, &ScrollCapturer::finished);
    for (int round = 0; round < 3; ++round) {
      auto cfg               = config();
      cfg.confirmPartialStop = round != 0;
      capture.start(cfg);
      QVERIFY(!capture.isPartial());
      backend.deliver();
      capture.tick();
      backend.deliver({120, 161});
      capture.stop();
      QCOMPARE(prompts.size(), round);
      if (round == 1) {
        capture.resolvePartialStop(true);
      } else if (round == 2) {
        capture.m_deadline.start(1);
        QTRY_VERIFY_WITH_TIMEOUT(!capture.isRunning(), 1000);
        capture.resolvePartialStop(false);  // Late response cannot restart.
      }
      QVERIFY(!capture.isRunning());
      QVERIFY(capture.isPartial());
      QVERIFY(!capture.m_deadline.isActive());
      QCOMPARE(finished.size(), round + 1);
      QCOMPARE(qvariant_cast<QImage>(finished.last().first()).size(),
               QSize(120, 160));
      QVERIFY(capture.report().contains(QStringLiteral("Samples=2 Partial=1")));
    }
  }

  void partialResultKeepsAllMatchedRows() {
    DeferredBackend backend;
    ScrollCapturer  capture(&backend);
    QSignalSpy      finished(&capture, &ScrollCapturer::finished);
    QSignalSpy      prompts(&capture, &ScrollCapturer::partialStopRequested);
    const QImage    page   = texturedPage(192, 1500);
    auto            cfg    = config();
    cfg.region             = QRectF(0, 0, 192, 320);
    cfg.stitcher.maxDy     = 100;
    cfg.confirmPartialStop = true;
    auto at                = [&](int y) {
      if (!backend.pending) { capture.tick(); }
      auto callback = std::exchange(backend.pending, {});
      callback({page.copy(0, y, 192, 320), 1., {}});
    };
    capture.start(cfg);
    at(160);
    at(240);
    at(1080);
    capture.stop();
    QCOMPARE(prompts.size(), 1);
    QVERIFY(finished.isEmpty());
    capture.resolvePartialStop(true);
    QVERIFY(capture.isPartial());
    QCOMPARE(finished.size(), 1);
    QCOMPARE(qvariant_cast<QImage>(finished.last().first()),
             page.copy(0, 160, 192, 400));

    cfg.stitcher.maxHeight = 400;
    capture.start(cfg);
    at(160);
    at(240);
    at(320);
    QVERIFY(!capture.isRunning());
    QVERIFY(capture.isPartial());
    QCOMPARE(prompts.size(), 1);
    QCOMPARE(finished.size(), 2);
    QCOMPARE(qvariant_cast<QImage>(finished.last().first()),
             page.copy(0, 160, 192, 400));
  }

  void resetWaitsForInFlightRequest() {
    DeferredBackend backend;
    ScrollCapturer  capture(&backend);
    capture.start(config());
    capture.reset();
    capture.reset();
    QCOMPARE(backend.requests, 1);
    backend.deliver();
    QVERIFY(!capture.stitcher().started());
    QTRY_COMPARE_WITH_TIMEOUT(backend.requests, 2, 1000);
    backend.deliver();
    QCOMPARE(capture.stitcher().frameCount(), 1);
  }

  void stalledFrameRetriesOnceAndRequiresAFreshMatch() {
    DeferredBackend backend;
    ScrollCapturer  capture(&backend);
    QSignalSpy      previews(&capture, &ScrollCapturer::previewUpdated);
    bool            timerDuringPreview = false;
    connect(&capture,
            &ScrollCapturer::previewUpdated,
            &capture,
            [&](const QImage&, int state) {
              if (state != 2) {
                timerDuringPreview |= capture.m_timer.isActive();
              }
            });
    capture.start(config());
    QVERIFY(!capture.m_timer.isActive());  // Permission waits on first capture.
    const auto duplicate = backend.pending;
    backend.deliver();
    capture.tick();
    QCOMPARE(capture.m_timer.interval(), 2000);
    duplicate({});  // Previous successful request may not claim this one.
    QVERIFY(capture.isRunning());
    QVERIFY(capture.m_timer.isActive());
    auto firstLost = std::exchange(backend.pending, {});
    capture.m_timer.start(1);  // Exercise the timeout without sleeping 2 s.
    QTRY_COMPARE_WITH_TIMEOUT(previews.size(), 2, 1000);
    QCOMPARE(previews.last().at(1).toInt(), 2);
    QCOMPARE(capture.m_samples, 1);
    QCOMPARE(capture.stitcher().rejectedCount(), 0);
    QVERIFY(capture.m_timedOut);
    QVERIFY(capture.m_timer.isActive());  // Grace period before a single retry.
    capture.m_timer.start(1);
    QTRY_VERIFY_WITH_TIMEOUT(backend.pending, 1000);
    QCOMPARE(backend.requests, 3);
    firstLost({});
    QVERIFY(capture.m_timer.isActive());
    QCOMPARE(capture.m_timer.interval(), 2000);
    capture.m_timer.start(1);
    QTRY_VERIFY_WITH_TIMEOUT(!capture.m_timer.isActive(), 1000);
    QCOMPARE(backend.requests, 3);
    QVERIFY(capture.m_deadline.isActive());
    backend.deliver();  // Stale retry wakes capture but does not clear the
                        // warning.
    QCOMPARE(capture.m_samples, 1);
    QCOMPARE(previews.last().at(1).toInt(), 2);
    QTRY_VERIFY_WITH_TIMEOUT(backend.pending, 1000);
    backend.deliver();
    QCOMPARE(previews.last().at(1).toInt(), 1);
    QVERIFY(!timerDuringPreview);
    QVERIFY(!capture.m_timedOut);
    capture.stop();
    QVERIFY(!capture.isPartial());
  }

  void stalledFrameStopsAsPartial() {
    DeferredBackend backend;
    ScrollCapturer  capture(&backend);
    QSignalSpy      prompts(&capture, &ScrollCapturer::partialStopRequested);
    QSignalSpy      finished(&capture, &ScrollCapturer::finished);
    auto            cfg    = config();
    cfg.confirmPartialStop = true;
    for (int round = 0; round < 2; ++round) {
      capture.start(cfg);
      backend.deliver();
      capture.tick();
      capture.m_timer.start(1);
      QTRY_VERIFY_WITH_TIMEOUT(capture.m_timedOut, 1000);
      if (round == 0) {
        capture.stop();
        QCOMPARE(prompts.size(), 1);
        QVERIFY(finished.isEmpty());
        capture.resolvePartialStop(true);
      } else {
        capture.m_deadline.start(1);
        QTRY_VERIFY_WITH_TIMEOUT(!capture.isRunning(), 1000);
      }
      backend.deliver();  // Late request after completion.
      QCOMPARE(finished.size(), round + 1);
      QCOMPARE(prompts.size(), 1);
      QVERIFY(capture.isPartial());
      QVERIFY(capture.report().contains(QStringLiteral("Samples=1 Partial=1")));
    }
  }

  void restartSurvivesLostCallback() {
    DeferredBackend backend;
    ScrollCapturer  capture(&backend);
    capture.start(config());
    auto late = std::exchange(backend.pending, CaptureBackend::ImageCallback{});
    capture.stop();
    capture.start(config());
    QTRY_COMPARE_WITH_TIMEOUT(backend.requests, 2, 2000);
    late({});
    QVERIFY(capture.isRunning());
    QVERIFY(!capture.m_timer.isActive());
    backend.deliver();
    QCOMPARE(capture.stitcher().frameCount(), 1);
  }

  void synchronousStopDuringPreview() {
    DeferredBackend backend;
    ScrollCapturer  capture(&backend);
    QSignalSpy      progress(&capture, &ScrollCapturer::progress);
    QSignalSpy      finished(&capture, &ScrollCapturer::finished);
    connect(&capture,
            &ScrollCapturer::previewUpdated,
            &capture,
            &ScrollCapturer::stop);
    capture.start(config());
    backend.deliver();
    QCOMPARE(finished.size(), 1);
    QVERIFY(progress.isEmpty());
    QVERIFY(!capture.m_timer.isActive());
    QVERIFY(!capture.isRunning());
  }
};

}  // namespace pinpix

QTEST_GUILESS_MAIN(pinpix::TestScrollTiming)
#include "TestScrollTiming.moc"
