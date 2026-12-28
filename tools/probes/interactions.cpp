// Benchmark 0.2.0 vs current implementation from the same source; depends only
// on pinpix_core and Qt6::Test. Run all suites or pass document / overlay /
// pin; metrics go to stdout, app logs to stderr.
#include "editor/AnnotationDocument.h"
#include "overlay/Overlay.h"
#include "pin/PinWindow.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QTemporaryDir>
#include <QTest>
#include <QTextStream>

#include <algorithm>
#include <stdexcept>

using namespace pinpix;

namespace {
constexpr int warmup  = 4;
constexpr int samples = 64;
const QRect   surface(0, 0, 3840, 2160);

void check(bool condition, const char* message) {
  if (!condition) { throw std::runtime_error(message); }
}

void report(const QString&  name,
            QVector<qint64> values,
            const QString&  unit = "ms") {
  check(values.size() == samples, "incomplete sample set");
  std::sort(values.begin(), values.end());
  auto percentile = [&](int p) {
    const qint64 value = values.at((p * values.size() + 99) / 100 - 1);
    return unit == "ms" ? value / 1e6 : double(value);
  };
  QTextStream(stdout) << name << " n=" << values.size() << " p50_" << unit
                      << '=' << percentile(50) << " p95_" << unit << '='
                      << percentile(95) << Qt::endl;
}

void documentCase() {
  constexpr int strokes = 150, points = 128;
  auto          point = [](int i, int j) {
    return QPointF(200 + (i % 10) * 150 + j, 120 + (i / 10) * 48 + (j % 17));
  };
  AnnotationDocument doc;
  for (int i = 0; i < strokes; ++i) {
    Annotation stroke;
    stroke.kind = ToolKind::Pen;
    stroke.points.reserve(points);
    for (int j = 0; j < points; ++j) { stroke.points.append(point(i, j)); }
    doc.add(stroke);
  }

  // Keep no copies of items()/points; only the document's own history triggers
  // copy-on-write.
  QVector<qint64> times;
  QPointF         offset;
  qint64          first = 0;
  for (int i = 0; i < warmup + samples; ++i) {
    const QPointF delta(-2, -1);
    QElapsedTimer timer;
    timer.start();
    doc.translateAll(delta);
    const qint64 ns = timer.nsecsElapsed();
    if (i == 0) { first = ns; }
    if (i >= warmup) { times.append(ns); }
    offset += delta;
  }

  auto verify = [&](int count) {
    check(doc.count() == count, "wrong stroke count");
    for (int i = 0; i < count; ++i) {
      const auto& stroke = doc.at(i);
      check(stroke.kind == ToolKind::Pen && stroke.points.size() == points,
            "wrong stroke");
      for (int j = 0; j < points; ++j) {
        check(stroke.points.at(j) == point(i, j) + offset,
              "stroke moved relative to desktop");
      }
    }
  };
  verify(strokes);
  for (int i = strokes; i > 0; --i) {
    check(doc.undo(), "missing undo step");
    verify(i - 1);
  }
  check(!doc.canUndo(), "unexpected undo step");
  // Resize selection once more to ensure redo also applies historical
  // coordinate offsets.
  doc.translateAll({3, 5});
  offset += QPointF(3, 5);
  for (int i = 1; i <= strokes; ++i) {
    check(doc.redo(), "missing redo step");
    verify(i);
  }
  check(!doc.canRedo(), "unexpected redo step");
  QTextStream(stdout) << "document strokes=" << strokes
                      << " points_each=" << points
                      << " first_translate_ms=" << first / 1e6
                      << " undo_redo=ok" << Qt::endl;
  report("document.translate", times);
}

QImage pattern(QSize size) {
  QImage image(size, QImage::Format_ARGB32);
  check(!image.isNull(), "image allocation failed");
  for (int y = 0; y < size.height(); ++y) {
    auto* row = reinterpret_cast<QRgb*>(image.scanLine(y));
    for (int x = 0; x < size.width(); ++x) {
      row[x] = qRgb(x & 255, y & 255, (x / 256) * 16 + y / 256);
    }
  }
  return image;
}

struct Paint {
  qint64 ns     = 0;
  qint64 pixels = 0;
  int    events = 0;
};

// Observe only real paint events on the target window; accumulate disjoint
// rects in region, preserving holes.
class ProbeApp final : public QApplication {
public:
  using QApplication::QApplication;
  QWidget* watched = nullptr;
  Paint    paint;

  bool notify(QObject* receiver, QEvent* event) override {
    if (event->type() != QEvent::Paint || receiver != watched) {
      return QApplication::notify(receiver, event);
    }
    const auto* paintEvent = static_cast<QPaintEvent*>(event);
    for (const QRect& rect : paintEvent->region()) {
      paint.pixels += qint64(rect.width()) * rect.height();
    }
    ++paint.events;
    QElapsedTimer timer;
    timer.start();
    const bool handled = QApplication::notify(receiver, event);
    paint.ns += timer.nsecsElapsed();
    return handled;
  }
};

void flushUpdates() {
  QCoreApplication::sendPostedEvents(nullptr, QEvent::UpdateRequest);
  QCoreApplication::processEvents();
}

struct Frames {
  QVector<qint64> input, paint, total, area;
  qint64          pixels = 0;
  int             events = 0;

  template <typename Action>
  void measure(ProbeApp& app, QWidget& window, bool record, Action action) {
    app.paint   = {};
    app.watched = &window;
    QElapsedTimer timer;
    timer.start();
    action();
    const auto inputNs = timer.nsecsElapsed();
    flushUpdates();  // Never call grab()/repaint(); let the application
                     // determine dirty regions.
    const auto totalNs = timer.nsecsElapsed();
    app.watched        = nullptr;
    check(app.paint.pixels > 0 && app.paint.ns > 0,
          "move did not trigger a paint event");
    if (!record) { return; }
    input.append(inputNs);
    paint.append(app.paint.ns);
    total.append(totalNs);
    area.append(app.paint.pixels);
    pixels += app.paint.pixels;
    events += app.paint.events;
  }

  void print(const QString& name) const {
    report(name + ".input", input);
    report(name + ".paint", paint);
    report(name + ".total", total);
    report(name + ".paint_area", area, "px");
    const qint64 full = qint64(surface.width()) * surface.height();
    QTextStream(stdout) << name << " surface_px=" << full
                        << " paint_events=" << events
                        << " painted_px=" << pixels
                        << " mean_surface_pct_per_event="
                        << 100.0 * pixels / (events * full)
                        << " mean_surface_pct_per_move="
                        << 100.0 * pixels / (samples * full) << Qt::endl;
  }
};

void overlayCase(ProbeApp& app) {
  const QImage desktop = pattern(surface.size());
  Overlay      overlay;
  overlay.setVirtualGeometry(surface);
  overlay.setAnnotationEnabled(true);
  SelectionResult selection;
  selection.logicalRect = QRectF(480, 400, 1920, 1080);
  overlay.beginAnnotating(selection, desktop, 1.0);
  flushUpdates();
  check(overlay.rect() == surface && overlay.devicePixelRatioF() == 1.0,
        "wrong overlay surface");
  Frames frames;
  QRectF target = selection.logicalRect;
  for (int i = 0; i < warmup + samples; ++i) {
    target.adjust(4, 2, 0, 0);
    frames.measure(app, overlay, i >= warmup, [&] {
      overlay.applySelectionLocal(target);
    });
    check(overlay.localSelectionRect() == target, "wrong crop position");
  }
  // Export is used only for end-state validation, not forced during timed runs.
  check(overlay.annotatedCapture().image == desktop.copy(target.toRect()),
        "wrong crop pixels");
  overlay.stopSelection();
  frames.print("overlay");
}

void pinCase(ProbeApp& app) {
  const QImage image = pattern({640, 400});
  PinWindow    pin(image, QPoint(80, 72));
  pin.setSurfaceForTest(surface);
  pin.showPin();
  flushUpdates();
  check(pin.rect() == surface && pin.devicePixelRatioF() == 1.0,
        "wrong pin surface");
  QRect expected = pin.pinRect();
  check(expected.size() == image.size(), "wrong initial pin size");
  Frames frames;
  // Four drag steps; press and release are untimed, and each move completes one
  // offscreen paint.
  for (int drag = 0; drag < 4; ++drag) {
    QPoint cursor = expected.center();
    QTest::mousePress(&pin, Qt::LeftButton, Qt::NoModifier, cursor);
    flushUpdates();
    const QPoint step(drag % 2 == 0 ? 16 : -12, 6);
    const int    skip = drag == 0 ? warmup : 0;
    for (int i = 0; i < skip + samples / 4; ++i) {
      cursor += step;
      expected.translate(step);
      QMouseEvent move(QEvent::MouseMove,
                       cursor,
                       pin.mapToGlobal(cursor),
                       Qt::NoButton,
                       Qt::LeftButton,
                       Qt::NoModifier);
      frames.measure(app, pin, i >= skip, [&] {
        QCoreApplication::sendEvent(&pin, &move);
      });
      check(pin.pinRect() == expected, "wrong drag position");
    }
    QTest::mouseRelease(&pin, Qt::LeftButton, Qt::NoModifier, cursor);
    flushUpdates();
    check(pin.pinRect() == expected, "wrong drag endpoint");
  }
  pin.closePin();
  frames.print("pin");
}
}  // namespace

int main(int argc, char** argv) {
  QTemporaryDir config;
  if (!config.isValid()) { return 1; }
  qputenv("XDG_CONFIG_HOME", config.path().toUtf8());
  qputenv("QT_QPA_PLATFORM", "offscreen");
  qputenv("QT_SCALE_FACTOR", "1");
  qunsetenv("QT_SCREEN_SCALE_FACTORS");
  ProbeApp      app(argc, argv);
  const QString name = app.arguments().value(1);
  if (argc > 2
      || (argc == 2 && name != "document" && name != "overlay"
          && name != "pin")) {
    QTextStream(stderr) << "Usage: " << app.applicationName()
                        << " [document|overlay|pin]" << Qt::endl;
    return 2;
  }
  try {
    check(app.platformName() == "offscreen", "offscreen platform required");
    if (name.isEmpty() || name == "document") { documentCase(); }
    if (name.isEmpty() || name == "overlay") { overlayCase(app); }
    if (name.isEmpty() || name == "pin") { pinCase(app); }
  } catch (const std::exception& e) {
    QTextStream(stderr) << e.what() << Qt::endl;
    return 1;
  }
  return 0;
}
