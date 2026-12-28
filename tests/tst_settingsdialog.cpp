// Settings UI: verify widget changes persist immediately (runs on offscreen
// platform without real display)
#include "config/Settings.h"
#include "ui/SettingsDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QKeySequenceEdit>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTemporaryDir>
#include <QtTest>

using namespace pinpix;

class TestSettingsDialog : public QObject {
  Q_OBJECT

private slots:
  void initTestCase() {
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName(QStringLiteral("pinpix-dialog-test"));
    QCoreApplication::setOrganizationName(QStringLiteral("pinpix-dialog-test"));
    QSettings().clear();
    QSettings().sync();
  }

  void init() {
    QSettings().clear();
    QSettings().sync();
  }

  void widgetsReflectCurrentSettings() {
    Settings settings;
    settings.setCopyAfterCapture(false);
    settings.setToastAutoHideMs(3000);
    settings.setGifFps(20);
    settings.setSaveDir(QStringLiteral("/tmp/pinpix-dialog"));

    SettingsDialog dialog(&settings, nullptr);
    QCOMPARE(dialog.findChild<QCheckBox*>(QStringLiteral("copyAfterCapture"))
                 ->isChecked(),
             false);
    QVERIFY(dialog.findChild<QCheckBox*>(QStringLiteral("keepShadowMargin"))
                ->isChecked());
    QCOMPARE(
        dialog.findChild<QSpinBox*>(QStringLiteral("toastAutoHideMs"))->value(),
        3000);
    QCOMPARE(dialog.findChild<QSpinBox*>(QStringLiteral("gifFps"))->value(),
             20);
    QCOMPARE(dialog.findChild<QLineEdit*>(QStringLiteral("saveDir"))->text(),
             QStringLiteral("/tmp/pinpix-dialog"));
    // Opening must not write widget values back to settings (m_loading guard)
    QCOMPARE(settings.gifFps(), 20);
  }

  void checkboxChangesApplyImmediately() {
    Settings       settings;
    SettingsDialog dialog(&settings, nullptr);

    auto* copyBox
        = dialog.findChild<QCheckBox*>(QStringLiteral("copyAfterCapture"));
    auto* editorBox = dialog.findChild<QCheckBox*>(
        QStringLiteral("openEditorAfterCapture"));
    auto* autoSaveBox
        = dialog.findChild<QCheckBox*>(QStringLiteral("autoSaveAfterCapture"));
    auto* shadowBox
        = dialog.findChild<QCheckBox*>(QStringLiteral("keepShadowMargin"));
    auto* trayBox
        = dialog.findChild<QCheckBox*>(QStringLiteral("trayPersistent"));
    QVERIFY(copyBox && editorBox && autoSaveBox && shadowBox && trayBox);

    copyBox->setChecked(false);
    editorBox->setChecked(true);
    autoSaveBox->setChecked(true);
    shadowBox->setChecked(false);
    trayBox->setChecked(false);

    Settings reread;
    QVERIFY(!reread.copyAfterCapture());
    QVERIFY(reread.openEditorAfterCapture());
    QVERIFY(reread.autoSaveAfterCapture());
    QVERIFY(!reread.keepShadowMargin());
    QVERIFY(!reread.trayPersistent());
  }

  void numericAndTextChangesApplyImmediately() {
    Settings       settings;
    SettingsDialog dialog(&settings, nullptr);

    dialog.findChild<QSpinBox*>(QStringLiteral("toastAutoHideMs"))
        ->setValue(2500);
    dialog.findChild<QSpinBox*>(QStringLiteral("gifFps"))->setValue(24);
    dialog.findChild<QLineEdit*>(QStringLiteral("saveDir"))
        ->setText(QStringLiteral("/tmp/x"));
    dialog.findChild<QLineEdit*>(QStringLiteral("filenameTemplate"))
        ->setText(QStringLiteral("s_%1"));

    Settings reread;
    QCOMPARE(reread.toastAutoHideMs(), 2500);
    QCOMPARE(reread.gifFps(), 24);
    QCOMPARE(reread.saveDir(), QStringLiteral("/tmp/x"));
    QCOMPARE(reread.filenameTemplate(), QStringLiteral("s_%1"));
  }

  void selectionAndPinChanges() {
    Settings       settings;
    QSignalSpy     updates(&settings, &Settings::changed);
    SettingsDialog dialog(&settings, nullptr);
    QCOMPARE(updates.count(), 0);
    auto* mode = dialog.findChild<QComboBox*>(QStringLiteral("detectionMode"));
    auto* margin
        = dialog.findChild<QSpinBox*>(QStringLiteral("detectionMargin"));
    auto* access
        = dialog.findChild<QCheckBox*>(QStringLiteral("accessibleDetection"));
    auto* step = dialog.findChild<QSpinBox*>(QStringLiteral("pinZoomStep"));
    auto* anchor
        = dialog.findChild<QComboBox*>(QStringLiteral("pinZoomAnchor"));
    auto* opacity
        = dialog.findChild<QSpinBox*>(QStringLiteral("pinDefaultOpacity"));
    auto* border = dialog.findChild<QCheckBox*>(QStringLiteral("pinBorder"));
    auto* restore
        = dialog.findChild<QCheckBox*>(QStringLiteral("pinRestoreSession"));
    QVERIFY(mode && margin && access && step && anchor && opacity && border
            && restore);
    QVERIFY(restore->accessibleDescription().contains(
        QStringLiteral("unredacted originals")));
    QVERIFY(access->accessibleDescription().contains(
        QStringLiteral("Does not read text")));
    mode->setCurrentIndex(1);
    margin->setValue(-8);
    access->setChecked(true);
    step->setValue(13);
    anchor->setCurrentIndex(2);
    opacity->setValue(83);
    border->setChecked(false);
    restore->setChecked(true);
    QCOMPARE(updates.count(), 8);
    Settings reread;
    QCOMPARE(reread.detectionMode(), 1);
    QCOMPARE(reread.detectionMargin(), -8);
    QVERIFY(reread.accessibleDetection());
    QCOMPARE(reread.pinZoomStep(), 13);
    QCOMPARE(reread.pinZoomAnchor(), 2);
    QCOMPARE(reread.pinDefaultOpacity(), 83);
    QVERIFY(!reread.pinBorder());
    QVERIFY(reread.pinRestoreSession());

    SettingsDialog reopened(&settings, nullptr);
    QCOMPARE(updates.count(), 8);
    QVERIFY(reopened.findChild<QCheckBox*>(QStringLiteral("pinRestoreSession"))
                ->isChecked());
    QCOMPARE(reopened.findChild<QSpinBox*>(QStringLiteral("detectionMargin"))
                 ->value(),
             -8);
    dialog.findChild<QPushButton*>(QStringLiteral("resetDefaults"))->click();
    QCOMPARE(updates.count(), 9);
    QCOMPARE(mode->currentIndex(), 2);
    QCOMPARE(margin->value(), 0);
    QVERIFY(!access->isChecked());
    QCOMPARE(step->value(), 10);
    QCOMPARE(anchor->currentIndex(), 0);
    QCOMPARE(opacity->value(), 100);
    QVERIFY(border->isChecked());
    QVERIFY(!restore->isChecked());
    QVERIFY(!settings.pinRestoreSession());
    QVERIFY(!settings.accessibleDetection());
  }

  void compactNavigationPreservesPage() {
    Settings       settings;
    SettingsDialog dialog(&settings, nullptr);
    auto*          nav = dialog.findChild<QListWidget*>(QStringLiteral("nav"));
    auto* compact = dialog.findChild<QComboBox*>(QStringLiteral("compactNav"));
    auto* pages   = dialog.findChild<QStackedWidget*>();
    QVERIFY(nav && compact && pages);
    dialog.resize(460, 360);
    dialog.show();
    QTRY_VERIFY(compact->isVisible());
    QVERIFY(!nav->isVisible());
    QVERIFY(dialog.width() <= 460);
    QCOMPARE(nav->count(), compact->count());
    QCOMPARE(pages->count(), compact->count());
    for (int index = 0; index < compact->count(); ++index) {
      compact->setCurrentIndex(index);
      QCOMPARE(pages->currentIndex(), index);
      auto* scroll = qobject_cast<QScrollArea*>(pages->currentWidget());
      QVERIFY(scroll);
      QTRY_COMPARE(scroll->horizontalScrollBar()->maximum(), 0);
    }
    const int pinIndex = compact->findText(QStringLiteral("Pin"));
    QVERIFY(pinIndex >= 0);
    compact->setCurrentIndex(pinIndex);
    QVERIFY(dialog.findChild<QCheckBox*>(QStringLiteral("pinRestoreSession"))
                ->isVisible());
    dialog.resize(800, 560);
    QTRY_VERIFY(nav->isVisible());
    QVERIFY(!compact->isVisible());
    QCOMPARE(nav->currentRow(), pinIndex);
    QCOMPARE(pages->currentIndex(), pinIndex);
  }

  void hotkeyEditWritesAndEmits() {
    Settings       settings;
    SettingsDialog dialog(&settings, nullptr);
    QSignalSpy     spy(&dialog, &SettingsDialog::hotkeyChanged);

    auto* hotkeyEdit
        = dialog.findChild<QKeySequenceEdit*>(QStringLiteral("hotkey"));
    QVERIFY(hotkeyEdit);
    hotkeyEdit->setKeySequence(QKeySequence(QStringLiteral("Ctrl+Alt+S")));
    QMetaObject::invokeMethod(
        hotkeyEdit,
        "editingFinished");  // Triggered in UI only on focus-out or timeout

    QCOMPARE(spy.count(), 1);
    QCOMPARE(settings.hotkey(),
             QKeySequence(QStringLiteral("Ctrl+Alt+S"))
                 .toString(QKeySequence::NativeText));

    // "Clear" button = unbind
    dialog.findChild<QPushButton*>(QStringLiteral("clearHotkey"))->click();
    QCOMPARE(settings.hotkey(), QString());
    QCOMPARE(spy.count(), 2);
  }

  void resetRestoresDefaults() {
    Settings settings;
    settings.setCopyAfterCapture(false);
    settings.setGifFps(30);
    settings.setHotkey(QStringLiteral("Ctrl+Alt+S"));
    settings.setSaveDir(QStringLiteral("/tmp/custom"));

    SettingsDialog dialog(&settings, nullptr);
    dialog.findChild<QPushButton*>(QStringLiteral("resetDefaults"))->click();

    Settings reread;
    QVERIFY(reread.copyAfterCapture());  // Restores default true
    QCOMPARE(reread.gifFps(), 15);
    QVERIFY(reread.hotkey().isEmpty());
    QVERIFY(reread.saveDir() != QStringLiteral("/tmp/custom"));
    // UI must follow back to defaults
    QVERIFY(dialog.findChild<QCheckBox*>(QStringLiteral("copyAfterCapture"))
                ->isChecked());
    QCOMPARE(dialog.findChild<QSpinBox*>(QStringLiteral("gifFps"))->value(),
             15);
  }

  void clearFormulaCacheButtonOnlyDeletesManagedFiles() {
    QTemporaryDir customDir;
    QVERIFY(customDir.isValid());
    auto writeFile = [&](const QString& rel, const QByteArray& data) {
      const QString p = customDir.filePath(rel);
      QVERIFY(QDir().mkpath(QFileInfo(p).absolutePath()));
      QFile f(p);
      QVERIFY(f.open(QIODevice::WriteOnly));
      QCOMPARE(f.write(data), data.size());
    };
    writeFile(QStringLiteral("encoder_model_quantized.onnx.part"),
              "foreign-part");
    writeFile(QStringLiteral("decoder_model_quantized.onnx.part"),
              "owned-part");
    writeFile(QStringLiteral(".pinpix-downloads.json"),
              R"({"parts":["decoder_model_quantized.onnx.part"]})");
    writeFile(QStringLiteral("tokenizer.json"),
              R"({"model":{"vocab":{"hello":0}},"foreign":true})");
    writeFile(QStringLiteral("keep_user_doc.txt"), "do-not-delete");
    writeFile(QStringLiteral("notes/important.md"), "stay-safe");
    writeFile(QStringLiteral("LICENSE"), "user-custom-license");

    Settings settings;
    settings.setFormulaModelDir(customDir.path());
    SettingsDialog dialog(&settings, nullptr);
    auto*          clearBtn
        = dialog.findChild<QPushButton*>(QStringLiteral("formulaClearModel"));
    QVERIFY(clearBtn);
    clearBtn->click();

    QVERIFY(!QFileInfo::exists(customDir.filePath(
        QStringLiteral("decoder_model_quantized.onnx.part"))));
    QVERIFY(QFileInfo::exists(customDir.filePath(
        QStringLiteral("encoder_model_quantized.onnx.part"))));
    QVERIFY(QFileInfo::exists(
        customDir.filePath(QStringLiteral("tokenizer.json"))));
    QVERIFY(QFileInfo::exists(
        customDir.filePath(QStringLiteral("keep_user_doc.txt"))));
    QVERIFY(QFileInfo::exists(
        customDir.filePath(QStringLiteral("notes/important.md"))));
    QVERIFY(QFileInfo::exists(customDir.filePath(QStringLiteral("LICENSE"))));
  }
};

QTEST_MAIN(TestSettingsDialog)
#include "tst_settingsdialog.moc"
