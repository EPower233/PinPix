// Runs on offscreen platform only; regression phase compares transparent layer
// and checkerboard compositing per frame. Performance phase skips frame capture
// and measures only move-to-refresh latency and painted area.
#include "editor/AnnotationCanvas.h"
#include "pin/PinTools.h"
#include "pin/PinWindow.h"

#include <QApplication>
#include <QBackingStore>
#include <QDebug>
#include <QElapsedTimer>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QTemporaryDir>
#include <QTest>
#include <QTextStream>
#include <QWheelEvent>
#include <QWindow>

#include <algorithm>
#include <stdexcept>

using namespace pinpix;

namespace {
void check(bool ok, const char* message) {
  if (!ok) { throw std::runtime_error(message); }
}

QImage pattern(QSize size, bool transparent) {
  QImage image(size, QImage::Format_ARGB32_Premultiplied);
  check(!image.isNull(), "allocation failed");
  constexpr int levels[] = {0, 96, 178, 255};
  for (int y = 0; y < size.height(); ++y) {
    auto* row = reinterpret_cast<QRgb*>(image.scanLine(y));
    for (int x = 0; x < size.width(); ++x) {
      const int cell = x / 16 + y / 16;
      row[x]
          = transparent
                ? qPremultiply(
                      qRgba(x & 255, y & 255, (x ^ y) & 255, levels[cell % 4]))
            : cell % 2 ? qRgb(233, 217, 172)
                       : qRgb(52, 104, 149);
    }
  }
  return image;
}

void flush() {
  QCoreApplication::sendPostedEvents(nullptr, QEvent::UpdateRequest);
  QCoreApplication::processEvents();
}

void movePointer(QWidget&              widget,
                 QPoint                to,
                 Qt::MouseButtons      buttons   = Qt::LeftButton,
                 Qt::KeyboardModifiers modifiers = {}) {
  QMouseEvent event(QEvent::MouseMove,
                    to,
                    widget.mapToGlobal(to),
                    Qt::NoButton,
                    buttons,
                    modifiers);
  QCoreApplication::sendEvent(&widget, &event);
}

class Probe final : public QApplication {
public:
  using QApplication::QApplication;
  PinWindow* pin = nullptr;
  QRegion    painted;
  QImage     raster;
  bool       capture = false;

  bool notify(QObject* receiver, QEvent* event) override {
    if (event->type() != QEvent::Paint || !pin || !receiver->isWidgetType()) {
      return QApplication::notify(receiver, event);
    }
    auto* widget = static_cast<QWidget*>(receiver);
    if (widget->window() != pin) {
      return QApplication::notify(receiver, event);
    }
    painted += static_cast<QPaintEvent*>(event)->region().translated(
        widget->mapTo(pin, QPoint()));
    const bool handled = QApplication::notify(receiver, event);
    // Still inside beginPaint/endPaint; read the final raster only when no
    // editor child widget is active. Beyond verifying dirty regions, this
    // catches translucent pixels double-composited at the same spot.
    if (capture && widget == pin && !pin->isEditing() && pin->backingStore()) {
      const auto* image
          = dynamic_cast<const QImage*>(pin->backingStore()->paintDevice());
      if (image && image->size() == pin->size() && image->hasAlphaChannel()) {
        raster = image->copy();
      }
    }
    return handled;
  }
};

void compare(const char*    what,
             const QImage&  actual,
             const QImage&  expected,
             const QRegion& painted) {
  check(actual.size() == expected.size(), "frame size mismatch");
  if (actual == expected) { return; }
  for (int y = 0; y < expected.height(); ++y) {
    for (int x = 0; x < expected.width(); ++x) {
      if (actual.pixel(x, y) == expected.pixel(x, y)) { continue; }
      const QPoint at(x, y);
      qCritical() << what << "first mismatch" << at << "inside damage"
                  << painted.contains(at) << "actual"
                  << actual.pixelColor(at).name(QColor::HexArgb) << "expected"
                  << expected.pixelColor(at).name(QColor::HexArgb) << "painted"
                  << painted;
      throw std::runtime_error("pixel mismatch");
    }
  }
}

void verifyMask(PinWindow& pin) {
  check(pin.windowHandle(), "missing platform window");
  const QRegion mask = pin.windowHandle()->mask();
  QRegion expected((pin.isClickThrough() ? pin.recoveryRect() : pin.pinRect())
                       .intersected(pin.rect()));
  if (pin.isEditing()) {
    auto* tools = pin.findChild<PinTools*>();
    check(tools && tools->isVisible(), "missing annotation toolbar");
    expected += tools->geometry().intersected(pin.rect());
  }
  if (pin.menuOpen()) {
    check((expected - mask).isEmpty() && !(mask - expected).isEmpty()
              && (mask - pin.rect()).isEmpty() && !mask.contains(QPoint(0, 0)),
          "wrong menu mask");
    int rows = 0;
    for (int y = 0; y < pin.height(); ++y) {
      const QPoint p(pin.pinRect().center().x() + 32, y);
      if (pin.menuItemAt(p) != PinWindow::MenuItem::None) {
        check(mask.contains(p), "non-interactive menu row");
        ++rows;
      }
    }
    check(rows > 0, "missing menu hit targets");
  } else if (mask != expected) {
    qCritical() << "mask" << mask << "expected" << expected;
    throw std::runtime_error("input mask mismatch");
  }
}

void regression(Probe& app) {
  const QImage desktop = pattern({1280, 800}, false);
  PinWindow    pin(pattern({348, 216}, true), {174, 180});
  pin.setSurfaceForTest(desktop.rect());
  pin.showPin();
  flush();
  check(pin.rect() == desktop.rect() && pin.devicePixelRatioF() == 1,
        "wrong surface");
  verifyMask(pin);
  auto fullFrame = [&] {
    return pin.grab().toImage().convertToFormat(
        QImage::Format_ARGB32_Premultiplied);
  };
  QImage     previous = fullFrame();
  const auto start    = pin.pinRect().topLeft();
  check(previous.size() == desktop.size()
            && qAlpha(previous.pixel(start + QPoint(7, 7))) == 0
            && qAlpha(previous.pixel(start + QPoint(22, 7))) == 96,
        "lost source alpha");
  int steps = 0, rasters = 0;
  app.capture = true;
  auto step   = [&](const char* name, auto action) {
    QTextStream(stdout) << "step=" << ++steps << " action=" << name << Qt::endl;
    app.painted = {};
    app.raster  = {};
    app.pin     = &pin;
    action();
    flush();
    app.pin = nullptr;  // grab forces a full-frame repaint; never count it
                        // toward real dirty area.
    verifyMask(pin);
    const QImage full    = fullFrame();
    QImage       rebuilt = previous;
    if (!app.painted.isEmpty()) {
      QPainter p(&rebuilt);
      p.setCompositionMode(QPainter::CompositionMode_Source);
      p.setClipRegion(app.painted);
      p.drawImage(0, 0, full);
    }
    compare("reconstructed", rebuilt, full, app.painted);
    if (!app.raster.isNull()) {
      ++rasters;
      compare("backing store",
              app.raster.convertToFormat(full.format()),
              full,
              app.painted);
    }
    // Desktop repaints only affected areas including the vacated old position,
    // then compares against a clean full composite.
    QImage incremental = desktop, reference = desktop;
    {
      QPainter p(&incremental);
      p.drawImage(0, 0, previous);
      p.setClipRegion(app.painted);
      p.drawImage(0, 0, desktop);
      p.drawImage(0, 0, full);
      QPainter ref(&reference);
      ref.drawImage(0, 0, full);
    }
    compare("checkerboard", incremental, reference, app.painted);
    const bool changed = full != previous;
    previous           = full;
    return changed;
  };
  auto key = [&](const char* name, Qt::Key code) {
    step(name, [&] { QTest::keyClick(&pin, code); });
  };
  auto drag = [&](const char* name, QPoint delta) {
    const auto   before = pin.pinRect();
    const QPoint from = (pin.isClickThrough() ? pin.recoveryRect()
                                              : before.intersected(pin.rect()))
                            .center();
    QTest::mousePress(&pin, Qt::LeftButton, Qt::NoModifier, from);
    step(name, [&] { movePointer(pin, from + delta); });
    check(pin.pinRect() == before.translated(delta), "wrong drag position");
    QTest::mouseRelease(&pin, Qt::LeftButton, Qt::NoModifier, from + delta);
    flush();
  };
  auto wheel
      = [&](const char* name, int ticks, Qt::KeyboardModifiers modifiers = {}) {
          step(name, [&] {
            const QPoint at = pin.pinRect().intersected(pin.rect()).center();
            QWheelEvent  event(at,
                               pin.mapToGlobal(at),
                               {},
                               {0, 120 * ticks},
                               Qt::NoButton,
                               modifiers,
                               Qt::NoScrollPhase,
                               false);
            QCoreApplication::sendEvent(&pin, &event);
          });
        };
  drag("one-pixel", {1, 0});
  drag("overlap", {15, -9});
  drag("disjoint", {420, 94});
  drag("reverse", {-108, -25});
  wheel("zoom-out", -2);
  check(pin.zoom() < 1, "zoom out failed");
  wheel("zoom-in", 2);
  check(qFuzzyCompare(pin.zoom(), 1.0), "zoom in failed");
  wheel("opacity", -2, Qt::ControlModifier);
  check(qFuzzyCompare(pin.pinOpacity(), .8), "opacity change failed");
  key("thumbnail", Qt::Key_M);
  check(!pin.thumbnail().isEmpty(), "missing thumbnail");
  const auto   thumb = pin.thumbnail();
  const QPoint from = pin.pinRect().center(), to = from + QPoint(32, 20);
  step("pan-thumbnail", [&] {
    QTest::mousePress(&pin, Qt::LeftButton, Qt::ShiftModifier, from);
    movePointer(pin, to, Qt::LeftButton, Qt::ShiftModifier);
    QTest::mouseRelease(&pin, Qt::LeftButton, Qt::ShiftModifier, to);
  });
  check(pin.thumbnail() != thumb, "thumbnail did not pan");
  drag("feedback-below", {0, 8 - pin.pinRect().top()});
  check(step("feedback-timeout", [] { QTest::qWait(1320); }),
        "feedback failed to disappear");
  key("full-image", Qt::Key_M);
  check(pin.thumbnail().isEmpty(), "thumbnail still active");
  key("through-on", Qt::Key_P);
  check(pin.isClickThrough(), "click-through failed");
  drag("recovery-handle", {10, 240});
  step("recover", [&] {
    QTest::mouseClick(&pin,
                      Qt::LeftButton,
                      Qt::NoModifier,
                      pin.recoveryRect().center());
  });
  check(!pin.isClickThrough(), "recovery failed");
  key("lock", Qt::Key_L);
  const auto locked = pin.pinRect();
  check(pin.isLocked(), "lock failed");
  wheel("locked-wheel", 1);
  check(pin.pinRect() == locked, "locked geometry changed");
  key("unlock", Qt::Key_L);
  check(!pin.isLocked(), "unlock failed");
  key("edit-open", Qt::Key_Space);
  auto* canvas = pin.findChild<AnnotationCanvas*>();
  check(pin.isEditing() && canvas && canvas->isVisible(), "editor missing");
  step("annotate", [&] {
    QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, {40, 42});
    movePointer(*canvas, {178, 119});
    QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, {178, 119});
  });
  key("edit-accept", Qt::Key_Return);
  check(!pin.isEditing() && pin.layeredImage().layers.count() == 1,
        "annotation not committed");
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  key("edit-reopen", Qt::Key_Space);
  check(pin.isEditing(), "reopen failed");
  key("edit-cancel", Qt::Key_Escape);
  check(!pin.isEditing(), "editor still visible");
  step("menu-open", [&] {
    QTest::mouseClick(&pin,
                      Qt::RightButton,
                      Qt::NoModifier,
                      pin.pinRect().center());
  });
  check(pin.menuOpen(), "menu missing");
  key("menu-close", Qt::Key_Escape);
  check(!pin.menuOpen(), "menu not closed");
  drag("bottom-right",
       QPoint(pin.width() - 57, pin.height() - 68) - pin.pinRect().topLeft());
  wheel("edge-feedback", -1, Qt::ControlModifier);
  drag("top-left", QPoint(-275, -155) - pin.pinRect().topLeft());
  drag("restore", start - pin.pinRect().topLeft());
  pin.closePin();
  QTextStream(stdout) << "pixel_regression=ok steps=" << steps
                      << " raster_checks=" << rasters
                      << " mask_checks=" << steps + 1 << Qt::endl;
}

void performance(Probe& app) {
  app.capture = false;
  const QRect surface(0, 0, 3840, 2160);
  PinWindow   pin(pattern({640, 400}, true), {80, 96});
  pin.setSurfaceForTest(surface);
  pin.showPin();
  flush();
  const QRect  initial = pin.pinRect();
  const QPoint from    = initial.center();
  QTest::mousePress(&pin, Qt::LeftButton, Qt::NoModifier, from);
  flush();
  QVector<qint64> times;
  qint64          pixels = 0;
  QPoint          delta;
  for (int i = 0; i < 68; ++i) {
    delta += QPoint(16, i < 34 ? 10 : -8);
    app.painted = {};
    app.pin     = &pin;
    QElapsedTimer timer;
    timer.start();
    movePointer(pin, from + delta);
    flush();
    const qint64 ns = timer.nsecsElapsed();
    app.pin         = nullptr;
    check(pin.pinRect() == initial.translated(delta) && !app.painted.isEmpty(),
          "missing drag frame");
    verifyMask(pin);
    if (i < 4) { continue; }
    times.append(ns);
    for (const auto& r : app.painted) {
      pixels += qint64(r.width()) * r.height();
    }
  }
  QTest::mouseRelease(&pin, Qt::LeftButton, Qt::NoModifier, from + delta);
  pin.closePin();
  std::sort(times.begin(), times.end());
  auto percentile = [&](int p) {
    return times.at((p * times.size() + 99) / 100 - 1) / 1e6;
  };
  QTextStream(stdout) << "pin.offscreen_3840x2160 n=" << times.size()
                      << " p50_ms=" << percentile(50)
                      << " p95_ms=" << percentile(95) << " mean_damage_pct="
                      << 100.0 * pixels / times.size() / surface.width()
                             / surface.height()
                      << Qt::endl;
}
}  // namespace

int main(int argc, char** argv) {
  if (argc != 1) { return 2; }
  QTemporaryDir config;
  if (!config.isValid()) { return 1; }
  qputenv("XDG_CONFIG_HOME", config.path().toUtf8());
  qputenv("QT_QPA_PLATFORM", "offscreen");
  qputenv("QT_SCALE_FACTOR", "1");
  qunsetenv("QT_SCREEN_SCALE_FACTORS");
  Probe app(argc, argv);
  if (app.platformName() != "offscreen") { return 2; }
  try {
    regression(app);
    performance(app);
  } catch (const std::exception& error) {
    qCritical() << error.what();
    return 1;
  }
  return 0;
}
