#include "core/VisualRegions.h"

#include <QPainter>
#include <QtTest>

using pinpix::visualRegionsAt;

class TestVisualRegions : public QObject {
  Q_OBJECT

private slots:
  void nestedOverText_data() {
    QTest::addColumn<QImage::Format>("format");
    QTest::addColumn<int>("background");
    QTest::newRow("light") << QImage::Format_RGB32 << 250;
    QTest::newRow("dark") << QImage::Format_ARGB32_Premultiplied << 20;
    QTest::newRow("packed-rgb") << QImage::Format_RGB888 << 250;
  }

  void nestedOverText() {
    QFETCH(QImage::Format, format);
    QFETCH(int, background);
    QImage frame(801, 600, format);
    frame.fill(QColor(background, background, background));
    const QRect panel(50, 40, 690, 500), card(110, 80, 550, 400);
    const QRect button(270, 206, 144, 36);
    const int   shade = background > 128 ? background - 10 : background + 10;
    QPainter    paint(&frame);
    paint.fillRect(panel, QColor(shade, shade, shade));
    paint.fillRect(card, QColor(background, background, background));
    paint.fillRect(button, QColor(36, 112, 192));
    // Fixed strokes independent of font, desktop, or scale settings.
    for (int x = 302; x < 384; x += 7) {
      paint.fillRect(x, 216, 4, 16, Qt::white);
    }
    paint.end();
    const QVector<QRect> expected{button, card, panel};
    for (const QPoint pt :
         {button.topLeft(), QPoint(317, 217), button.bottomRight()}) {
      QCOMPARE(visualRegionsAt(frame, pt, frame.rect()), expected);
    }
    QCOMPARE(visualRegionsAt(frame, QPoint(269, 220), frame.rect()),
             (QVector<QRect>{card, panel}));
  }

  void outlineAndRoundedButton() {
    QImage frame(800, 600, QImage::Format_ARGB32);
    frame.fill(Qt::white);
    const QRect input(176, 330, 400, 44), rounded(270, 206, 144, 36);
    QPainter    paint(&frame);
    paint.fillRect(input, QColor(196, 196, 196));
    paint.fillRect(input.adjusted(1, 1, -1, -1), Qt::white);
    paint.setRenderHint(QPainter::Antialiasing);
    paint.setPen(Qt::NoPen);
    paint.setBrush(QColor(55, 102, 201));
    paint.drawRoundedRect(QRectF(rounded), 7, 7);
    paint.end();
    for (const QPoint pt : {input.center(), input.bottomRight()}) {
      QCOMPARE(visualRegionsAt(frame, pt, frame.rect()), QVector<QRect>{input});
    }
    QCOMPARE(visualRegionsAt(frame, rounded.center(), frame.rect()),
             QVector<QRect>{rounded});
  }

  void pictures() {
    QImage frame(800, 600, QImage::Format_RGB32);
    frame.fill(Qt::white);
    const QRect picture(161, 112, 390, 160);
    quint32     seed = 97;
    for (int mode = 0; mode < 3; ++mode) {
      for (int y = picture.top(); y <= picture.bottom(); ++y) {
        auto* row = reinterpret_cast<QRgb*>(frame.scanLine(y));
        for (int x = picture.left(); x <= picture.right(); ++x) {
          seed = 1664525u * seed + 1013904223u;
          if (mode == 0) {
            row[x] = 0xff000000u | (seed >> 8);
          } else if (mode == 1) {
            row[x] = qRgb((x - picture.left()) / 2, y - picture.top(), 99);
          } else {
            row[x] = ((x / 12 ^ y / 12) & 1) ? qRgb(18, 52, 86)
                                             : qRgb(120, 136, 170);
          }
        }
      }
      for (QPoint pt :
           {picture.topLeft(), picture.center(), picture.bottomRight()}) {
        QCOMPARE(visualRegionsAt(frame, pt, frame.rect()),
                 QVector<QRect>{picture});
      }
    }
  }

  void denseRowsAndGaps() {
    QImage frame(800, 600, QImage::Format_RGB32);
    frame.fill(Qt::white);
    const QRect panel(17, 18, 766, 564), button(399, 277, 80, 32);
    QPainter    paint(&frame);
    paint.fillRect(panel, QColor(246, 246, 246));
    for (int x = 39; x + 80 < 780; x += 90) {
      for (int y = 37; y + 32 < 580; y += 40) {
        paint.fillRect(x, y, 80, 32, QColor(52, 122, 189));
        for (int xx = x + 23; xx < x + 57; xx += 7) {
          paint.fillRect(xx, y + 10, 4, 13, Qt::white);
        }
      }
    }
    paint.end();
    QCOMPARE(visualRegionsAt(frame, {430, 291}, frame.rect()),
             (QVector<QRect>{button, panel}));
    for (QPoint gap : {QPoint(390, 259), QPoint(470, 316), QPoint(481, 295)}) {
      QCOMPARE(visualRegionsAt(frame, gap, frame.rect()),
               QVector<QRect>{panel});
    }
  }

  void steepGradient() {
    QImage frame(800, 600, QImage::Format_RGB32);
    frame.fill(QColor(237, 238, 238));
    const QRect bar(257, 91, 364, 31);
    for (int y = 0; y < bar.height(); ++y) {
      for (int x = 0; x < bar.width(); ++x) {
        frame.setPixel(x + bar.left(),
                       y + bar.top(),
                       qRgb(x * 170 / bar.width(), y * 200 / bar.height(), 99));
      }
    }
    QCOMPARE(visualRegionsAt(frame, bar.center(), frame.rect()),
             QVector<QRect>{bar});
  }

  void noRegion() {
    QImage frame(800, 600, QImage::Format_RGB32);
    frame.fill(Qt::white);
    QVERIFY(visualRegionsAt(frame, {150, 60}, frame.rect()).isEmpty());
    QPainter paint(&frame);
    for (int y = 37; y < 570; y += 24) {
      for (int x = 39; x < 760; x += 10) {
        paint.fillRect(x, y, 5, 15, Qt::black);
      }
    }
    paint.end();
    QVERIFY(visualRegionsAt(frame, {400, 303}, frame.rect()).isEmpty());
    frame.fill(Qt::white);
    paint.begin(&frame);
    for (int y = 45; y < 570; y += 35) {
      paint.fillRect(0, y, 800, 1, Qt::gray);
    }
    paint.end();
    QVERIFY(visualRegionsAt(frame, {400, 300}, frame.rect()).isEmpty());
  }

  void clippedBounds() {
    QImage frame(800, 600, QImage::Format_RGB32);
    frame.fill(Qt::white);
    const QRect box(30, 20, 260, 182), client(80, 65, 630, 450);
    QPainter    paint(&frame);
    paint.fillRect(box, Qt::black);
    paint.end();
    QCOMPARE(visualRegionsAt(frame, client.topLeft(), client),
             QVector<QRect>{box.intersected(client)});
    QCOMPARE(visualRegionsAt(frame, box.center(), {-10, -10, 900, 700}),
             QVector<QRect>{box});
    const auto narrowMargin = box.adjusted(-3, -2, 4, 1);
    QCOMPARE(visualRegionsAt(frame, box.center(), narrowMargin),
             QVector<QRect>{box});
    for (QPoint p :
         {QPoint(29, 100), QPoint(290, 80), QPoint(81, 19), QPoint(82, 202)}) {
      QVERIFY(visualRegionsAt(frame, p, narrowMargin).isEmpty());
    }
    QVERIFY(visualRegionsAt(frame, box.topLeft(), client).isEmpty());
    QVERIFY(visualRegionsAt(frame, box.center(), box).isEmpty());
    QVERIFY(visualRegionsAt(frame, box.center(), {}).isEmpty());
    QVERIFY(visualRegionsAt({}, {}, client).isEmpty());
  }
};

QTEST_APPLESS_MAIN(TestVisualRegions)
#include "TestVisualRegions.moc"
