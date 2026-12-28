// Step 11 recording enhancements and post-recording editing tests (M29-M40)
#include "app/RecordingController.h"
#include "backend/CaptureBackend.h"
#include "config/Settings.h"
#include "record/AudioCapturer.h"
#include "record/GifEncoder.h"
#include "record/GifRecorder.h"
#include "record/InputHud.h"
#include "record/WebcamOverlay.h"
#include "ui/RecordingIndicator.h"
#include "ui/SaveExportDialog.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QPainter>
#include <QProcess>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

using namespace pinpix;

namespace {
class ColorStepBackend : public CaptureBackend {
public:
  explicit ColorStepBackend(QSize size = QSize(96, 72))
      : CaptureBackend(nullptr), m_size(size) {}
  QString name() const override { return QStringLiteral("stub-rec"); }
  bool    initialize(QString*) override { return true; }
  QVector<OutputInfo> outputs() const override {
    return {{QStringLiteral("stub-0"), QRect(0, 0, 800, 600), 1.0}};
  }
  QVector<WindowInfo> windows() const override { return {}; }
  void captureWindow(const WindowInfo&, ImageCallback) override {}
  void captureRect(const QRectF&, ImageCallback cb) override {
    CaptureImage cap;
    cap.image = QImage(m_size, QImage::Format_ARGB32);
    cap.image.fill(QColor((++m_n * 19) % 240, 80, 160));
    cap.scale = 1.0;
    cb(cap);
  }

private:
  QSize m_size;
  int   m_n = 0;
};
}  // namespace

class TestRecordingV2 : public QObject {
  Q_OBJECT
  QTemporaryDir m_home;

private slots:
  void initTestCase() {
    QVERIFY(m_home.isValid());
    QVERIFY(qputenv("HOME", QFile::encodeName(m_home.path())));
    const auto ownerOnly
        = QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner;
    QVERIFY(QDir().mkdir(m_home.filePath(".cache"), ownerOnly));
    QVERIFY(QDir().mkdir(m_home.filePath(".cache/pinpix"), ownerOnly));
    qRegisterMetaType<GifRecorder::Stats>("pinpix::GifRecorder::Stats");
  }

  void pauseResumeAndHudWebcamPostProcessing() {
    if (!GifEncoder::ffmpegAvailable()) { QSKIP("ffmpeg required"); }

    // M32: Keypress / mouse click HUD rendering
    InputHudOverlay hud;
    hud.setEnabled(true);
    hud.setHighlightCursor(false);
    hud.setRegion(QRectF(0, 0, 160, 120), 1.0);
    hud.recordClick(QPointF(40, 40), Qt::LeftButton, 100);
    hud.recordKey(
        InputHudOverlay::formatKeyEvent(Qt::Key_C, Qt::ControlModifier),
        120);
    QCOMPARE(InputHudOverlay::formatKeyEvent(Qt::Key_C, Qt::ControlModifier),
             QStringLiteral("Ctrl + C"));

    QImage frame(160, 120, QImage::Format_ARGB32);
    frame.fill(Qt::white);
    hud.compositeOnto(frame, 150);
    // Red ripple should appear near the click position, and a dark key capsule
    // centered at the bottom
    bool foundRed = false;
    for (int r = 10; r <= 20; ++r) {
      const QColor c = frame.pixelColor(40 + r, 40);
      if (c.red() > 180 && c.green() < 150) {
        foundRed = true;
        break;
      }
    }
    QVERIFY(foundRed);
    QVERIFY(frame.pixelColor(80, 96).red() < 80);  // Bottom key capsule

    // M33: Camera PiP overlay
    WebcamOverlay cam;
    cam.setEnabled(true);
    cam.setCorner(WebcamOverlay::Corner::BottomRight);
    cam.setScaleRatio(0.30);
    QImage camFrame(80, 60, QImage::Format_ARGB32);
    camFrame.fill(QColor(20, 180, 60));
    cam.setOverrideFrame(camFrame);

    QImage host(160, 120, QImage::Format_ARGB32);
    host.fill(Qt::black);
    cam.compositeOnto(host);
    // Bottom-right PiP region should turn green
    const QColor pipPixel = host.pixelColor(135, 95);
    QVERIFY2(pipPixel.green() > 150 && pipPixel.red() < 60,
             qPrintable(pipPixel.name()));

    // M30: GifRecorder pause/resume excludes paused duration
    ColorStepBackend backend(QSize(64, 48));
    GifRecorder      recorder;
    recorder.setDeferExport(true);
    QString err;
    QVERIFY2(recorder.start(&backend, QRectF(0, 0, 64, 48), 20, &err),
             qPrintable(err));
    QTest::qWait(160);
    QVERIFY(recorder.pause());
    QVERIFY(recorder.isPaused());
    const qint64 pausedElapsed = recorder.stats().elapsedMs;
    QTest::qWait(260);
    QVERIFY(recorder.resume());
    QVERIFY(!recorder.isPaused());
    QTest::qWait(140);
    QSignalSpy done(&recorder, &GifRecorder::finished);
    recorder.stop();
    QVERIFY(done.wait(30000));
    // Total recording duration should be near 300ms (well below 560ms including
    // the 260ms pause)
    QVERIFY2(recorder.stats().elapsedMs < pausedElapsed + 260,
             qPrintable(QStringLiteral("elapsed=%1 pausedAt=%2")
                            .arg(recorder.stats().elapsedMs)
                            .arg(pausedElapsed)));
    recorder.abort();
  }

  void audioArgsTrimCropSpeedAndAudioMux() {
    // M31: Single-track and dual-track amix argument construction
    AudioCaptureConfig dual;
    dual.captureSystem = true;
    dual.captureMic    = true;
    dual.systemSource  = QStringLiteral("sink0.monitor");
    dual.micSource     = QStringLiteral("mic0");
    dual.systemVolume  = 0.8;
    dual.micVolume     = 1.2;
    const QStringList args
        = AudioCapturer::buildCaptureArgs(dual,
                                          QStringLiteral("/tmp/test.wav"));
    QVERIFY(args.contains(QStringLiteral("sink0.monitor")));
    QVERIFY(args.contains(QStringLiteral("mic0")));
    const int fcIdx = args.indexOf(QStringLiteral("-filter_complex"));
    QVERIFY(fcIdx >= 0);
    QVERIFY(args.at(fcIdx + 1).contains(QStringLiteral("amix=inputs=2")));

    // M36: atempo filter chaining (0.25x and 4.0x)
    QCOMPARE(GifEncoder::buildAudioTempoFilter(0.25).size(), 2);
    QCOMPARE(GifEncoder::buildAudioTempoFilter(4.0).size(), 2);

    if (!GifEncoder::ffmpegAvailable()) { QSKIP("ffmpeg required"); }

    // Build a real 2s lossless intermediate recording to test preview
    // extraction, crop, trim, 2x speed, and audio muxing
    GifEncoder enc;
    QString    err;
    QVERIFY2(enc.start(QSize(120, 80), 10, &err), qPrintable(err));
    for (int i = 0; i < 20; ++i) {
      QImage f(120, 80, QImage::Format_ARGB32);
      f.fill(QColor(i * 12, 100, 220 - i * 8));
      QVERIFY2(enc.writeFrame(f, &err), qPrintable(err));
    }
    QVERIFY2(enc.closeIntermediate(&err), qPrintable(err));
    const QString inter = enc.intermediatePath();

    // M34: Preview frame extraction and duration probing
    const QImage preview
        = GifEncoder::extractPreviewFrame(inter, 500, QSize(100, 100));
    QVERIFY(!preview.isNull());
    QCOMPARE(GifEncoder::probeVideoSize(inter), QSize(120, 80));
    QVERIFY(GifEncoder::probeDurationMs(inter) >= 1800);

    // Generate a 2s synthetic sine-wave audio track
    const QString wavPath = m_home.filePath(QStringLiteral("tone.wav"));
    QProcess      tone;
    tone.start(GifEncoder::ffmpegPath(),
               {QStringLiteral("-hide_banner"),
                QStringLiteral("-loglevel"),
                QStringLiteral("error"),
                QStringLiteral("-f"),
                QStringLiteral("lavfi"),
                QStringLiteral("-i"),
                QStringLiteral("sine=frequency=440:duration=2"),
                QStringLiteral("-y"),
                wavPath});
    QVERIFY(tone.waitForFinished(10000));
    QCOMPARE(tone.exitCode(), 0);

    // M34 + M35 + M36 + M31: Trim 0.4s..1.6s + crop 60x40 + 2x speed + audio
    // muxing export to MP4
    if (!GifEncoder::mp4Encoder().isEmpty()) {
      const QString mp4Out = m_home.filePath(QStringLiteral("edited.mp4"));
      RecordingExportOptions opts;
      opts.startMs   = 400;
      opts.endMs     = 1600;
      opts.cropRect  = QRect(10, 10, 60, 40);
      opts.speed     = 2.0;
      opts.quality   = 1;
      opts.audioPath = wavPath;
      QVERIFY2(GifEncoder::transcode(inter, mp4Out, 10, opts, &err),
               qPrintable(err));
      QCOMPARE(GifEncoder::probeVideoSize(mp4Out), QSize(60, 40));
      const qint64 dur = GifEncoder::probeDurationMs(mp4Out);
      QVERIFY2(dur >= 300 && dur <= 1000, qPrintable(QString::number(dur)));

      // Verify output MP4 contains an audio stream
      QProcess probe;
      probe.start(QStringLiteral("ffprobe"),
                  {QStringLiteral("-v"),
                   QStringLiteral("error"),
                   QStringLiteral("-select_streams"),
                   QStringLiteral("a"),
                   QStringLiteral("-show_entries"),
                   QStringLiteral("stream=codec_type"),
                   QStringLiteral("-of"),
                   QStringLiteral("default=noprint_wrappers=1:nokey=1"),
                   mp4Out});
      QVERIFY(probe.waitForFinished(5000));
      QVERIFY(probe.readAllStandardOutput().contains("audio"));
    }

    // M34 + M35 + M36: Crop + speed-adjusted export to GIF
    const QString gifOut = m_home.filePath(QStringLiteral("edited.gif"));
    RecordingExportOptions gifOpts;
    gifOpts.startMs  = 200;
    gifOpts.endMs    = 1200;
    gifOpts.cropRect = QRect(0, 0, 64, 48);
    gifOpts.speed    = 2.0;
    gifOpts.quality  = 0;
    QVERIFY2(GifEncoder::transcode(inter, gifOut, 10, gifOpts, &err),
             qPrintable(err));
    QVERIFY(QFileInfo(gifOut).size() > 100);
    enc.abort();
  }

  void crashRecoveryAndDialogOptions() {
    if (!GifEncoder::ffmpegAvailable()) { QSKIP("ffmpeg required"); }

    // M40: Create a recording cache + sidecar metadata with an exited PID to
    // verify discovery and export recovery
    QProcess child;
    child.start(QStringLiteral("/bin/cat"), QStringList{});
    QVERIFY(child.waitForStarted(5000));
    const qint64 deadPid = child.processId();
    QVERIFY(deadPid > 0);
    child.closeWriteChannel();
    QVERIFY(child.waitForFinished(5000));

    GifEncoder enc;
    QString    err;
    QVERIFY2(enc.start(QSize(48, 36), 10, &err), qPrintable(err));
    QImage f(48, 36, QImage::Format_ARGB32);
    f.fill(Qt::cyan);
    QVERIFY2(enc.writeFrame(f, &err), qPrintable(err));
    QVERIFY2(enc.closeIntermediate(&err), qPrintable(err));
    const QString orig = enc.intermediatePath();
    const QString fakeCrash
        = QDir(GifEncoder::intermediateDirectory())
              .filePath(
                  QStringLiteral("pinpix-record-%1-Rec001.mkv").arg(deadPid));
    QVERIFY(QFile::copy(orig, fakeCrash));
    enc.abort();
    QVERIFY(GifEncoder::writeRecoverySidecar(fakeCrash, 12, QSize(48, 36)));

    const auto found = GifEncoder::findRecoverableRecordings();
    QVERIFY(!found.isEmpty());
    bool                 matched = false;
    RecoverableRecording target;
    for (const auto& r : found) {
      if (r.path == fakeCrash) {
        matched = true;
        target  = r;
        break;
      }
    }
    QVERIFY(matched);
    QCOMPARE(target.fps, 12);
    QCOMPARE(target.size, QSize(48, 36));

    GifRecorder recorder;
    QVERIFY(recorder.adoptRecoverableRecording(target));
    QVERIFY(recorder.hasPendingExport());
    const QString recoveredGif
        = m_home.filePath(QStringLiteral("recovered.gif"));
    QVERIFY2(recorder.exportTo(recoveredGif, &err), qPrintable(err));
    QVERIFY(QFileInfo(recoveredGif).size() > 0);
    QVERIFY(!QFile::exists(fakeCrash));

    // PP20 regression: 0-byte and corrupted MKV files with valid sidecars must
    // be flagged unreadable, rejected by adoptRecoverableRecording without
    // deleting them, and must not block subsequent recordings.
    const QString emptyMkv
        = QDir(GifEncoder::intermediateDirectory())
              .filePath(
                  QStringLiteral("pinpix-record-%1-Empty0.mkv").arg(deadPid));
    const QString junkMkv
        = QDir(GifEncoder::intermediateDirectory())
              .filePath(
                  QStringLiteral("pinpix-record-%1-Junk01.mkv").arg(deadPid));
    {
      QFile ef(emptyMkv);
      QVERIFY(ef.open(QIODevice::WriteOnly));
    }
    {
      QFile jf(junkMkv);
      QVERIFY(jf.open(QIODevice::WriteOnly));
      jf.write(QByteArray(5120, 'X'));
    }
    QVERIFY(GifEncoder::writeRecoverySidecar(emptyMkv, 15, QSize(320, 180)));
    QVERIFY(GifEncoder::writeRecoverySidecar(junkMkv, 15, QSize(320, 180)));

    const auto damagedList = GifEncoder::findRecoverableRecordings();
    bool       sawEmpty = false, sawJunk = false;
    for (const auto& item : damagedList) {
      if (item.path == emptyMkv) {
        sawEmpty = true;
        QVERIFY(!item.readable);
        QVERIFY(!item.damageReason.isEmpty());
        QVERIFY(!recorder.adoptRecoverableRecording(item));
      } else if (item.path == junkMkv) {
        sawJunk = true;
        QVERIFY(!item.readable);
        QVERIFY(!item.damageReason.isEmpty());
        QVERIFY(!recorder.adoptRecoverableRecording(item));
      }
    }
    QVERIFY(sawEmpty);
    QVERIFY(sawJunk);
    QVERIFY(!recorder.hasPendingExport());
    // Original damaged files must NOT be silently deleted.
    QVERIFY(QFile::exists(emptyMkv));
    QVERIFY(QFile::exists(junkMkv));
    GifEncoder::removeRecoverySidecar(emptyMkv);
    GifEncoder::removeRecoverySidecar(junkMkv);
    QFile::remove(emptyMkv);
    QFile::remove(junkMkv);

    // M29/M34-M38: SaveExportDialog post-recording edit options + countdown
    // indicator
    SaveExportDialog dlg;
    dlg.setRecording(20, 2000, {}, true);
    dlg.setRecordingMedia(QString(), QSize(320, 240), 2000, f);
    dlg.setRecoverableCount(1);
    dlg.setCanRerecord(true);
    const auto opts = dlg.recordingExportOptions();
    QCOMPARE(opts.startMs, 0);
    QCOMPARE(opts.endMs, -1);
    QVERIFY(qFuzzyCompare(opts.speed, 1.0));
    QCOMPARE(opts.quality, 2);

    RecordingIndicator ind;
    ind.showCountdown(QRectF(100, 100, 200, 150), 3);
    QVERIFY(ind.isVisible());
    ind.hideIndicator();

    // evdev key-name mapping and recording audio source persistence
    QCOMPARE(InputHudOverlay::evdevKeyName(30), QStringLiteral("A"));
    QCOMPARE(InputHudOverlay::evdevKeyName(28), QStringLiteral("Enter"));
    QCOMPARE(InputHudOverlay::evdevKeyName(57), QStringLiteral("Space"));

    Settings settings;
    settings.setRecordSystemSource(QStringLiteral("sink.test.monitor"));
    settings.setRecordMicSource(QStringLiteral("mic.test"));
    QCOMPARE(settings.recordSystemSource(),
             QStringLiteral("sink.test.monitor"));
    QCOMPARE(settings.recordMicSource(), QStringLiteral("mic.test"));
  }

  void webcamOverlayClearsStaleFrameOnStopAndFailedRestart() {
    // M33 regression: stopping or failing to restart must never leave stale
    // camera frames from a previous recording (privacy risk)
    WebcamOverlay cam;
    cam.setEnabled(true);
    cam.setCorner(WebcamOverlay::Corner::BottomRight);
    cam.setScaleRatio(0.25);

    QImage prev(80, 60, QImage::Format_ARGB32);
    prev.fill(QColor(220, 40, 180));
    cam.setOverrideFrame(prev);
    QVERIFY(!cam.latestFrame().isNull());

    QImage hostBefore(160, 120, QImage::Format_ARGB32);
    hostBefore.fill(QColor(30, 30, 30));
    cam.compositeOnto(hostBefore);
    QVERIFY(hostBefore.pixelColor(140, 100) != QColor(30, 30, 30));

    // 1) stop() must clear cached frames immediately
    cam.stop();
    QVERIFY(cam.latestFrame().isNull());

    // 2) After injecting a stale frame, failing to restart with a nonexistent
    // device must clear it with zero leakage
    cam.setOverrideFrame(prev);
    cam.setDevicePath(m_home.filePath(QStringLiteral("nonexistent-video-dev")));
    QString err;
    QVERIFY(!cam.start(&err));
    QVERIFY(!err.isEmpty());
    QVERIFY(cam.latestFrame().isNull());

    QImage hostAfter(160, 120, QImage::Format_ARGB32);
    hostAfter.fill(QColor(30, 30, 30));
    cam.compositeOnto(hostAfter);
    QImage expected(160, 120, QImage::Format_ARGB32);
    expected.fill(QColor(30, 30, 30));
    QCOMPARE(hostAfter, expected);
  }

  void failedExportPreservesRecoveryAndValidatesManagedAudioPath() {
    if (!GifEncoder::ffmpegAvailable()) { QSKIP("ffmpeg required"); }
    // R1-03 & R1-11a regression: releasePendingForRecovery() keeps the closed
    // MKV, recovery sidecar, and managed audio WAV intact across
    // ~GifRecorder(), while findRecoverableRecordings() ignores untrusted
    // audioPath values.
    const QString recDir = GifEncoder::intermediateDirectory();
    QVERIFY(QDir().mkpath(recDir));
    QVERIFY(QFile::setPermissions(
        recDir,
        QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));

    const QString managedWav
        = QDir(recDir).filePath(QStringLiteral("pinpix-audio-999991.wav"));
    {
      QFile wf(managedWav);
      QVERIFY(wf.open(QIODevice::WriteOnly));
      wf.write(QByteArray(128, 'A'));
    }
    QVERIFY(GifEncoder::isManagedAudioFile(managedWav));

    const QString externalFile = m_home.filePath(QStringLiteral("outside.wav"));
    {
      QFile ef(externalFile);
      QVERIFY(ef.open(QIODevice::WriteOnly));
      ef.write(QByteArray(128, 'E'));
    }
    QVERIFY(!GifEncoder::isManagedAudioFile(externalFile));

    const QString symlinkWav
        = QDir(recDir).filePath(QStringLiteral("pinpix-audio-999992.wav"));
    QVERIFY(QFile::link(externalFile, symlinkWav));
    QVERIFY(!GifEncoder::isManagedAudioFile(symlinkWav));
    QFile::remove(symlinkWav);

    QString keptIntermediate;
    {
      ColorStepBackend backend(QSize(64, 48));
      GifRecorder      recorder;
      recorder.setDeferExport(true);
      recorder.setAudioPath(managedWav);
      QString err;
      QVERIFY2(recorder.start(&backend, QRectF(0, 0, 64, 48), 10, &err),
               qPrintable(err));
      QTest::qWait(150);
      QSignalSpy done(&recorder, &GifRecorder::finished);
      recorder.stop();
      QVERIFY(done.wait(30000));
      QVERIFY(recorder.hasPendingExport());
      keptIntermediate = recorder.intermediatePath();
      QVERIFY(QFileInfo::exists(keptIntermediate));
      recorder.releasePendingForRecovery();
      // Destructor runs here and must NOT delete the released recovery clip.
    }
    QVERIFY(QFileInfo::exists(keptIntermediate));
    QVERIFY(
        QFileInfo::exists(GifEncoder::recoverySidecarPath(keptIntermediate)));
    QVERIFY(QFileInfo::exists(managedWav));

    // Rename to a dead PID and inject an untrusted audioPath into a second
    // sidecar to verify findRecoverableRecordings() strips foreign paths.
    const QString deadMkv
        = QDir(recDir).filePath(QStringLiteral("pinpix-record-999993.mkv"));
    QFile::remove(deadMkv);
    QVERIFY(QFile::rename(keptIntermediate, deadMkv));
    GifEncoder::removeRecoverySidecar(keptIntermediate);
    QVERIFY(GifEncoder::writeRecoverySidecar(deadMkv,
                                             10,
                                             QSize(64, 48),
                                             externalFile));

    const auto recs    = GifEncoder::findRecoverableRecordings();
    bool       sawDead = false;
    for (const auto& rec : recs) {
      if (rec.path == deadMkv) {
        sawDead = true;
        QVERIFY(rec.readable);
        QVERIFY(rec.audioPath.isEmpty());
      }
    }
    QVERIFY(sawDead);

    GifEncoder::removeRecoverySidecar(deadMkv);
    QFile::remove(deadMkv);
    QFile::remove(managedWav);
    QVERIFY(QFileInfo::exists(externalFile));
  }

  void stopCancelsPendingTransitionAndCountdown() {
    // R2-01 regression: stopRecording() arriving during the post-selection
    // overlay fade-out transition must invalidate the pending transition token
    // so stale callbacks never start recording, and stop during countdown must
    // cancel cleanly without starting capture.
    ColorStepBackend backend(QSize(64, 48));
    Settings         settings;
    settings.setRecordCountdownSeconds(5);
    RecordingIndicator indicator;
    bool               overlayCancelled = false;

    RecordingHost host;
    host.settings            = &settings;
    host.backend             = &backend;
    host.indicator           = &indicator;
    host.virtualGeometry     = []() { return QRect(0, 0, 800, 600); };
    host.interactiveGeometry = []() { return QRect(0, 0, 800, 600); };
    host.isOverlayVisible    = []() { return false; };
    host.isOneShot           = []() { return false; };
    host.startRecordOverlay  = [](const QVector<WindowInfo>&) {};
    host.cancelRecordOverlay = [&]() { overlayCancelled = true; };

    RecordingController controller(std::move(host));

    // 1) Interactive request -> user releases selection (transition pending) ->
    // stopRecording() arrives before hide timer fires -> stale transition
    // callback must return Cancelled and never start recording.
    RecordingRequest req;
    req.hasRect          = false;
    req.seconds          = 2;
    req.quitWhenFinished = false;
    QVERIFY(controller.startRecordingRequest(req));
    QVERIFY(controller.isRecordIntent());
    const quint64 gen = controller.beginRecordTransition();
    QVERIFY(controller.isRecordTransitionPending());
    QVERIFY(!controller.isRecordIntent());

    controller.stopRecording();
    QVERIFY(overlayCancelled);
    QVERIFY(!controller.isRecordTransitionPending());

    SelectionResult sel;
    sel.mode        = SelectionMode::Rect;
    sel.logicalRect = QRectF(10, 10, 120, 90);
    QCOMPARE(controller.beginTransitionedRecording(gen, sel),
             RecordingController::TransitionResult::Cancelled);
    QVERIFY(!controller.isRecording());
    QVERIFY(!controller.isCountdownActive());

    // 2) Countdown active -> stopRecording() cancels countdown cleanly without
    // starting capture.
    QVERIFY(controller.startRecordingRequest(req));
    const quint64 gen2 = controller.beginRecordTransition();
    QCOMPARE(controller.beginTransitionedRecording(gen2, sel),
             RecordingController::TransitionResult::Started);
    QVERIFY(controller.isCountdownActive());
    QVERIFY(!controller.isRecording());

    controller.stopRecording();
    QVERIFY(!controller.isCountdownActive());
    QVERIFY(!controller.isRecording());
    QVERIFY(!indicator.isVisible());
  }
};

QTEST_MAIN(TestRecordingV2)
#include "TestRecordingV2.moc"
