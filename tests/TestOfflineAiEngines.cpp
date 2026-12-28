#include "ai/BgRemovalOnnxEngine.h"
#include "ai/InpaintOnnxEngine.h"
#include "ai/OnnxModelDownloader.h"
#include "ai/OnnxRuntimeLoader.h"
#include "editor/ImageSmartTools.h"
#include "ocr/FormulaOnnxEngine.h"
#include "ocr/PaddleOcrOnnxEngine.h"

#include <QDir>
#include <QFile>
#include <QPainter>
#include <QTemporaryDir>
#include <QtTest>

using namespace pinpix;

class TestOfflineAiEngines : public QObject {
  Q_OBJECT

private slots:
  void manifestVerificationDetectsMissingSizeAndHash() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString filePath = dir.filePath(QStringLiteral("dummy.onnx"));
    {
      QFile f(filePath);
      QVERIFY(f.open(QIODevice::WriteOnly));
      f.write("pinpix-onnx-test-payload");
    }
    const QString realHash = ort::Runtime::sha256OfFile(filePath);
    QCOMPARE(realHash.size(), 64);

    QVector<OnnxModelFileSpec> okSpec{
        {QStringLiteral("dummy.onnx"), 24, realHash, {}}};
    QStringList bad;
    QVERIFY(
        OnnxModelDownloader::verifyManifest(dir.path(), okSpec, true, &bad));
    QVERIFY(bad.isEmpty());

    QVector<OnnxModelFileSpec> wrongHash{
        {QStringLiteral("dummy.onnx"), 24, QStringLiteral("0000"), {}}};
    QVERIFY(!OnnxModelDownloader::verifyManifest(dir.path(),
                                                 wrongHash,
                                                 true,
                                                 &bad));
    QVERIFY(!bad.isEmpty());

    QVector<OnnxModelFileSpec> wrongSize{
        {QStringLiteral("dummy.onnx"), 999, realHash, {}}};
    QVERIFY(!OnnxModelDownloader::verifyManifest(dir.path(),
                                                 wrongSize,
                                                 false,
                                                 &bad));
  }

  void clearingModelCachePreservesUnrelatedUserFiles() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    auto writeFile = [&](const QString& rel, const QByteArray& data) {
      const QString p = dir.filePath(rel);
      QVERIFY(QDir().mkpath(QFileInfo(p).absolutePath()));
      QFile f(p);
      QVERIFY(f.open(QIODevice::WriteOnly));
      QCOMPARE(f.write(data), data.size());
    };

    // Place foreign tokenizer.json / LICENSE / zero-filled models / symlinks /
    // untracked external .part files, regular files and subdirs: probeStatus
    // must reject them as ready, and clearManagedFiles must keep them all
    writeFile(QStringLiteral("encoder_model_quantized.onnx"),
              QByteArray(1024, '\0'));
    writeFile(QStringLiteral("encoder_model_quantized.onnx.part"),
              "foreign-part-file");
    writeFile(QStringLiteral("tokenizer.json"),
              R"({"project":"other","vocab":{"a":1},"size":58})");
    writeFile(QStringLiteral("LICENSE"), "user-own-project-license");
    writeFile(QStringLiteral("keep_me.txt"), "precious-notes");
    writeFile(QStringLiteral("subdir/nested.txt"), "nested-data");
    QVERIFY(QFile::link(
        dir.filePath(QStringLiteral("keep_me.txt")),
        dir.filePath(QStringLiteral("decoder_model_quantized.onnx"))));

    const FormulaOnnxStatus badStatus
        = FormulaOnnxEngine::probeStatus(dir.path());
    QVERIFY(!badStatus.modelReady);
    QVERIFY(!badStatus.modelVerified);
    QVERIFY(badStatus.filesPresent);

    // Untracked .part files and any same-named files with mismatched SHA-256 in
    // custom dirs must be preserved
    QCOMPARE(FormulaOnnxEngine::clearManagedFiles(dir.path()), 0);
    QVERIFY(QFileInfo::exists(
        dir.filePath(QStringLiteral("encoder_model_quantized.onnx"))));
    QVERIFY(QFileInfo::exists(
        dir.filePath(QStringLiteral("encoder_model_quantized.onnx.part"))));
    QVERIFY(
        QFileInfo(dir.filePath(QStringLiteral("decoder_model_quantized.onnx")))
            .isSymLink());
    QVERIFY(QFileInfo::exists(dir.filePath(QStringLiteral("tokenizer.json"))));
    QVERIFY(QFileInfo::exists(dir.filePath(QStringLiteral("LICENSE"))));
    QVERIFY(QFileInfo::exists(dir.filePath(QStringLiteral("keep_me.txt"))));
    QVERIFY(
        QFileInfo::exists(dir.filePath(QStringLiteral("subdir/nested.txt"))));

    // After writing a downloader-tracked .part, cleanup removes only that
    // managed .part and keeps external files
    writeFile(QStringLiteral("decoder_model_quantized.onnx.part"),
              "owned-partial");
    writeFile(QStringLiteral(".pinpix-downloads.json"),
              R"({"parts":["decoder_model_quantized.onnx.part"]})");
    QCOMPARE(FormulaOnnxEngine::clearManagedFiles(dir.path()), 1);
    QVERIFY(!QFileInfo::exists(
        dir.filePath(QStringLiteral("decoder_model_quantized.onnx.part"))));
    QVERIFY(QFileInfo::exists(
        dir.filePath(QStringLiteral("encoder_model_quantized.onnx.part"))));
    QVERIFY(QFileInfo::exists(dir.filePath(QStringLiteral("tokenizer.json"))));

    // Generic OnnxModelDownloader manifest cleanup: SHA-256-matched managed
    // files are deleted; .part files not listed in .pinpix-downloads.json and
    // hash-mismatched same-named files must stay intact
    writeFile(QStringLiteral("det.onnx"), "managed-det-payload");
    writeFile(QStringLiteral("rec.onnx"), "foreign-rec-payload");
    writeFile(QStringLiteral("rec.onnx.part"), "rec-part");
    const QString detHash
        = ort::Runtime::sha256OfFile(dir.filePath(QStringLiteral("det.onnx")));
    const QVector<OnnxModelFileSpec> manifest{
        {QStringLiteral("det.onnx"), 19, detHash, {}},
        {QStringLiteral("rec.onnx"),
         999,
         QStringLiteral("000000000000000000000000000000000000000000000000000000"
                        "0000000000"),
         {}},
    };
    QCOMPARE(OnnxModelDownloader::removeManagedFiles(dir.path(), manifest), 1);
    QVERIFY(!QFileInfo::exists(dir.filePath(QStringLiteral("det.onnx"))));
    QVERIFY(QFileInfo::exists(dir.filePath(QStringLiteral("rec.onnx.part"))));
    QVERIFY(QFileInfo::exists(dir.filePath(QStringLiteral("rec.onnx"))));
    // Deletion is allowed only after registering the .part as created by this
    // app
    writeFile(QStringLiteral(".pinpix-downloads.json"),
              R"({"parts":["rec.onnx.part"]})");
    QCOMPARE(OnnxModelDownloader::removeManagedFiles(dir.path(), manifest), 1);
    QVERIFY(!QFileInfo::exists(dir.filePath(QStringLiteral("rec.onnx.part"))));
    QVERIFY(QFileInfo::exists(dir.filePath(QStringLiteral("rec.onnx"))));
    QVERIFY(QFileInfo::exists(dir.filePath(QStringLiteral("keep_me.txt"))));
    QVERIFY(
        QFileInfo::exists(dir.filePath(QStringLiteral("subdir/nested.txt"))));
  }

  void paddleOcrDbnetBoxExtractionAndReadingOrder() {
    // Build 160x100 probability map with 2 rows, 3 text blocks (shuffled to
    // verify top-to-bottom, left-to-right sort)
    const int      W = 160, H = 100;
    QVector<float> prob(W * H, 0.0f);
    auto           paintBlock = [&](int x0, int y0, int w, int h, float val) {
      for (int y = y0; y < y0 + h; ++y) {
        for (int x = x0; x < x0 + w; ++x) { prob[y * W + x] = val; }
      }
    };
    paintBlock(90, 18, 40, 12, 0.92f);  // Row 1 right
    paintBlock(16, 20, 42, 12, 0.90f);  // Row 1 left
    paintBlock(24, 62, 70, 14, 0.88f);  // Row 2
    paintBlock(140,
               80,
               2,
               2,
               0.95f);  // Noise (too small, should be filtered out)
    paintBlock(
        110,
        64,
        15,
        10,
        0.35f);  // Low confidence (below boxThresh=0.5, should be filtered out)

    const QVector<QRect> boxes
        = PaddleOcrOnnxEngine::extractTextBoxes(prob.constData(),
                                                W,
                                                H,
                                                1.0,
                                                1.0,
                                                W,
                                                H,
                                                0);
    QCOMPARE(boxes.size(), 3);
    // Row 1 left -> Row 1 right -> Row 2
    QVERIFY(boxes[0].left() < boxes[1].left());
    QVERIFY(qAbs(boxes[0].center().y() - boxes[1].center().y()) <= 6);
    QVERIFY(boxes[2].top() > boxes[0].bottom());
    // Unclip-expanded box must be larger than the core block
    QVERIFY(boxes[0].width() > 42 && boxes[0].height() > 12);
  }

  void paddleOcrCtcGreedyDecodeHandlesProbAndLogits() {
    const QStringList dict{QStringLiteral("你"),
                           QStringLiteral("好"),
                           QStringLiteral("P"),
                           QStringLiteral("i")};
    // C = 6: 0=blank, 1="你", 2="好", 3="P", 4="i", 5=" "
    const int      T = 9, C = 6;
    QVector<float> probs(T * C, 0.01f);
    // Sequence: blank, 你, 你, blank, 好, space, P, i, blank -> "你好 Pi"
    const int seq[T] = {0, 1, 1, 0, 2, 5, 3, 4, 0};
    for (int t = 0; t < T; ++t) { probs[t * C + seq[t]] = 0.92f; }

    double        conf = 0.0;
    const QString decoded
        = PaddleOcrOnnxEngine::decodeCtc(probs.constData(), T, C, dict, &conf);
    QCOMPARE(decoded, QStringLiteral("你好 Pi"));
    QVERIFY(conf > 90.0 && conf <= 100.0);

    // Raw logits path (values outside [0,1] to verify local Softmax)
    QVector<float> logits(T * C, -2.0f);
    for (int t = 0; t < T; ++t) { logits[t * C + seq[t]] = 6.0f; }
    double logitConf = 0.0;
    QCOMPARE(PaddleOcrOnnxEngine::decodeCtc(logits.constData(),
                                            T,
                                            C,
                                            dict,
                                            &logitConf),
             QStringLiteral("你好 Pi"));
    QVERIFY(logitConf > 95.0);
  }

  void bgRemovalSaliencyAndRefineMask() {
    // Build 32x32 raw logits (center foreground +4.0, surrounding background
    // -4.0)
    const int      W = 32, H = 32;
    QVector<float> logits(W * H, -4.0f);
    for (int y = 8; y < 24; ++y) {
      for (int x = 8; x < 24; ++x) { logits[y * W + x] = 4.0f; }
    }

    const QImage alpha
        = BgRemovalOnnxEngine::saliencyToAlphaMask(logits.constData(),
                                                   W,
                                                   H,
                                                   QSize(64, 64));
    QCOMPARE(alpha.size(), QSize(64, 64));
    QCOMPARE(qGray(alpha.pixel(32, 32)),
             255);  // Center foreground fully opaque
    QCOMPARE(qGray(alpha.pixel(4, 4)),
             0);  // Corner background fully transparent

    QImage src(64, 64, QImage::Format_ARGB32);
    src.fill(QColor(200, 120, 40));
    QImage refine(64, 64, QImage::Format_ARGB32);
    refine.fill(Qt::transparent);
    {
      QPainter p(&refine);
      p.fillRect(0,
                 0,
                 8,
                 8,
                 QColor(0, 255, 0));  // Green brush forces keeping corner
      p.fillRect(28,
                 28,
                 8,
                 8,
                 QColor(255, 0, 0));  // Red brush forces erasing center
    }
    const QImage cutout
        = BgRemovalOnnxEngine::applyAlphaWithRefine(src, alpha, refine);
    QCOMPARE(qAlpha(cutout.pixel(4, 4)), 255);
    QCOMPARE(qAlpha(cutout.pixel(32, 32)), 0);
    QCOMPARE(qAlpha(cutout.pixel(20, 20)), 255);
    QCOMPARE(qAlpha(cutout.pixel(60, 60)), 0);
  }

  void inpaintContextRoiAndFeatheredBlendPreservesOutsidePixels() {
    const QRect roi
        = InpaintOnnxEngine::computeContextRoi(QSize(1920, 1080),
                                               QRect(10, 10, 60, 30));
    QVERIFY(roi.contains(QRect(10, 10, 60, 30)));
    QVERIFY(QRect(0, 0, 1920, 1080).contains(roi));
    QVERIFY(roi.width() >= 150 && roi.height() >= 120);

    QImage src(100, 100, QImage::Format_ARGB32);
    src.fill(QColor(30, 60, 90));
    QImage mask(100, 100, QImage::Format_Grayscale8);
    mask.fill(0);
    for (int y = 40; y < 55; ++y) {
      for (int x = 40; x < 55; ++x) { mask.scanLine(y)[x] = 255; }
    }

    const QRect patchRoi(20, 20, 60, 60);
    QImage      repaired(60, 60, QImage::Format_ARGB32);
    repaired.fill(QColor(220, 180, 40));

    const QImage out
        = InpaintOnnxEngine::blendFeatheredPatch(src, mask, patchRoi, repaired);
    QCOMPARE(out.pixelColor(47, 47),
             QColor(220, 180, 40));  // Masked center is replaced
    QCOMPARE(out.pixelColor(5, 5),
             QColor(30, 60, 90));  // Pixels outside the mask remain bit-exact
    QCOMPARE(
        out.pixelColor(22, 22),
        QColor(
            30,
            60,
            90));  // Pixels inside ROI but outside mask also remain unchanged
    // PP21 regression: every pixel outside the original binary mask (including
    // 1px and 2px adjacent to the mask border) must stay bit-exact unchanged.
    for (int y = 0; y < 100; ++y) {
      for (int x = 0; x < 100; ++x) {
        if (mask.constScanLine(y)[x] == 0) {
          QCOMPARE(out.pixel(x, y), src.pixel(x, y));
        }
      }
    }
  }

  void manifestsAreWellFormed() {
    QCOMPARE(PaddleOcrOnnxEngine::modelManifest().size(), 2);
    QCOMPARE(BgRemovalOnnxEngine::modelManifest().size(), 1);
    QCOMPARE(BgRemovalOnnxEngine::lightweightManifest().size(), 1);
    QCOMPARE(InpaintOnnxEngine::modelManifest().size(), 1);
    for (const auto& spec : PaddleOcrOnnxEngine::modelManifest()) {
      QVERIFY(spec.expectedBytes > 1000000);
      QCOMPARE(spec.sha256Hex.size(), 64);
      QVERIFY(spec.urls.size() >= 2);
    }
  }

  void optionalEnginesRejectFakeFilesAndKeepUntrackedParts() {
    // R13: PP-OCR / BgRemoval / Inpaint must reject zero-filled fakes of
    // matching size and symlinks, and keep untracked .part files
    QTemporaryDir root;
    QVERIFY(root.isValid());
    auto checkEngine = [&](const QString&                    sub,
                           const QVector<OnnxModelFileSpec>& manifest,
                           auto                              probeFn) {
      const QDir dir(root.filePath(sub));
      QVERIFY(QDir().mkpath(dir.path()));
      for (const auto& s : manifest) {
        QFile f(dir.filePath(s.filename));
        QVERIFY(f.open(QIODevice::WriteOnly) && f.resize(s.expectedBytes));
      }
      QVERIFY(!probeFn(dir.path()));

      // Untracked same-named .part must not be deleted by removeManagedFiles
      const QString untrackedPart
          = dir.filePath(manifest.first().filename + QStringLiteral(".part"));
      {
        QFile pf(untrackedPart);
        QVERIFY(pf.open(QIODevice::WriteOnly));
        pf.write("external");
      }
      QCOMPARE(OnnxModelDownloader::removeManagedFiles(dir.path(), manifest),
               0);
      QVERIFY(QFileInfo::exists(untrackedPart));
    };

    checkEngine(QStringLiteral("ppocr"),
                PaddleOcrOnnxEngine::modelManifest(),
                [](const QString& d) {
                  return PaddleOcrOnnxEngine::probeStatus(d).modelReady;
                });
    checkEngine(QStringLiteral("bg"),
                BgRemovalOnnxEngine::modelManifest(),
                [](const QString& d) {
                  return BgRemovalOnnxEngine::probeStatus(d).modelReady;
                });
    checkEngine(QStringLiteral("inpaint"),
                InpaintOnnxEngine::modelManifest(),
                [](const QString& d) {
                  return InpaintOnnxEngine::probeStatus(d).modelReady;
                });
  }

  void failedDownloadPreservesUnmanagedPartFilesAndRejectsSymlinks() {
    // PP15 regression: downloading into a custom directory must use isolated
    // temp files and never overwrite or delete pre-existing unmanaged .part
    // files or symlink targets on either downloader chain.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString formulaPart
        = dir.filePath(QStringLiteral("encoder_model_quantized.onnx.part"));
    const QString genericPart = dir.filePath(QStringLiteral("det.onnx.part"));
    const QString targetFile  = dir.filePath(QStringLiteral("precious.bin"));
    const QString symlinkDest = dir.filePath(QStringLiteral("det.onnx"));
    {
      QFile f(formulaPart);
      QVERIFY(f.open(QIODevice::WriteOnly));
      f.write("KEEP-F7");
    }
    {
      QFile f(genericPart);
      QVERIFY(f.open(QIODevice::WriteOnly));
      f.write("KEEP-G7");
    }
    {
      QFile f(targetFile);
      QVERIFY(f.open(QIODevice::WriteOnly));
      f.write("ORIGINAL");
    }
    QVERIFY(QFile::link(targetFile, symlinkDest));

    // 1) OnnxModelDownloader with invalid local mirror URLs -> fails without
    // touching genericPart or symlink target
    {
      OnnxModelDownloader dl;
      QSignalSpy          doneSpy(&dl, &OnnxModelDownloader::finished);
      const QVector<OnnxModelFileSpec> spec{
          {QStringLiteral("det.onnx"),
           16,
           QStringLiteral("000000000000000000000000000000000000000000000000000"
                          "0000000000000"),
           {QStringLiteral("http://127.0.0.1:1/nonexistent.onnx")}},
      };
      dl.startDownload(dir.path(), spec);
      QTRY_VERIFY_WITH_TIMEOUT(doneSpy.count() == 1, 5000);
      QVERIFY(!doneSpy.first().at(0).toBool());
    }
    {
      QFile f(genericPart);
      QVERIFY(f.open(QIODevice::ReadOnly));
      QCOMPARE(f.readAll(), QByteArray("KEEP-G7"));
    }
    {
      QFile f(targetFile);
      QVERIFY(f.open(QIODevice::ReadOnly));
      QCOMPARE(f.readAll(), QByteArray("ORIGINAL"));
    }
    QVERIFY(QFileInfo(symlinkDest).isSymLink());

    // 2) FormulaModelDownloader cancelled/failed -> must preserve formulaPart
    {
      FormulaModelDownloader fdl;
      QSignalSpy             doneSpy(&fdl, &FormulaModelDownloader::finished);
      fdl.startDownload(dir.path());
      fdl.cancel();
      QTRY_VERIFY_WITH_TIMEOUT(doneSpy.count() == 1, 5000);
      QVERIFY(!doneSpy.first().at(0).toBool());
    }
    {
      QFile f(formulaPart);
      QVERIFY(f.open(QIODevice::ReadOnly));
      QCOMPARE(f.readAll(), QByteArray("KEEP-F7"));
    }

    // R1-10a regression: even when a symlink target matches the expected size
    // and SHA-256, downloadNextFile() must not skip it and report
    // finished(true) because verifyManifest() rejects symlinks.
    {
      const QString validTarget
          = dir.filePath(QStringLiteral("real_valid.bin"));
      const QString validLink = dir.filePath(QStringLiteral("valid_link.onnx"));
      {
        QFile f(validTarget);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("pinpix-valid-model-bytes");
      }
      QVERIFY(QFile::link(validTarget, validLink));
      const QString validHash = ort::Runtime::sha256OfFile(validTarget);
      const QVector<OnnxModelFileSpec> linkSpec{
          {QStringLiteral("valid_link.onnx"),
           24,
           validHash,
           {QStringLiteral("http://127.0.0.1:1/unused.onnx")}},
      };
      QVERIFY(!OnnxModelDownloader::verifyManifest(dir.path(), linkSpec, true));
      OnnxModelDownloader dl;
      QSignalSpy          doneSpy(&dl, &OnnxModelDownloader::finished);
      dl.startDownload(dir.path(), linkSpec);
      QTRY_VERIFY_WITH_TIMEOUT(doneSpy.count() == 1, 5000);
      QVERIFY(!doneSpy.first().at(0).toBool());
      QVERIFY(QFileInfo(validLink).isSymLink());
    }

    // R1-10b regression: tampered .pinpix-downloads.json entries without a
    // .part suffix must never be deleted by
    // FormulaOnnxEngine::clearManagedFiles.
    {
      const QString userDoc = dir.filePath(QStringLiteral("user_notes.txt"));
      {
        QFile f(userDoc);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("keep-this-user-file");
      }
      {
        QFile marker(dir.filePath(QStringLiteral(".pinpix-downloads.json")));
        QVERIFY(marker.open(QIODevice::WriteOnly | QIODevice::Truncate));
        marker.write(R"({"parts":["user_notes.txt","../escape.part"]})");
      }
      QCOMPARE(FormulaOnnxEngine::clearManagedFiles(dir.path()), 0);
      QVERIFY(QFileInfo::exists(userDoc));
    }
  }
};

QTEST_MAIN(TestOfflineAiEngines)
#include "TestOfflineAiEngines.moc"
