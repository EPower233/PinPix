#include "config/Settings.h"
#include "config/ShortcutMap.h"
#include "pin/PinWindow.h"
#include "script/ScriptEngine.h"

#include <QFile>
#include <QKeyEvent>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

using namespace pinpix;

class TestAutomationAndScripts : public QObject {
  Q_OBJECT

private slots:
  void initTestCase() {
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName(
        QStringLiteral("pinpix-automation-test"));
    QCoreApplication::setOrganizationName(
        QStringLiteral("pinpix-automation-test"));
  }

  void init() {
    QSettings().clear();
    QSettings().sync();
  }

  void autostartSettingsExportImportAndIgnoreApps() {
    // P26: XDG Autostart .desktop creation and cleanup
    QString err;
    QVERIFY2(Settings::writeAutostartEntry(true,
                                           QStringLiteral("/usr/bin/pinpix"),
                                           &err),
             qPrintable(err));
    const QString desktopPath = Settings::autostartDesktopFilePath();
    QVERIFY(QFile::exists(desktopPath));
    QFile f(desktopPath);
    QVERIFY(f.open(QIODevice::ReadOnly));
    const QByteArray body = f.readAll();
    QVERIFY(body.contains("Exec=/usr/bin/pinpix"));
    QVERIFY(body.contains("X-GNOME-Autostart-enabled=true"));
    f.close();
    QVERIFY2(Settings::writeAutostartEntry(false, {}, &err), qPrintable(err));
    QVERIFY(!QFile::exists(desktopPath));

    // P27 / P28 / P29 / P30 / P31: Settings JSON export/import + foreground app
    // ignore rules
    Settings s;
    s.setThemeMode(QStringLiteral("dark"));
    s.setTrayLeftClickAction(QStringLiteral("custom-capture"));
    s.setTrayMiddleClickAction(QStringLiteral("history"));
    s.setGlobalActionHotkey(QStringLiteral("pin-clipboard"),
                            QStringLiteral("Ctrl+2"));
    s.setIgnoredApps(
        {QStringLiteral("gamescope"), QStringLiteral("keepassxc:capture")});

    QVERIFY(s.isAppIgnored(QStringLiteral("org.valve.gamescope"),
                           QStringLiteral("capture")));
    QVERIFY(s.isAppIgnored(QStringLiteral("org.keepassxc.KeePassXC"),
                           QStringLiteral("capture")));
    QVERIFY(!s.isAppIgnored(QStringLiteral("org.keepassxc.KeePassXC"),
                            QStringLiteral("pin-clipboard")));
    QVERIFY(!s.isAppIgnored(QStringLiteral("org.kde.dolphin"),
                            QStringLiteral("capture")));

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString jsonPath = dir.filePath(QStringLiteral("cfg.json"));
    QVERIFY2(s.exportToFile(jsonPath, &err), qPrintable(err));
    s.clearAll();
    QCOMPARE(s.themeMode(), QStringLiteral("system"));
    QVERIFY(s.ignoredApps().isEmpty());

    QVERIFY2(s.importFromFile(jsonPath, &err), qPrintable(err));
    QCOMPARE(s.themeMode(), QStringLiteral("dark"));
    QCOMPARE(s.trayLeftClickAction(), QStringLiteral("custom-capture"));
    QCOMPARE(s.trayMiddleClickAction(), QStringLiteral("history"));
    QCOMPARE(s.globalActionHotkey(QStringLiteral("pin-clipboard")),
             QStringLiteral("Ctrl+2"));
    QCOMPARE(s.ignoredApps().size(), 2);
  }

  void contextShortcutRemappingAndPinGestures() {
    // P32: Conflict detection + key rebinding + activation
    QString conflict;
    QVERIFY(!ShortcutMap::setSequence(ShortcutMap::Context::Pin,
                                      QStringLiteral("ocr"),
                                      QStringLiteral("Q"),
                                      &conflict));
    QVERIFY(!conflict.isEmpty());
    QVERIFY(ShortcutMap::setSequence(ShortcutMap::Context::Pin,
                                     QStringLiteral("ocr"),
                                     QStringLiteral("Alt+O"),
                                     &conflict));
    QCOMPARE(ShortcutMap::sequenceFor(ShortcutMap::Context::Pin,
                                      QStringLiteral("ocr")),
             QStringLiteral("Alt+O"));

    QImage img(100, 80, QImage::Format_ARGB32);
    img.fill(Qt::darkCyan);
    PinWindow pin(img, QPoint(60, 60));
    pin.setSurfaceForTest(QRect(0, 0, 800, 600));
    pin.showPin();
    QSignalSpy ocrSpy(&pin, &PinWindow::ocrRequested);
    QTest::keyClick(&pin, Qt::Key_O, Qt::AltModifier);
    QCOMPARE(ocrSpy.size(), 1);

    // P33: Custom mouse double-click and middle-click gestures
    PinPreferences prefs;
    prefs.leftDblClickAction = QStringLiteral("copy");
    prefs.middleClickAction  = QStringLiteral("lock");
    pin.setPreferences(prefs);
    QSignalSpy copySpy(&pin, &PinWindow::copyRequested);
    QTest::mouseDClick(&pin,
                       Qt::LeftButton,
                       Qt::NoModifier,
                       pin.pinRect().center());
    QCOMPARE(copySpy.size(), 1);
    QVERIFY(pin.isVisible());  // Executes copy instead of default close
    QTest::mouseClick(&pin,
                      Qt::MiddleButton,
                      Qt::NoModifier,
                      pin.pinRect().center());
    QVERIFY(pin.isLocked());

    ShortcutMap::resetAll();
  }

  void jsScriptEngineAndBuiltinPresets() {
    // P34 & P35: 13 built-in presets + QJSEngine executing PixPin API
    const auto presets = ScriptActionStore::builtinPresets();
    QCOMPARE(presets.size(), 13);
    QVERIFY(ScriptEngine::isAvailable());

    int         lastShotAction    = -1;
    bool        pinned            = false;
    bool        shortcutsDisabled = false;
    QString     savedPath;
    QStringList logs;

    ScriptHostBridge bridge;
    bridge.screenShot          = [&](int act) { lastShotAction = act; };
    bridge.pinFromClipboard    = [&]() { pinned = true; };
    bridge.setDisableShortcuts = [&](bool d) { shortcutsDisabled = d; };
    bridge.isDisableShortcuts  = [&]() { return shortcutsDisabled; };
    bridge.directScreenShot    = [&](const QRect& r, int, const QString& p) {
      if (!r.isEmpty()) { savedPath = p; }
    };
    bridge.getSpecialRect = [](int type) {
      return type == PixPinScriptApi::SpRectAllScreen ? QRect(0, 0, 3840, 1080)
                                                      : QRect(0, 0, 1920, 1080);
    };
    bridge.logMessage = [&](const QString& m) { logs.append(m); };

    ScriptEngine engine(bridge);
    auto         res = engine.evaluate(QStringLiteral(
        "pixpin.screenShot(ShotAction.Copy);\n"
        "pixpin.pinFromCilpBoard();\n"
        "pixpin.disableShortcuts(!pixpin.isDisableShortcuts());\n"
        "var r = pixpin.genRect(10, 20, 300, 200);\n"
        "pixpin.directScreenShotAndSaveTo(r, '/tmp/out.png');\n"
        "var all = pixpin.getSpRect(PixConst.SpRectAllScreen);\n"
        "pixpin.log('done');\n"
        "all.width + ':' + ShotAction.StitchImages;\n"));
    QVERIFY2(res.ok, qPrintable(res.error));
    QCOMPARE(lastShotAction, int(PixPinScriptApi::Copy));
    QVERIFY(pinned);
    QVERIFY(shortcutsDisabled);
    QCOMPARE(savedPath, QStringLiteral("/tmp/out.png"));
    QCOMPARE(logs, QStringList{QStringLiteral("done")});
    QCOMPARE(res.value, QStringLiteral("3840:19"));

    // Syntax errors should be caught gracefully without crashing
    const auto bad = engine.evaluate(QStringLiteral("pixpin.screenShot(;;;"));
    QVERIFY(!bad.ok);
    QVERIFY(!bad.error.isEmpty());
  }
};

QTEST_MAIN(TestAutomationAndScripts)
#include "TestAutomationAndScripts.moc"
