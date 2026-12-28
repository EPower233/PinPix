// Run only in a private virtual Wayland compositor. Creates two synthetic
// windows and reads their pixels to distinguish a client capture from a desktop
// crop.
#include "backend/wayland/WaylandBackend.h"
#include "editor/AnnotationCanvas.h"
#include "overlay/Overlay.h"
#include "pin/LiveWindowFeed.h"
#include "pin/PinTools.h"
#include "pin/PinWindow.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QPainter>
#include <QScreen>
#include <QTest>
#include <QWindow>

using namespace pinpix;

namespace {
const QColor sourceColor("#087e8b");
const QColor coverColor("#e45141");
const QColor changedColor("#3346ac");
class Swatch : public QWidget {
public:
  QColor color;
  bool   inset = false;
  Swatch(QString name, QColor fill, bool inner)
      : color(std::move(fill)), inset(inner) {
    setWindowTitle(name);
    resize(620, 420);
  }
  void paintEvent(QPaintEvent*) override {
    QPainter painter(this);
    painter.fillRect(rect(), inset ? QColor("#eef2f8") : color);
    if (inset) { painter.fillRect(QRect(40, 54, 384, 216), color); }
  }
};

WindowInfo lookup(const WaylandBackend& backend, const QString& title) {
  for (const auto& w : backend.windows()) {
    if (w.pid == QCoreApplication::applicationPid()
        && w.title.startsWith(title)) {
      return w;
    }
  }
  return {};
}
QColor sample(const QImage& im) {
  return im.isNull() ? QColor() : im.pixelColor(im.rect().center());
}
bool flat(const QImage& im, QColor color) {
  if (im.isNull()) { return false; }
  for (int y = 0; y < im.height(); ++y) {
    for (int x = 0; x < im.width(); ++x) {
      if (im.pixelColor(x, y) != color) { return false; }
    }
  }
  return true;
}
CaptureImage desktop(WaylandBackend& backend, const QRectF& region) {
  struct Result {
    CaptureImage frame;
    bool         done = false;
  };
  auto result = std::make_shared<Result>();
  backend.captureRect(region, [result](const CaptureImage& frame) {
    result->frame = frame;
    result->done  = true;
  });
  if (!QTest::qWaitFor([&] { return result->done; }, 3500)) {
    return {{}, 1., QStringLiteral("No reply to synthetic capture")};
  }
  return result->frame;
}
}  // namespace
#define CHECK_FLOW(condition, what)                   \
  do {                                                \
    if (!(condition)) {                               \
      qCritical() << "FLOW_FAIL" << __LINE__ << what; \
      return 1;                                       \
    }                                                 \
  } while (false)

int main(int argc, char** argv) {
  if (qEnvironmentVariable("PINPIX_VIRTUAL_TEST") != QStringLiteral("1")
      || qEnvironmentVariable("WAYLAND_DISPLAY")
             != QStringLiteral("pinpix-fixture")) {
    qCritical("Use only with a private pinpix-fixture compositor");
    return 2;
  }
  QApplication app(argc, argv);
  QCoreApplication::setApplicationName(QStringLiteral("pinpix"));
  QCoreApplication::setOrganizationName(QStringLiteral("pinpix"));
  QGuiApplication::setDesktopFileName(QStringLiteral("pinpix"));
  app.setQuitOnLastWindowClosed(false);
  CHECK_FLOW(app.platformName().startsWith("wayland"), "Wayland platform");
  Swatch source(QStringLiteral("synthetic-source"), sourceColor, true);
  source.show();
  CHECK_FLOW(QTest::qWaitForWindowExposed(&source), "source exposed");
  QTest::qWait(380);
  WaylandBackend backend;
  QString        error;
  CHECK_FLOW(backend.initialize(&error), error);
  auto src = lookup(backend, source.windowTitle());
  CHECK_FLOW(src.isValid(), backend.diagnostics());
  qInfo() << "FLOW_WINDOW" << src.appId << src.frameGeometry
          << src.clientGeometry << src.normal << src.visible << src.pid;
  CHECK_FLOW(backend.supportsIsolatedWindowCapture(), "no isolated capture");
  const auto region = QRectF(src.clientGeometry.topLeft() + QPointF(52, 70),
                             QSizeF(192, 120));
  const auto before = desktop(backend, region);
  CHECK_FLOW(before.ok() && flat(before.image, sourceColor),
             sample(before.image) << before.error);

  // Verify the real backend and the overlay agree on logical geometry.
  const auto screen = source.screen()->geometry();
  const auto frozen = desktop(backend, screen);
  CHECK_FLOW(frozen.ok(), frozen.error);
  Overlay overlay;
  overlay.setVirtualGeometry(screen);
  overlay.setWindows(backend.windows());
  overlay.setAnnotationEnabled(true);
  overlay.setLivePinAvailable(true);
  overlay.startSelection(frozen);
  CHECK_FLOW(QTest::qWaitForWindowExposed(&overlay), "overlay exposure");
  const auto  at = region.center().toPoint() - screen.topLeft();
  QMouseEvent move(QEvent::MouseMove,
                   at,
                   overlay.mapToGlobal(at),
                   Qt::NoButton,
                   Qt::NoButton,
                   Qt::NoModifier);
  QCoreApplication::sendEvent(&overlay, &move);
  CHECK_FLOW(QTest::qWaitFor(
                 [&] {
                   return overlay.smartSelection().current().kind
                              == SmartSelection::Kind::Element
                          && !overlay.smartSelection().current().rect.isEmpty();
                 },
                 1000),
             overlay.smartSelection().current().rect);
  const QRect expected = QRect(src.clientGeometry.topLeft().toPoint()
                                   - screen.topLeft() + QPoint(40, 54),
                               QSize(384, 216));
  const auto  picked   = overlay.smartSelection().current().rect;
  qInfo() << "FLOW_DETECT" << picked << expected;
  CHECK_FLOW(
      (picked.topLeft() - expected.topLeft()).manhattanLength() <= 2
          && (picked.bottomRight() - expected.bottomRight()).manhattanLength()
                 <= 2,
      "detect bounds");
  SelectionResult selection;
  selection.logicalRect = region;
  overlay.beginAnnotating(selection);
  bool approved = false;
  QObject::connect(&overlay,
                   &Overlay::annotationConfirmed,
                   &app,
                   [&](const SelectionResult&, Overlay::ConfirmAction action) {
                     approved = action == Overlay::ConfirmAction::LivePin;
                   });
  CHECK_FLOW(
      overlay.liveTarget().id == src.id && overlay.liveRegion() == region,
      "identified target");
  QTest::keyClick(&overlay, Qt::Key_T, Qt::ControlModifier | Qt::ShiftModifier);
  CHECK_FLOW(!approved, "must confirm live capture first");
  QTest::keyClick(&overlay, Qt::Key_Escape);
  CHECK_FLOW(!approved, "dismiss live capture");
  QTest::keyClick(&overlay, Qt::Key_T, Qt::ControlModifier | Qt::ShiftModifier);
  QTest::keyClick(&overlay, Qt::Key_Return);
  CHECK_FLOW(approved, "confirm live capture");
  overlay.stopSelection();

  Swatch cover(QStringLiteral("synthetic-cover"), coverColor, false);
  cover.showFullScreen();
  CHECK_FLOW(QTest::qWaitForWindowExposed(&cover), "cover exposed");
  QTest::qWait(470);
  backend.refresh();
  const auto covered = desktop(backend, region);
  CHECK_FLOW(covered.ok() && flat(covered.image, coverColor),
             sample(covered.image) << covered.error);
  qInfo() << "FLOW_COVER" << sample(covered.image).name() << "source"
          << sample(before.image).name();

  QImage blank(192, 120, QImage::Format_RGB32);
  blank.fill(Qt::black);
  PinWindow pin(blank, screen.topLeft() + QPoint(640, 360));
  pin.showPin();
  CHECK_FLOW(QTest::qWaitForWindowExposed(&pin), "pin surface");
  auto*   feed   = new LiveWindowFeed(&backend, &pin);
  int     frames = 0;
  QString stopped;
  QObject::connect(feed,
                   &LiveWindowFeed::stopped,
                   &pin,
                   [&](const QString& why) {
                     stopped = why;
                     qWarning() << "FLOW_STOP" << why;
                   });
  QObject::connect(feed,
                   &LiveWindowFeed::frameReady,
                   &pin,
                   [&](const QImage&, double) { ++frames; });
  CHECK_FLOW(feed->start(src, region, 8), stopped);
  pin.attachFeed(feed);
  CHECK_FLOW(
      QTest::qWaitFor([&] { return frames >= 2 || !stopped.isEmpty(); }, 4500)
          && stopped.isEmpty(),
      stopped);
  CHECK_FLOW(flat(pin.image(), sourceColor),
             "client not isolated" << sample(pin.image()).name());
  qInfo() << "FLOW_ISOLATED" << pin.image().size() << sample(pin.image()).name()
          << frames;
  QTest::keyClick(&pin, Qt::Key_Space);
  const int paused = frames;
  source.color     = changedColor;
  source.update();
  QTest::qWait(480);
  CHECK_FLOW(frames == paused && flat(pin.image(), sourceColor), "pause");
  QTest::keyClick(&pin, Qt::Key_Space);
  CHECK_FLOW(
      QTest::qWaitFor([&] { return sample(pin.image()) == changedColor; },
                      3500),
      "change under cover" << sample(pin.image()).name() << stopped);
  CHECK_FLOW(flat(pin.image(), changedColor), "updated crop");
  QTest::keyClick(&pin, Qt::Key_Return);
  const int fixed = frames;
  CHECK_FLOW(!pin.isLive(), "freeze");
  QTest::qWait(300);
  CHECK_FLOW(frames == fixed && flat(pin.image(), changedColor),
             "frozen frame");
  qInfo() << "FLOW_PAUSE_RESUME_FREEZE" << fixed << "frames";
  QTest::keyClick(&pin, Qt::Key_P);
  CHECK_FLOW(pin.isClickThrough()
                 && pin.windowHandle()->mask() == QRegion(pin.recoveryRect()),
             "recovery region");
  QTest::qWait(120);
  qInfo() << "FLOW_RECOVER" << pin.recoveryRect();
  QTest::mouseClick(&pin, Qt::LeftButton, {}, pin.recoveryRect().center());
  CHECK_FLOW(!pin.isClickThrough(), "recover");
  QTest::keyClick(&pin, Qt::Key_Space);
  auto* canvas = pin.findChild<AnnotationCanvas*>();
  auto* tools  = pin.findChild<PinTools*>();
  CHECK_FLOW(canvas && tools && pin.isEditing() && pin.layerShellApplied(),
             "inline editor");
  QTest::keyClick(canvas, Qt::Key_2);
  QTest::mousePress(canvas, Qt::LeftButton, {}, QPoint(17, 17));
  QTest::mouseRelease(canvas, Qt::LeftButton, {}, QPoint(130, 80));
  QTest::qWait(100);
  CHECK_FLOW(pin.windowHandle()->mask().contains(tools->geometry().center()),
             "tool mask");
  QTest::keyClick(canvas, Qt::Key_Return);
  CHECK_FLOW(pin.layeredImage().layers.count() == 1 && pin.image() != blank
                 && flat(pin.layeredImage().base, changedColor),
             "commit layers");
  CHECK_FLOW(pin.windowHandle()->mask()
                 == QRegion(pin.pinRect().translated(-screen.topLeft())),
             "restore pin mask");
  qInfo() << "FLOW_LAYERS" << pin.layeredImage().layers.count()
          << pin.pinRect();
  pin.closePin();
  backend.shutdown();
  qInfo() << "FLOW_OK";
  return 0;
}
