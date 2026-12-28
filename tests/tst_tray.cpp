// Tray: menu items and registration status (runs offscreen without requiring a
// visible panel icon)
#include "app/Tray.h"

#include <QtTest>

using namespace pinpix;

class TestTray : public QObject {
  Q_OBJECT

private slots:
  void menuHasExpectedActions() {
    Tray              tray;
    const QStringList texts = tray.menuActionTexts();
    QVERIFY2(texts.contains(QStringLiteral("Screenshot")),
             qPrintable(texts.join(QLatin1Char('|'))));
    QVERIFY(texts.contains(QStringLiteral("Settings…")));
    QVERIFY(texts.contains(QStringLiteral("KDE Shortcut Settings…")));
    QVERIFY(texts.contains(QStringLiteral("Quit PinPix")));
    // Order must also stay stable: Screenshot -> Settings -> Shortcuts -> Quit
    QCOMPARE(texts.indexOf(QStringLiteral("Screenshot"))
                 < texts.indexOf(QStringLiteral("Settings…")),
             true);
    QCOMPARE(texts.indexOf(QStringLiteral("Settings…"))
                 < texts.indexOf(QStringLiteral("KDE Shortcut Settings…")),
             true);
    QCOMPARE(texts.indexOf(QStringLiteral("KDE Shortcut Settings…"))
                 < texts.indexOf(QStringLiteral("Quit PinPix")),
             true);
  }

  void itemIsCreated() {
    Tray tray;
    QVERIFY(tray.available());
  }
};

QTEST_MAIN(TestTray)
#include "tst_tray.moc"
