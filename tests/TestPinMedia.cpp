#include "backend/CaptureBackend.h"
#include "editor/AnnotationCanvas.h"
#include "pin/AnimatedPin.h"
#include "pin/LiveWindowFeed.h"
#include "pin/PinCard.h"
#include "pin/PinContent.h"
#include "pin/PinWindow.h"

#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QFile>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QWheelEvent>
#include <QtTest>

#include <memory>
#include <utility>

using namespace pinpix;

namespace {

using Item = PinWindow::MenuItem;

QImage still() {
  QImage image(128, 72, QImage::Format_ARGB32);
  image.fill(Qt::darkGray);
  return image;
}

// Three 96x64 solid-color frames, leaving enough area to test canvas input
// after freezing.
QByteArray animation() {
  QByteArray gif = QByteArray::fromHex(
      "47494638396160004000810000ff000000ff000000ffffffff");
  for (int i = 0; i < 3; ++i) {
    gif += QByteArray::fromHex("21f90404c80000002c00000000600040000002");
    // One clear code and one color index per pixel; four 3+3-bit codes pack
    // into exactly three bytes.
    const int  pair = 4 | (i << 3);
    const int  four = pair | (pair << 6) | (pair << 12) | (pair << 18);
    QByteArray pixels;
    for (int n = 0; n < 96 * 64 / 4; ++n) {
      pixels += char(four);
      pixels += char(four >> 8);
      pixels += char(four >> 16);
    }
    pixels += char(5);
    for (qsizetype offset = 0; offset < pixels.size(); offset += 255) {
      const auto block = pixels.mid(offset, 255);
      gif += char(block.size());
      gif += block;
    }
    gif += char(0);
  }
  gif += char(0x3b);
  return gif;
}

void show(PinWindow& pin) {
  pin.setSurfaceForTest(QRect(0, 0, 900, 660));
  pin.showPin();
  pin.activateWindow();
  QCoreApplication::processEvents();
}

bool menuClick(PinWindow& pin, Item item) {
  if (!pin.menuOpen()) { return false; }
  for (int y = 8; y < pin.height(); y += 8) {
    for (int x = 16; x < pin.width(); x += 96) {
      const QPoint pos(x, y);
      if (pin.menuItemAt(pos) == item) {
        QTest::mouseClick(&pin, Qt::LeftButton, Qt::NoModifier, pos);
        return true;
      }
    }
  }
  return false;
}

void annotateStill(PinWindow& pin) {
  QVERIFY(!pin.specialContent());
  QVERIFY(!pin.snapshot().payload);
  const auto original = pin.image();
  QTest::keyClick(&pin, Qt::Key_Space);
  QVERIFY(pin.isEditing());
  auto* canvas = pin.findChild<AnnotationCanvas*>();
  QVERIFY(canvas && canvas->isVisible());
  QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, QPoint(12, 14));
  QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, QPoint(62, 46));
  QCOMPARE(canvas->document().count(), 1);
  QTest::keyClick(canvas, Qt::Key_Return);
  QVERIFY(!pin.isEditing());
  QCOMPARE(pin.layeredImage().base, original);
  QCOMPARE(pin.layeredImage().layers.count(), 1);
  QCOMPARE(pin.image(), pin.layeredImage().render());
  QVERIFY(pin.image() != original);
  QSignalSpy copied(&pin, &PinWindow::copyRequested);
  QTest::keyClick(&pin, Qt::Key_C, Qt::ControlModifier);
  QCOMPARE(copied.size(), 1);
  QCOMPARE(copied.first().first().value<QImage>(), pin.image());
}

class WindowBackend final : public CaptureBackend {
public:
  WindowBackend() {
    window.id             = QStringLiteral("fake-client");
    window.pid            = 42;
    window.appId          = QStringLiteral("org.example.Fake");
    window.frameGeometry  = QRectF(74, 20, 182, 124);
    window.clientGeometry = QRectF(80, 40, 160, 96);
  }

  QString             name() const override { return QStringLiteral("fake"); }
  bool                initialize(QString*) override { return true; }
  QVector<OutputInfo> outputs() const override { return {}; }
  QVector<WindowInfo> windows() const override { return {window}; }
  bool supportsIsolatedWindowCapture() const override { return true; }
  void captureWindow(const WindowInfo&, ImageCallback) override {
    QFAIL("whole window");
  }
  void captureRect(const QRectF&, ImageCallback) override {
    QFAIL("desktop capture");
  }
  void captureWindowClient(const WindowInfo& target,
                           ImageCallback     callback) override {
    QCOMPARE(target.id, window.id);
    QVERIFY(!pending);
    ++requests;
    pending = std::move(callback);
  }

  void deliver(QColor color) {
    QVERIFY(pending);
    QImage frame(240, 144, QImage::Format_ARGB32);
    frame.fill(Qt::magenta);
    QPainter painter(&frame);
    painter.fillRect(QRect(24, 18, 192, 108), color);
    painter.end();
    auto callback = std::exchange(pending, {});
    callback({frame, 1.5, {}});
  }

  const QRectF  region{96, 52, 128, 72};
  WindowInfo    window;
  ImageCallback pending;
  int           requests = 0;
};

}  // namespace

class TestPinMedia final : public QObject {
  Q_OBJECT

private slots:
  void initTestCase() {
    QCOMPARE(QGuiApplication::platformName(), QStringLiteral("offscreen"));
    QCOMPARE(QDir::homePath(), qEnvironmentVariable("HOME"));
    QVERIFY(
        QStandardPaths::findExecutable(QStringLiteral("wl-copy")).isEmpty());
    QVERIFY(QApplication::clipboard());
  }

  void cleanup() {
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QApplication::clipboard()->clear();
  }

  void screenshotStaysAnImage() {
    QMimeData input;
    input.setImageData(still());
    const auto payload = std::make_shared<PinPayload>(pinPayload(&input));
    QVERIFY(!payload->isNull());
    PinWindow pin(payload->preview, {72, 80});
    pin.setPayload(payload);
    show(pin);
    QVERIFY(!pin.findChild<PinCard*>());
    QCOMPARE(pin.image(), still());
    annotateStill(pin);
    pin.closePin();
  }

  void focusedRichCardAndMenu() {
    QMimeData input;
    input.setText(QStringLiteral("Hello PinPix"));
    input.setHtml(QStringLiteral("<b>Hello</b> PinPix"));
    auto payload = std::make_shared<PinPayload>(pinPayload(&input));
    QVERIFY(!payload->isNull());
    PinWindow pin(payload->preview, {72, 80});
    pin.setPayload(payload);
    show(pin);
    QPointer<PinCard> card = pin.findChild<PinCard*>();
    QVERIFY(pin.hasCard() && card && card->isVisible());
    QCOMPARE(card->geometry(), pin.pinRect());
    QCOMPARE(pin.image(), card->renderCard());
    QSignalSpy copied(&pin, &PinWindow::copyRequested);
    QTest::mouseClick(card.data(),
                      Qt::LeftButton,
                      Qt::NoModifier,
                      QPoint(15, 15));
    QTRY_VERIFY(card->hasFocus());
    auto* clipboard = QApplication::clipboard();
    QTest::keyClick(QApplication::focusWidget(),
                    Qt::Key_C,
                    Qt::ControlModifier);
    QCOMPARE(clipboard->text(), input.text());
    QVERIFY(clipboard->mimeData()->hasHtml());
    QVERIFY(clipboard->mimeData()->html().contains(
        QStringLiteral("font-weight:bold")));
    QCOMPARE(copied.size(), 0);

    const QImage formatted = pin.image();
    QTest::keyClick(QApplication::focusWidget(), Qt::Key_F);
    QVERIFY(card->ignoreFormatting());
    QCOMPARE(pin.image(), card->renderCard());
    QVERIFY(pin.image() != formatted);
    QTest::keyClick(QApplication::focusWidget(),
                    Qt::Key_C,
                    Qt::ControlModifier);
    QVERIFY(!clipboard->mimeData()->hasHtml());
    QCOMPARE(clipboard->text(), input.text());
    QTest::mouseClick(card.data(),
                      Qt::RightButton,
                      Qt::NoModifier,
                      QPoint(20, 16));
    QVERIFY(pin.menuOpen() && card->isHidden());
    QVERIFY(menuClick(pin, Item::CopyFrame));
    QVERIFY(!pin.menuOpen() && card->isVisible());
    QCOMPARE(copied.size(), 1);
    QCOMPARE(copied.first().first().value<QImage>(), pin.image());

    QTest::mouseClick(card.data(),
                      Qt::LeftButton,
                      Qt::NoModifier,
                      QPoint(15, 15));
    QTRY_VERIFY(card->hasFocus());
    QTest::keyClick(QApplication::focusWidget(), Qt::Key_Space);
    QVERIFY(!pin.isEditing());
    const QImage flat = pin.image();
    QTest::keyClick(QApplication::focusWidget(), Qt::Key_Return);
    QVERIFY(!pin.hasCard());
    QTRY_VERIFY(card.isNull());
    QCOMPARE(pin.image(), flat);
    annotateStill(pin);
    pin.closePin();
  }

  void colorCardForwardsDragWheelAndKeys() {
    QMimeData input;
    input.setColorData(QColor(10, 100, 240, 128));
    auto payload = std::make_shared<PinPayload>(pinPayload(&input));
    QVERIFY(payload->color.isValid());
    PinWindow pin(payload->preview, {80, 90});
    pin.setPayload(payload);
    show(pin);
    auto* card = pin.findChild<PinCard*>();
    QVERIFY(card && card->isVisible());
    const QPoint start(35, 20), by(30, 24);
    const QRect  before = pin.pinRect();
    QTest::mousePress(card, Qt::LeftButton, Qt::NoModifier, start);
    QMouseEvent move(QEvent::MouseMove,
                     start + by,
                     card->mapToGlobal(start + by),
                     Qt::NoButton,
                     Qt::LeftButton,
                     Qt::NoModifier);
    QApplication::sendEvent(card, &move);
    QTest::mouseRelease(card, Qt::LeftButton, Qt::NoModifier, start);
    QCOMPARE(pin.pinRect(), before.translated(by));
    QCOMPARE(card->geometry(), pin.pinRect());
    QWheelEvent zoom(start,
                     card->mapToGlobal(start),
                     {},
                     QPoint(0, 120),
                     Qt::NoButton,
                     Qt::NoModifier,
                     Qt::NoScrollPhase,
                     false);
    QApplication::sendEvent(card, &zoom);
    QVERIFY(pin.zoom() > 1.0);
    QCOMPARE(card->geometry(), pin.pinRect());
    QTest::mouseClick(card,
                      Qt::LeftButton,
                      Qt::NoModifier,
                      QPoint(100, qRound(158 * pin.zoom())));
    QCOMPARE(QApplication::clipboard()->text(),
             QStringLiteral("10, 100, 240, 0.502"));
    QTRY_VERIFY(card->hasFocus());
    QTest::keyClick(QApplication::focusWidget(),
                    Qt::Key_C,
                    Qt::ControlModifier);
    QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("#0A64F080"));
    QSignalSpy closed(&pin, &PinWindow::closed);
    QTest::mouseClick(card, Qt::RightButton, Qt::NoModifier, start);
    QVERIFY(menuClick(pin, Item::Close));
    pin.closePin();
    QCOMPARE(closed.size(), 1);
    QVERIFY(!pin.isVisible());
  }

  void fileSelectionSurvivesHostFocus() {
    // Pass URL data only without opening files or invoking the system file
    // manager.
    auto payload     = std::make_shared<PinPayload>();
    payload->preview = still();
    for (int i = 0; i < 3; ++i) {
      const auto name = QStringLiteral("/笔记 %1.txt").arg(i);
      payload->files.append(QUrl::fromLocalFile(QDir::homePath() + name));
    }
    PinWindow pin(payload->preview, {72, 80});
    pin.setPayload(payload);
    show(pin);
    auto* card = pin.findChild<PinCard*>();
    QVERIFY(card && card->isVisible());
    QTest::mouseClick(card, Qt::LeftButton, Qt::NoModifier, QPoint(90, 64));
    QTest::mouseClick(card,
                      Qt::LeftButton,
                      Qt::ControlModifier,
                      QPoint(90, 160));
    QTRY_VERIFY(card->hasFocus());
    QTest::keyClick(QApplication::focusWidget(),
                    Qt::Key_C,
                    Qt::ControlModifier);
    const QList<QUrl> selected{payload->files.first(), payload->files.last()};
    auto*             clipboard = QApplication::clipboard();
    QVERIFY(clipboard->mimeData());
    QCOMPARE(clipboard->mimeData()->urls(), selected);
    QTest::mouseClick(card, Qt::RightButton, Qt::NoModifier, QPoint(90, 160));
    QVERIFY(pin.menuOpen());
    QTest::keyClick(&pin, Qt::Key_Escape);
    QVERIFY(!pin.menuOpen() && pin.isVisible());
    QTRY_VERIFY(pin.hasFocus());
    QTest::keyClick(QApplication::focusWidget(),
                    Qt::Key_C,
                    Qt::ControlModifier | Qt::ShiftModifier);
    QVERIFY(!clipboard->mimeData()->hasUrls());
    QCOMPARE(clipboard->text(),
             selected.first().toLocalFile() + QLatin1Char('\n')
                 + selected.last().toLocalFile());
    QTest::keyClick(QApplication::focusWidget(), Qt::Key_Escape);
    QVERIFY(pin.isVisible());
    QTest::keyClick(QApplication::focusWidget(),
                    Qt::Key_C,
                    Qt::ControlModifier);
    QCOMPARE(clipboard->mimeData()->urls(), payload->files);
    pin.closePin();
  }

  void gifCommandsDeliverSourceAndFrame() {
    const QByteArray gif = animation();
    QMimeData        input;
    input.setData(QStringLiteral("image/gif"), gif);
    auto payload = std::make_shared<PinPayload>(pinPayload(&input));
    QCOMPARE(payload->animation, gif);
    PinWindow pin(payload->preview, {72, 80});
    pin.setPayload(payload);
    show(pin);
    QPointer<AnimatedPin> player = pin.findChild<AnimatedPin*>();
    QVERIFY(player && pin.isAnimated());
    QCOMPARE(pin.image().pixelColor(12, 12), QColor(Qt::red));
    QTest::keyClick(&pin, Qt::Key_Space);
    QVERIFY(player->paused() && !pin.isEditing());
    QTest::keyClick(&pin, Qt::Key_Right);
    QTRY_COMPARE(pin.image().pixelColor(12, 12), QColor(Qt::green));
    QTest::keyClick(&pin, Qt::Key_Up);
    QCOMPARE(player->speed(), 150);
    QTest::keyClick(&pin, Qt::Key_R);
    QCOMPARE(player->speed(), 100);
    QTest::mouseClick(&pin,
                      Qt::RightButton,
                      Qt::NoModifier,
                      pin.pinRect().center());
    QVERIFY(menuClick(pin, Item::NextFrame));
    QTRY_COMPARE(pin.image().pixelColor(12, 12), QColor(Qt::blue));
    QTest::keyClick(&pin, Qt::Key_Left);
    QTRY_COMPARE(pin.image().pixelColor(12, 12), QColor(Qt::green));
    QSignalSpy copied(&pin, &PinWindow::copyRequested);
    QSignalSpy saved(&pin, &PinWindow::saveAnimationRequested);
    QTest::keyClick(&pin, Qt::Key_C, Qt::ControlModifier);
    const auto* mime = QApplication::clipboard()->mimeData();
    QVERIFY(mime && mime->hasImage());
    QCOMPARE(mime->data(QStringLiteral("image/gif")), gif);
    QCOMPARE(mime->imageData().value<QImage>(), pin.image());
    QCOMPARE(copied.size(), 0);
    QTest::keyClick(&pin, Qt::Key_C, Qt::ControlModifier | Qt::ShiftModifier);
    QCOMPARE(copied.size(), 1);
    QCOMPARE(copied.first().first().value<QImage>(), pin.image());
    QTest::keyClick(&pin, Qt::Key_S, Qt::ControlModifier | Qt::ShiftModifier);
    QCOMPARE(saved.size(), 1);
    QCOMPARE(saved.first().first().toByteArray(), gif);
    QCOMPARE(saved.first().last().toString(), QStringLiteral("image/gif"));
    const QImage displayed = pin.image();
    QTest::keyClick(&pin, Qt::Key_Return);
    QTRY_VERIFY(player.isNull());
    QCOMPARE(pin.image(), displayed);
    annotateStill(pin);
    pin.closePin();
  }

  void livePauseMenuVisibilityAndFreeze() {
    WindowBackend            backend;
    PinWindow                pin(still(), {72, 80});
    QPointer<LiveWindowFeed> feed = new LiveWindowFeed(&backend, &pin);
    QVERIFY(feed->start(backend.window, backend.region, 15));
    pin.attachFeed(feed);
    QVERIFY(pin.isLive() && feed->isPaused());
    show(pin);
    QTRY_VERIFY(backend.pending);
    backend.deliver(Qt::cyan);
    QCOMPARE(pin.image().size(), QSize(192, 108));
    QCOMPARE(pin.image().pixelColor(0, 0), QColor(Qt::cyan));
    QCOMPARE(pin.layeredImage().scale, 1.5);
    QCOMPARE(pin.pinRect().size(), QSize(128, 72));
    const auto initial = pin.image();
    QSignalSpy copied(&pin, &PinWindow::copyRequested);
    QTest::keyClick(&pin, Qt::Key_C, Qt::ControlModifier);
    QCOMPARE(copied.size(), 1);
    QCOMPARE(copied.first().first().value<QImage>(), initial);
    QTRY_VERIFY(backend.pending);
    QTest::keyClick(&pin, Qt::Key_Space);
    QVERIFY(feed->isPaused() && !pin.isEditing());
    backend.deliver(Qt::red);
    QCOMPARE(pin.image(), initial);
    pin.hide();
    pin.showPin();
    QVERIFY(feed->isPaused());
    QTest::keyClick(&pin, Qt::Key_Space);
    QTRY_VERIFY(backend.pending);
    pin.hide();
    QVERIFY(feed->isPaused());
    backend.deliver(Qt::red);
    const int hidden = backend.requests;
    QTest::qWait(150);
    QCOMPARE(backend.requests, hidden);
    QCOMPARE(pin.image(), initial);
    pin.showPin();
    QTRY_VERIFY(backend.pending);
    backend.deliver(Qt::green);
    QTest::mouseClick(&pin,
                      Qt::RightButton,
                      Qt::NoModifier,
                      pin.pinRect().center());
    QVERIFY(pin.menuOpen() && feed->isPaused());
    const int covered = backend.requests;
    QTest::qWait(150);
    QCOMPARE(backend.requests, covered);
    QVERIFY(menuClick(pin, Item::Pause));
    QVERIFY(feed->isPaused());
    QTest::keyClick(&pin, Qt::Key_Space);
    QTRY_VERIFY(backend.pending);
    const auto chosen = pin.image();
    QTest::keyClick(&pin, Qt::Key_Enter);
    QVERIFY(!pin.isLive());
    backend.deliver(Qt::yellow);
    QTRY_VERIFY(feed.isNull());
    QCOMPARE(pin.image(), chosen);
    annotateStill(pin);
    pin.closePin();
  }

  void closeDuringLiveRequest() {
    WindowBackend backend;
    {
      PinWindow pin(still(), {72, 80});
      auto*     feed = new LiveWindowFeed(&backend, &pin);
      QVERIFY(feed->start(backend.window, backend.region, 15));
      pin.attachFeed(feed);
      show(pin);
      QTRY_VERIFY(backend.pending);
      QSignalSpy closed(&pin, &PinWindow::closed);
      QTest::keyClick(&pin, Qt::Key_Escape);
      QVERIFY(!pin.isVisible());
      QVERIFY(feed->isPaused());
      pin.closePin();
      QCOMPARE(closed.size(), 1);
    }
    backend.deliver(Qt::yellow);  // Backend returns after the pin window; the
                                  // stale callback must not commit.
    QTest::qWait(100);
    QCOMPARE(backend.requests, 1);
  }
};

int main(int argc, char** argv) {
  QTemporaryDir sandbox;
  if (!sandbox.isValid()) { return 2; }
  const auto home = QFile::encodeName(sandbox.path());
  for (const char* key : {"HOME",
                          "XDG_RUNTIME_DIR",
                          "XDG_CONFIG_HOME",
                          "XDG_CONFIG_DIRS",
                          "XDG_CACHE_HOME",
                          "XDG_DATA_HOME",
                          "XDG_STATE_HOME",
                          "PATH"}) {
    qputenv(key, home);
  }
  for (const char* key : {"DISPLAY",
                          "WAYLAND_DISPLAY",
                          "WAYLAND_SOCKET",
                          "QT_QPA_PLATFORMTHEME"}) {
    qunsetenv(key);
  }
  qputenv("QT_QPA_PLATFORM", "offscreen");
  qputenv("QT_SCALE_FACTOR", "1");
  qputenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=" + home + "/no-session-bus");
  // Prevent CLI -platform options from overriding the isolated platform; pass
  // only case filters etc. to QtTest.
  int          appArgc   = 1;
  char*        appArgv[] = {argv[0], nullptr};
  QApplication app(appArgc, appArgv);
  if (app.platformName() != QStringLiteral("offscreen")) { return 2; }
  app.setQuitOnLastWindowClosed(false);
  TestPinMedia tests;
  return QTest::qExec(&tests, argc, argv);
}

#include "TestPinMedia.moc"
