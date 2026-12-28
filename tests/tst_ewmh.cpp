// EWMH property parsing (testable part of the X11 backend)
#include "backend/x11/Ewmh.h"
#include "backend/x11/X11Backend.h"

#include <QtTest>

using namespace pinpix;

namespace {
QByteArray cardinals(std::initializer_list<quint32> values) {
  QByteArray data;
  for (quint32 value : values) {
    data.append(char(value & 0xff));
    data.append(char((value >> 8) & 0xff));
    data.append(char((value >> 16) & 0xff));
    data.append(char((value >> 24) & 0xff));
  }
  return data;
}
}  // namespace

class TestEwmh : public QObject {
  Q_OBJECT

private slots:
  void keyboardMappingUsesRowOffsetsAndStaysInBounds() {
    const quint32 symbols[] = {10, 11, 20, 21, 30, 31, 40, 41};
    QCOMPARE(X11Backend::findKeycode(symbols, 2, 8, 10), 8u);
    QCOMPARE(X11Backend::findKeycode(symbols, 2, 8, 21), 9u);
    QCOMPARE(X11Backend::findKeycode(symbols, 2, 8, 40), 11u);
    QCOMPARE(X11Backend::findKeycode(symbols, 2, 8, 41), 11u);
    QCOMPARE(X11Backend::findKeycode(symbols, 2, 8, 99), 0u);
    QCOMPARE(X11Backend::findKeycode(symbols, 0, 8, 10), 0u);
    QCOMPARE(X11Backend::findKeycode({}, 2, 8, 10), 0u);
  }

  void parsesFrameExtents() {
    bool       ok      = false;
    const auto extents = ewmh::parseFrameExtents(cardinals({1, 2, 28, 3}), &ok);
    QVERIFY(ok);
    QCOMPARE(extents.left, 1);
    QCOMPARE(extents.right, 2);
    QCOMPARE(extents.top, 28);
    QCOMPARE(extents.bottom, 3);
  }

  void rejectsShortFrameExtents() {
    bool ok = true;
    ewmh::parseFrameExtents(QByteArray(8, '\0'), &ok);
    QVERIFY(!ok);
  }

  void frameRectExpandsClientByExtents() {
    ewmh::FrameExtents extents;
    extents.left   = 1;
    extents.right  = 1;
    extents.top    = 28;
    extents.bottom = 1;
    // Client area 600x400 @ (660,354) -> frame 602x429 @ (659,326)
    QCOMPARE(ewmh::frameRectFor(QRect(660, 354, 600, 400), extents),
             QRectF(659, 326, 602, 429));
  }

  void parsesCardinalLists() {
    const QVector<quint32> ids
        = ewmh::parseCardinalList(cardinals({0x1000001, 0x1000002, 0x1000003}));
    QCOMPARE(ids.size(), 3);
    QCOMPARE(ids.at(0), 0x1000001u);
    QCOMPARE(ids.at(2), 0x1000003u);
    // Ignore trailing remainder shorter than 4 bytes
    QCOMPARE(
        ewmh::parseCardinalList(cardinals({7}) + QByteArray(2, '\0')).size(),
        1);
  }

  void atomListLookup() {
    const QByteArray atoms = cardinals({100, 200, 300});
    QVERIFY(ewmh::atomListContains(atoms, 200));
    QVERIFY(!ewmh::atomListContains(atoms, 999));
    QVERIFY(!ewmh::atomListContains(atoms, 0));
  }

  void parsesPidAndNames() {
    QCOMPARE(ewmh::parsePid(cardinals({4242})), 4242);
    QCOMPARE(ewmh::parseUtf8String(QByteArray("访达")), QStringLiteral("访达"));
    QCOMPARE(ewmh::parsePid(QByteArray()), 0);
  }

  void parsesDesktopAndVisibility() {
    bool ok = false;
    QCOMPARE(ewmh::parseDesktop(cardinals({2}), &ok), 2u);
    QVERIFY(ok);
    QCOMPARE(ewmh::parseDesktop(cardinals({ewmh::kAllDesktops}), &ok),
             ewmh::kAllDesktops);
    QVERIFY(ok);
    QCOMPARE(ewmh::parseDesktop(QByteArray(2, '\0'), &ok), 0u);
    QVERIFY(!ok);

    QVERIFY(ewmh::isVisibleOnDesktop(1, true, 1, true));
    QVERIFY(!ewmh::isVisibleOnDesktop(2, true, 1, true));
    QVERIFY(ewmh::isVisibleOnDesktop(ewmh::kAllDesktops, true, 1, true));
    // Treat missing property (some minimal WMs omit desktop properties) as
    // visible
    QVERIFY(ewmh::isVisibleOnDesktop(0, false, 1, true));
    QVERIFY(ewmh::isVisibleOnDesktop(2, true, 0, false));
  }

  void keysymMappingCoversFullKeyboard() {
    QCOMPARE(X11Backend::keysymForQtKey(Qt::Key_A), 0x0061u);
    QCOMPARE(X11Backend::keysymForQtKey(Qt::Key_Z), 0x007au);
    QCOMPARE(X11Backend::keysymForQtKey(Qt::Key_0), 0x0030u);
    QCOMPARE(X11Backend::keysymForQtKey(Qt::Key_9), 0x0039u);
    QCOMPARE(X11Backend::keysymForQtKey(Qt::Key_F1), 0xffbeu);
    QCOMPARE(X11Backend::keysymForQtKey(Qt::Key_F12), 0xffc9u);
    QCOMPARE(X11Backend::keysymForQtKey(Qt::Key_Minus), quint32('-'));
    QCOMPARE(X11Backend::keysymForQtKey(Qt::Key_Equal), quint32('='));
    QCOMPARE(X11Backend::keysymForQtKey(Qt::Key_Slash), quint32('/'));
    QCOMPARE(X11Backend::keysymForQtKey(Qt::Key_BracketLeft), quint32('['));
    QCOMPARE(X11Backend::keysymForQtKey(Qt::Key_QuoteLeft), quint32('`'));
    QCOMPARE(X11Backend::keysymForQtKey(Qt::Key_Backspace), 0xff08u);
    QCOMPARE(X11Backend::keysymForQtKey(Qt::Key_Tab), 0xff09u);
    QCOMPARE(X11Backend::keysymForQtKey(Qt::Key_Return), 0xff0du);
    QCOMPARE(X11Backend::keysymForQtKey(Qt::Key_Enter), 0xff8du);
    QCOMPARE(X11Backend::keysymForQtKey(Qt::Key_Escape), 0xff1bu);
    QCOMPARE(X11Backend::keysymForQtKey(Qt::Key_Print), 0xff61u);
    QCOMPARE(X11Backend::keysymForQtKey(Qt::Key_Delete), 0xffffu);
    QCOMPARE(X11Backend::keysymForQtKey(Qt::Key_Pause), 0xff13u);
    QCOMPARE(X11Backend::keysymForQtKey(Qt::Key_unknown), 0u);
  }

  void capabilitiesExposeX11Features() {
    X11Backend backend;
    const auto caps = backend.capabilities();
    QVERIFY(caps.testFlag(CaptureBackend::CapWindowList));
    QVERIFY(caps.testFlag(CaptureBackend::CapCursorOption));
    QVERIFY(caps.testFlag(CaptureBackend::CapNativeHotkey));
    QVERIFY(caps.testFlag(CaptureBackend::CapCurrentOutput));
    QVERIFY(!caps.testFlag(CaptureBackend::CapIsolatedWindow));
    QVERIFY(!caps.testFlag(CaptureBackend::CapSelfExclusion));
  }
};

QTEST_MAIN(TestEwmh)
#include "tst_ewmh.moc"
