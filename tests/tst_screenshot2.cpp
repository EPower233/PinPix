#include "backend/wayland/ScreenShot2.h"
#include "backend/wayland/WaylandBackend.h"

#include <unistd.h>
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusUnixFileDescriptor>
#include <QDBusVirtualObject>
#include <QSocketNotifier>
#include <QTimer>
#include <QtTest>

namespace pinpix {

class FakeScreenShotService : public QDBusVirtualObject {
public:
  int          delayMs   = 0;
  int          completed = 0;
  QImage       frame;
  bool         replyBeforePixels = false;
  bool         skipDelayedWrite  = false;
  QDBusMessage lastRequest;

  QString introspect(const QString&) const override { return {}; }
  bool    handleMessage(const QDBusMessage&    message,
                        const QDBusConnection& connection) override {
    lastRequest   = message;
    const auto fd = message.arguments().last().value<QDBusUnixFileDescriptor>();
    const int  writer = ::dup(fd.fileDescriptor());
    if (writer < 0) { return false; }
    message.setDelayedReply(true);
    QTimer::singleShot(
        delayMs,
        this,
        [this, message, connection, writer, image = frame]() {
          const QVariantMap result{{"type", QStringLiteral("raw")},
                                   {"width", uint(image.width())},
                                   {"height", uint(image.height())},
                                   {"stride", uint(image.bytesPerLine())},
                                   {"format", uint(image.format())},
                                   {"scale", image.devicePixelRatio()}};
          const auto        writeFrame = [this, writer, image]() {
            const ssize_t written = ::write(writer,
                                            image.constBits(),
                                            size_t(image.sizeInBytes()));
            ::close(writer);
            QCOMPARE(written, image.sizeInBytes());
            ++completed;
          };
          if (!replyBeforePixels) { writeFrame(); }
          connection.send(message.createReply(QVariantList{result}));
          if (replyBeforePixels) {
            if (skipDelayedWrite) {
              ::close(writer);
            } else {
              QTimer::singleShot(20, this, writeFrame);
            }
          }
        });
    return true;
  }
};

class TestScreenShot2 : public QObject {
  Q_OBJECT
private slots:
  void initTestCase() {
    m_connection
        = std::make_unique<QDBusConnection>(QDBusConnection::connectToBus(
            qEnvironmentVariable("DBUS_SESSION_BUS_ADDRESS"),
            QStringLiteral("fake-kwin")));
    QVERIFY(m_connection->registerService(QStringLiteral("org.kde.KWin")));
    QVERIFY(m_connection->registerVirtualObject(
        QStringLiteral("/org/kde/KWin/ScreenShot2"),
        &m_service));
  }

  void init() {
    m_service.frame = QImage(8, 8, QImage::Format_ARGB32);
    m_service.frame.fill(Qt::white);
    m_service.replyBeforePixels = false;
    m_service.skipDelayedWrite  = false;
    m_service.delayMs           = 0;
  }

  void decodesKWinPixels_data() {
    QTest::addColumn<QString>("method");
    QTest::addColumn<int>("format");
    QTest::addColumn<double>("scale");
    QTest::newRow("plasma68-area") << QStringLiteral("CaptureArea")
                                   << int(QImage::Format_RGBX8888) << 1.25;
    QTest::newRow("plasma68-screen") << QStringLiteral("CaptureScreen")
                                     << int(QImage::Format_RGBX8888) << 2.0;
    QTest::newRow("plasma68-window")
        << QStringLiteral("CaptureWindow")
        << int(QImage::Format_RGBA8888_Premultiplied) << 1.5;
    QTest::newRow("straight-alpha") << QStringLiteral("CaptureWindow")
                                    << int(QImage::Format_RGBA8888) << 1.0;
  }

  void decodesKWinPixels() {
    QFETCH(QString, method);
    QFETCH(int, format);
    QFETCH(double, scale);
    m_service.replyBeforePixels = true;
    m_service.frame = QImage(8, 8, static_cast<QImage::Format>(format));
    m_service.frame.setDevicePixelRatio(scale);
    m_service.frame.fill(QColor(12, 34, 245));
    const QColor corner(255,
                        0,
                        0,
                        m_service.frame.hasAlphaChannel() ? 127 : 255);
    m_service.frame.setPixelColor(7, 7, corner);

    ScreenShot2  shot;
    CaptureImage result;
    int          callbacks = 0;
    const auto   done      = [&](const CaptureImage& capture) {
      result = capture;
      ++callbacks;
    };
    if (method == QStringLiteral("CaptureArea")) {
      shot.captureRect(QRect(0, 0, 8, 8), {}, done);
    } else if (method == QStringLiteral("CaptureScreen")) {
      shot.captureScreen(QStringLiteral("DP-1"), {}, done);
    } else {
      shot.captureWindow(
          QStringLiteral("{abcdef00-0000-0000-0000-000000000000}"),
          {},
          done);
    }

    QTRY_COMPARE(callbacks, 1);
    QCOMPARE(m_service.lastRequest.member(), method);
    QVERIFY2(result.ok(), qPrintable(result.error));
    QCOMPARE(result.scale, scale);
    QCOMPARE(result.image.size(), QSize(8, 8));
    QCOMPARE(result.image.format(), m_service.frame.format());
    QCOMPARE(result.image.pixelColor(0, 0).rgba(), qRgba(12, 34, 245, 255));
    QCOMPARE(result.image.pixelColor(7, 7).rgba(), corner.rgba());
  }

  void isolatedLimit_data() {
    QTest::addColumn<bool>("replyFirst");
    QTest::newRow("metadata-first") << true;
    QTest::newRow("pixels-first") << false;
  }

  void isolatedLimit() {
    QFETCH(bool, replyFirst);
    m_service.replyBeforePixels = replyFirst;
    // For metadata-first the reader closes before a late fake write.
    // Suppress only that write rather than sending SIGPIPE to the test.
    m_service.skipDelayedWrite = replyFirst;
    ScreenShot2  shot;
    CaptureImage result;
    int          calls = 0;
    shot.captureWindow(
        QStringLiteral("window"),
        {},
        [&](const CaptureImage& im) {
          result = im;
          ++calls;
        },
        128);
    QTRY_COMPARE(calls, 1);
    QVERIFY(!result.ok());
    QVERIFY(!result.error.isEmpty());
    QVERIFY(result.image.isNull());
    QTRY_VERIFY(shot.findChildren<QSocketNotifier*>().isEmpty());
    QTRY_VERIFY(shot.findChildren<QTimer*>().isEmpty());
  }

  void completedRequestsReleaseCallbacksAndTimers() {
    ScreenShot2              shot;
    int                      callbacks = 0;
    auto                     marker    = std::make_shared<int>(42);
    const std::weak_ptr<int> weak      = marker;
    for (int i = 0; i < 32; ++i) {
      shot.captureRect(QRect(0, 0, 8, 8),
                       {},
                       [&, marker](const CaptureImage& result) {
                         QVERIFY(result.ok());
                         QCOMPARE(result.image.size(), QSize(8, 8));
                         ++callbacks;
                       });
    }
    marker.reset();
    QTRY_COMPARE(callbacks, 32);
    QTRY_VERIFY(weak.expired());
    QTRY_VERIFY(shot.findChildren<QTimer*>().isEmpty());
    QTRY_VERIFY(shot.findChildren<QSocketNotifier*>().isEmpty());
  }

  void probeOnOffsetOutputDecodesPlasma68Frame() {
    m_service.frame = QImage(8, 8, QImage::Format_RGBX8888);
    m_service.frame.fill(Qt::black);
    m_service.replyBeforePixels = true;
    WaylandBackend backend;
    backend.m_outputs
        = {{QStringLiteral("DP-1"), QRect(-1600, 120, 1600, 1000), 1.25},
           {QStringLiteral("DP-2"), QRect(0, 0, 1920, 1080), 2.0}};
    QString detail;
    QVERIFY2(backend.probePermission(&detail), qPrintable(detail));
    QCOMPARE(m_service.lastRequest.member(), QStringLiteral("CaptureArea"));
    const auto args = m_service.lastRequest.arguments();
    QCOMPARE(args[0].toInt(), -1600);
    QCOMPARE(args[1].toInt(), 120);
    QCOMPARE(args[2].toUInt(), 8u);
    QCOMPARE(args[3].toUInt(), 8u);
  }

  void areaKeepsLogicalCoordinatesAndOwnDialogs_data() {
    QTest::addColumn<double>("scale");
    QTest::newRow("normal") << 1.0;
    QTest::newRow("fractional") << 1.25;
    QTest::newRow("hidpi") << 2.0;
  }

  void areaKeepsLogicalCoordinatesAndOwnDialogs() {
    QFETCH(double, scale);
    WaylandBackend backend;
    backend.m_outputs
        = {{QStringLiteral("DP-1"), QRect(-1600, 0, 1600, 1000), scale},
           {QStringLiteral("DP-2"), QRect(0, 0, 1920, 1080), 2.0}};
    backend.m_mapper.setOutputs(backend.m_outputs);
    // KWin 6.8 CaptureArea may use the max desktop scale even when the
    // selection is solely on the first screen.
    m_service.frame.setDevicePixelRatio(2.0);
    const QRectF selected(-1500, 125, 320, 240);
    bool         completed = false;
    backend.captureRect(selected, [&](const CaptureImage& image) {
      QVERIFY(image.ok());
      QCOMPARE(image.scale, 2.0);
      completed = true;
    });
    QTRY_VERIFY(completed);
    const auto args = m_service.lastRequest.arguments();
    QCOMPARE(m_service.lastRequest.member(), QStringLiteral("CaptureArea"));
    QCOMPARE(args[0].toInt(), -1500);
    QCOMPARE(args[1].toInt(), 125);
    QCOMPARE(args[2].toUInt(), 320u);
    QCOMPARE(args[3].toUInt(), 240u);
    const auto options = qdbus_cast<QVariantMap>(args[4]);
    QVERIFY(options.contains(QStringLiteral("hide-caller-windows")));
    QVERIFY(!options.value(QStringLiteral("hide-caller-windows")).toBool());
    QVERIFY(options.value(QStringLiteral("native-resolution")).toBool());
  }

  void permissionResponseAfterTimeoutIsSafe() {
    m_service.delayMs     = 6500;
    const int      before = m_service.completed;
    WaylandBackend backend;
    QString        detail;
    QVERIFY(!backend.probePermission(&detail));
    QVERIFY(detail.contains(QStringLiteral("timed out")));
    QTRY_COMPARE_WITH_TIMEOUT(m_service.completed, before + 1, 2000);
    QTRY_VERIFY(backend.m_shot2.findChildren<QTimer*>().isEmpty());
  }

private:
  FakeScreenShotService            m_service;
  std::unique_ptr<QDBusConnection> m_connection;
};

}  // namespace pinpix

QTEST_MAIN(pinpix::TestScreenShot2)
#include "tst_screenshot2.moc"
