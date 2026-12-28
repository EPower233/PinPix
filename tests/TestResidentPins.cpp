#include "app/Application.h"
#include "app/HotkeyController.h"
#include "backend/CaptureBackend.h"
#include "config/Settings.h"
#include "editor/AnnotationCanvas.h"
#include "ocr/PinText.h"
#include "pin/PinManager.h"
#include "pin/PinSession.h"
#include "pin/PinWindow.h"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QMessageBox>
#include <QSettings>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QWindow>
#include <QtTest>

namespace pinpix {
namespace {

class NoCapture final : public CaptureBackend {
public:
  QString name() const override { return QStringLiteral("synthetic"); }
  bool    initialize(QString*) override { return true; }
  bool    excludeOwnWindows(bool, QString*) override { return true; }
  QVector<OutputInfo> outputs() const override { return {}; }
  QVector<WindowInfo> windows() const override { return {}; }
  void                captureRect(const QRectF&, ImageCallback) override {
    QFAIL("unexpected capture");
  }
  void captureWindow(const WindowInfo&, ImageCallback) override {
    QFAIL("unexpected capture");
  }
};

QString sessionPath() {
  return QDir(QStandardPaths::writableLocation(
                  QStandardPaths::AppLocalDataLocation))
      .filePath(QStringLiteral("session/pins.pks"));
}

QByteArray sessionBytes() {
  QFile file(sessionPath());
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

PinState sample(int id) {
  PinState state;
  state.topLeft      = QPoint(20 + 3 * id, 50 + 2 * id);
  state.content.base = QImage(200, 144, QImage::Format_ARGB32);
  state.content.base.fill(qRgb(id, 65, 120));
  return state;
}

}  // namespace

class TestResidentPins final : public QObject {
  Q_OBJECT

  std::unique_ptr<Application> m_app;
  QTimer                       m_dialogGuard;
  int                          m_warnings = 0;

  void openApp(bool resident, Options options = {}) {
    m_app.reset();
    options.noCopy = true;
    m_app = std::make_unique<Application>(options,
                                          std::make_unique<NoCapture>(),
                                          nullptr);
    // Exercise only the session entry point without registering hotkeys, tray,
    // server, or portal.
    m_app->m_resident = resident;
    m_app->pinManager()->setResident(resident);
    m_app->pinManager()->applySettings();
  }

  void setEnabled(bool enabled) {
    const QSignalBlocker block(m_app->m_settings.get());
    m_app->m_settings->setPinRestoreSession(enabled);
    m_app->pinManager()->applySettings();
  }

  PinWindow* add(const PinState& state) {
    const auto size = m_app->pinManager()->pins().size();
    m_app->pinManager()->pinLayered(state.content, state.topLeft, &state);
    return m_app->pinManager()->pins().size() == size + 1
               ? m_app->pinManager()->pins().last().data()
               : nullptr;
  }

private slots:
  void initTestCase() {
    QCOMPARE(QGuiApplication::platformName(), QStringLiteral("offscreen"));
    QCOMPARE(QDir::homePath(), qEnvironmentVariable("HOME"));
    const QString prefix = QDir::homePath() + QLatin1Char('/');
    QVERIFY(QSettings().fileName().startsWith(prefix));
    QVERIFY(sessionPath().startsWith(prefix));
    // Trayless resident instances report errors via synchronous QMessageBox;
    // ensures clean exit even on unexpected error paths.
    connect(&m_dialogGuard, &QTimer::timeout, this, [this] {
      if (auto* box
          = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
        ++m_warnings;
        box->accept();
      }
    });
    m_dialogGuard.start(5);
  }

  void init() {
    m_warnings = 0;
    QSettings().clear();
    QString error;
    QVERIFY2(PinSession().clear(&error), qPrintable(error));
    QVERIFY(!QFile::exists(sessionPath()));
  }

  void cleanup() {
    const bool startedServices
        = m_app
          && (m_app->m_tray || m_app->m_router->isListening()
              || m_app->m_hotkeys->hasPortal());
    m_app.reset();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QVERIFY(!startedServices);
    QVERIFY(!QApplication::activeModalWidget());
    QCOMPARE(m_warnings, 0);
    for (auto* widget : QApplication::topLevelWidgets()) {
      QVERIFY(!qobject_cast<PinWindow*>(widget));
    }
  }

  void optInRequired() {
    openApp(true);
    QVERIFY(!m_app->m_settings->pinRestoreSession());
    QVERIFY(!m_app->pinManager()->sessionEnabled());
    QVERIFY(add(sample(1)));
    m_app->pinManager()->saveSession();
    QVERIFY(!QFile::exists(sessionPath()));
    // Unrecognized config values must not be treated as consent.
    QSettings().setValue(QStringLiteral("pin/restoreSession"),
                         QStringLiteral("unknown"));
    m_app->pinManager()->applySettings();
    QVERIFY(!m_app->pinManager()->sessionEnabled());
    QVERIFY(PinSession().save({sample(2)}));
    m_app->pinManager()->restoreSession();
    QCOMPARE(m_app->pinManager()->pins().size(), 1);
    QCOMPARE(qRed(m_app->pinManager()->pins().first()->image().pixel(0, 0)), 1);
  }

  void cliDoesNotConsumeOrReplaceResidentSession_data() {
    QTest::addColumn<bool>("pinFile");
    QTest::newRow("capture-screen") << false;
    QTest::newRow("pin-file") << true;
  }

  void cliDoesNotConsumeOrReplaceResidentSession() {
    QFETCH(bool, pinFile);
    Settings().setPinRestoreSession(true);
    QVERIFY(PinSession().save({sample(31)}));
    const auto original = sessionBytes();
    QVERIFY(!original.isEmpty());
    Options options;
    if (pinFile) {
      options.pinPath = QDir::home().filePath(QStringLiteral("synthetic.png"));
    } else {
      options.captureScreen = true;
    }
    openApp(false, options);
    QVERIFY(m_app->pinManager()->sessionEnabled());
    if (!pinFile) { QVERIFY(m_app->isOneShot()); }
    m_app->pinManager()->restoreSession();
    QVERIFY(m_app->pinManager()->pins().isEmpty());
    QCOMPARE(sessionBytes(), original);
    QVERIFY(add(sample(32)));
    m_app->pinManager()->saveSession();
    m_app.reset();
    QCOMPARE(sessionBytes(), original);
  }

  void saveOnShutdownThenConsumeOnce() {
    openApp(true);
    setEnabled(true);
    QVERIFY(m_app->pinManager()->sessionEnabled());
    auto first = sample(1);
    first.content.base.setDevicePixelRatio(2);
    first.content.scale = 1.25;
    QVERIFY(first.content.reorient(QTransform().rotate(90)));
    Annotation mark;
    mark.points = {QPointF(10, 15), QPointF(50, 40)};
    mark.filled = true;
    first.content.layers.add(mark);
    mark.visible = false;
    mark.locked  = true;
    first.content.layers.add(mark);
    first.zoom      = 1.5;
    first.opacity   = 0.65;
    first.thumbnail = QRect(12, 20, 96, 120);
    first.locked    = true;
    first.border    = false;
    auto* through   = add(first);
    QVERIFY(through);
    through->setClickThrough(true);
    QVERIFY(through->isClickThrough());
    auto* menu = add(sample(2));
    QVERIFY(menu);
    QTest::mouseClick(menu,
                      Qt::RightButton,
                      Qt::NoModifier,
                      menu->mapFromGlobal(menu->pinRect().center()));
    QVERIFY(menu->menuOpen());
    auto* textPin = add(sample(3));
    QVERIFY(textPin);
    auto* text = textPin->findChild<PinText*>();
    QVERIFY(text);
    QVERIFY(text->setTsv("5\t1\t1\t1\t1\t1\t10\t10\t60\t20\t99\tTest\n",
                         textPin->image().size()));
    QTest::keyClick(textPin, Qt::Key_T);
    QVERIFY(textPin->textMode());
    text->begin(QPointF(20, 20));
    QCOMPARE(text->selectedText(), QStringLiteral("Test"));
    auto draft = sample(4);
    draft.content.layers.add(first.content.layers.at(0));
    auto* editing = add(draft);
    QVERIFY(editing);
    editing->beginEditing();
    QVERIFY(editing->isEditing());
    auto* canvas = editing->findChild<AnnotationCanvas*>();
    QVERIFY(canvas);
    canvas->selectAnnotation(0);
    canvas->setSelectedOpacity(.25);
    QCOMPARE(canvas->layeredImage().layers.at(0).opacity, .25);

    QVERIFY(!QFile::exists(sessionPath()));
    m_app->pinManager()->saveSession();
    QVERIFY(!sessionBytes().isEmpty());
    openApp(true);
    QVERIFY(m_app->pinManager()->sessionEnabled());
    QVERIFY(m_app->pinManager()->pins().isEmpty());
    m_app->pinManager()->restoreSession();
    QVERIFY(!m_app->pinManager()->sessionReadFailed());
    QVERIFY(!QFile::exists(sessionPath()));
    QCOMPARE(m_app->pinManager()->pins().size(), 4);
    for (int i = 0; i < 4; ++i) {
      const auto pin = m_app->pinManager()->pins().at(i);
      QVERIFY(pin && pin->isVisible());
      QVERIFY(!pin->isClickThrough() && !pin->menuOpen());
      QVERIFY(!pin->textMode() && !pin->isEditing());
      auto* words = pin->findChild<PinText*>();
      QVERIFY(words && !words->ready() && words->selectedText().isEmpty());
      QCOMPARE(qRed(pin->layeredImage().base.pixel(0, 0)), i + 1);
      QVERIFY(pin->windowHandle());
      QCOMPARE(pin->windowHandle()->mask(),
               QRegion(pin->pinRect().intersected(pin->rect())));
    }
    const auto restored = m_app->pinManager()->pins().first()->snapshot();
    QCOMPARE(restored.topLeft, first.topLeft);
    QCOMPARE(restored.zoom, first.zoom);
    QCOMPARE(restored.opacity, first.opacity);
    QCOMPARE(restored.thumbnail, first.thumbnail);
    QVERIFY(restored.locked && !restored.border);
    QCOMPARE(restored.content.scale, first.content.scale);
    QCOMPARE(restored.content.base.devicePixelRatio(), 2.);
    QCOMPARE(restored.content.orientation, first.content.orientation);
    QVERIFY(restored.content.layers.items() == first.content.layers.items());
    QVERIFY(!restored.content.layers.canUndo());
    QVERIFY(m_app->pinManager()->pins().last()->layeredImage().layers.items()
            == draft.content.layers.items());
    m_app->pinManager()->restoreSession();
    QCOMPARE(m_app->pinManager()->pins().size(), 4);
  }

  void disablingRemovesCacheAndPreventsFurtherWrites() {
    openApp(true);
    setEnabled(true);
    QVERIFY(add(sample(5)));
    m_app->pinManager()->saveSession();
    QVERIFY(QFile::exists(sessionPath()));
    setEnabled(false);
    QVERIFY(!m_app->pinManager()->sessionEnabled());
    QVERIFY(!QFile::exists(sessionPath()));
    QCOMPARE(m_app->pinManager()->pins().size(), 1);
    m_app->pinManager()->saveSession();
    QVERIFY(!QFile::exists(sessionPath()));
  }

  void newestSixteenOpenPinsInOriginalOrder() {
    openApp(true);
    setEnabled(true);
    for (int id = 1; id <= 19; ++id) { QVERIFY(add(sample(id))); }
    m_app->pinManager()->pins().last()->closePin();
    QCOMPARE(m_app->pinManager()->closedPins().size(), 1);
    QCOMPARE(m_app->pinManager()->pins().size(), 18);
    m_app->pinManager()->saveSession();
    QString    error;
    const auto states = PinSession().load(&error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(states.size(), 16);
    for (int i = 0; i < states.size(); ++i) {
      QCOMPARE(qRed(states.at(i).content.base.pixel(0, 0)), i + 3);
    }
  }

  void recoverCommandExitsClickThroughAndShowsHiddenPins() {
    openApp(true);
    auto* one = add(sample(1));
    auto* two = add(sample(2));
    QVERIFY(one && two);
    for (auto* pin : {one, two}) {
      pin->setClickThrough(true);
      QVERIFY(pin->windowHandle());
      QCOMPARE(pin->windowHandle()->mask(), QRegion(pin->recoveryRect()));
    }
    m_app->handleInstanceCommand(QStringLiteral("toggle-pins"));
    QVERIFY(m_app->pinManager()->pinsHidden() && !one->isVisible()
            && !two->isVisible());
    m_app->handleInstanceCommand(QStringLiteral("recover-pins"));
    QVERIFY(!m_app->pinManager()->pinsHidden());
    for (auto* pin : {one, two}) {
      QVERIFY(pin->isVisible() && !pin->isClickThrough());
      QCOMPARE(pin->windowHandle()->mask(), QRegion(pin->pinRect()));
    }
    m_app->handleInstanceCommand(QStringLiteral("recover-pins"));
    QCOMPARE(m_app->pinManager()->pins().size(), 2);
    QVERIFY(one->isVisible() && two->isVisible());
  }

  void failedRestoreNeverOverwritesOriginal() {
    openApp(true);
    setEnabled(true);
    QVERIFY(PinSession().save({sample(1), sample(2)}));
    QFile file(sessionPath());
    QVERIFY(file.open(QIODevice::ReadWrite));
    QVERIFY(file.resize(file.size() - 1));
    file.close();
    const auto corrupt = sessionBytes();
    QVERIFY(!corrupt.isEmpty());
    m_app->pinManager()->restoreSession();
    QVERIFY(m_app->pinManager()->sessionReadFailed());
    QCOMPARE(m_warnings, 1);
    m_warnings = 0;
    QVERIFY(m_app->pinManager()->pins().isEmpty());
    m_app->pinManager()->saveSession();
    QCOMPARE(sessionBytes(), corrupt);
    QVERIFY(add(sample(3)));
    m_app->pinManager()->saveSession();
    QCOMPARE(sessionBytes(), corrupt);
    setEnabled(false);
    QVERIFY(!m_app->pinManager()->sessionReadFailed());
    QVERIFY(!QFile::exists(sessionPath()));
  }
};

}  // namespace pinpix

int main(int argc, char** argv) {
  // Must run before QApplication and Application; construction also queries and
  // cleans up recording cache.
  QTemporaryDir sandbox;
  if (!sandbox.isValid()) { return 2; }
  const auto home = QFile::encodeName(sandbox.path());
  for (const char* key : {"HOME",
                          "XDG_RUNTIME_DIR",
                          "XDG_CONFIG_HOME",
                          "XDG_CONFIG_DIRS",
                          "XDG_CACHE_HOME",
                          "XDG_DATA_HOME",
                          "XDG_DATA_DIRS",
                          "XDG_STATE_HOME"}) {
    if (!qputenv(key, home)) { return 2; }
  }
  qputenv("QT_QPA_PLATFORM", "offscreen");
  qputenv("PINPIX_NO_FIRST_RUN_ASK", "1");
  qputenv("PINPIX_RECORD_POLLING", "1");
  qunsetenv("PINPIX_EDITOR_GRAB");
  QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
  QApplication app(argc, argv);
  app.setQuitOnLastWindowClosed(false);
  app.setOrganizationName(QStringLiteral("pinpix-resident-test"));
  app.setApplicationName(QStringLiteral("pinpix-resident-test"));
  QSettings::setPath(QSettings::NativeFormat,
                     QSettings::UserScope,
                     sandbox.path());
  QSettings::setPath(QSettings::NativeFormat,
                     QSettings::SystemScope,
                     sandbox.path());
  pinpix::TestResidentPins tests;
  return QTest::qExec(&tests, argc, argv);
}

#include "TestResidentPins.moc"
