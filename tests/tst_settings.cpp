// Settings: filename template, unique save-path generation, image saving
#include "config/Settings.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageWriter>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

#include <utime.h>
#include <memory>

using namespace pinpix;

class TestSettings : public QObject {
  Q_OBJECT

private slots:
  void initTestCase() {
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName(QStringLiteral("pinpix-test"));
    QCoreApplication::setOrganizationName(QStringLiteral("pinpix-test"));
    // Start every test run with clean settings (otherwise a prior
    // valuesRoundTrip would pollute default assertions)
    QSettings().clear();
    QSettings().sync();
    m_tempDir = std::make_unique<QTemporaryDir>();
    QVERIFY(m_tempDir->isValid());
    m_dir = m_tempDir->filePath(QStringLiteral("case"));
    QVERIFY(QDir().mkpath(m_dir));
  }

  void init() {
    // Start each test case with clean settings (otherwise a prior case would
    // pollute default assertions)
    QSettings().clear();
    QSettings().sync();
    // Also clean temp dir: a leftover fixed.png would shift the suffix
    // assertion from _1 to _2
    QDir(m_dir).removeRecursively();
    QVERIFY(QDir().mkpath(m_dir));
  }

  void defaultsAreSane() {
    Settings settings;
    QVERIFY(settings.copyAfterCapture());
    QVERIFY(settings.keepShadowMargin());
    QVERIFY(settings.trayPersistent());
    QVERIFY(!settings.autoSaveAfterCapture());
    QCOMPARE(settings.gifFps(), 15);
    QVERIFY(!settings.saveDir().isEmpty());
    QCOMPARE(settings.detectionMode(), 2);
    QCOMPARE(settings.detectionMargin(), 0);
    QVERIFY(!settings.accessibleDetection());
    QCOMPARE(settings.pinZoomStep(), 10);
    QCOMPARE(settings.pinZoomAnchor(), 0);
    QCOMPARE(settings.pinDefaultOpacity(), 100);
    QVERIFY(settings.pinBorder());
    QVERIFY(!settings.pinRestoreSession());
  }

  void selectionAndPinLimits() {
    Settings settings;
    settings.setDetectionMode(-5);
    settings.setDetectionMargin(-25);
    settings.setPinZoomStep(0);
    settings.setPinZoomAnchor(-1);
    settings.setPinDefaultOpacity(0);
    QCOMPARE(settings.detectionMode(), 0);
    QCOMPARE(settings.detectionMargin(), -24);
    QCOMPARE(settings.pinZoomStep(), 1);
    QCOMPARE(settings.pinZoomAnchor(), 0);
    QCOMPARE(settings.pinDefaultOpacity(), 10);
    settings.setDetectionMode(3);
    settings.setDetectionMargin(49);
    settings.setPinZoomStep(51);
    settings.setPinZoomAnchor(3);
    settings.setPinDefaultOpacity(120);
    QCOMPARE(settings.detectionMode(), 2);
    QCOMPARE(settings.detectionMargin(), 48);
    QCOMPARE(settings.pinZoomStep(), 50);
    QCOMPARE(settings.pinZoomAnchor(), 2);
    QCOMPARE(settings.pinDefaultOpacity(), 100);
  }

  void malformedConfigurationDoesNotEnablePrivateFeatures() {
    QSettings raw;
    raw.setValue(QStringLiteral("capture/accessibleDetection"),
                 QStringLiteral("unknown"));
    raw.setValue(QStringLiteral("pin/restoreSession"), -1);
    raw.setValue(QStringLiteral("pin/zoomStep"), QStringLiteral("unknown"));
    raw.setValue(QStringLiteral("capture/detectionMargin"), 500);
    raw.setValue(QStringLiteral("pin/defaultOpacity"), -1);
    raw.sync();
    Settings settings;
    QVERIFY(!settings.accessibleDetection());
    QVERIFY(!settings.pinRestoreSession());
    QCOMPARE(settings.pinZoomStep(), 10);
    QCOMPARE(settings.detectionMargin(), 48);
    QCOMPARE(settings.pinDefaultOpacity(), 10);
  }

  void valuesRoundTrip() {
    Settings settings;
    settings.setSaveDir(m_dir);
    settings.setFilenameTemplate(QStringLiteral("shot_%1"));
    settings.setAutoSaveAfterCapture(true);
    settings.setKeepShadowMargin(false);
    settings.setGifFps(24);
    settings.setOpenEditorAfterCapture(true);
    settings.setToastAutoHideMs(3000);

    Settings reloaded;
    QCOMPARE(reloaded.saveDir(), m_dir);
    QCOMPARE(reloaded.filenameTemplate(), QStringLiteral("shot_%1"));
    QVERIFY(reloaded.autoSaveAfterCapture());
    QVERIFY(!reloaded.keepShadowMargin());
    QCOMPARE(reloaded.gifFps(), 24);
    QVERIFY(reloaded.openEditorAfterCapture());
    QCOMPARE(reloaded.toastAutoHideMs(), 3000);
  }

  void clearAllRestoresDefaults() {
    Settings settings;
    QVERIFY(!settings.openEditorAfterCapture());  // Off by default
    QCOMPARE(settings.toastAutoHideMs(), 0);      // No auto-hide by default
    settings.setOpenEditorAfterCapture(true);
    settings.setToastAutoHideMs(5000);
    settings.setGifFps(42);

    settings.clearAll();
    Settings reread;
    QVERIFY(!reread.openEditorAfterCapture());
    QCOMPARE(reread.toastAutoHideMs(), 0);
    QCOMPARE(reread.gifFps(), 15);
    QVERIFY(reread.copyAfterCapture());
  }

  void defaultSavePathUsesTemplateAndAvoidsOverwrite() {
    Settings settings;
    settings.setSaveDir(m_dir);
    // Use a time-invariant template so crossing a second boundary does not
    // flake the base name
    settings.setFilenameTemplate(QStringLiteral("fixed"));

    const QString first = settings.defaultSavePath(QStringLiteral("png"));
    QVERIFY(first.startsWith(m_dir));
    QVERIFY(first.endsWith(QStringLiteral(".png")));

    QImage image(8, 8, QImage::Format_ARGB32);
    image.fill(Qt::red);
    QString error;
    QVERIFY(Settings::saveImage(first, image, &error));
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QVERIFY(QFile::exists(first));

    // Append numeric suffix on collision instead of overwriting
    const QString second = settings.defaultSavePath(QStringLiteral("png"));
    QVERIFY(second != first);
    QVERIFY(second.contains(QStringLiteral("_1.")));
  }

  void saveImageUsesSuffix_data() {
    QTest::addColumn<QString>("filename");
    QTest::addColumn<QByteArray>("format");
    QTest::newRow("no suffix") << QStringLiteral("shot") << QByteArray("png");
    QTest::newRow("PNG") << QStringLiteral("shot.PNG") << QByteArray("png");
    QTest::newRow("jpg") << QStringLiteral("shot.jpg") << QByteArray("jpeg");
    QTest::newRow("JPEG") << QStringLiteral("shot.JpEg") << QByteArray("jpeg");
    QTest::newRow("webp") << QStringLiteral("shot.webp") << QByteArray("webp");
  }

  void saveImageUsesSuffix() {
    QFETCH(QString, filename);
    QFETCH(QByteArray, format);
    QFile  file(QDir(m_dir).filePath(filename));
    QImage image(32, 32, QImage::Format_ARGB32);
    image.fill(QColor(255, 0, 0, 0));
    image.setDevicePixelRatio(2.0);
    QString error;
    if (!QImageWriter::supportedImageFormats().contains(format)) {
      QVERIFY(!Settings::saveImage(file.fileName(), image, &error));
      QVERIFY(error.contains(QString::fromLatin1(format.toUpper())));
      QVERIFY(!file.exists());
      return;
    }

    QVERIFY2(Settings::saveImage(file.fileName(), image, &error),
             qPrintable(error));
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QByteArray bytes = file.readAll();
    if (format == "png") {
      QVERIFY(bytes.startsWith(QByteArray::fromHex("89504e470d0a1a0a")));
    } else if (format == "jpeg") {
      QVERIFY(bytes.startsWith(QByteArray::fromHex("ffd8ff")));
    } else {
      QVERIFY(bytes.startsWith("RIFF"));
      QCOMPARE(bytes.mid(8, 4), QByteArray("WEBP"));
    }
    const QImage decoded = QImage::fromData(bytes);
    QCOMPARE(decoded.size(), image.size());
    if (format == "jpeg") {
      QCOMPARE(decoded.pixelColor(0, 0), QColor(Qt::white));
    } else {
      QCOMPARE(decoded.pixelColor(0, 0).alpha(), 0);
    }
    QCOMPARE(image.pixelColor(0, 0).alpha(), 0);
  }

  void unsupportedFormatPreservesExistingFile() {
    QFile file(QDir(m_dir).filePath(QStringLiteral("shot.xyz")));
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write("original"), 8);
    file.close();
    QImage image(8, 8, QImage::Format_RGB32);
    image.fill(Qt::blue);
    QString error;
    QVERIFY(!Settings::saveImage(file.fileName(), image, &error));
    QVERIFY(error.contains(QStringLiteral(".xyz")));
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), QByteArray("original"));
  }

  void saveImageRejectsEmptyImage() {
    QString error;
    QVERIFY(!Settings::saveImage(m_dir + QStringLiteral("/empty.png"),
                                 QImage(),
                                 &error));
    QVERIFY(!error.isEmpty());
  }

  void autoBackupCleanupOnlyDeletesVerifiedManagedBackups() {
    QTemporaryDir backupDir;
    QVERIFY(backupDir.isValid());

    auto writeAgeFile = [&](const QString&    rel,
                            const QByteArray& data,
                            qint64            ageDays) -> QString {
      const QString p = backupDir.filePath(rel);
      if (!QDir().mkpath(QFileInfo(p).absolutePath())) { return {}; }
      QFile f(p);
      if (!f.open(QIODevice::WriteOnly) || f.write(data) != data.size()) {
        return {};
      }
      f.close();
      if (ageDays > 0) {
        const time_t oldTs
            = time_t(QDateTime::currentSecsSinceEpoch() - ageDays * 86400);
        utimbuf tb{oldTs, oldTs};
        if (::utime(QFile::encodeName(p).constData(), &tb) != 0) { return {}; }
      }
      return p;
    };

    // Place old personal images, spoofed backup-named external images, new
    // images, and subdirectory old images
    const QString family
        = writeAgeFile(QStringLiteral("family.png"), "personal-png", 45);
    const QString friends
        = writeAgeFile(QStringLiteral("friends.jpg"), "personal-jpg", 45);
    const QString notes
        = writeAgeFile(QStringLiteral("notes.webp"), "personal-webp", 45);
    const QString spoofed
        = writeAgeFile(QStringLiteral("backup_copy_20250101_000000.png"),
                       "spoofed",
                       45);
    const QString fresh
        = writeAgeFile(QStringLiteral("today.png"), "fresh-personal", 0);
    const QString subOld
        = writeAgeFile(QStringLiteral("album/old.png"), "sub-old", 45);
    QVERIFY(!family.isEmpty() && !friends.isEmpty() && !notes.isEmpty()
            && !spoofed.isEmpty() && !fresh.isEmpty() && !subOld.isEmpty());

    Settings settings;
    settings.setAutoBackupEnabled(true);
    settings.setAutoBackupDir(backupDir.path());
    settings.setAutoBackupTriggers({QStringLiteral("copy")});
    settings.setAutoBackupRetentionDays(30);
    settings.setAutoBackupMaxFiles(0);

    QImage shot(24, 24, QImage::Format_RGB32);
    shot.fill(Qt::darkCyan);
    QString firstBackup;
    QVERIFY(
        settings.performAutoBackup(shot, QStringLiteral("copy"), &firstBackup));
    QVERIFY(QFileInfo::exists(firstBackup));

    // 1) Prune by age: all external, spoofed, and subdirectory images must
    // remain intact
    for (const QString& p :
         {family, friends, notes, spoofed, fresh, subOld, firstBackup}) {
      QVERIFY2(QFileInfo::exists(p), qPrintable(p));
    }

    // Backdate the genuine PinPix-written firstBackup to 40 days ago -> pruning
    // should delete only firstBackup
    {
      const time_t oldTs
          = time_t(QDateTime::currentSecsSinceEpoch() - 40 * 86400);
      utimbuf tb{oldTs, oldTs};
      QCOMPARE(::utime(QFile::encodeName(firstBackup).constData(), &tb), 0);
    }
    QCOMPARE(settings.cleanupAutoBackup(), 1);
    QVERIFY(!QFileInfo::exists(firstBackup));
    for (const QString& p : {family, friends, notes, spoofed, fresh, subOld}) {
      QVERIFY2(QFileInfo::exists(p), qPrintable(p));
    }

    // 2) Prune by count (retentionDays=0, maxFiles=2): external images are
    // neither deleted nor counted toward maxFiles
    settings.setAutoBackupRetentionDays(0);
    settings.setAutoBackupMaxFiles(2);
    QString b1, b2, b3;
    shot.fill(Qt::red);
    QVERIFY(settings.performAutoBackup(shot, QStringLiteral("copy"), &b1));
    {
      const time_t t1 = time_t(QDateTime::currentSecsSinceEpoch() - 3600);
      utimbuf      tb{t1, t1};
      QCOMPARE(::utime(QFile::encodeName(b1).constData(), &tb), 0);
    }
    shot.fill(Qt::green);
    QVERIFY(settings.performAutoBackup(shot, QStringLiteral("copy"), &b2));
    {
      const time_t t2 = time_t(QDateTime::currentSecsSinceEpoch() - 1800);
      utimbuf      tb{t2, t2};
      QCOMPARE(::utime(QFile::encodeName(b2).constData(), &tb), 0);
    }
    shot.fill(Qt::blue);
    QVERIFY(settings.performAutoBackup(shot, QStringLiteral("copy"), &b3));

    QVERIFY(!QFileInfo::exists(b1));  // Oldest managed backup is pruned
    QVERIFY(QFileInfo::exists(b2));
    QVERIFY(QFileInfo::exists(b3));
    for (const QString& p : {family, friends, notes, spoofed, fresh, subOld}) {
      QVERIFY2(QFileInfo::exists(p), qPrintable(p));
    }
  }

  void exportJsonExcludesApiKeyByDefault() {
    // PP04 regression: sensitive API keys must never leak in default JSON
    // export unless explicitly opted in.
    Settings      settings;
    const QString fakeKey = QStringLiteral("sk-test-pinpix-do-not-leak-0001");
    settings.setFormulaVlmApiKey(fakeKey);
    QVERIFY(settings.hasExportableSecrets());

    QString          err;
    const QByteArray safeJson = settings.exportToJson(&err);
    QVERIFY2(!safeJson.isEmpty(), qPrintable(err));
    QVERIFY(!safeJson.contains(fakeKey.toUtf8()));
    const QJsonObject safeVals
        = QJsonDocument::fromJson(safeJson).object().value("values").toObject();
    QVERIFY(!safeVals.contains(QStringLiteral("ocr/formulaVlmApiKey")));

    const QByteArray fullJson = settings.exportToJson(&err, true);
    QVERIFY2(!fullJson.isEmpty(), qPrintable(err));
    QVERIFY(fullJson.contains(fakeKey.toUtf8()));
    const QJsonObject fullVals
        = QJsonDocument::fromJson(fullJson).object().value("values").toObject();
    QCOMPARE(fullVals.value(QStringLiteral("ocr/formulaVlmApiKey")).toString(),
             fakeKey);

    // R1-05 & R2-03 regression: importing a redacted backup preserves local
    // sensitive credentials ONLY when the service endpoint matches. When the
    // imported redacted backup points to a different endpoint, never pair the
    // old local key with the new service endpoint.
    const QString endpointA
        = QStringLiteral("https://service-a.invalid/v1/chat/completions");
    const QString endpointB
        = QStringLiteral("https://service-b.invalid/v1/chat/completions");
    const QString modelA = QStringLiteral("model-a");
    const QString modelB = QStringLiteral("model-b");

    // 1) Same service (including trailing-slash / host-case normalization):
    // redacted import automatically preserves local key A.
    settings.setSaveDir(QStringLiteral("/tmp/old-dir"));
    settings.setFormulaVlmEndpoint(
        QStringLiteral("HTTPS://SERVICE-A.INVALID/v1/chat/completions/"));
    settings.setFormulaVlmModel(modelA);
    settings.setFormulaVlmApiKey(fakeKey);
    const QByteArray redactedSameA = settings.exportToJson(&err, false);
    QVERIFY(!redactedSameA.isEmpty());

    settings.setSaveDir(QStringLiteral("/tmp/newer-dir"));
    settings.setFormulaVlmEndpoint(endpointA);
    settings.setFormulaVlmModel(modelA);
    settings.setFormulaVlmApiKey(fakeKey);
    Settings::ImportPreview previewSame;
    QVERIFY(settings.inspectImportJson(redactedSameA, &previewSame, &err));
    QVERIFY(!previewSame.hasSecretServiceConflict);
    QVERIFY2(settings.importFromJson(redactedSameA, &err), qPrintable(err));
    QCOMPARE(settings.saveDir(), QStringLiteral("/tmp/old-dir"));
    QCOMPARE(settings.formulaVlmApiKey(), fakeKey);

    // 2) Different service B (redacted backup) imported over local A:
    settings.setSaveDir(QStringLiteral("/tmp/dir-b"));
    settings.setFormulaVlmEndpoint(endpointB);
    settings.setFormulaVlmModel(modelB);
    const QString replacementKey
        = QStringLiteral("sk-test-pinpix-replacement-0002");
    settings.setFormulaVlmApiKey(replacementKey);
    const QByteArray redactedB = settings.exportToJson(&err, false);
    const QByteArray explicitB = settings.exportToJson(&err, true);
    QVERIFY(!redactedB.isEmpty() && !explicitB.isEmpty());

    // Restore local A state
    settings.setSaveDir(QStringLiteral("/tmp/dir-a"));
    settings.setFormulaVlmEndpoint(endpointA);
    settings.setFormulaVlmModel(modelA);
    settings.setFormulaVlmApiKey(fakeKey);

    Settings::ImportPreview previewChanged;
    QVERIFY(settings.inspectImportJson(redactedB, &previewChanged, &err));
    QVERIFY(previewChanged.hasSecretServiceConflict);
    QCOMPARE(previewChanged.localVlmEndpoint, endpointA);
    QCOMPARE(previewChanged.importedVlmEndpoint, endpointB);

    // 2a) Default policy (KeepLocalServiceGroup): imports non-VLM settings
    // from B while keeping local VLM group A intact (no cross-binding, no
    // silent loss).
    QVERIFY2(settings.importFromJson(redactedB, &err), qPrintable(err));
    QCOMPARE(settings.saveDir(), QStringLiteral("/tmp/dir-b"));
    QCOMPARE(settings.formulaVlmEndpoint(), endpointA);
    QCOMPARE(settings.formulaVlmModel(), modelA);
    QCOMPARE(settings.formulaVlmApiKey(), fakeKey);

    // 2b) SwitchServiceClearKey policy: switches to endpoint B and clears key
    // A (no cross-binding).
    QVERIFY2(settings.importFromJson(
                 redactedB,
                 Settings::SecretImportPolicy::SwitchServiceClearKey,
                 &err),
             qPrintable(err));
    QCOMPARE(settings.formulaVlmEndpoint(), endpointB);
    QCOMPARE(settings.formulaVlmModel(), modelB);
    QVERIFY(settings.formulaVlmApiKey().isEmpty());

    // 3) Explicit credential export for B: no conflict, updates to B + key B.
    settings.setFormulaVlmEndpoint(endpointA);
    settings.setFormulaVlmModel(modelA);
    settings.setFormulaVlmApiKey(fakeKey);
    Settings::ImportPreview previewExplicit;
    QVERIFY(settings.inspectImportJson(explicitB, &previewExplicit, &err));
    QVERIFY(!previewExplicit.hasSecretServiceConflict);
    QVERIFY2(settings.importFromJson(explicitB, &err), qPrintable(err));
    QCOMPARE(settings.formulaVlmEndpoint(), endpointB);
    QCOMPARE(settings.formulaVlmModel(), modelB);
    QCOMPARE(settings.formulaVlmApiKey(), replacementKey);
  }

private:
  std::unique_ptr<QTemporaryDir> m_tempDir;
  QString                        m_dir;
};

QTEST_MAIN(TestSettings)
#include "tst_settings.moc"
