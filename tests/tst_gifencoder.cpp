// GIF encoder: CLI argument construction + end-to-end verification with real
// ffmpeg
#include "record/GifEncoder.h"

#include <sys/stat.h>
#include <unistd.h>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtEndian>
#include <QtTest>
#include <thread>

using namespace pinpix;

class TestGifEncoder : public QObject {
  Q_OBJECT
  QTemporaryDir m_home;

private slots:
  void initTestCase() {
    QVERIFY(m_home.isValid());
    QVERIFY(qputenv("HOME", QFile::encodeName(m_home.path())));
    QVERIFY(qputenv("TMPDIR", QFile::encodeName(m_home.path())));
    QCOMPARE(GifEncoder::intermediateDirectory(),
             m_home.filePath(".cache/pinpix/recording"));
    QCOMPARE(QStandardPaths::writableLocation(QStandardPaths::TempLocation),
             m_home.path());
    const auto ownerOnly
        = QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner;
    QVERIFY(QDir().mkdir(m_home.filePath(".cache"), ownerOnly));
    QVERIFY(QDir().mkdir(m_home.filePath(".cache/pinpix"), ownerOnly));
  }

  void removesOnlyDeadRecordings() {
    const QDir dir(GifEncoder::intermediateDirectory());
    const auto ownerOnly
        = QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner;
    QVERIFY(QDir().mkpath(dir.path()));
    QVERIFY(QFile::setPermissions(dir.path(), ownerOnly));
    QProcess child;
    child.start(QStringLiteral("/bin/cat"), QStringList{});
    QVERIFY(child.waitForStarted());
    const QString prefix
        = QStringLiteral("pinpix-record-%1").arg(child.processId());
    const QString     oldFile = dir.filePath(prefix + ".mkv");
    const QString     newFile = dir.filePath(prefix + "-abCDef.mp4");
    const QStringList kept{
        m_home.filePath(prefix + ".mkv"),
        dir.filePath(prefix + ".gif"),
        dir.filePath(prefix + ".mkv.bak"),
        dir.filePath(prefix + "-bad.mp4"),
        dir.filePath(prefix + ".mp4\n"),
        dir.filePath("pinpix-record-nan.mp4"),
        dir.filePath("pinpix-record-0.mp4"),
        dir.filePath("pinpix-record-0001.mp4"),
        dir.filePath("pinpix-record-4194304.mp4"),
        dir.filePath("pinpix-record-999999999999.mkv"),
        dir.filePath(QStringLiteral("pinpix-record-%1.mkv")
                         .arg(QCoreApplication::applicationPid()))};
    for (const QString& path : kept + QStringList{oldFile, newFile}) {
      QFile file(path);
      QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::NewOnly));
    }
    const QString symlink = dir.filePath(prefix + ".mp4");
    QVERIFY(QFile::link(kept.first(), symlink));
    const QString hardlink = dir.filePath(prefix + "-abcdef.mkv");
    QCOMPARE(::link(QFile::encodeName(kept.first()).constData(),
                    QFile::encodeName(hardlink).constData()),
             0);
    QCOMPARE(GifEncoder::cleanStaleIntermediates(), 0);
    child.closeWriteChannel();
    QVERIFY(child.waitForFinished());
    QCOMPARE(GifEncoder::cleanStaleIntermediates(), 2);
    QCOMPARE(GifEncoder::cleanStaleIntermediates(), 0);
    QVERIFY(!QFile::exists(oldFile));
    QVERIFY(!QFile::exists(newFile));
    for (const QString& path : kept) {
      QVERIFY2(QFile::exists(path), qPrintable(path));
    }
    QVERIFY(QFileInfo(symlink).isSymLink());
    QVERIFY(QFile::exists(hardlink));
  }

  void refusesLinkedRecordingDirectory() {
    const QString path = GifEncoder::intermediateDirectory();
    QTemporaryDir target;
    QVERIFY(target.isValid());
    const QString saved  = path + ".saved";
    const bool    exists = QFile::exists(path);
    if (exists) { QVERIFY(QDir().rename(path, saved)); }
    QVERIFY(QFile::link(target.path(), path));
    QFile file(target.filePath("pinpix-record-4194303.mp4"));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.close();
    QCOMPARE(GifEncoder::cleanStaleIntermediates(), 0);
    QVERIFY(file.exists());
    QVERIFY(QFile::remove(path));
    if (exists) { QVERIFY(QDir().rename(saved, path)); }
  }

  void concurrentEncodersUsePrivateFiles() {
    if (!GifEncoder::ffmpegAvailable()) { QSKIP("ffmpeg required"); }
    GifEncoder first, second;
    QString    error;
    QVERIFY2(first.start(QSize(32, 32), 10, &error), qPrintable(error));
    QVERIFY2(second.start(QSize(32, 32), 10, &error), qPrintable(error));
    QVERIFY(first.intermediatePath() != second.intermediatePath());
    const auto others = QFile::ReadGroup | QFile::WriteGroup | QFile::ExeGroup
                        | QFile::ReadOther | QFile::WriteOther
                        | QFile::ExeOther;
    QVERIFY(
        !(QFile::permissions(GifEncoder::intermediateDirectory()) & others));
    QVERIFY(!(QFile::permissions(first.intermediatePath()) & others));
    QCOMPARE(GifEncoder::cleanStaleIntermediates(), 0);
    first.abort();
    QVERIFY(QFile::exists(second.intermediatePath()));
  }

  void oddSizedMp4IsPadded_data() {
    QTest::addColumn<bool>("lossless");
    QTest::newRow("lossless-to-mp4") << true;
    QTest::newRow("direct-mp4") << false;
  }

  void oddSizedMp4IsPadded() {
    if (!GifEncoder::ffmpegAvailable()) { QSKIP("ffmpeg required"); }
    QFETCH(bool, lossless);
    QProcess capabilities;
    capabilities.start(GifEncoder::ffmpegPath(), {"-hide_banner", "-encoders"});
    QVERIFY(capabilities.waitForFinished(10000));
    QCOMPARE(capabilities.exitCode(), 0);
    const QByteArray list = capabilities.readAllStandardOutput();
    const bool       h264 = list.contains(" libx264 ");
    const bool       av1  = list.contains(" libaom-av1 ");
    QTemporaryDir    output;
    QVERIFY(output.isValid());
    const QString path = output.filePath(QStringLiteral("odd.mp4"));
    GifEncoder    encoder;
    encoder.setLossless(lossless);
    QString error;
    if (!h264 && !av1 && !lossless) {
      QVERIFY(!encoder.start(QSize(63, 47), 10, &error));
      QVERIFY(error.contains(QStringLiteral("libaom-av1")));
      return;
    }
    QVERIFY2(encoder.start(QSize(63, 47), 10, &error), qPrintable(error));
    QImage frame(63, 47, QImage::Format_ARGB32);
    frame.fill(Qt::red);
    QVERIFY2(encoder.writeFrame(frame, &error), qPrintable(error));
    if (!h264 && !av1) {
      QVERIFY(!encoder.finish(path, &error));
      QVERIFY(error.contains(QStringLiteral("libaom-av1")));
      QVERIFY(!QFile::exists(path));
      return;
    }
    QVERIFY2(encoder.finish(path, &error), qPrintable(error));
    QProcess probe;
    probe.start(QStringLiteral("ffprobe"),
                {"-v",
                 "error",
                 "-show_entries",
                 "stream=codec_name,width,height:format=format_name",
                 "-of",
                 "default=noprint_wrappers=1",
                 path});
    QVERIFY(probe.waitForFinished(10000));
    QCOMPARE(probe.exitCode(), 0);
    const QByteArray metadata = probe.readAllStandardOutput();
    QVERIFY(metadata.contains(h264 ? "codec_name=h264" : "codec_name=av1"));
    QVERIFY(metadata.contains("format_name=mov,mp4"));
    QVERIFY(metadata.contains("width=64"));
    QVERIFY(metadata.contains("height=48"));
  }

  void exportsAnimatedWebpFromLosslessRecording() {
    if (!GifEncoder::ffmpegAvailable()) { QSKIP("ffmpeg required"); }
    QProcess capabilities;
    capabilities.start(GifEncoder::ffmpegPath(), {"-hide_banner", "-encoders"});
    QVERIFY(capabilities.waitForFinished(10000));
    QCOMPARE(capabilities.exitCode(), 0);
    const bool supportsWebp
        = capabilities.readAllStandardOutput().contains(" libwebp_anim ");
    QTemporaryDir output;
    QVERIFY(output.isValid());
    const QString path = output.filePath(QStringLiteral("动画 测试.WeBp"));
    GifEncoder    encoder;
    QString       error;
    QImage        frame(63, 47, QImage::Format_ARGB32);
    QVERIFY2(encoder.start(frame.size(), 10, &error), qPrintable(error));
    for (int i = 0; i < 4; ++i) {
      frame.fill(QColor(i * 60, 100, 200 - i * 40));
      QVERIFY2(encoder.writeFrame(frame, &error), qPrintable(error));
    }
    QVERIFY2(encoder.closeIntermediate(&error), qPrintable(error));
    const QString intermediate = encoder.intermediatePath();
    QVERIFY(intermediate.endsWith(QStringLiteral(".mkv")));
    QVERIFY(!GifEncoder::transcode(intermediate, QString(), 10, &error));
    QVERIFY(!GifEncoder::transcode(intermediate, intermediate, 10, &error));
    QVERIFY(!GifEncoder::transcode(intermediate,
                                   path + QStringLiteral(".txt"),
                                   10,
                                   &error));
    QVERIFY(QFile::exists(intermediate));
    if (!supportsWebp) {
      QVERIFY(!GifEncoder::transcode(intermediate, path, 10, &error));
      QVERIFY(error.contains(QStringLiteral("libwebp_anim")));
      QVERIFY(!QFile::exists(path));
      QVERIFY(QFile::exists(intermediate));
      return;
    }
    QVERIFY2(GifEncoder::transcode(intermediate, path, 10, &error),
             qPrintable(error));
    QVERIFY(QFile::exists(intermediate));
    encoder.abort();
    QVERIFY(!QFile::exists(intermediate));

    // Some ffprobe versions only recognize static WebP; inspect RIFF animation
    // chunks and frame durations directly.
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QByteArray data = file.readAll();
    QVERIFY(data.size() > 12);
    QCOMPARE(data.left(4), QByteArray("RIFF"));
    QCOMPARE(data.mid(8, 4), QByteArray("WEBP"));
    QCOMPARE(qFromLittleEndian<quint32>(data.constData() + 4),
             quint32(data.size() - 8));
    int  frames = 0;
    bool loop   = false;
    for (qsizetype pos = 12; pos < data.size();) {
      QVERIFY(pos + 8 <= data.size());
      const QByteArray tag = data.mid(pos, 4);
      const qsizetype  size
          = qFromLittleEndian<quint32>(data.constData() + pos + 4);
      pos += 8;
      QVERIFY(pos + size <= data.size());
      if (tag == "ANIM") {
        QCOMPARE(size, 6);
        loop = data.mid(pos + 4, 2) == QByteArray(2, '\0');
      } else if (tag == "ANMF") {
        QVERIFY(size > 20);
        QCOMPARE(data.mid(pos + 12, 3), QByteArray::fromHex("640000"));
        QCOMPARE(data.mid(pos + 16, 4), QByteArray("VP8L"));
        ++frames;
      }
      pos += size + (size & 1);
    }
    QVERIFY(loop);
    QCOMPARE(frames, 4);
  }

  void failedTranscodePreservesDestination() {
    if (!GifEncoder::ffmpegAvailable()) { QSKIP("ffmpeg required"); }
    QTemporaryDir output;
    QVERIFY(output.isValid());
    QFile input(output.filePath(QStringLiteral("corrupt.mkv")));
    QVERIFY(input.open(QIODevice::WriteOnly));
    input.write("not a recording");
    input.close();
    QFile target(output.filePath(QStringLiteral("existing.gif")));
    QVERIFY(target.open(QIODevice::WriteOnly));
    target.write("original");
    target.close();
    QString error;
    QVERIFY(!GifEncoder::transcode(input.fileName(),
                                   target.fileName(),
                                   10,
                                   &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(input.exists());
    QVERIFY(target.open(QIODevice::ReadOnly));
    QCOMPARE(target.readAll(), QByteArray("original"));
    QCOMPARE(QDir(output.path()).entryList(QDir::Files | QDir::Hidden).size(),
             2);
  }

  void rawInputArgsCarrySizeAndFps() {
    const QStringList args
        = GifEncoder::rawInputArgs(QSize(320, 240),
                                   15,
                                   QStringLiteral("/tmp/x.mkv"));
    QVERIFY(args.contains(QStringLiteral("rawvideo")));
    QVERIFY(args.contains(QStringLiteral("bgra")));
    QVERIFY(args.contains(QStringLiteral("320x240")));
    QVERIFY(args.contains(QStringLiteral("15")));
    QVERIFY(args.contains(QStringLiteral("ffv1")));
    QCOMPARE(args.last(), QStringLiteral("/tmp/x.mkv"));
  }

  void gifArgsUsePaletteTwoPass() {
    const QStringList args
        = GifEncoder::gifEncodeArgs(QStringLiteral("/tmp/x.mkv"),
                                    QStringLiteral("/tmp/x.gif"),
                                    12);
    const QString filter = args.at(args.indexOf(QStringLiteral("-vf")) + 1);
    QVERIFY(filter.contains(QStringLiteral("fps=12")));
    QVERIFY(filter.contains(QStringLiteral("palettegen")));
    QVERIFY(filter.contains(QStringLiteral("paletteuse")));
    QVERIFY(args.contains(QStringLiteral("-loop")));
    QCOMPARE(args.last(), QStringLiteral("/tmp/x.gif"));
  }

  void encodesRealGifWithFfmpeg() {
    if (!GifEncoder::ffmpegAvailable()) {
      QSKIP(
          "ffmpeg not available on this host; skipping real encoding "
          "verification");
    }

    const QSize   size(64, 48);
    const int     fps     = 10;
    const int     frames  = 10;
    const QString gifPath = m_home.filePath("encoder.gif");

    GifEncoder encoder;
    QString    error;
    QVERIFY2(encoder.start(size, fps, &error), qPrintable(error));
    const QString intermediate = encoder.intermediatePath();
    QVERIFY(!intermediate.isEmpty());

    for (int frame = 0; frame < frames; ++frame) {
      QImage image(size, QImage::Format_ARGB32);
      image.fill(QColor(frame * 20, 40, 200 - frame * 10));
      QVERIFY2(encoder.writeFrame(image, &error), qPrintable(error));
    }
    QCOMPARE(encoder.frameCount(), frames);
    QVERIFY2(encoder.finish(gifPath, &error), qPrintable(error));

    // Intermediate file must be removed and the GIF must exist
    QVERIFY2(!QFile::exists(intermediate),
             "FFV1 intermediate file should have been removed");
    QVERIFY(QFile::exists(gifPath));
    QVERIFY(QFileInfo(gifPath).size() > 0);

    // Verify dimensions and frame count in the final GIF using ffprobe
    QProcess probe;
    probe.start(QStringLiteral("ffprobe"),
                {QStringLiteral("-v"),
                 QStringLiteral("error"),
                 QStringLiteral("-select_streams"),
                 QStringLiteral("v:0"),
                 QStringLiteral("-show_entries"),
                 QStringLiteral("stream=width,height,nb_frames"),
                 QStringLiteral("-of"),
                 QStringLiteral("default=noprint_wrappers=1"),
                 gifPath});
    QVERIFY(probe.waitForFinished(20000));
    const QString out = QString::fromLocal8Bit(probe.readAllStandardOutput());
    QVERIFY2(out.contains(QStringLiteral("width=64")), qPrintable(out));
    QVERIFY2(out.contains(QStringLiteral("height=48")), qPrintable(out));
    QVERIFY2(out.contains(QStringLiteral("nb_frames=10")), qPrintable(out));

    QFile::remove(gifPath);
  }

  void rejectsInconsistentFrameSize() {
    if (!GifEncoder::ffmpegAvailable()) {
      QSKIP("ffmpeg not available on this host; skipping");
    }

    GifEncoder encoder;
    QString    error;
    QVERIFY2(encoder.start(QSize(32, 32), 10, &error), qPrintable(error));
    QImage wrong(16, 16, QImage::Format_ARGB32);
    wrong.fill(Qt::red);
    QVERIFY(!encoder.writeFrame(wrong,
                                &error));  // Dimension changes must be rejected
    QVERIFY(!error.isEmpty());
    encoder.abort();
  }

  void acceptsUmask0002ParentCacheAndReportsUnsafePaths() {
    if (!GifEncoder::ffmpegAvailable()) { QSKIP("ffmpeg required"); }
    const QString cacheDir = m_home.filePath(QStringLiteral(".cache"));
    const QString appDir   = m_home.filePath(QStringLiteral(".cache/pinpix"));
    const QString leafDir  = GifEncoder::intermediateDirectory();
    QVERIFY(QDir().mkpath(appDir));

    // 1) Simulate default Debian/Ubuntu/Fedora perms: HOME=0700, ~/.cache and
    // ~/.cache/pinpix at 0775
    QCOMPARE(::chmod(QFile::encodeName(m_home.path()).constData(), 0700), 0);
    QCOMPARE(::chmod(QFile::encodeName(cacheDir).constData(), 0775), 0);
    QCOMPARE(::chmod(QFile::encodeName(appDir).constData(), 0775), 0);
    {
      GifEncoder encoder;
      QString    error;
      QVERIFY2(encoder.start(QSize(32, 32), 10, &error), qPrintable(error));
      encoder.abort();
    }
    // Parent directory permissions must never be altered, while the leaf
    // recording directory stays strictly 0700
    struct stat stCache{}, stApp{}, stLeaf{};
    QCOMPARE(::lstat(QFile::encodeName(cacheDir).constData(), &stCache), 0);
    QCOMPARE(::lstat(QFile::encodeName(appDir).constData(), &stApp), 0);
    QCOMPARE(::lstat(QFile::encodeName(leafDir).constData(), &stLeaf), 0);
    QCOMPARE(int(stCache.st_mode & 0777), 0775);
    QCOMPARE(int(stApp.st_mode & 0777), 0775);
    QCOMPARE(int(stLeaf.st_mode & 0777), 0700);

    // 2) World-writable parent directory (0777) must still be rejected with an
    // error naming the offending path
    QCOMPARE(::chmod(QFile::encodeName(cacheDir).constData(), 0777), 0);
    {
      GifEncoder encoder;
      QString    error;
      QVERIFY(!encoder.start(QSize(32, 32), 10, &error));
      QVERIFY2(error.contains(cacheDir), qPrintable(error));
    }
    QCOMPARE(::chmod(QFile::encodeName(cacheDir).constData(), 0700), 0);
    QCOMPARE(::chmod(QFile::encodeName(appDir).constData(), 0700), 0);
  }

  void writeFrameDrainsAllPendingBytesWithoutEventLoop() {
    if (!GifEncoder::ffmpegAvailable()) { QSKIP("ffmpeg required"); }

    // Regression: write 45 frames at 1280x720 (~158 MiB total) on a standalone
    // std::thread without QEventLoop; pendingBytes() must be strictly 0 after
    // each frame so QProcess write buffers never back up.
    QImage frame(1280, 720, QImage::Format_RGB32);
    frame.fill(QColor(42, 128, 210));
    bool        ok                   = false;
    qint64      maxPendingAfterFrame = -1;
    QString     threadErr;
    std::thread worker([&]() {
      GifEncoder encoder;
      if (!encoder.start(frame.size(), 15, &threadErr)) { return; }
      for (int i = 0; i < 45; ++i) {
        if (!encoder.writeFrame(frame, &threadErr)) {
          encoder.abort();
          return;
        }
        maxPendingAfterFrame
            = qMax(maxPendingAfterFrame, encoder.pendingBytes());
      }
      ok = encoder.closeIntermediate(&threadErr);
      encoder.abort();
    });
    worker.join();
    QVERIFY2(ok, qPrintable(threadErr));
    QCOMPARE(maxPendingAfterFrame, qint64(0));
  }
};

QTEST_MAIN(TestGifEncoder)
#include "tst_gifencoder.moc"
