// Fixed synthetic image without capturing the user desktop; times a single
// visualRegionsAt call and requires exact innermost rect match.
#include "core/VisualRegions.h"

#include <QElapsedTimer>
#include <QPainter>
#include <QTextStream>

#include <algorithm>
#include <iterator>

static bool measure(int scale) {
  const auto rect = [scale](int x, int y, int w, int h) {
    return QRect(x * scale, y * scale, w * scale, h * scale);
  };
  QImage frame(1920 * scale, 1080 * scale, QImage::Format_ARGB32_Premultiplied);
  if (frame.isNull()) { return false; }
  frame.fill(Qt::white);
  const QRect panel   = rect(120, 100, 1680, 880),
              button  = rect(280, 270, 188, 40);
  const QRect input   = rect(280, 400, 520, 42),
              picture = rect(890, 240, 780, 580);
  QPainter    paint(&frame);
  paint.fillRect(panel, QColor(236, 238, 242));
  paint.fillRect(button, QColor(39, 110, 201));
  for (int x = 342; x < 410; x += 8) {
    paint.fillRect(rect(x, 283, 4, 14), Qt::white);
  }
  paint.fillRect(input, QColor(170, 171, 172));
  paint.fillRect(input.adjusted(1, 1, -1, -1), Qt::white);
  paint.end();
  quint32    state = 17;
  const auto random
      = [&] { return (state = state * 1664525u + 1013904223u) >> 8; };
  for (int y = picture.top(); y <= picture.bottom(); ++y) {
    auto* row = reinterpret_cast<QRgb*>(frame.scanLine(y));
    for (int x = picture.left(); x <= picture.right(); ++x) {
      row[x] = 0xff000000u | random();
    }
  }

  struct Case {
    QRect hover, expected;
  };
  const Case      cases[] = {{button, button},
                             {input, input},
                             {picture, picture},
                             {rect(190, 550, 460, 360), panel},
                             {rect(0, 0, 1920, 80), {}}};
  QVector<qint64> ns;
  int             hits = 0, positive = 0, blank = 0, falseHits = 0;
  for (int i = 0; i < 420; ++i) {
    const auto& [hover, expected] = cases[i % std::size(cases)];
    const int     dx              = int(random() % hover.width());
    const int     dy              = int(random() % hover.height());
    const QPoint  point           = hover.topLeft() + QPoint(dx, dy);
    QElapsedTimer timer;
    timer.start();
    const auto result  = pinpix::visualRegionsAt(frame, point, frame.rect());
    const auto elapsed = timer.nsecsElapsed();
    if (i < 20) { continue; }
    ns.append(elapsed);
    if (expected.isValid()) {
      ++positive;
      hits += !result.isEmpty() && result.first() == expected;
    } else {
      ++blank;
      falseHits += !result.isEmpty();
    }
  }
  std::sort(ns.begin(), ns.end());
  auto percentile
      = [&](int p) { return ns.at((p * ns.size() + 99) / 100 - 1) / 1e6; };
  QTextStream(stdout) << frame.width() << 'x' << frame.height()
                      << " n=" << ns.size() << " p50_ms=" << percentile(50)
                      << " p95_ms=" << percentile(95) << " exact_hits=" << hits
                      << '/' << positive
                      << " hit_pct=" << 100.0 * hits / positive
                      << " blank_false_hits=" << falseHits << '/' << blank
                      << Qt::endl;
  return hits == positive && falseHits == 0;
}

int main() {
  const bool hd  = measure(1);
  const bool uhd = measure(2);
  return hd && uhd ? 0 : 1;
}
