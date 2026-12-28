#include "app/ActionRouter.h"
#include "app/Tray.h"
#include "config/Settings.h"
#include "config/ShortcutMap.h"
#include "i18n/I18n.h"
#include "ui/SettingsDialog.h"

#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QListWidget>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

using namespace pinpix;

class TestI18n : public QObject {
  Q_OBJECT

private slots:
  void initTestCase() {
    QCoreApplication::setOrganizationName(QStringLiteral("pinpix-test-i18n"));
    QCoreApplication::setApplicationName(QStringLiteral("pinpix-test-i18n"));
    QStandardPaths::setTestModeEnabled(true);
  }

  void cleanup() {
    i18n::resetLanguage();
    Settings().clearAll();
    qunsetenv("PINPIX_LANG");
  }

  void resolveLanguageRules() {
    QCOMPARE(i18n::resolveLanguage(QStringLiteral("zh_CN")),
             QStringLiteral("zh_CN"));
    QCOMPARE(i18n::resolveLanguage(QStringLiteral("zh-Hans")),
             QStringLiteral("zh_CN"));
    QCOMPARE(i18n::resolveLanguage(QStringLiteral("en")), QStringLiteral("en"));
    QCOMPARE(i18n::resolveLanguage(QStringLiteral("en_US")),
             QStringLiteral("en"));

    qputenv("PINPIX_LANG", "zh_SG");
    QCOMPARE(i18n::resolveLanguage(QStringLiteral("system")),
             QStringLiteral("zh_CN"));
    qunsetenv("PINPIX_LANG");

    i18n::setCliLanguageOverride(QStringLiteral("zh_CN"));
    QCOMPARE(i18n::resolveLanguage(QStringLiteral("en")),
             QStringLiteral("zh_CN"));
    i18n::clearCliLanguageOverride();
    QCOMPARE(i18n::resolveLanguage(QStringLiteral("en")), QStringLiteral("en"));
  }

  void nativeEnglishAndEmbeddedChineseCatalog() {
    // 1) Native English source strings contain no untranslated CJK.
    QVERIFY(i18n::installLanguage(QStringLiteral("en")));
    QCOMPARE(i18n::currentLanguage(), QStringLiteral("en"));

    const QRegularExpression cjk(QStringLiteral("[\\x{4e00}-\\x{9fff}]"));

    const auto actions = ActionRouter::residentActions();
    QVERIFY(!actions.isEmpty());
    for (const auto& a : actions) {
      QVERIFY2(!cjk.match(a.description).hasMatch(),
               qPrintable(QStringLiteral("Non-English ActionRouter: %1")
                              .arg(a.description)));
    }

    for (auto ctx : {ShortcutMap::Context::Overlay,
                     ShortcutMap::Context::Pin,
                     ShortcutMap::Context::Editor}) {
      const auto entries = ShortcutMap::entries(ctx);
      QVERIFY(!entries.isEmpty());
      for (const auto& e : entries) {
        QVERIFY2(
            !cjk.match(e.label).hasMatch(),
            qPrintable(
                QStringLiteral("Non-English ShortcutMap: %1").arg(e.label)));
      }
    }

    Tray              tray;
    const QStringList enTexts = tray.menuActionTexts();
    QVERIFY(enTexts.size() >= 10);
    for (const QString& t : enTexts) {
      QVERIFY2(
          !cjk.match(t).hasMatch(),
          qPrintable(QStringLiteral("Non-English Tray action: %1").arg(t)));
    }
    QVERIFY(enTexts.contains(QStringLiteral("Screenshot")));

    // 2) Switch live to embedded Simplified Chinese catalog (pinpix_zh_CN.ts).
    QVERIFY(i18n::installLanguage(QStringLiteral("zh_CN")));
    QCOMPARE(i18n::currentLanguage(), QStringLiteral("zh_CN"));
    tray.retranslateUi();
    const QStringList zhTexts = tray.menuActionTexts();
    QVERIFY(zhTexts.contains(QStringLiteral("截图")));
    QVERIFY(zhTexts.contains(QStringLiteral("设置…")));
  }

  void settingsDialogLanguageSwitchAndPersistence() {
    Settings settings;
    QCOMPARE(settings.uiLanguage(), QStringLiteral("system"));

    QVERIFY(i18n::installLanguage(QStringLiteral("en")));
    SettingsDialog           dlg(&settings, nullptr);
    const QRegularExpression cjk(QStringLiteral("[\\x{4e00}-\\x{9fff}]"));
    QVERIFY(!cjk.match(dlg.windowTitle()).hasMatch());

    auto* nav = dlg.findChild<QListWidget*>();
    QVERIFY(nav != nullptr);
    QVERIFY(nav->count() >= 8);
    for (int i = 0; i < nav->count(); ++i) {
      QVERIFY2(!cjk.match(nav->item(i)->text()).hasMatch(),
               qPrintable(QStringLiteral("Non-English nav item: %1")
                              .arg(nav->item(i)->text())));
    }

    auto* langCombo = dlg.findChild<QComboBox*>(QStringLiteral("uiLanguage"));
    QVERIFY(langCombo != nullptr);
    const int zhIdx = langCombo->findData(QStringLiteral("zh_CN"));
    QVERIFY(zhIdx >= 0);
    langCombo->setCurrentIndex(zhIdx);
    QCOMPARE(settings.uiLanguage(), QStringLiteral("zh_CN"));
  }

  void externalTsCatalogOverride() {
    // PP09 regression: README-documented $XDG_DATA_HOME/pinpix/i18n must load
    // without requiring the nested <org>/<app> AppDataLocation directory.
    const QString i18nDir = QDir(QStandardPaths::writableLocation(
                                     QStandardPaths::GenericDataLocation))
                                .filePath(QStringLiteral("pinpix/i18n"));
    QVERIFY(QDir().mkpath(i18nDir));
    const QString customTs
        = QDir(i18nDir).filePath(QStringLiteral("pinpix_fr_FR.ts"));
    QFile f(customTs);
    QVERIFY(
        f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text));
    f.write(R"(<?xml version="1.0" encoding="utf-8"?>
<TS version="2.1" language="fr_FR">
<context>
  <name>PinPix</name>
  <message>
    <source>Screenshot</source>
    <translation>Capture d'écran</translation>
  </message>
</context>
</TS>)");
    f.close();

    QVERIFY(i18n::installLanguage(QStringLiteral("fr_FR")));
    QCOMPARE(i18n::tr("Screenshot"), QStringLiteral("Capture d'écran"));
    QFile::remove(customTs);
  }

  void ocrAndQrStatusTranslationsPresentInZhCn() {
    // PP11 regression: all 6 OCR/QR status messages must translate cleanly in
    // zh_CN and preserve placeholder substitution.
    QVERIFY(i18n::installLanguage(QStringLiteral("zh_CN")));
    const QRegularExpression cjk(QStringLiteral("[\\x{4e00}-\\x{9fff}]"));

    const QString s1
        = i18n::tr(
              "Recognized %1 distinct item(s) · Decoded locally, links "
              "will not open automatically")
              .arg(3);
    const QString s2 = i18n::tr("Recognition complete · %1 · %2 line(s)")
                           .arg(QStringLiteral("chi_sim+eng"))
                           .arg(5);
    const QString s3
        = i18n::tr("Recognition failed · %1").arg(QStringLiteral("timeout"));
    const QString s4 = i18n::tr("Copied all %1 character(s)").arg(42);
    const QString s5 = i18n::tr("Copied current line (%1 character(s))").arg(8);
    const QString s6 = i18n::tr("Copied %1 selected character(s)").arg(12);

    for (const QString& s : {s1, s2, s3, s4, s5, s6}) {
      QVERIFY2(cjk.match(s).hasMatch(), qPrintable(s));
      QVERIFY2(!s.contains(QStringLiteral("%1")), qPrintable(s));
      QVERIFY2(!s.contains(QStringLiteral("%2")), qPrintable(s));
    }
    QVERIFY(s1.contains(QStringLiteral("3")));
    QVERIFY(s2.contains(QStringLiteral("5")));
    QVERIFY(s4.contains(QStringLiteral("42")));
    QVERIFY(s5.contains(QStringLiteral("8")));
    QVERIFY(s6.contains(QStringLiteral("12")));
  }
};

QTEST_MAIN(TestI18n)
#include "tst_i18n.moc"
