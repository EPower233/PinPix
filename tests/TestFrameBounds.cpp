#include "record/PipeWireFrameSource.h"

#include <QtTest>
#include <limits>

using pinpix::validPackedFrameLayout;

class TestFrameBounds : public QObject {
  Q_OBJECT

private slots:
  void contiguousFrames() {
    QVERIFY(validPackedFrameLayout(1, 1, 4, 0, 4, 4));
    QVERIFY(validPackedFrameLayout(1920, 1080, 7680, 0, 8294400, 8294400));
    QVERIFY(validPackedFrameLayout(3, 2, 16, 8, 32, 40));
    QVERIFY(validPackedFrameLayout(3, 2, 16, 8, 36, 48));
  }

  void invalidRows() {
    QVERIFY(!validPackedFrameLayout(0, 2, 16, 0, 32, 32));
    QVERIFY(!validPackedFrameLayout(3, 0, 16, 0, 32, 32));
    QVERIFY(!validPackedFrameLayout(3, 2, 0, 0, 32, 32));
    QVERIFY(!validPackedFrameLayout(3, 2, -16, 0, 32, 32));
    QVERIFY(!validPackedFrameLayout(3, 2, 8, 0, 32, 32));
    QVERIFY(!validPackedFrameLayout(3, 2, 13, 0, 32, 32));
    QVERIFY(!validPackedFrameLayout(3, 2, 16, 1, 32, 40));
  }

  void truncatedOrWrapped() {
    QVERIFY(!validPackedFrameLayout(3, 2, 16, 0, 0, 32));
    QVERIFY(!validPackedFrameLayout(3, 2, 16, 0, 31, 32));
    QVERIFY(!validPackedFrameLayout(3, 2, 16, 8, 32, 39));
    QVERIFY(!validPackedFrameLayout(3, 2, 16, 0, 32, 0));
    QVERIFY(!validPackedFrameLayout(3, 2, 16, 32, 32, 32));
    QVERIFY(!validPackedFrameLayout(3, 2, 16, 0, 33, 32));
  }

  void arithmeticOverflow() {
    constexpr auto max = std::numeric_limits<quint32>::max();
    QVERIFY(!validPackedFrameLayout(0x40000001u, 1, 4, 0, 4, 4));
    QVERIFY(!validPackedFrameLayout(1, 0x40000001u, 4, 0, 4, 4));
    QVERIFY(!validPackedFrameLayout(1, 1, 4, max - 3, 4, max));
    QVERIFY(!validPackedFrameLayout(1, max, 0x7ffffffc, 0, max, max));
  }
};

QTEST_APPLESS_MAIN(TestFrameBounds)
#include "TestFrameBounds.moc"
