#include "app/HotkeyController.h"
#include "app/SelfTest.h"
#include "backend/BackendFactory.h"
#include "backend/wayland/PortalWaylandBackend.h"
#include "backend/wayland/WlrootsBackend.h"
#include "config/Settings.h"
#include "hotkey/GlobalShortcutsPortal.h"
#include "platform/FloatingSurface.h"
#include "util/Clipboard.h"
#ifdef PINPIX_WITH_X11
#include "backend/x11/X11Backend.h"
#endif

#include <QDBusAbstractAdaptor>
#include <QDBusConnection>
#include <QDBusContext>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QImage>
#include <QPainter>
#include <QScreen>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>
#include <QWidget>
#include <QWindow>
#include <QtTest>

namespace pinpix {

class MockPortalScreenshot : public QObject {
  Q_OBJECT
  Q_CLASSINFO("D-Bus Interface", "org.freedesktop.portal.Screenshot")

public:
  explicit MockPortalScreenshot(const QDBusConnection& bus,
                                QObject*               parent = nullptr)
      : QObject(parent), m_bus(bus) {}

  QString imagePath;
  uint    responseCode = 0;
  int     callCount    = 0;

public slots:
  QDBusObjectPath Screenshot(const QString&, const QVariantMap& options) {
    ++callCount;
    const QString token
        = options.value(QStringLiteral("handle_token")).toString();
    const QString reqPath
        = QStringLiteral("/org/freedesktop/portal/desktop/request/mock/%1")
              .arg(token);
    QTimer::singleShot(15, this, [this, reqPath]() {
      QVariantMap results;
      if (responseCode == 0 && !imagePath.isEmpty()) {
        results.insert(QStringLiteral("uri"),
                       QUrl::fromLocalFile(imagePath).toString());
      }
      QDBusMessage sig = QDBusMessage::createSignal(
          reqPath,
          QStringLiteral("org.freedesktop.portal.Request"),
          QStringLiteral("Response"));
      sig << responseCode << results;
      m_bus.send(sig);
    });
    return QDBusObjectPath(reqPath);
  }

private:
  QDBusConnection m_bus;
};

class MockGlobalShortcutsPortal : public QObject, protected QDBusContext {
  Q_OBJECT
  Q_CLASSINFO("D-Bus Interface", "org.freedesktop.portal.GlobalShortcuts")
  Q_PROPERTY(uint version READ version)

public:
  enum class Mode {
    CreateSessionDenied,
    CreateSessionDBusError,
    ListShortcutsDBusError,
    ListShortcutsDenied,
  };

  explicit MockGlobalShortcutsPortal(const QDBusConnection& bus,
                                     QObject*               parent = nullptr)
      : QObject(parent), m_bus(bus) {}

  uint version() const { return 1; }
  Mode mode = Mode::CreateSessionDenied;

public slots:
  QDBusObjectPath CreateSession(const QVariantMap& options) {
    if (mode == Mode::CreateSessionDBusError) {
      sendErrorReply(QDBusError::Failed,
                     QStringLiteral("simulated CreateSession error"));
      return {};
    }
    const QString reqPath = makeReqPath(options);
    const uint    resp    = (mode == Mode::CreateSessionDenied) ? 1u : 0u;
    const QString sesPath
        = QStringLiteral("/org/freedesktop/portal/desktop/session/mock/s1");
    QTimer::singleShot(10, this, [this, reqPath, resp, sesPath]() {
      QVariantMap results;
      if (resp == 0) {
        results.insert(QStringLiteral("session_handle"), sesPath);
      }
      QDBusMessage sig = QDBusMessage::createSignal(
          reqPath,
          QStringLiteral("org.freedesktop.portal.Request"),
          QStringLiteral("Response"));
      sig << resp << results;
      m_bus.send(sig);
    });
    return QDBusObjectPath(reqPath);
  }

  QDBusObjectPath ListShortcuts(const QDBusObjectPath&,
                                const QVariantMap& options) {
    if (mode == Mode::ListShortcutsDBusError) {
      sendErrorReply(QDBusError::Failed,
                     QStringLiteral("simulated ListShortcuts error"));
      return {};
    }
    const QString reqPath = makeReqPath(options);
    const uint    resp    = (mode == Mode::ListShortcutsDenied) ? 2u : 0u;
    QTimer::singleShot(10, this, [this, reqPath, resp]() {
      QDBusMessage sig = QDBusMessage::createSignal(
          reqPath,
          QStringLiteral("org.freedesktop.portal.Request"),
          QStringLiteral("Response"));
      sig << resp << QVariantMap();
      m_bus.send(sig);
    });
    return QDBusObjectPath(reqPath);
  }

private:
  QString makeReqPath(const QVariantMap& options) const {
    QString sender = message().service();
    if (sender.startsWith(QLatin1Char(':'))) { sender.remove(0, 1); }
    sender.replace(QLatin1Char('.'), QLatin1Char('_'));
    const QString token
        = options.value(QStringLiteral("handle_token")).toString();
    return QStringLiteral("/org/freedesktop/portal/desktop/request/%1/%2")
        .arg(sender, token);
  }

  QDBusConnection m_bus;
};

class HotkeySpyBackend : public CaptureBackend {
public:
  QString name() const override { return QStringLiteral("wayland-spy"); }
  bool    initialize(QString*) override { return true; }
  QVector<OutputInfo> outputs() const override { return {}; }
  QVector<WindowInfo> windows() const override { return {}; }
  void                captureRect(const QRectF&, ImageCallback) override {}
  void captureWindow(const WindowInfo&, ImageCallback) override {}
  bool setActionHotkeys(const QMap<QString, QKeySequence>& hotkeys,
                        QString*) override {
    ++applyCount;
    lastHotkeys = hotkeys;
    return true;
  }

  int                         applyCount = 0;
  QMap<QString, QKeySequence> lastHotkeys;
};

class TestPlatformBackends final : public QObject {
  Q_OBJECT

private slots:
  void resolveAllLinuxWaylandDesktops() {
    const auto kde = BackendFactory::resolve(BackendKind::Auto,
                                             QStringLiteral("wayland"),
                                             QStringLiteral("wayland-0"),
                                             QStringLiteral("KDE"));
    QCOMPARE(kde.kind, BackendKind::WaylandKWin);

    // R1-11b regression: inside Flatpak sandbox on KDE, Auto must route to
    // XDG Screenshot portal because org.kde.KWin.ScreenShot2 is not exposed.
    const auto kdeFlatpak = BackendFactory::resolve(BackendKind::Auto,
                                                    QStringLiteral("wayland"),
                                                    QStringLiteral("wayland-0"),
                                                    QStringLiteral("KDE"),
                                                    {},
                                                    {},
                                                    {},
                                                    /*inFlatpak=*/true);
    QCOMPARE(kdeFlatpak.kind, BackendKind::WaylandPortal);

    const auto hypr = BackendFactory::resolve(BackendKind::Auto,
                                              QStringLiteral("wayland"),
                                              QStringLiteral("wayland-1"),
                                              QStringLiteral("Hyprland"),
                                              QStringLiteral("sig-1"));
    QCOMPARE(hypr.kind, BackendKind::WaylandWlroots);

    const auto sway = BackendFactory::resolve(BackendKind::Auto,
                                              QStringLiteral("wayland"),
                                              QStringLiteral("wayland-1"),
                                              QStringLiteral("sway"),
                                              {},
                                              QStringLiteral("/run/sway.sock"));
    QCOMPARE(sway.kind, BackendKind::WaylandWlroots);

    const auto niri = BackendFactory::resolve(BackendKind::Auto,
                                              QStringLiteral("wayland"),
                                              QStringLiteral("wayland-1"),
                                              QStringLiteral("niri"),
                                              {},
                                              {},
                                              QStringLiteral("/run/niri.sock"));
    QCOMPARE(niri.kind, BackendKind::WaylandWlroots);

    const auto gnome = BackendFactory::resolve(BackendKind::Auto,
                                               QStringLiteral("wayland"),
                                               QStringLiteral("wayland-0"),
                                               QStringLiteral("GNOME"));
    QCOMPARE(gnome.kind, BackendKind::WaylandPortal);

    const auto cosmic = BackendFactory::resolve(BackendKind::Auto,
                                                QStringLiteral("wayland"),
                                                QStringLiteral("wayland-0"),
                                                QStringLiteral("COSMIC"));
    QCOMPARE(cosmic.kind, BackendKind::WaylandPortal);

    const auto x11 = BackendFactory::resolve(BackendKind::Auto,
                                             QStringLiteral("x11"),
                                             {},
                                             QStringLiteral("XFCE"));
    QCOMPARE(x11.kind, BackendKind::X11);
  }

  void parseHyprlandSwayAndNiriIpc() {
    const QByteArray hyprMonitors = R"([
            {"name":"DP-1","x":0,"y":0,"width":2560,"height":1440,"scale":1.25,"transform":0},
            {"name":"HDMI-A-1","x":-1080,"y":0,"width":1920,"height":1080,"scale":1.0,"transform":1}
        ])";
    const auto hMons = WlrootsBackend::parseHyprlandMonitors(hyprMonitors);
    QCOMPARE(hMons.size(), 2);
    QCOMPARE(hMons.at(0).logicalGeometry, QRect(0, 0, 2048, 1152));
    QCOMPARE(hMons.at(1).logicalGeometry, QRect(-1080, 0, 1080, 1920));

    const QByteArray hyprClients = R"([
            {"address":"0x123","mapped":true,"hidden":false,"at":[100,200],"size":[800,600],"class":"firefox","title":"Docs","pid":4242,"focusHistoryID":0},
            {"address":"0x999","mapped":false,"hidden":true,"at":[0,0],"size":[100,100],"class":"ghost","title":"Hidden","pid":99,"focusHistoryID":1}
        ])";
    const auto       hWins = WlrootsBackend::parseHyprlandClients(hyprClients);
    QCOMPARE(hWins.size(), 1);
    QCOMPARE(hWins.first().appId, QStringLiteral("firefox"));
    QVERIFY(hWins.first().active);
    QCOMPARE(hWins.first().frameGeometry, QRectF(100, 200, 800, 600));

    const auto cursor
        = WlrootsBackend::parseHyprlandCursor(R"({"x":320,"y":180})");
    QVERIFY(cursor.has_value());
    QCOMPARE(*cursor, QPoint(320, 180));

    const QByteArray swayOutputs = R"([
            {"name":"eDP-1","active":true,"scale":2.0,"rect":{"x":0,"y":0,"width":1440,"height":900}},
            {"name":"DP-2","active":false,"scale":1.0,"rect":{"x":1440,"y":0,"width":1920,"height":1080}}
        ])";
    const auto       sOuts = WlrootsBackend::parseSwayOutputs(swayOutputs);
    QCOMPARE(sOuts.size(), 1);
    QCOMPARE(sOuts.first().scale, 2.0);

    const QByteArray swayTree = R"({
            "type":"root",
            "nodes":[{
                "type":"workspace",
                "nodes":[{
                    "type":"con","id":77,"pid":500,"app_id":"foot","name":"Terminal",
                    "focused":true,"visible":true,
                    "rect":{"x":10,"y":20,"width":700,"height":500}
                }]
            }]
        })";
    const auto       sWins    = WlrootsBackend::parseSwayTree(swayTree);
    QCOMPARE(sWins.size(), 1);
    QCOMPARE(sWins.first().appId, QStringLiteral("foot"));
    QCOMPARE(sWins.first().frameGeometry, QRectF(10, 20, 700, 500));

    const QByteArray niriOutputs = R"({
            "DP-3":{"logical":{"x":0,"y":0,"width":1920,"height":1080,"scale":1.5}}
        })";
    const auto       nOuts = WlrootsBackend::parseNiriOutputs(niriOutputs);
    QCOMPARE(nOuts.size(), 1);
    QCOMPARE(nOuts.first().name, QStringLiteral("DP-3"));
    QCOMPARE(nOuts.first().scale, 1.5);

    const QByteArray niriWindows = R"([
            {"id":12,"pid":777,"app_id":"org.gnome.Nautilus","title":"Files","is_focused":true,
             "layout":{"tile_pos_in_workspace_view":[40,60],"window_size":[900,620]}}
        ])";
    const auto       nWins = WlrootsBackend::parseNiriWindows(niriWindows);
    QCOMPARE(nWins.size(), 1);
    QCOMPARE(nWins.first().frameGeometry, QRectF(40, 60, 900, 620));
  }

  void portalBackendCapturesAndCropsViaDBus() {
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) { QSKIP("No session D-Bus available"); }

    const QScreen* screen = QGuiApplication::primaryScreen();
    QVERIFY(screen);
    const QRect screenGeom = screen->geometry();

    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString imgPath = temp.filePath(QStringLiteral("portal-frame.png"));
    QImage        synthetic(screenGeom.size(), QImage::Format_RGB32);
    synthetic.fill(QColor(20, 40, 60));
    {
      QPainter p(&synthetic);
      p.fillRect(QRect(100, 80, 120, 90), QColor(220, 60, 40));
    }
    QVERIFY(synthetic.save(imgPath, "PNG"));

    MockPortalScreenshot mock(bus);
    mock.imagePath = imgPath;
    QVERIFY(
        bus.registerService(QStringLiteral("org.freedesktop.portal.Desktop")));
    QVERIFY(
        bus.registerObject(QStringLiteral("/org/freedesktop/portal/desktop"),
                           &mock,
                           QDBusConnection::ExportAllSlots));

    PortalWaylandBackend backend(bus);
    QString              error;
    QVERIFY2(backend.initialize(&error), qPrintable(error));

    CaptureImage captured;
    bool         done = false;
    backend.captureRect(
        QRectF(screenGeom.x() + 100, screenGeom.y() + 80, 120, 90),
        [&](const CaptureImage& img) {
          captured = img;
          done     = true;
        });
    QTRY_VERIFY_WITH_TIMEOUT(done, 4000);
    QVERIFY2(captured.ok(), qPrintable(captured.error));
    QCOMPARE(captured.image.size(), QSize(120, 90));
    QCOMPARE(captured.image.pixelColor(60, 45), QColor(220, 60, 40));

    // User cancellation path
    mock.responseCode = 1;
    done              = false;
    backend.captureRect(QRectF(screenGeom.x(), screenGeom.y(), 64, 64),
                        [&](const CaptureImage& img) {
                          captured = img;
                          done     = true;
                        });
    QTRY_VERIFY_WITH_TIMEOUT(done, 4000);
    QVERIFY(!captured.ok());

    // Invalid / empty window target or empty rect must fail fast without
    // calling Portal D-Bus
    mock.responseCode             = 0;
    const int  callsBeforeInvalid = mock.callCount;
    WindowInfo invalidWin;
    invalidWin.id = QStringLiteral("missing-window-id");
    done          = false;
    backend.captureWindow(invalidWin, [&](const CaptureImage& img) {
      captured = img;
      done     = true;
    });
    QVERIFY(done);
    QVERIFY(!captured.ok());
    QCOMPARE(mock.callCount, callsBeforeInvalid);

    done = false;
    backend.captureRect(QRectF(), [&](const CaptureImage& img) {
      captured = img;
      done     = true;
    });
    QVERIFY(done);
    QVERIFY(!captured.ok());
    QCOMPARE(mock.callCount, callsBeforeInvalid);

    bus.unregisterObject(QStringLiteral("/org/freedesktop/portal/desktop"));
    bus.unregisterService(QStringLiteral("org.freedesktop.portal.Desktop"));
  }

  void globalShortcutsPortalFailuresFallBackToNativeHotkeys() {
    // R1-04 regression: first-query portal failures (CreateSession denied /
    // D-Bus error, ListShortcuts D-Bus error / non-zero response) must emit
    // listed(ok=false) and fall back to native backend hotkey registration.
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) { QSKIP("No session D-Bus available"); }

    QTemporaryDir cfgHome;
    QVERIFY(cfgHome.isValid());
    const QByteArray prevCfg = qgetenv("XDG_CONFIG_HOME");
    qputenv("XDG_CONFIG_HOME", QFile::encodeName(cfgHome.path()));
    qputenv("PINPIX_NO_FIRST_RUN_ASK", "1");

    MockGlobalShortcutsPortal mock(bus);
    QVERIFY(
        bus.registerService(QStringLiteral("org.freedesktop.portal.Desktop")));
    QVERIFY(
        bus.registerObject(QStringLiteral("/org/freedesktop/portal/desktop"),
                           &mock,
                           QDBusConnection::ExportAllSlots
                               | QDBusConnection::ExportAllProperties));

    const QVector<MockGlobalShortcutsPortal::Mode> modes{
        MockGlobalShortcutsPortal::Mode::CreateSessionDenied,
        MockGlobalShortcutsPortal::Mode::CreateSessionDBusError,
        MockGlobalShortcutsPortal::Mode::ListShortcutsDBusError,
        MockGlobalShortcutsPortal::Mode::ListShortcutsDenied,
    };
    for (const auto mode : modes) {
      mock.mode = mode;
      Settings settings;
      settings.clearAll();
      settings.setHotkey(QStringLiteral("Ctrl+Alt+S"));
      HotkeySpyBackend backend;
      HotkeyController controller(&settings, &backend);
      controller.startResident();
      QTRY_VERIFY_WITH_TIMEOUT(backend.applyCount >= 1, 4000);
      QCOMPARE(backend.lastHotkeys.value(QStringLiteral("capture")),
               QKeySequence(QStringLiteral("Ctrl+Alt+S")));
    }

    bus.unregisterObject(QStringLiteral("/org/freedesktop/portal/desktop"));
    bus.unregisterService(QStringLiteral("org.freedesktop.portal.Desktop"));
    if (prevCfg.isEmpty()) {
      qunsetenv("XDG_CONFIG_HOME");
    } else {
      qputenv("XDG_CONFIG_HOME", prevCfg);
    }
  }

  void floatingSurfaceFallbackAndTopmost() {
    QWidget widget;
    widget.setWindowFlags(Qt::FramelessWindowHint | Qt::Window);
    widget.resize(200, 120);
    const bool ls
        = FloatingSurface::apply(&widget,
                                 {FloatingSurface::Role::FullscreenPin,
                                  FloatingSurface::Keyboard::OnDemand,
                                  QStringLiteral("on-screen-display"),
                                  true});
    QVERIFY(!ls);  // offscreen platform
    QVERIFY(widget.windowFlags().testFlag(Qt::WindowStaysOnTopHint));
    QVERIFY(FloatingSurface::setTopmost(&widget, false, ls));
    QVERIFY(!widget.windowFlags().testFlag(Qt::WindowStaysOnTopHint));
    QVERIFY(FloatingSurface::setTopmost(&widget, true, ls));
    QVERIFY(widget.windowFlags().testFlag(Qt::WindowStaysOnTopHint));
    FloatingSurface::setInputRegion(&widget, QRegion(10, 10, 50, 40));
    QCOMPARE(widget.windowHandle()->mask(), QRegion(10, 10, 50, 40));
  }

  void distroDetectionAndDoctorReport() {
    const auto fed = SelfTest::detectDistro(
        QStringLiteral("ID=fedora\nPRETTY_NAME=\"Fedora Linux 45\"\n"));
    QCOMPARE(fed.id, QStringLiteral("fedora"));
    QCOMPARE(fed.prettyName, QStringLiteral("Fedora Linux 45"));
    QVERIFY(SelfTest::installHint(
                fed.id,
                {QStringLiteral("ffmpeg"), QStringLiteral("tesseract")})
                .contains(QStringLiteral("dnf install ffmpeg-free tesseract "
                                         "tesseract-langpack-chi_sim")));

    const auto arch = SelfTest::detectDistro(
        QStringLiteral("ID=cachyos\nID_LIKE=arch\nPRETTY_NAME=\"CachyOS\"\n"));
    QCOMPARE(arch.id, QStringLiteral("arch"));
    QVERIFY(SelfTest::installHint(
                arch.id,
                {QStringLiteral("pactl"), QStringLiteral("tesseract")})
                .contains(QStringLiteral("pacman -S --needed libpulse "
                                         "tesseract tesseract-data-chi_sim")));

    const auto ub = SelfTest::detectDistro(QStringLiteral(
        "ID=ubuntu\nID_LIKE=debian\nPRETTY_NAME=\"Ubuntu 24.04\"\n"));
    QCOMPARE(ub.id, QStringLiteral("debian"));
    QVERIFY(
        SelfTest::installHint(
            ub.id,
            {QStringLiteral("wl-copy"), QStringLiteral("tesseract")})
            .contains(QStringLiteral("apt install wl-clipboard tesseract-ocr "
                                     "tesseract-ocr-chi-sim")));

    const auto suse = SelfTest::detectDistro(
        QStringLiteral("ID=opensuse-tumbleweed\nID_LIKE=\"opensuse suse\"\n"));
    QCOMPARE(suse.id, QStringLiteral("opensuse"));
    QVERIFY(SelfTest::installHint(suse.id, {QStringLiteral("grim")})
                .contains(QStringLiteral("zypper install grim")));

    const auto    choice = BackendFactory::resolve(BackendKind::Auto,
                                                   QStringLiteral("wayland"),
                                                   QStringLiteral("wayland-0"),
                                                   QStringLiteral("KDE"));
    const QString report = SelfTest::doctorReport(choice);
    QVERIFY(report.contains(QStringLiteral("--doctor")));
    QVERIFY(report.contains(QStringLiteral("[Build Features]")));
    QVERIFY(report.contains(QStringLiteral("[Runtime Dependencies]")));

    // Doctor diagnostics and multi-distro install hints for X11 sessions
    QVERIFY(SelfTest::installHint(
                QStringLiteral("fedora"),
                {QStringLiteral("xclip"), QStringLiteral("xdotool")})
                .contains(QStringLiteral("dnf install xclip xdotool")));
    QVERIFY(SelfTest::installHint(
                QStringLiteral("debian"),
                {QStringLiteral("xclip"), QStringLiteral("xdotool")})
                .contains(QStringLiteral("apt install xclip xdotool")));
    QVERIFY(SelfTest::installHint(
                QStringLiteral("arch"),
                {QStringLiteral("xclip"), QStringLiteral("xdotool")})
                .contains(QStringLiteral("pacman -S --needed xclip xdotool")));
    QVERIFY(SelfTest::installHint(
                QStringLiteral("opensuse"),
                {QStringLiteral("xclip"), QStringLiteral("xdotool")})
                .contains(QStringLiteral("zypper install xclip xdotool")));

    const auto    x11Choice = BackendFactory::resolve(BackendKind::Auto,
                                                      QStringLiteral("x11"),
                                                      {},
                                                      QStringLiteral("XFCE"));
    const QString x11Report = SelfTest::doctorReport(x11Choice);
    QVERIFY(x11Report.contains(
        QStringLiteral("X11 Persistent Image/GIF Clipboard (xclip)")));
    QVERIFY(x11Report.contains(
        QStringLiteral("Scrolling Capture Auto-Scroll (xdotool)")));
    QVERIFY(x11Report.contains(QStringLiteral("Local OCR Capability")));
    QVERIFY(
        x11Report.contains(QStringLiteral("Tesseract OCR CLI (tesseract)")));
    QVERIFY(!x11Report.contains(QStringLiteral("Wayland Clipboard (wl-copy)")));

    // PP22 regression: when tesseract is absent, doctor must never report
    // Tesseract CLI as [OK  ] or claim PP-OCR is falling back to Tesseract.
    {
      const QByteArray prevTess = qgetenv("PINPIX_TESSERACT");
      const QByteArray prevOcr  = qgetenv("PINPIX_OCR_MODEL_DIR");
      QTemporaryDir    emptyOcr;
      QVERIFY(emptyOcr.isValid());
      qputenv("PINPIX_TESSERACT", "/nonexistent/pinpix-no-tesseract");
      qputenv("PINPIX_OCR_MODEL_DIR", emptyOcr.path().toUtf8());
      const QString noOcrReport = SelfTest::doctorReport(choice);
      QVERIFY(
          noOcrReport.contains(QStringLiteral("[MISS] Local OCR Capability")));
      QVERIFY(noOcrReport.contains(
          QStringLiteral("[MISS] Tesseract OCR CLI (tesseract)")));
      QVERIFY(noOcrReport.contains(
          QStringLiteral("no Tesseract fallback installed")));
      QVERIFY(!noOcrReport.contains(
          QStringLiteral("currently falling back to Tesseract")));
      if (prevTess.isEmpty()) {
        qunsetenv("PINPIX_TESSERACT");
      } else {
        qputenv("PINPIX_TESSERACT", prevTess);
      }
      if (prevOcr.isEmpty()) {
        qunsetenv("PINPIX_OCR_MODEL_DIR");
      } else {
        qputenv("PINPIX_OCR_MODEL_DIR", prevOcr);
      }
    }

    // Clipboard session detection (falls back to XDG_SESSION_TYPE on offscreen
    // platform)
    const QByteArray prevSession = qgetenv("XDG_SESSION_TYPE");
    const QByteArray prevWayland = qgetenv("WAYLAND_DISPLAY");
    qputenv("XDG_SESSION_TYPE", "x11");
    qunsetenv("WAYLAND_DISPLAY");
    QVERIFY(!Clipboard::isWaylandSession());
    qputenv("XDG_SESSION_TYPE", "wayland");
    QVERIFY(Clipboard::isWaylandSession());
    if (prevSession.isEmpty()) {
      qunsetenv("XDG_SESSION_TYPE");
    } else {
      qputenv("XDG_SESSION_TYPE", prevSession);
    }
    if (prevWayland.isEmpty()) {
      qunsetenv("WAYLAND_DISPLAY");
    } else {
      qputenv("WAYLAND_DISPLAY", prevWayland);
    }
  }

#ifdef PINPIX_WITH_X11
  void x11PixmapConversionAndHiDpiCoordinateMapping() {
    // PP07 regression: 16-bit RGB565 (including odd width with 32-bit scanline
    // padding), 24-bit packed, and 32-bit XRGB conversion.
    X11Backend::PixmapFormat fmt16;
    fmt16.depth          = 16;
    fmt16.bitsPerPixel   = 16;
    fmt16.scanlinePad    = 32;
    fmt16.imageByteOrder = XCB_IMAGE_ORDER_LSB_FIRST;
    fmt16.redMask        = 0xf800u;
    fmt16.greenMask      = 0x07e0u;
    fmt16.blueMask       = 0x001fu;

    // Odd width = 3 -> 3*16 = 48 bits -> padded to 64 bits = 8 bytes/row
    QCOMPARE(X11Backend::pixmapBytesPerLine(3, 16, 32), 8);
    QCOMPARE(X11Backend::pixmapBytesPerLine(4, 16, 32), 8);
    QByteArray raw16(8 * 2, '\0');
    auto       put16 = [&](int x, int y, quint16 v) {
      raw16[y * 8 + x * 2]     = char(v & 0xffu);
      raw16[y * 8 + x * 2 + 1] = char((v >> 8) & 0xffu);
    };
    put16(0, 0, 0xf800u);  // pure red
    put16(1, 0, 0x07e0u);  // pure green
    put16(2, 0, 0x001fu);  // pure blue
    put16(0, 1, 0xffffu);  // white
    put16(1, 1, 0x0000u);  // black
    put16(2, 1, 0xf81fu);  // magenta
    const QImage img16 = X11Backend::convertPixmapToRgb32(
        reinterpret_cast<const uchar*>(raw16.constData()),
        raw16.size(),
        3,
        2,
        fmt16);
    QVERIFY(!img16.isNull());
    QCOMPARE(img16.size(), QSize(3, 2));
    QCOMPARE(img16.pixelColor(0, 0), QColor(255, 0, 0));
    QCOMPARE(img16.pixelColor(1, 0), QColor(0, 255, 0));
    QCOMPARE(img16.pixelColor(2, 0), QColor(0, 0, 255));
    QCOMPARE(img16.pixelColor(0, 1), QColor(255, 255, 255));
    QCOMPARE(img16.pixelColor(1, 1), QColor(0, 0, 0));
    QCOMPARE(img16.pixelColor(2, 1), QColor(255, 0, 255));

    // PP13 regression: X11 logical <-> physical coordinate mapping across 100%,
    // 125% (X220 1366x768), 150%, and negative origins.
    const QRect root1366(0, 0, 1366, 768);
    // Exact X220 reproduction: physical drag (200,175)->(900,575) at 125% ->
    // logical (160,140,560,320) -> physical (200,175,700,400)
    QCOMPARE(X11Backend::logicalToPhysicalRect(QRectF(160, 140, 560, 320),
                                               1.25,
                                               root1366),
             QRect(200, 175, 700, 400));
    // Full logical 1093x614 at 125% clamps cleanly to 1366x768
    QCOMPARE(X11Backend::logicalToPhysicalRect(QRectF(0, 0, 1093, 614),
                                               1.25,
                                               root1366),
             QRect(0, 0, 1366, 768));
    // 150% + negative origin round-trip
    const QRectF negLogical
        = X11Backend::physicalToLogicalRect(QRectF(-300, -150, 600, 450), 1.5);
    QCOMPARE(negLogical, QRectF(-200, -100, 400, 300));
    QCOMPARE(X11Backend::logicalToPhysicalRect(negLogical, 1.5),
             QRect(-300, -150, 600, 450));
  }
#endif
};

}  // namespace pinpix

QTEST_MAIN(pinpix::TestPlatformBackends)
#include "TestPlatformBackends.moc"
