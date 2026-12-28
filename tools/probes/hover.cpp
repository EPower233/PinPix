// Uses synthetic frozen images only; end-to-end time spans mouse move dispatch
// to offscreen software paint completion, including app timers and background
// detection, excluding window compositing, display refresh, or scanout.
#include "overlay/Overlay.h"

#include <QApplication>
#include <QDebug>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QTemporaryDir>
#include <QTest>
#include <QTextStream>
#include <QTimer>

#include <algorithm>
#include <array>

using namespace pinpix;

namespace {
constexpr int warmup    = 3;
constexpr int samples   = 60;
constexpr int timeoutMs = 350;

class HoverApp final : public QApplication {
public:
  using QApplication::QApplication;

  qint64 measure(Overlay& overlay, const QPoint& point, const QRect& target) {
    // Adjacent targets are disjoint so a leftover candidate rect from the
    // previous point cannot satisfy the next.
    if (overlay.smartSelection().current().rect == target) { return -1; }
    QMouseEvent move(QEvent::MouseMove,
                     point,
                     overlay.mapToGlobal(point),
                     Qt::NoButton,
                     Qt::NoButton,
                     Qt::NoModifier);
    QEventLoop  loop;
    QTimer      timeout;
    timeout.setSingleShot(true);
    timeout.setTimerType(Qt::PreciseTimer);
    connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
    m_loop     = &loop;
    m_overlay  = &overlay;
    m_expected = {target, SmartSelection::Kind::Element};
    m_elapsed  = -1;
    timeout.start(timeoutMs);
    m_timer.start();
    QCoreApplication::sendEvent(&overlay, &move);
    // Wait directly for paint events rather than polling or forcing repaint,
    // which would skew latency.
    if (m_elapsed < 0 && m_timer.elapsed() < timeoutMs) {
      loop.exec(QEventLoop::ExcludeUserInputEvents);
    }
    m_overlay = nullptr;
    m_loop    = nullptr;
    return m_elapsed <= timeoutMs * 1000000LL ? m_elapsed : -1;
  }

  bool notify(QObject* receiver, QEvent* event) override {
    if (event->type() != QEvent::Paint || receiver != m_overlay || !m_overlay
        || m_elapsed >= 0 || m_overlay->smartSelection().current() != m_expected
        || !static_cast<QPaintEvent*>(event)->region().intersects(
            m_expected.rect)) {
      return QApplication::notify(receiver, event);
    }

    const bool   handled = QApplication::notify(receiver, event);
    const qint64 ns      = m_timer.nsecsElapsed();
    if (handled && m_overlay->smartSelection().current() == m_expected) {
      m_elapsed = ns;
      m_loop->quit();
    }
    return handled;
  }

private:
  Overlay*                  m_overlay = nullptr;
  QEventLoop*               m_loop    = nullptr;
  SmartSelection::Candidate m_expected;
  QElapsedTimer             m_timer;
  qint64                    m_elapsed = -1;
};

bool run(HoverApp& app, int scale, const QElapsedTimer& budget) {
  const auto rect = [scale](int x, int y, int w, int h) {
    return QRect(x * scale, y * scale, w * scale, h * scale);
  };
  CaptureImage frozen;
  QImage&      frame = frozen.image;
  frame
      = QImage(1920 * scale, 1080 * scale, QImage::Format_ARGB32_Premultiplied);
  if (frame.isNull()) { return false; }
  frame.fill(Qt::white);
  const QRect button = rect(280, 270, 188, 40), input = rect(280, 400, 520, 42);
  const QRect picture = rect(890, 240, 780, 580);
  QPainter    painter(&frame);
  painter.fillRect(rect(120, 100, 1680, 880), QColor(236, 238, 242));
  painter.fillRect(button, QColor(39, 110, 201));
  for (int x = 342; x < 410; x += 8) {
    painter.fillRect(rect(x, 283, 4, 14), Qt::white);
  }
  painter.fillRect(input, QColor(170, 171, 172));
  painter.fillRect(input.adjusted(1, 1, -1, -1), Qt::white);
  painter.end();
  quint32 state = 17;
  for (int y = picture.top(); y <= picture.bottom(); ++y) {
    auto* row = reinterpret_cast<QRgb*>(frame.scanLine(y));
    for (int x = picture.left(); x <= picture.right(); ++x) {
      state  = state * 1664525u + 1013904223u;
      row[x] = 0xff000000u | (state >> 8);
    }
  }

  Overlay overlay;
  overlay.setVirtualGeometry(frame.rect());
  overlay.setDetection({2, 0, false});  // Visual detection only; does not query
                                        // system accessibility services.
  overlay.startSelection(frozen);
  if (!QTest::qWaitForWindowExposed(&overlay, 1000) || !overlay.hasFrozenFrame()
      || overlay.rect() != frame.rect() || overlay.devicePixelRatioF() != 1.0) {
    QTextStream(stderr) << "offscreen overlay setup failed" << Qt::endl;
    overlay.stopSelection();
    return false;
  }

  const std::array targets{button, input, picture};
  QVector<qint64>  times;
  int              attempts = 0, warmupHits = 0;
  for (int i = 0; i < warmup + samples && budget.elapsed() < 55000; ++i) {
    const QRect target = targets[i % targets.size()];
    // Sample 5 x 4 interior points per widget type; warmup points are excluded
    // from statistics.
    const int    k = i / 3 - 1;
    const QPoint point
        = i < warmup ? target.center()
                     : target.topLeft()
                           + QPoint((2 * (k % 5) + 1) * target.width() / 10,
                                    (2 * (k / 5) + 1) * target.height() / 8);
    const qint64 ns = app.measure(overlay, point, target);
    if (i < warmup) {
      warmupHits += ns >= 0;
    } else {
      ++attempts;
      if (ns >= 0) { times.append(ns); }
    }
    if (ns < 0) {
      qWarning() << "hover miss" << frame.size() << point << "expected"
                 << target << "current"
                 << overlay.smartSelection().current().rect;
    }
  }
  overlay.stopSelection();
  std::sort(times.begin(), times.end());
  auto percentile = [&](int p) {
    return times.isEmpty() ? -1.0
                           : times.at((p * times.size() + 99) / 100 - 1) / 1e6;
  };
  QTextStream(stdout) << "hover.offscreen_software_paint " << frame.width()
                      << 'x' << frame.height() << " n=" << times.size()
                      << " p50_ms=" << percentile(50)
                      << " p95_ms=" << percentile(95)
                      << " exact_painted_hits=" << times.size() << '/'
                      << attempts << " hit_pct="
                      << (attempts ? 100.0 * times.size() / attempts : 0)
                      << " warmup_hits=" << warmupHits << '/' << warmup
                      << " timeout_ms=" << timeoutMs << Qt::endl;
  return warmupHits == warmup && times.size() == samples;
}
}  // namespace

int main(int argc, char** argv) {
  if (argc != 1) {
    return 2;  // Do not accept platform override flags such as -platform.
  }
  QTemporaryDir config;
  if (!config.isValid()) { return 1; }
  qputenv("XDG_CONFIG_HOME", config.path().toUtf8());
  qputenv("QT_QPA_PLATFORM", "offscreen");
  qputenv("QT_SCALE_FACTOR", "1");
  qunsetenv("QT_SCREEN_SCALE_FACTORS");
  HoverApp app(argc, argv);
  if (app.platformName() != "offscreen") { return 2; }
  QElapsedTimer budget;
  budget.start();
  const bool hd  = run(app, 1, budget);
  const bool uhd = run(app, 2, budget);
  return hd && uhd ? 0 : 1;
}
