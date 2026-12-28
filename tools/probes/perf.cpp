// Without args, spawn a subprocess per benchmark to isolate Linux peak RSS;
// metrics on stdout, logs on stderr.
#include "app/CaptureHistory.h"
#include "editor/AnnotationRenderer.h"
#include "scroll/ScrollStitcher.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QListWidget>
#include <QProcess>
#include <QPushButton>
#include <QTextStream>

#include <algorithm>
#include <stdexcept>

using namespace pinpix;

namespace {
constexpr int warmup  = 4;
constexpr int samples = 40;

void check(bool ok, const char* message) {
  if (!ok) { throw std::runtime_error(message); }
}

struct Memory {
  qint64 rss  = 0;
  qint64 peak = 0;
};

Memory memory() {
  QFile status(QStringLiteral("/proc/self/status"));
  check(status.open(QIODevice::ReadOnly), "cannot read /proc/self/status");
  Memory result;
  for (const auto& line : status.readAll().split('\n')) {
    if (line.startsWith("VmRSS:")) {
      result.rss = line.simplified().split(' ').value(1).toLongLong();
    }
    if (line.startsWith("VmHWM:")) {
      result.peak = line.simplified().split(' ').value(1).toLongLong();
    }
  }
  check(result.rss > 0 && result.peak > 0, "missing Linux RSS counters");
  return result;
}

void reportMemory(const QString& name, Memory before, Memory after) {
  QTextStream(stdout) << name << " base_rss_kib=" << before.rss
                      << " rss_kib=" << after.rss
                      << " rss_delta_kib=" << after.rss - before.rss
                      << " peak_rss_kib=" << after.peak
                      << " peak_minus_base_kib=" << after.peak - before.rss
                      << Qt::endl;
}

void report(const QString& name, QVector<qint64> ns) {
  std::sort(ns.begin(), ns.end());
  // Nearest-rank percentiles; input generation, correctness checks, and memory
  // stats are outside timed intervals.
  auto percentile
      = [&](int p) { return ns.at((p * ns.size() + 99) / 100 - 1) / 1e6; };
  QTextStream(stdout) << name << " n=" << ns.size()
                      << " p50_ms=" << percentile(50)
                      << " p95_ms=" << percentile(95) << Qt::endl;
}

QImage pattern(int width, int height) {
  QImage image(width, height, QImage::Format_RGB32);
  check(!image.isNull(), "input allocation failed");
  quint32 state = 12345;
  for (int y = 0; y < height; ++y) {
    auto* row = reinterpret_cast<QRgb*>(image.scanLine(y));
    for (int x = 0; x < width; ++x) {
      state  = state * 1664525u + 1013904223u;
      row[x] = 0xff000000u | (state >> 8);
    }
  }
  return image;
}

void historyCase(const QString& name, QImage source) {
  CaptureHistory  history;
  QVector<qint64> times;
  const auto      before = memory();
  for (int i = 0; i < warmup + samples; ++i) {
    source.setPixel(0, 0, qRgb(i, 1, 2));
    QElapsedTimer timer;
    timer.start();
    history.add(source);
    const auto ns = timer.nsecsElapsed();
    if (i >= warmup) { times.append(ns); }
  }
  const auto after = memory();

  // After timing and RSS sampling, verify the latest snapshot via offscreen
  // viewer signals; system clipboard is disconnected.
  QImage last;
  QObject::connect(&history,
                   &CaptureHistory::copyRequested,
                   [&](const QImage& img) { last = img; });
  history.showBrowser();
  for (auto* widget : QApplication::topLevelWidgets()) {
    if (widget->objectName() != QStringLiteral("captureHistoryBrowser")) {
      continue;
    }
    auto* list = widget->findChild<QListWidget*>();
    auto* copy = widget->findChild<QPushButton*>(QStringLiteral("copyCapture"));
    check(list && list->count() > 0 && copy, "no history entries");
    copy->click();
    QTextStream(stdout) << name << " retained_entries=" << list->count()
                        << Qt::endl;
  }
  check(last == source, "latest history image mismatch");
  report(name, times);
  reportMemory(name, before, after);
}

void annotationCase(const QString& name, const QImage& source) {
  Annotation box;
  box.points = {{100, 100}, {600, 400}};
  Annotation pen;
  pen.kind   = ToolKind::Pen;
  pen.points = {{120, 220}, {280, 220}, {350, 180}, {480, 270}};
  Annotation arrow;
  arrow.kind   = ToolKind::Arrow;
  arrow.points = {{900, 500}, {640, 500}};
  const QVector<Annotation> marks{box, pen, arrow};
  QVector<qint64>           times;
  const auto                before = memory();
  for (int i = 0; i < warmup + samples; ++i) {
    QElapsedTimer timer;
    timer.start();
    const QImage result = renderAnnotations(source, marks);
    const auto   ns     = timer.nsecsElapsed();
    check(result.size() == source.size()
              && result.pixel(0, 0) == source.pixel(0, 0)
              && result.pixel(250, 100) == box.color.rgb()
              && result.pixel(180, 220) == pen.color.rgb()
              && result.pixel(770, 500) == arrow.color.rgb(),
          "annotation mismatch");
    if (i >= warmup) { times.append(ns); }
  }
  reportMemory(name, before, memory());
  report(name, times);
}

void scrollCase(const QString& name) {
  constexpr int width = 1280, height = 720, frames = 120, step = 8;
  const QImage  page = pattern(width, height + step * (frames - 1));
  auto frame = [&](int i) { return page.copy(0, i * step, width, height); };
  ScrollStitcher  stitcher;
  QVector<qint64> alignment, absorption, composition;
  const auto      before = memory();
  // Measure pure alignment and full absorb separately to avoid running both
  // back-to-back on the same frame pair.
  for (const int count : {warmup + 1, frames}) {
    QImage prev = frame(0);
    for (int i = 1; i < count; ++i) {
      const QImage next = frame(i);
      check(!prev.isNull() && !next.isNull(), "frame allocation failed");
      QElapsedTimer timer;
      timer.start();
      const auto result
          = ScrollStitcher::align(prev, next, stitcher.config().maxDy);
      const auto ns = timer.nsecsElapsed();
      check(result.dy == step && result.residual == 0, "alignment mismatch");
      if (count == frames) { alignment.append(ns); }
      prev = next;
    }
  }
  for (const int count : {warmup + 1, frames}) {
    stitcher.start(frame(0));
    for (int i = 1; i < count; ++i) {
      const QImage  next = frame(i);
      QElapsedTimer timer;
      timer.start();
      const auto result = stitcher.absorb(next);
      const auto ns     = timer.nsecsElapsed();
      check(result.verdict == ScrollStitcher::Verdict::Absorbed
                && result.dy == step && stitcher.totalDy() == i * step,
            "scroll displacement mismatch");
      if (count == frames) { absorption.append(ns); }
    }
  }
  check(stitcher.frameCount() == frames, "wrong accepted frame count");
  for (int i = 0; i < warmup + samples; ++i) {
    QElapsedTimer timer;
    timer.start();
    const QImage result = stitcher.image();
    const auto   ns     = timer.nsecsElapsed();
    check(result == page, "stitched pixels mismatch");
    if (i >= warmup) { composition.append(ns); }
  }
  reportMemory(name, before, memory());
  QTextStream(stdout) << name << " frames=" << frames << " step_px=" << step
                      << " max_dy=" << stitcher.config().maxDy
                      << " retained_bytes=" << stitcher.retainedImageBytes()
                      << Qt::endl;
  report(name + ".align", alignment);
  report(name + ".absorb", absorption);
  report(name + ".image", composition);
}
}  // namespace

int main(int argc, char** argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  QApplication      app(argc, argv);
  const QStringList cases{"history.1920x1080",
                          "history.3840x2160",
                          "annotation.1920x1080",
                          "annotation.3840x2160",
                          "scroll.1280x720"};
  if (argc == 1) {
    for (const auto& name : cases) {
      QProcess child;
      child.setProcessChannelMode(QProcess::ForwardedChannels);
      child.start(app.applicationFilePath(), {name});
      if (!child.waitForFinished(-1)
          || child.exitStatus() != QProcess::NormalExit
          || child.exitCode() != 0) {
        QTextStream(stderr) << "failed: " << name << Qt::endl;
        return 1;
      }
    }
    return 0;
  }
  const QString name = app.arguments().at(1);
  if (argc != 2 || !cases.contains(name)) {
    QTextStream(stderr) << "expected no argument or one of " << cases.join(", ")
                        << Qt::endl;
    return 2;
  }
  try {
    if (name.startsWith("scroll")) {
      scrollCase(name);
    } else {
      const int scale = name.endsWith("2160") ? 2 : 1;
      if (name.startsWith("history")) {
        historyCase(name, pattern(1920 * scale, 1080 * scale));
      } else {
        annotationCase(name, pattern(1920 * scale, 1080 * scale));
      }
    }
  } catch (const std::exception& e) {
    QTextStream(stderr) << name << ": " << e.what() << Qt::endl;
    return 1;
  }
  return 0;
}
