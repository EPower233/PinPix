// Recorder: timed capture / frame-drop policy / post-stop encoding (using a
// fake backend)
#include "record/GifRecorder.h"

#include "backend/CaptureBackend.h"
#include "record/GifEncoder.h"

#include <QDir>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest>

using namespace pinpix;

namespace {

/// Fake backend: returns fixed-size solid frames after a configured delay
class StubBackend : public CaptureBackend {
public:
  explicit StubBackend(int delayMs = 0)
      : CaptureBackend(nullptr), m_delayMs(delayMs) {}

  QString             name() const override { return QStringLiteral("stub"); }
  bool                initialize(QString*) override { return true; }
  QVector<OutputInfo> outputs() const override {
    return {{QStringLiteral("stub-0"), QRect(0, 0, 800, 600), 1.0}};
  }
  QVector<WindowInfo> windows() const override { return {}; }
  void captureWindow(const WindowInfo&, ImageCallback) override {}

  void captureRect(const QRectF&, ImageCallback callback) override {
    ++requests;
    const auto deliver = [this, callback]() {
      CaptureImage image;
      image.image = QImage(m_size, QImage::Format_ARGB32);
      image.image.fill(QColor(++m_frame % 255, 60, 120));
      image.scale = 1.0;
      callback(image);
    };
    if (m_delayMs > 0) {
      QTimer::singleShot(m_delayMs, this, deliver);
    } else {
      deliver();
    }
  }

  int   requests = 0;
  QSize m_size{64, 48};

private:
  int m_delayMs = 0;
  int m_frame   = 0;
};

}  // namespace

class TestGifRecorder : public QObject {
  Q_OBJECT
  QTemporaryDir m_home;

private slots:
  void initTestCase() {
    QVERIFY(m_home.isValid());
    QVERIFY(qputenv("HOME", QFile::encodeName(m_home.path())));
    QCOMPARE(GifEncoder::intermediateDirectory(),
             m_home.filePath(".cache/pinpix/recording"));
    qRegisterMetaType<GifRecorder::Stats>("pinpix::GifRecorder::Stats");
  }

  void capturesAtRequestedRate() {
    if (!GifEncoder::ffmpegAvailable()) {
      QSKIP(
          "ffmpeg not available on this host; skipping (required for recording "
          "encoding)");
    }

    StubBackend   backend(0);
    GifRecorder   recorder;
    const QString gifPath = m_home.filePath("recorder.gif");
    recorder.setOutputPath(gifPath);
    QString error;
    QVERIFY2(recorder.start(&backend, QRectF(0, 0, 64, 48), 30, &error),
             qPrintable(error));
    QVERIFY(recorder.isRecording());
    QCOMPARE(recorder.fps(), 30);

    QSignalSpy finished(&recorder, &GifRecorder::finished);
    QTest::qWait(320);
    recorder.stop();
    QVERIFY(finished.wait(30000));

    const auto stats = recorder.stats();
    // 30fps for ~320ms: expect ~10 frames within +/-3 (timer jitter +
    // synchronous first frame)
    QVERIFY2(stats.captured >= 7 && stats.captured <= 14,
             qPrintable(QStringLiteral("captured=%1").arg(stats.captured)));
    QCOMPARE(stats.failed, 0);
    QVERIFY(stats.elapsedMs >= 250);
    QCOMPARE(finished.first().at(2).toString(), QString());  // No error
    QCOMPARE(finished.first().at(0).toString(), gifPath);
    QVERIFY2(QFile::exists(gifPath), qPrintable(gifPath));
    QFile::remove(gifPath);
    QVERIFY(!recorder.isRecording());
  }

  void dropsFramesInsteadOfQueueing() {
    if (!GifEncoder::ffmpegAvailable()) {
      QSKIP("ffmpeg not available on this host; skipping");
    }

    // Each frame takes 60ms while triggered at 30fps (33ms) -> inevitably
    // overlaps the previous in-flight frame
    StubBackend   backend(60);
    GifRecorder   recorder;
    const QString gifPath = m_home.filePath("recorder-drop.gif");
    recorder.setOutputPath(gifPath);
    QString error;
    QVERIFY2(recorder.start(&backend, QRectF(0, 0, 64, 48), 30, &error),
             qPrintable(error));

    QSignalSpy finished(&recorder, &GifRecorder::finished);
    QTest::qWait(400);
    recorder.stop();
    QVERIFY(finished.wait(30000));

    const auto stats = recorder.stats();
    QVERIFY2(
        stats.dropped > 0,
        "Slow backend must drop frames instead of queuing capture requests");
    QVERIFY(stats.requested > stats.captured);
    QVERIFY(stats.dropRate() > 0.2);
    QFile::remove(gifPath);
  }

  void rejectsTinyRegion() {
    StubBackend backend(0);
    GifRecorder recorder;
    QString     error;
    QVERIFY(!recorder.start(&backend, QRectF(0, 0, 1, 1), 15, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!recorder.isRecording());
  }

  void slowBackendPreservesPlaybackDuration() {
    if (!GifEncoder::ffmpegAvailable()) { QSKIP("ffmpeg required"); }
    QTemporaryDir output;
    const QString path = output.filePath(GifEncoder::mp4Encoder().isEmpty()
                                             ? QStringLiteral("slow.gif")
                                             : QStringLiteral("slow.mp4"));
    StubBackend   backend(120);
    GifRecorder   recorder;
    recorder.setOutputPath(path);
    QString error;
    QVERIFY2(recorder.start(&backend, QRectF(0, 0, 64, 48), 30, &error),
             qPrintable(error));
    QSignalSpy finished(&recorder, &GifRecorder::finished);
    QTest::qWait(1200);
    recorder.stop();
    QVERIFY(finished.wait(30000));
    QVERIFY(recorder.stats().dropped > 0);
    QCOMPARE(finished.first().at(2).toString(), QString());
    QProcess probe;
    probe.start(QStringLiteral("ffprobe"),
                {"-v",
                 "error",
                 "-show_entries",
                 "format=duration",
                 "-of",
                 "default=noprint_wrappers=1:nokey=1",
                 path});
    QVERIFY(probe.waitForFinished(10000));
    const double duration = probe.readAllStandardOutput().trimmed().toDouble();
    const double expected = recorder.stats().elapsedMs / 1000.0;
    QVERIFY2(qAbs(duration - expected) < 0.1,
             qPrintable(QStringLiteral("duration=%1 elapsed=%2")
                            .arg(duration)
                            .arg(expected)));
  }

  void asyncExportIsExclusiveAndRetryable() {
    if (!GifEncoder::ffmpegAvailable()) { QSKIP("ffmpeg required"); }
    QTemporaryDir dir;
    StubBackend   backend;
    GifRecorder   recorder;
    recorder.setDeferExport(true);
    QString error;
    QVERIFY2(recorder.start(&backend, QRectF(0, 0, 64, 48), 10, &error),
             qPrintable(error));
    QSignalSpy finished(&recorder, &GifRecorder::finished);
    recorder.stop();
    QVERIFY(finished.wait(30000));
    QVERIFY(recorder.hasPendingExport());
    QStringList   replies;
    const QString path = dir.filePath("async.gif");
    auto          done = [&](const QString& message) {
      QCOMPARE(QThread::currentThread(), recorder.thread());
      replies << message;
    };
    QVERIFY(recorder.exportAsync(QString(), done));
    QVERIFY(recorder.isFinishing());
    QVERIFY(!recorder.exportAsync(path, done));
    QTRY_COMPARE_WITH_TIMEOUT(replies.size(), 1, 10000);
    QVERIFY(!replies.first().isEmpty());
    QVERIFY(recorder.hasPendingExport());
    QVERIFY(recorder.exportAsync(path, done));
    QVERIFY(!recorder.hasPendingExport());
    QVERIFY(!recorder.exportAsync(path, done));
    QTRY_COMPARE_WITH_TIMEOUT(replies.size(), 2, 10000);
    QVERIFY2(replies.last().isEmpty(), qPrintable(replies.last()));
    QVERIFY(QFileInfo(path).size() > 0);
    QVERIFY(!recorder.isFinishing());
    QVERIFY(!recorder.hasPendingExport());
  }

  void pollingHonorsMp4IntermediateAndClearsExportState() {
    if (!GifEncoder::ffmpegAvailable()) { QSKIP("ffmpeg required"); }
    QTemporaryDir output;
    StubBackend   backend;
    GifRecorder   recorder;
    recorder.setLossless(false);
    recorder.setDeferExport(true);
    QString       error;
    const QString encoder = GifEncoder::mp4Encoder();
    if (encoder.isEmpty()) {
      QVERIFY(!recorder.start(&backend, QRectF(0, 0, 64, 48), 15, &error));
      QVERIFY(error.contains(QStringLiteral("libaom-av1")));
      QVERIFY(!recorder.isRecording());
      return;
    }
    QVERIFY2(recorder.start(&backend, QRectF(0, 0, 64, 48), 15, &error),
             qPrintable(error));
    QSignalSpy finished(&recorder, &GifRecorder::finished);
    recorder.stop();
    QVERIFY(finished.wait(30000));
    QVERIFY(recorder.hasPendingExport());
    const QDir    recordings(GifEncoder::intermediateDirectory());
    const QString filter = QStringLiteral("pinpix-record-%1-??????.mp4")
                               .arg(QCoreApplication::applicationPid());
    const auto    files
        = recordings.entryList({filter}, QDir::Files | QDir::NoSymLinks);
    QCOMPARE(files.size(), 1);
    const QString intermediate = recordings.filePath(files.first());
    QVERIFY(QFile::exists(intermediate));
    QProcess probe;
    probe.start(QStringLiteral("ffprobe"),
                {"-v",
                 "error",
                 "-show_entries",
                 "stream=codec_name",
                 "-of",
                 "default=noprint_wrappers=1",
                 intermediate});
    QVERIFY(probe.waitForFinished(10000));
    QCOMPARE(probe.exitCode(), 0);
    const auto expected = encoder == QStringLiteral("libx264")
                              ? "codec_name=h264"
                              : "codec_name=av1";
    QVERIFY(probe.readAllStandardOutput().contains(expected));
    QVERIFY(!recorder.exportTo(QString(), &error));
    QVERIFY(recorder.hasPendingExport());
    QVERIFY(QFile::exists(intermediate));
    QVERIFY2(recorder.exportTo(output.filePath(QStringLiteral("result.mp4")),
                               &error),
             qPrintable(error));
    QVERIFY(!recorder.hasPendingExport());
    QVERIFY(!QFile::exists(intermediate));
  }

  void switchingFromProviderToPollingUsesNewSource() {
    if (!GifEncoder::ffmpegAvailable()) { QSKIP("ffmpeg required"); }
    QImage frame(64, 48, QImage::Format_ARGB32);
    frame.fill(Qt::blue);
    GifRecorder recorder;
    recorder.setDeferExport(true);
    QString error;
    QVERIFY(recorder.startFromProvider([frame] { return frame; },
                                       frame.size(),
                                       QRectF(0, 0, 64, 48),
                                       30,
                                       &error));
    QSignalSpy finished(&recorder, &GifRecorder::finished);
    recorder.stop();
    QVERIFY(finished.wait(30000));
    finished.clear();
    StubBackend backend;
    QVERIFY(recorder.start(&backend, QRectF(0, 0, 64, 48), 30, &error));
    QTest::qWait(150);
    recorder.stop();
    QVERIFY(finished.wait(30000));
    QVERIFY(backend.requests > 1);
    QVERIFY(recorder.lastFrame().pixelColor(0, 0) != QColor(Qt::blue));
  }

  void asyncWriterHandlesRgb32ZeroCopyAndJitterCatchUp() {
    if (!GifEncoder::ffmpegAvailable()) { QSKIP("ffmpeg required"); }

    // Simulate KWin ScreenShot2 returning Format_RGB32 with 18ms latency (zero
    // drops at 30fps = 33ms interval)
    class Rgb32JitterBackend : public CaptureBackend {
    public:
      QString name() const override { return QStringLiteral("rgb32-stub"); }
      bool    initialize(QString*) override { return true; }
      QVector<OutputInfo> outputs() const override {
        return {{QStringLiteral("out"), QRect(0, 0, 1280, 720), 1.0}};
      }
      QVector<WindowInfo> windows() const override { return {}; }
      void captureWindow(const WindowInfo&, ImageCallback) override {}
      void captureRect(const QRectF&, ImageCallback cb) override {
        const int idx = ++n;
        // Inject a 36ms single-frame jitter on frame 5 (just over 33ms period)
        // to verify single-slot catch-up drops no frames
        const int delay = (idx == 5) ? 36 : 14;
        QTimer::singleShot(delay, this, [cb, idx]() {
          CaptureImage img;
          img.image = QImage(320, 180, QImage::Format_RGB32);
          img.image.fill(QColor((idx * 23) % 250, 110, 180));
          img.scale = 1.0;
          cb(img);
        });
      }
      int n = 0;
    };

    QTemporaryDir output;
    QVERIFY(output.isValid());
    const QString path = output.filePath(GifEncoder::mp4Encoder().isEmpty()
                                             ? QStringLiteral("rgb32.gif")
                                             : QStringLiteral("rgb32.mp4"));
    Rgb32JitterBackend backend;
    GifRecorder        recorder;
    recorder.setOutputPath(path);
    QString error;
    QVERIFY2(recorder.start(&backend, QRectF(0, 0, 320, 180), 30, &error),
             qPrintable(error));
    QSignalSpy finished(&recorder, &GifRecorder::finished);
    QTest::qWait(500);
    recorder.stop();
    QVERIFY(finished.wait(30000));
    QCOMPARE(finished.first().at(2).toString(), QString());
    const auto stats = recorder.stats();
    QCOMPARE(stats.failed, 0);
    QCOMPARE(stats.dropped, 0);
    QVERIFY2(stats.captured >= 12, qPrintable(QString::number(stats.captured)));
    QVERIFY(QFileInfo(path).size() > 0);
  }
};

QTEST_MAIN(TestGifRecorder)
#include "tst_gifrecorder.moc"
