#include "app/Application.h"
#include "app/HotkeyController.h"
#include "app/RecordingController.h"
#include "app/Tray.h"
#include "backend/CaptureBackend.h"
#include "config/Settings.h"
#include "config/ShortcutMap.h"
#include "editor/EditorWindow.h"
#include "editor/LayerPanel.h"
#include "i18n/I18n.h"
#include "pin/PinManager.h"
#include "pin/PinSession.h"
#include "pin/PinWindow.h"
#include "record/GifEncoder.h"
#include "record/GifRecorder.h"
#include "scroll/ScrollCapturer.h"
#include "ui/FloatingBall.h"
#include "ui/RecordingIndicator.h"
#include "ui/SaveExportDialog.h"
#include "ui/SettingsDialog.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QFile>
#include <QFocusEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLocalServer>
#include <QLocalSocket>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QScopeGuard>
#include <QScreen>
#include <QSettings>
#include <QSignalSpy>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QToolButton>
#include <QtTest>

namespace pinpix {

class ChangingBackend : public CaptureBackend {
public:
  void triggerCaptureHotkey() {
    QVERIFY(m_hotkeyCallback);
    m_hotkeyCallback();
  }
  QString name() const override { return QStringLiteral("test"); }
  bool    initialize(QString*) override { return true; }
  void    refresh() override {
    ++refreshes;
    if (onRefresh) { onRefresh(); }
  }
  bool excludeOwnWindows(bool, QString*) override { return true; }
  QVector<OutputInfo> outputs() const override {
    return {{"test", QRect(0, 0, 800, 600), scale}};
  }
  QVector<WindowInfo> windows() const override { return windowList; }
  void captureWindow(const WindowInfo& win, ImageCallback callback) override {
    lastCapturedWindow  = win;
    const QRectF target = win.frameGeometry.isEmpty() ? QRectF(100, 100, 64, 48)
                                                      : win.frameGeometry;
    captureRect(target, std::move(callback));
  }
  void captureRect(const QRectF& rect, ImageCallback callback) override {
    if (beforeCapture) { beforeCapture(); }
    CaptureImage image;
    image.scale = scale;
    image.image = QImage(
        QSize(qRound(rect.width() * scale), qRound(rect.height() * scale)),
        QImage::Format_ARGB32);
    image.image.fill(++captures == 1 ? Qt::red : Qt::blue);
    if (delayMs > 0) {
      QTimer::singleShot(
          delayMs,
          this,
          [callback = std::move(callback), image]() { callback(image); });
    } else {
      callback(image);
    }
  }
  int                   captures  = 0;
  int                   refreshes = 0;
  double                scale     = 1.0;
  int                   delayMs   = 0;
  QVector<WindowInfo>   windowList;
  WindowInfo            lastCapturedWindow;
  std::function<void()> beforeCapture;
  std::function<void()> onRefresh;
};

class TestApplication : public QObject {
  Q_OBJECT
private slots:
  void initTestCase() {
    QVERIFY(m_config.isValid());
    qApp->setQuitOnLastWindowClosed(false);
    QCoreApplication::setOrganizationName(QStringLiteral("pinpix-app-test"));
    QCoreApplication::setApplicationName(QStringLiteral("pinpix-app-test"));
    QSettings::setPath(QSettings::NativeFormat,
                       QSettings::UserScope,
                       m_config.path());
    const QString runtime = m_config.filePath(QStringLiteral("runtime"));
    QVERIFY(QDir().mkpath(runtime));
    QVERIFY(QFile::setPermissions(
        runtime,
        QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
    qputenv("XDG_RUNTIME_DIR", runtime.toUtf8());
    qputenv("PINPIX_RECORD_POLLING", "1");
  }

  void init() { QSettings().clear(); }

  void captureWithSaveBypassesResident() {
    QTemporaryDir output;
    QVERIFY(output.isValid());
    QLocalServer resident;
    QVERIFY(resident.listen(Application::socketPath()));
    Settings settings;
    settings.setCopyAfterCapture(false);
    Options options;
    options.capture = true;
    options.saveTo  = output.filePath(QStringLiteral("one shot.png"));
    Application application(options,
                            std::make_unique<ChangingBackend>(),
                            nullptr);
    QVERIFY(application.isOneShot());

    QTimer select;
    connect(&select, &QTimer::timeout, &application, [&]() {
      if (!application.m_overlay->isVisible()) { return; }
      select.stop();
      SelectionResult selection;
      selection.logicalRect = QRectF(100, 100, 64, 48);
      application.handleSelection(selection);
      if (application.m_overlay->isAnnotating()) {
        application.m_overlay->annotationConfirmed(
            selection,
            Overlay::ConfirmAction::Plain);
      }
    });
    select.start(10);
    QTimer::singleShot(5000, &application, []() {
      QCoreApplication::exit(99);
    });
    QCOMPARE(application.run(), 0);
    QVERIFY(!resident.hasPendingConnections());
    const QImage saved(options.saveTo);
    QCOMPARE(saved.size(), QSize(64, 48));
    QCOMPARE(saved.pixelColor(32, 24), QColor(Qt::red));
  }

  void synchronousCaptureReportsSaveResult_data() {
    QTest::addColumn<bool>("invalidPath");
    QTest::newRow("file") << false;
    QTest::newRow("directory") << true;
  }

  void synchronousCaptureReportsSaveResult() {
    QFETCH(bool, invalidPath);
    QTemporaryDir output;
    QVERIFY(output.isValid());
    Options options;
    options.noCopy  = true;
    options.hasRect = true;
    options.rect    = QRectF(10, 20, 64, 48);
    options.saveTo  = invalidPath ? output.path()
                                  : output.filePath(QStringLiteral("shot.png"));
    bool        enteredLoop = false;
    Application application(options,
                            std::make_unique<ChangingBackend>(),
                            nullptr);
    QTimer::singleShot(0, &application, [&]() { enteredLoop = true; });
    QCOMPARE(application.runNonInteractiveCapture(), invalidPath ? 4 : 0);
    QVERIFY(!enteredLoop);
    QCOMPARE(application.m_lastImage.size(), QSize(64, 48));
    if (invalidPath) {
      QVERIFY(application.m_lastSavedPath.isEmpty());
    } else {
      QCOMPARE(application.m_lastSavedPath, options.saveTo);
      QCOMPARE(QImage(options.saveTo).size(), QSize(64, 48));
    }
  }

  void nonInteractiveWindowCaptureRefreshesAndRejectsInvalidTarget() {
    QTemporaryDir output;
    QVERIFY(output.isValid());

    // 1) Invalid window ID: refresh() first, fail immediately without capturing
    // or writing to disk if unmatched
    {
      Options options;
      options.noCopy       = false;
      options.windowHandle = QStringLiteral("nonexistent-win-42");
      options.saveTo = output.filePath(QStringLiteral("should-not-exist.png"));
      auto        backend = std::make_unique<ChangingBackend>();
      auto*       source  = backend.get();
      Application application(options, std::move(backend), nullptr);
      QCOMPARE(application.runNonInteractiveCapture(), 3);
      QVERIFY(source->refreshes >= 1);
      QCOMPARE(source->captures, 0);
      QVERIFY(application.m_lastImage.isNull());
      QVERIFY(application.m_lastSavedPath.isEmpty());
      QVERIFY(!QFileInfo::exists(options.saveTo));
    }

    // 2) Valid window appearing after refresh(): hits real geometry and saves
    // accurately
    {
      Options options;
      options.noCopy       = true;
      options.windowHandle = QStringLiteral("win-101");
      options.saveTo       = output.filePath(QStringLiteral("matched-win.png"));
      auto  backend        = std::make_unique<ChangingBackend>();
      auto* source         = backend.get();
      source->onRefresh    = [source]() {
        WindowInfo w;
        w.id               = QStringLiteral("win-101");
        w.title            = QStringLiteral("Alacritty");
        w.frameGeometry    = QRectF(200, 185, 120, 80);
        w.clientGeometry   = w.frameGeometry;
        source->windowList = {w};
      };
      Application application(options, std::move(backend), nullptr);
      QCOMPARE(application.runNonInteractiveCapture(), 0);
      QVERIFY(source->refreshes >= 1);
      QCOMPARE(source->captures, 1);
      QCOMPARE(source->lastCapturedWindow.id, QStringLiteral("win-101"));
      QCOMPARE(source->lastCapturedWindow.frameGeometry,
               QRectF(200, 185, 120, 80));
      QCOMPARE(QImage(options.saveTo).size(), QSize(120, 80));
    }
  }

  void confirmationKeepsFrozenPixels_data() {
    QTest::addColumn<double>("scale");
    QTest::newRow("normal") << 1.0;
    QTest::newRow("fractional") << 1.25;
    QTest::newRow("hidpi") << 2.0;
  }

  void confirmationKeepsFrozenPixels() {
    QFETCH(double, scale);
    QTemporaryDir output;
    Options       options;
    options.noCopy = true;
    options.saveTo = output.filePath(QStringLiteral("shot.png"));
    auto  backend  = std::make_unique<ChangingBackend>();
    auto* source   = backend.get();
    source->scale  = scale;
    Application application(options, std::move(backend), nullptr);
    application.m_overlay->setVirtualGeometry(QRect(0, 0, 800, 600));
    application.m_pendingSelection.logicalRect = QRectF(100, 100, 64, 48);
    application.enterAnnotationPhase();
    QTRY_VERIFY(application.m_overlay->isAnnotating());
    Annotation annotation;
    annotation.kind   = ToolKind::Rectangle;
    annotation.color  = Qt::green;
    annotation.width  = 2;
    annotation.points = {QPointF(10, 10), QPointF(40, 30)};
    const_cast<AnnotationDocument&>(application.m_overlay->document())
        .add(annotation);
    application.m_overlay->annotationConfirmed(application.m_pendingSelection,
                                               Overlay::ConfirmAction::Plain);
    const QImage saved(options.saveTo);
    QCOMPARE(source->captures, 1);
    QCOMPARE(saved.size(), QSize(qRound(64 * scale), qRound(48 * scale)));
    QCOMPARE(saved.pixelColor(qRound(5 * scale), qRound(5 * scale)),
             QColor(Qt::red));
    QCOMPARE(saved.pixelColor(int(10 * scale), int(20 * scale)),
             QColor(Qt::green));
  }

  void freezesBeforeOverlayCanDismissMenu_data() {
    QTest::addColumn<double>("scale");
    QTest::addColumn<bool>("annotate");
    for (const double scale : {1.0, 1.25, 2.0}) {
      QTest::newRow(qPrintable(QStringLiteral("%1-annotate").arg(scale)))
          << scale << true;
      QTest::newRow(qPrintable(QStringLiteral("%1-direct").arg(scale)))
          << scale << false;
    }
  }

  void freezesBeforeOverlayCanDismissMenu() {
    QFETCH(double, scale);
    QFETCH(bool, annotate);
    const auto old     = qgetenv("PINPIX_INPLACE_ANNOTATE");
    const auto restore = qScopeGuard([old]() {
      if (old.isNull()) {
        qunsetenv("PINPIX_INPLACE_ANNOTATE");
      } else {
        qputenv("PINPIX_INPLACE_ANNOTATE", old);
      }
    });
    qputenv("PINPIX_INPLACE_ANNOTATE", annotate ? "1" : "0");
    QTemporaryDir output;
    Options       options;
    options.noCopy = true;
    options.saveTo = output.filePath(QStringLiteral("menu.png"));
    auto  backend  = std::make_unique<ChangingBackend>();
    auto* source   = backend.get();
    source->scale  = scale;
    Application application(options, std::move(backend), nullptr);
    bool        capturedOverOverlay = false;
    source->beforeCapture
        = [&]() { capturedOverOverlay |= application.m_overlay->isVisible(); };
    application.startCapture();
    QTRY_VERIFY(application.m_overlay->isVisible());
    QCOMPARE(source->captures, 1);
    QVERIFY(!capturedOverOverlay);
    QCOMPARE(application.m_overlay->frozenFrame().pixelColor(10, 200),
             QColor(Qt::red));
    const auto   preview = application.m_overlay->grab().toImage();
    const QColor pixel
        = preview.pixelColor(10, qRound(200 * preview.devicePixelRatio()));
    QVERIFY(pixel.red() > pixel.blue());

    SelectionResult selection;
    selection.logicalRect = QRectF(100, 100, 64, 48);
    application.handleSelection(selection);
    if (annotate) {
      QTRY_VERIFY(application.m_overlay->isAnnotating());
      application.m_overlay->annotationConfirmed(selection,
                                                 Overlay::ConfirmAction::Plain);
    }
    QTRY_VERIFY(QFileInfo::exists(options.saveTo));
    const QImage saved(options.saveTo);
    QCOMPARE(source->captures, 1);
    QCOMPARE(saved.size(), QSize(qRound(64 * scale), qRound(48 * scale)));
    QCOMPARE(saved.pixelColor(saved.width() / 2, saved.height() / 2),
             QColor(Qt::red));
  }

  void cancelledCaptureDoesNotReopenFromLateFrame() {
    Options options;
    options.noCopy  = true;
    auto  backend   = std::make_unique<ChangingBackend>();
    auto* source    = backend.get();
    source->delayMs = 30;
    Application application(options, std::move(backend), nullptr);
    application.startCapture();
    application.startCapture();
    QCOMPARE(source->captures, 1);
    QVERIFY(!application.m_overlay->isVisible());
    application.m_overlay->selectionCancelled();
    QTest::qWait(80);
    QVERIFY(!application.m_overlay->isVisible());
    application.startCapture();
    QTRY_VERIFY(application.m_overlay->isVisible());
    QCOMPARE(source->captures, 2);
    application.m_overlay->selectionCancelled();
  }

  void residentCaptureActionsFinishScrollWithoutOpeningAnotherOverlay() {
    Settings settings;
    settings.setPortalHotkeyAsked(true);
    settings.setTrayPersistent(true);
    settings.setFloatingBallEnabled(true);
    settings.setPinRestoreSession(false);
    settings.setIgnoredApps({QStringLiteral("ignored")});
    Options options;
    options.noCopy      = true;
    auto        backend = std::make_unique<ChangingBackend>();
    auto*       source  = backend.get();
    Application app(options, std::move(backend), nullptr);
    QVERIFY(app.startServer());
    app.startResident();
    QVERIFY(app.m_tray && app.m_floatingBall);
    QSignalSpy delivered(app.recording(), &RecordingController::scrollCaptured);
    QSignalSpy stopped(app.recording()->scrollCapturer(),
                       &ScrollCapturer::stopped);

    for (int round = 0; round < 4; ++round) {
      source->triggerCaptureHotkey();
      QVERIFY(app.isAnyOverlayVisible());
      SelectionResult selection;
      selection.logicalRect = QRectF(50, 50, 200 + round, 120);
      app.m_overlay->setAnnotationEnabled(true);
      app.handleSelection(selection);
      QVERIFY(app.m_overlay->isAnnotating());
      app.m_overlay->annotationConfirmed(selection,
                                         Overlay::ConfirmAction::Scroll);
      QTRY_VERIFY_WITH_TIMEOUT(app.recording()->isScrolling(), 2000);
      QVERIFY(app.recording()->scrollCapturer()->stitcher().started());
      QVERIFY(!app.isAnyOverlayVisible());
      const auto   generation = app.m_captureGeneration;
      QLocalSocket socket;
      if (round == 0) {
        app.startDelayedCapture(3);
        QCOMPARE(app.m_captureDelayRemaining, 0);
        QVERIFY(app.recording()->isScrolling());
        WindowInfo ignored;
        ignored.appId  = QStringLiteral("ignored");
        ignored.active = ignored.visible = true;
        source->windowList               = {ignored};
        source->triggerCaptureHotkey();
        QVERIFY(!app.recording()->isScrolling());
        source->triggerCaptureHotkey();  // Ignore new captures as usual.
        source->windowList.clear();
      } else if (round == 1) {
        socket.connectToServer(Application::socketPath());
        QVERIFY(socket.waitForConnected());
        socket.write("capture\n");
        socket.flush();
      } else if (round == 2) {
        app.m_tray->captureRequested();
      } else {
        app.m_floatingBall->captureRequested();
      }
      QTRY_VERIFY_WITH_TIMEOUT(!app.recording()->isScrolling(), 2000);
      QCOMPARE(stopped.count(), round + 1);
      QCOMPARE(delivered.count(), round + 1);
      QCOMPARE(app.m_lastImage.size(), selection.logicalRect.size().toSize());
      QCOMPARE(app.m_captureGeneration, generation);
      QVERIFY(!app.m_capturePreparing && !app.isAnyOverlayVisible());
      QVERIFY(!app.m_recordingIndicator->isVisible());
    }

    // Cover all available screens so even the compact bar cannot be placed.
    QRect bounds;
    for (auto* screen : QGuiApplication::screens()) {
      bounds = bounds.united(screen->geometry());
    }
    SelectionResult fullScreen;
    fullScreen.logicalRect = bounds;
    auto*      menu        = app.m_tray->contextMenu();
    const auto original    = menu->actions();
    QSignalSpy messages(app.m_tray.get(), &Tray::notify);
    app.recording()->startScrollCapture(fullScreen);
    QVERIFY(app.recording()->isScrolling());
    QVERIFY(!app.m_recordingIndicator->isVisible());
    QCOMPARE(messages.count(), 0);
    QCOMPARE(menu->actions().size(), original.size() + 1);
    app.ensureScrollStopAction();
    QCOMPARE(menu->actions().size(), original.size() + 1);
    menu->actions().first()->trigger();
    QVERIFY(!app.recording()->isScrolling());
    QCOMPARE(menu->actions(), original);
    QCOMPARE(delivered.count(), 5);
    QCOMPARE(messages.count(), 1);
  }

  void scrollPartialPromptCanResumeOrKeep() {
    if (QGuiApplication::platformName() != QLatin1String("offscreen")) {
      QSKIP("Requires the offscreen Qt platform used by CTest");
    }
    Options options;
    options.noCopy = true;
    Application     app(options, std::make_unique<ChangingBackend>(), nullptr);
    SelectionResult selection;
    selection.logicalRect = QRectF(100, 100, 120, 160);
    app.recording()->startScrollCapture(selection);
    auto* scroll = app.recording()->scrollCapturer();
    QVERIFY(scroll->stitcher().started());
    scroll->m_config.confirmPartialStop = true;
    scroll->tick();  // Fake backend switches from solid red to solid blue.
    QVERIFY(scroll->hasMissingView());
    QSignalSpy done(scroll, &ScrollCapturer::finished);
    const auto prompt = [&]() -> QMessageBox* {
      for (auto* box : app.m_recordingIndicator->findChildren<QMessageBox*>()) {
        if (box->isVisible()) { return box; }
      }
      return nullptr;
    };
    scroll->stop();
    QVERIFY(prompt());
    QTest::keyClick(prompt(), Qt::Key_Escape);
    QTRY_VERIFY_WITH_TIMEOUT(!scroll->m_confirming, 1000);
    QVERIFY(done.isEmpty());
    QVERIFY(scroll->isRunning() && scroll->hasMissingView());
    scroll->stop();
    auto* box = prompt();
    QVERIFY(box);
    QAbstractButton* keep = nullptr;
    for (auto* button : box->buttons()) {
      if (box->buttonRole(button) == QMessageBox::AcceptRole) { keep = button; }
    }
    QVERIFY(keep);
    keep->click();
    QCOMPARE(done.count(), 1);
    QVERIFY(scroll->isPartial());
    QVERIFY(!scroll->isRunning());
    QVERIFY(!prompt());
  }

  void untimedOneShotMustHaveControls() {
    if (QGuiApplication::platformName() != QLatin1String("offscreen")) {
      QSKIP("Requires the offscreen Qt platform used by CTest");
    }
    Options options;
    options.scrollCapture = true;
    options.noCopy        = true;
    auto        backend   = std::make_unique<ChangingBackend>();
    auto*       source    = backend.get();
    Application app(options, std::move(backend), nullptr);
    auto*       scroll = app.recording()->scrollCapturer();
    scroll->disconnect(app.recording());  // Keep the test event loop alive.
    QSignalSpy failed(scroll, &ScrollCapturer::failed);
    QRect      bounds;
    for (auto* screen : QGuiApplication::screens()) {
      bounds = bounds.united(screen->geometry());
    }
    SelectionResult selection;
    selection.logicalRect = bounds;
    app.recording()->startScrollCapture(selection);
    QCOMPARE(failed.count(), 1);
    QVERIFY(failed.first().first().toString().contains(
        QStringLiteral("--scroll-ms")));
    QCOMPARE(source->captures, 0);
    app.m_options.scrollMs = 5000;
    app.recording()->startScrollCapture(selection);
    QCOMPARE(source->captures, 1);
    QVERIFY(scroll->isRunning());
    scroll->stop();
  }

  void scrollWindowCloseWaitsForCaptureToStop() {
    if (QGuiApplication::platformName() != QLatin1String("offscreen")) {
      QSKIP("Requires the offscreen Qt platform used by CTest");
    }
    RecordingIndicator bar;
    QSignalSpy         stops(&bar, &RecordingIndicator::stopRequested);
    const QRectF       region(100, 100, 100, 100);
    bar.showForScroll(region, {});
    QImage thumbnail(60, 80, QImage::Format_RGB32);
    thumbnail.fill(Qt::red);
    bar.updateScrollPreview(thumbnail, 2);
    const auto visible = [](const QString& title) {
      for (auto* window : QApplication::topLevelWidgets()) {
        if (window->isVisible() && window->windowTitle() == title) {
          return true;
        }
      }
      return false;
    };
    const auto preview = QStringLiteral("pinpix-scroll-preview");
    const auto border  = QStringLiteral("pinpix-scroll-border");
    // A pending partial-save decision must leave all controls available.
    QVERIFY(!bar.close());
    QCOMPARE(stops.count(), 1);
    QVERIFY(bar.isVisible() && visible(preview) && visible(border));

    bar.hideIndicator();  // ScrollCapturer::stopped
    QVERIFY(!bar.isVisible() && !visible(preview) && !visible(border));
    bar.showCountdown(region, 3);
    QVERIFY(bar.close());
    QCOMPARE(stops.count(), 1);
  }

  void scrollResetNeedsTwoDeliberateActions() {
    RecordingIndicator bar;
    bar.showForScroll(QRectF(100, 100, 100, 100), {});
    QSignalSpy resets(&bar, &RecordingIndicator::resetRequested);
    QSignalSpy stops(&bar, &RecordingIndicator::stopRequested);
    QTest::keyClick(&bar, Qt::Key_R, Qt::ControlModifier);
    QTest::keyClick(&bar, Qt::Key_R);
    QCOMPARE(resets.count(), 0);
    QKeyEvent held(QEvent::KeyPress,
                   Qt::Key_R,
                   Qt::NoModifier,
                   QStringLiteral("r"),
                   true);
    QCoreApplication::sendEvent(&bar, &held);
    QCOMPARE(resets.count(), 0);
    bar.updateScrollStats(900, 2);
    QTest::keyClick(&bar, Qt::Key_R);
    QCOMPARE(resets.count(), 1);

    // Reset and Confirm share the same painted button, just left of Done.
    const QPoint reset(bar.width() - 112, bar.height() / 2);
    QTest::mouseClick(&bar, Qt::LeftButton, Qt::NoModifier, reset);
    QCOMPARE(resets.count(), 1);
    QTest::mouseClick(&bar, Qt::LeftButton, Qt::NoModifier, reset);
    QCOMPARE(resets.count(), 2);
    QCOMPARE(stops.count(), 0);
  }

  void scrollResetConfirmationExpiresOnFocusLossOrRestart() {
    RecordingIndicator bar;
    const QRectF       region(100, 100, 100, 100);
    bar.showForScroll(region, {});
    QSignalSpy resets(&bar, &RecordingIndicator::resetRequested);
    QTest::keyClick(&bar, Qt::Key_R);
    QFocusEvent lost(QEvent::FocusOut);
    QCoreApplication::sendEvent(&bar, &lost);
    QTest::keyClick(&bar, Qt::Key_R);
    QCOMPARE(resets.count(), 0);
    bar.updateScrollStats(0, 0);  // In-place reset without a new session.
    QTest::keyClick(&bar, Qt::Key_R);
    QCOMPARE(resets.count(), 0);
    bar.hideIndicator();
    bar.showForScroll(region, {});
    QTest::keyClick(&bar, Qt::Key_R);
    QCOMPARE(resets.count(), 0);
    QTest::keyClick(&bar, Qt::Key_R);
    QCOMPARE(resets.count(), 1);
  }

  void scrollStatusDragStaysOutsideSelection() {
    if (QGuiApplication::platformName() != QLatin1String("offscreen")) {
      QSKIP("Requires the offscreen Qt platform used by CTest");
    }
    RecordingIndicator bar;
    const QRect        selection(30, 160, 160, 120);
    bar.showForScroll(selection, {});
    QVERIFY(bar.isVisible());
    const QPoint start = bar.pos();
    const QPoint hit(48, bar.height() / 2);
    const QPoint delta(28, 12);  // Diagonally into the selection.
    QTest::mousePress(&bar, Qt::LeftButton, Qt::NoModifier, hit);
    QMouseEvent move(QEvent::MouseMove,
                     QPointF(hit + delta),
                     QPointF(bar.mapToGlobal(hit + delta)),
                     Qt::NoButton,
                     Qt::LeftButton,
                     Qt::NoModifier);
    QCoreApplication::sendEvent(&bar, &move);
    QTest::mouseRelease(&bar, Qt::LeftButton, Qt::NoModifier, hit);
    QVERIFY(bar.x() > start.x());
    QVERIFY(!bar.frameGeometry().intersects(selection));
  }

  void scrollPreviewConsumesClickAndStaysCollapsed() {
    // CTest supplies a virtual screen. Native compositors can suppress the
    // popup if a safe position outside the selection cannot be guaranteed.
    if (QGuiApplication::platformName() != QLatin1String("offscreen")) {
      QSKIP("Requires the offscreen Qt platform used by CTest");
    }
    RecordingIndicator bar;
    bar.showForScroll(QRectF(100, 100, 100, 100), {});
    QImage thumbnail(60, 80, QImage::Format_RGB32);
    thumbnail.fill(Qt::blue);
    bar.updateScrollPreview(thumbnail, 0);
    QPointer<QToolButton> preview;
    for (auto* window : QApplication::topLevelWidgets()) {
      if (window->isVisible()
          && window->windowTitle() == QStringLiteral("pinpix-scroll-preview")) {
        preview = qobject_cast<QToolButton*>(window);
        break;
      }
    }
    QVERIFY(preview);
    QVERIFY(!preview->windowFlags().testFlag(Qt::WindowTransparentForInput));
    QVERIFY(!preview->testAttribute(Qt::WA_TransparentForMouseEvents));
    QTest::mousePress(preview.data(), Qt::LeftButton);
    QVERIFY(preview && preview->isVisible());
    QTest::mouseRelease(preview.data(), Qt::LeftButton);
    QVERIFY(preview && !preview->isVisible());
    thumbnail.fill(Qt::red);
    bar.updateScrollPreview(thumbnail, 2);
    QVERIFY(preview && !preview->isVisible());
    // The bar exposes a Preview button to the left of Reset while collapsed.
    QTest::mouseClick(&bar,
                      Qt::LeftButton,
                      Qt::NoModifier,
                      QPoint(bar.width() - 192, bar.height() / 2));
    QVERIFY(preview && preview->isVisible());
  }

  void scrollUsesThirtyMinuteFallback() {
    Options options;
    options.noCopy = true;
    Application     application(options,
                                std::make_unique<ChangingBackend>(),
                                nullptr);
    SelectionResult selection;
    selection.logicalRect = QRectF(0, 0, 64, 48);
    application.recording()->startScrollCapture(selection);
    QCOMPARE(application.recording()->scrollCapturer()->m_config.maxDurationMs,
             30 * 60 * 1000);
    application.recording()->scrollCapturer()->disconnect(
        application.recording());
    application.recording()->scrollCapturer()->stop();
    application.m_options.scrollMs = 5000;
    application.recording()->startScrollCapture(selection);
    QCOMPARE(application.recording()->scrollCapturer()->m_config.maxDurationMs,
             5000);
    application.recording()->scrollCapturer()->stop();
  }

  void forwardedRecordingKeepsOptionsAndStops() {
    if (!GifEncoder::ffmpegAvailable()) { QSKIP("ffmpeg required"); }
    QTemporaryDir output;
    Options       options;
    options.noCopy = true;
    Application application(options,
                            std::make_unique<ChangingBackend>(),
                            nullptr);
    QVERIFY(application.startServer());
    const QString     path = output.filePath(QStringLiteral("视频 export.mp4"));
    const QJsonObject message{{"command", "record"},
                              {"seconds", 1},
                              {"saveTo", path},
                              {"rect", QJsonArray{10, 20, 64, 48}}};
    const QByteArray  payload
        = QJsonDocument(message).toJson(QJsonDocument::Compact);
    QSignalSpy   finished(application.recording()->recorder(),
                          &GifRecorder::finished);
    QLocalSocket socket;
    socket.connectToServer(Application::socketPath());
    QVERIFY(socket.waitForConnected());
    socket.write(payload.first(payload.size() / 2));
    socket.flush();
    QTest::qWait(30);
    QVERIFY(!application.recording()->isRecording());
    socket.write(payload.mid(payload.size() / 2) + '\n');
    socket.flush();
    QTRY_VERIFY(application.recording()->isRecording());
    QCOMPARE(application.recording()->currentRequest().seconds, 1);
    QCOMPARE(application.recording()->recorder()->region(),
             QRectF(10, 20, 64, 48));
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 5000);
    QCOMPARE(finished.first().at(2).toString(), QString());
    QVERIFY(QFileInfo(path).size() > 0);
    QVERIFY(application.m_router->isListening());
    QVERIFY(application.m_options.saveTo.isEmpty());
    application.recording()->startRecordFlow();
    QCOMPARE(application.recording()->currentRequest().seconds, 0);
    QVERIFY(application.recording()->currentRequest().saveTo.isEmpty());
    application.m_overlay->selectionCancelled();
    QVERIFY(!application.recording()->isRecordIntent());
    QTRY_VERIFY(application.m_router->server()
                    ->findChildren<QLocalSocket*>()
                    .isEmpty());
  }

  void pendingRecordingBlocksReplacement_data() {
    QTest::addColumn<bool>("discard");
    QTest::newRow("export") << false;
    QTest::newRow("confirm-discard") << true;
  }

  void pendingRecordingBlocksReplacement() {
    QFETCH(bool, discard);
    if (!GifEncoder::ffmpegAvailable()) { QSKIP("ffmpeg required"); }
    QTemporaryDir output;
    QVERIFY(output.isValid());
    Settings settings;
    settings.setSaveDir(output.path());
    settings.setFilenameTemplate(QStringLiteral("original"));
    Application      application(Options{},
                                 std::make_unique<ChangingBackend>(),
                                 nullptr);
    RecordingRequest request;
    request.hasRect = true;
    request.rect    = QRectF(10, 20, 64, 48);
    QVERIFY(application.recording()->startRecordingRequest(request));
    QSignalSpy finished(application.recording()->recorder(),
                        &GifRecorder::finished);
    application.recording()->stopRecording();
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 5000);
    QCOMPARE(finished.first().at(2).toString(), QString());
    QVERIFY(application.recording()->hasPendingExport());
    auto* dialog = application.m_saveExport.get();
    QVERIFY(dialog);
    dialog->showPage(SaveExportDialog::Page::Screenshot);
    dialog->hide();

    RecordingRequest other;
    other.saveTo  = output.filePath(QStringLiteral("other.mp4"));
    other.hasRect = !discard;
    other.rect    = QRectF(30, 40, 80, 60);
    QVERIFY(!application.recording()->startRecordingRequest(other));
    QVERIFY(application.recording()->hasPendingExport());
    QVERIFY(!application.recording()->isRecordIntent());
    QVERIFY(!application.recording()->isRecording());
    QCOMPARE(application.recording()->currentRequest().rect, request.rect);
    QVERIFY(application.recording()->currentRequest().saveTo.isEmpty());
    QVERIFY(dialog->isVisible());
    auto* tabs = dialog->findChild<QTabWidget*>();
    QVERIFY(tabs);
    QCOMPARE(tabs->currentIndex(), 1);

    if (discard) {
      for (const auto answer : {QMessageBox::No, QMessageBox::Yes}) {
        bool   answered     = false;
        bool   defaultsToNo = false;
        QTimer responder;
        connect(&responder, &QTimer::timeout, dialog, [&]() {
          auto* box = dialog->findChild<QMessageBox*>();
          if (!box) {
            box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
          }
          if (!box) { return; }
          defaultsToNo = box->defaultButton() == box->button(QMessageBox::No);
          if (auto* button = box->button(answer)) {
            answered = true;
            button->click();
          } else {
            box->reject();
          }
        });
        responder.start(10);
        dialog->discardRecordingRequested();
        QVERIFY(answered);
        QVERIFY(defaultsToNo);
        QCOMPARE(application.recording()->hasPendingExport(),
                 answer == QMessageBox::No);
      }
    } else {
      QFile blocked(output.filePath(QStringLiteral("not-a-directory")));
      QVERIFY(blocked.open(QIODevice::WriteOnly));
      blocked.close();
      settings.setSaveDir(blocked.fileName());
      dialog->exportMp4Requested();
      QVERIFY(application.recording()->isFinishing());
      QVERIFY(!application.recording()->startRecordingRequest(other));
      QTRY_VERIFY_WITH_TIMEOUT(application.recording()->hasPendingExport(),
                               10000);
      settings.setSaveDir(output.path());
      dialog->exportMp4Requested();
      QVERIFY(application.recording()->isFinishing());
      QTRY_VERIFY_WITH_TIMEOUT(!application.recording()->isFinishing(), 30000);
      QVERIFY(QFileInfo(output.filePath(QStringLiteral("original.mp4"))).size()
              > 0);
      QVERIFY(!application.recording()->hasPendingExport());
    }
    QVERIFY(application.recording()->startRecordingRequest(RecordingRequest{}));
    application.m_overlay->selectionCancelled();
  }

  void recordingStartupRejectsReentrantRequests() {
    if (!GifEncoder::ffmpegAvailable()) { QSKIP("ffmpeg required"); }
    QTemporaryDir output;
    Options       options;
    auto          backend = std::make_unique<ChangingBackend>();
    backend->delayMs      = 30;
    Application      application(options, std::move(backend), nullptr);
    RecordingRequest request;
    request.hasRect = true;
    request.rect    = QRectF(10, 20, 64, 48);
    request.saveTo  = output.filePath(QStringLiteral("original.mp4"));
    bool attempted  = false;
    bool accepted   = true;
    QTimer::singleShot(0, &application, [&]() {
      attempted              = true;
      RecordingRequest other = request;
      other.saveTo           = output.filePath(QStringLiteral("other.mp4"));
      other.seconds          = 1;
      accepted = application.recording()->startRecordingRequest(other);
    });
    QVERIFY(application.recording()->startRecordingRequest(request));
    QVERIFY(attempted);
    QVERIFY(!accepted);
    QVERIFY(!application.recording()->isRecordStarting());
    QCOMPARE(application.recording()->currentRequest().saveTo, request.saveTo);
    QCOMPARE(application.recording()->currentRequest().seconds, 0);
    QSignalSpy finished(application.recording()->recorder(),
                        &GifRecorder::finished);
    application.recording()->stopRecording();
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 5000);
    QCOMPARE(finished.first().at(2).toString(), QString());
    QVERIFY(QFileInfo(request.saveTo).size() > 0);
  }

  void anotherServerCannotRemoveLiveSocket() {
    Options     options;
    Application first(options, std::make_unique<ChangingBackend>(), nullptr);
    QVERIFY(first.startServer());
    Application second(options, std::make_unique<ChangingBackend>(), nullptr);
    QVERIFY(!second.startServer());
    QLocalSocket socket;
    socket.connectToServer(Application::socketPath());
    QVERIFY(socket.waitForConnected());
  }

  void cliForwardsRecordingAndExits_data() {
    QTest::addColumn<bool>("recording");
    QTest::addColumn<bool>("acknowledge");
    QTest::newRow("record-options") << true << true;
    QTest::newRow("record-unconfirmed-timeout") << true << false;
    QTest::newRow("existing-resident") << false << false;
  }

  void cliForwardsRecordingAndExits() {
    QFETCH(bool, recording);
    QFETCH(bool, acknowledge);
    QTemporaryDir runtime;
    QLocalServer  server;
    QVERIFY(server.listen(runtime.filePath(QStringLiteral("pinpix.sock"))));
    QByteArray command;
    connect(&server, &QLocalServer::newConnection, this, [&]() {
      auto*      socket = server.nextPendingConnection();
      const auto read   = [&, socket]() {
        command += socket->readAll();
        if (recording && acknowledge && command.contains('\n')) {
          socket->write("OK\n");
          socket->flush();
          socket->disconnectFromServer();
        }
      };
      connect(socket, &QLocalSocket::readyRead, this, read);
      read();
    });
    QProcess client;
    auto     environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("DISPLAY"), QString());
    environment.insert(QStringLiteral("XDG_RUNTIME_DIR"), runtime.path());
    environment.insert(QStringLiteral("DBUS_SESSION_BUS_ADDRESS"),
                       QStringLiteral("unix:path=")
                           + runtime.filePath(QStringLiteral("no-bus")));
    client.setProcessEnvironment(environment);
    client.setWorkingDirectory(runtime.path());
    QStringList args{QStringLiteral("--backend"), QStringLiteral("x11")};
    if (recording) {
      args << "--record" << "--rect" << "10,20,64,48" << "--seconds" << "7"
           << "--save" << "out clip.mp4";
    }
    client.start(QStringLiteral(PINPIX_BINARY), args);
    QTRY_COMPARE_WITH_TIMEOUT(client.state(), QProcess::NotRunning, 5000);
    const QByteArray out = client.readAllStandardOutput();
    if (recording && !acknowledge) {
      QCOMPARE(client.exitCode(), 3);
      QVERIFY(out.contains("RECORD_ERROR"));
      QVERIFY(!out.contains("RECORD_FORWARDED"));
      QTRY_VERIFY(command.contains('\n'));
      return;
    }
    QCOMPARE(client.exitCode(), 0);
    QTRY_VERIFY(command.contains('\n'));
    if (recording) {
      QVERIFY(out.contains("RECORD_FORWARDED"));
      const auto message = QJsonDocument::fromJson(command).object();
      QCOMPARE(message.value("seconds").toInt(), 7);
      QCOMPARE(message.value("saveTo").toString(),
               runtime.filePath("out clip.mp4"));
      QCOMPARE(message.value("rect").toArray(), QJsonArray({10, 20, 64, 48}));
    } else {
      QVERIFY(out.contains("PINPIX_ALREADY_RUNNING"));
    }
  }

  void cliRejectsMalformedRectAndInvalidBackend() {
    auto runCli = [](const QStringList& args) {
      QProcess proc;
      proc.start(QStringLiteral(PINPIX_BINARY), args);
      proc.waitForFinished(5000);
      return proc.exitCode();
    };
    QCOMPARE(runCli({QStringLiteral("--rect"),
                     QStringLiteral("oops,2,15,8"),
                     QStringLiteral("--no-copy")}),
             2);
    QCOMPARE(runCli({QStringLiteral("--rect"),
                     QStringLiteral("1,,20,9"),
                     QStringLiteral("--no-copy")}),
             2);
    QCOMPARE(runCli({QStringLiteral("--backend"),
                     QStringLiteral("invalid"),
                     QStringLiteral("--print-config")}),
             2);
    QCOMPARE(runCli({QStringLiteral("--delay"),
                     QStringLiteral("abc"),
                     QStringLiteral("--print-config")}),
             2);
  }

  void countdownFailureHidesIndicatorAndRecordsError() {
    if (!GifEncoder::ffmpegAvailable()) { QSKIP("ffmpeg required"); }
    QTemporaryDir fakeHome;
    QVERIFY(fakeHome.isValid());
    const QByteArray oldHome     = qgetenv("HOME");
    const auto       restoreHome = qScopeGuard([&]() {
      if (oldHome.isNull()) {
        qunsetenv("HOME");
      } else {
        qputenv("HOME", oldHome);
      }
    });
    qputenv("HOME", QFile::encodeName(fakeHome.path()));
    QVERIFY(QDir().mkpath(fakeHome.filePath(QStringLiteral(".cache/pinpix"))));
    // Occupy the recording path with a regular file to reliably trigger startup
    // failure after countdown
    QFile blocker(fakeHome.filePath(QStringLiteral(".cache/pinpix/recording")));
    QVERIFY(blocker.open(QIODevice::WriteOnly));
    blocker.write("block");
    blocker.close();

    Settings settings;
    settings.setRecordCountdownSeconds(1);

    Options options;
    options.noCopy = true;
    Application     application(options,
                                std::make_unique<ChangingBackend>(),
                                nullptr);
    SelectionResult sel;
    sel.mode        = SelectionMode::Rect;
    sel.logicalRect = QRectF(10, 20, 120, 80);
    QVERIFY(application.recording()->beginRecording(sel));
    QVERIFY(application.recording()->isCountdownActive());

    // Without tray, reportError shows a QMessageBox; capture it, verify it
    // contains the failing path, and close it
    QString shownDialogText;
    QTimer  dialogCloser;
    connect(&dialogCloser, &QTimer::timeout, this, [&]() {
      if (auto* box
          = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
        shownDialogText = box->text();
        box->accept();
      }
    });
    dialogCloser.start(15);

    // Countdown fails after 1s: timer stops, indicator hides, and both dialog
    // and lastRecordError include the path
    QTRY_VERIFY_WITH_TIMEOUT(!application.recording()->isCountdownActive()
                                 && !shownDialogText.isEmpty(),
                             4000);
    dialogCloser.stop();
    QVERIFY(!application.recording()->isRecording());
    QVERIFY(!application.m_recordingIndicator->isVisible());
    QVERIFY2(
        application.recording()->lastRecordError().contains(blocker.fileName()),
        qPrintable(application.recording()->lastRecordError()));
    QVERIFY2(shownDialogText.contains(blocker.fileName()),
             qPrintable(shownDialogText));
  }

  void delayedCaptureEscCancelsAndRefreshHidesOverlay() {
    // S04: Pressing Esc during delayed capture cancels without grabbing a frame
    // or sending a notification
    auto    backend    = std::make_unique<ChangingBackend>();
    auto*   rawBackend = backend.get();
    Options options;
    options.noCopy = true;
    Application application(options, std::move(backend), nullptr);
    application.startDelayedCapture(3);
    QVERIFY(application.m_captureDelayTimer.isActive());
    QVERIFY(application.m_recordingIndicator->isVisible());
    QTest::keyClick(application.m_recordingIndicator.get(), Qt::Key_Escape);
    QVERIFY(!application.m_captureDelayTimer.isActive());
    QVERIFY(!application.m_captureDelayFireTimer.isActive());
    QVERIFY(!application.m_recordingIndicator->isVisible());
    QCOMPARE(rawBackend->captures, 0);

    // S15: Even if backend claims self-exclusion, F5 refresh must hide the
    // overlay before calling captureRect
    application.startCapture();
    QTRY_VERIFY_WITH_TIMEOUT(application.m_overlay->isVisible(), 2000);
    QVERIFY(application.m_selfExclusion);
    bool overlayHiddenDuringRefresh = false;
    rawBackend->beforeCapture       = [&]() {
      overlayHiddenDuringRefresh = !application.m_overlay->isVisible();
    };
    const int beforeCount = rawBackend->captures;
    application.refreshOverlayFrame();
    QTRY_VERIFY_WITH_TIMEOUT(rawBackend->captures > beforeCount
                                 && application.m_overlay->isVisible(),
                             2000);
    QVERIFY2(overlayHiddenDuringRefresh,
             "Overlay must be hidden during refresh captureRect");
    application.m_overlay->stopSelection();
  }

  void quitSavesPinSessionAndActiveWindowIgnoreAndShortcutRebind() {
    // P31: Ignore list must refresh the window stack and prefer active=true
    // foreground app over stackIndex=0 desktop background
    {
      auto       backend    = std::make_unique<ChangingBackend>();
      auto*      rawBackend = backend.get();
      WindowInfo desktop;
      desktop.id         = QStringLiteral("{desktop}");
      desktop.appId      = QStringLiteral("plasmashell");
      desktop.stackIndex = 0;
      desktop.normal     = false;
      desktop.active     = false;
      desktop.visible    = true;
      WindowInfo fg;
      fg.id                  = QStringLiteral("{fg}");
      fg.appId               = QStringLiteral("python3");
      fg.stackIndex          = 2;
      fg.normal              = true;
      fg.active              = true;
      fg.visible             = true;
      rawBackend->windowList = {desktop, fg};

      Settings s;
      s.setIgnoredApps({QStringLiteral("python3")});
      Application app(Options{}, std::move(backend), nullptr);
      const int   refreshesBefore = rawBackend->refreshes;
      QVERIFY(app.isForegroundAppIgnored(QStringLiteral("capture")));
      QVERIFY(rawBackend->refreshes > refreshesBefore);

      fg.appId               = QStringLiteral("firefox-esr");
      rawBackend->windowList = {desktop, fg};
      QVERIFY(!app.isForegroundAppIgnored(QStringLiteral("capture")));
    }

    // P24: requestQuit() must save the session file before closing pin windows
    {
      QString err;
      QVERIFY(PinSession().clear(&err));
      Settings s;
      s.setTrayPersistent(false);
      s.setPinRestoreSession(true);
      Application app(Options{}, std::make_unique<ChangingBackend>(), nullptr);
      app.startResident();
      QImage pinImg(64, 48, QImage::Format_ARGB32);
      pinImg.fill(QColor(83, 81, 193));
      auto* pin = app.pinManager()->pinLayered(LayeredImage::flat(pinImg),
                                               QPoint(100, 100));
      QVERIFY(pin);
      app.requestQuit();
      const auto saved = PinSession().load(&err);
      QVERIFY2(err.isEmpty(), qPrintable(err));
      QCOMPARE(saved.size(), 1);
      QCOMPARE(saved.first().content.base.pixelColor(4, 4).red(), 83);
      PinSession().clear(&err);
    }

    // P32: Both Overlay and EditorWindow honor ShortcutMap rebinding and
    // invalidate old keys
    {
      ShortcutMap::resetAll();
      const auto restoreShortcuts
          = qScopeGuard([]() { ShortcutMap::resetAll(); });
      QString why;
      QVERIFY(ShortcutMap::setSequence(ShortcutMap::Context::Overlay,
                                       QStringLiteral("guides"),
                                       QStringLiteral("Alt+J"),
                                       &why));
      QVERIFY(ShortcutMap::setSequence(ShortcutMap::Context::Editor,
                                       QStringLiteral("layers"),
                                       QStringLiteral("Alt+J"),
                                       &why));

      Overlay ov;
      ov.setVirtualGeometry(QRect(0, 0, 640, 400));
      ov.setAnnotationEnabled(true);
      QImage frozen(640, 400, QImage::Format_ARGB32);
      frozen.fill(Qt::white);
      SelectionResult sel;
      sel.logicalRect = QRectF(80, 60, 260, 180);
      ov.beginAnnotating(sel, frozen, 1.0);
      ov.setAlignmentGuidesEnabled(false);
      QTest::keyClick(&ov, Qt::Key_G);
      QVERIFY(!ov.alignmentGuidesEnabled());
      QTest::keyClick(&ov, Qt::Key_J, Qt::AltModifier);
      QVERIFY(ov.alignmentGuidesEnabled());
      ov.stopSelection();

      QImage edImg(120, 80, QImage::Format_ARGB32);
      edImg.fill(Qt::white);
      EditorWindow ed(edImg);
      ed.show();
      ed.activateWindow();
      QTest::qWait(20);
      auto* panel = ed.findChild<LayerPanel*>();
      QVERIFY(panel);
      const bool initVis = panel->isVisible();
      QTest::keyClick(&ed, Qt::Key_F7);
      QApplication::processEvents();
      QCOMPARE(panel->isVisible(), initVis);
      QTest::keyClick(&ed, Qt::Key_J, Qt::AltModifier);
      QApplication::processEvents();
      QVERIFY(panel->isVisible() != initVis);

      // R11: Reserved shortcuts and aliases must be rejected on conflict
      QString conflict;
      QVERIFY(!ShortcutMap::setSequence(ShortcutMap::Context::Overlay,
                                        QStringLiteral("refresh"),
                                        QStringLiteral("Esc"),
                                        &conflict));
      QVERIFY(!ShortcutMap::setSequence(ShortcutMap::Context::Overlay,
                                        QStringLiteral("pin"),
                                        QStringLiteral("Shift+F5"),
                                        &conflict));
      QVERIFY(!ShortcutMap::setSequence(ShortcutMap::Context::Overlay,
                                        QStringLiteral("pin"),
                                        QStringLiteral("Ctrl+Shift+S"),
                                        &conflict));
      QVERIFY(!ShortcutMap::setSequence(ShortcutMap::Context::Editor,
                                        QStringLiteral("layers"),
                                        QStringLiteral("2"),
                                        &conflict));
      QVERIFY(!ShortcutMap::setSequence(ShortcutMap::Context::Editor,
                                        QStringLiteral("layers"),
                                        QStringLiteral("Ctrl+Y"),
                                        &conflict));
    }

    // T02: Deleting EditorWindow while the text editor holds focus must not
    // crash
    {
      QImage edImg(200, 140, QImage::Format_ARGB32);
      edImg.fill(Qt::white);
      auto* ed = new EditorWindow(edImg);
      ed->show();
      ed->activateWindow();
      ed->canvas()->setFocus();
      ed->canvas()->setTool(ToolKind::Text);
      QTest::mouseClick(ed->canvas(),
                        Qt::LeftButton,
                        Qt::NoModifier,
                        ed->canvas()->imageToWidgetForTest({40, 40}).toPoint());
      QVERIFY(ed->canvas()->isEditingText());
      delete ed;
      QApplication::processEvents();
    }
  }

  void scrollCliManualSelectionAndAutoRefreshCancelInFlight() {
    // R04 gap 1: CLI --scroll-capture manual selection enters scroll capture
    // via the unified exit path
    {
      auto    backend    = std::make_unique<ChangingBackend>();
      auto*   rawBackend = backend.get();
      Options opts;
      opts.scrollCapture = true;
      opts.noCopy        = true;
      Application app(opts, std::move(backend), nullptr);
      app.startCapture();
      QTRY_VERIFY_WITH_TIMEOUT(app.m_overlay->isVisible(), 2000);
      const int       before = rawBackend->captures;
      SelectionResult sel;
      sel.mode        = SelectionMode::Rect;
      sel.logicalRect = QRectF(40, 40, 160, 120);
      app.handleSelection(sel);
      QTRY_VERIFY_WITH_TIMEOUT(app.recording()->isScrolling(), 2000);
      QVERIFY(!app.m_overlay->isVisible());
      QVERIFY(rawBackend->captures > before);
      app.recording()->scrollCapturer()->disconnect(app.recording());
      app.recording()->scrollCapturer()->stop();
    }

    // R04 gap 2: Shift+F5 during continuous refresh aborts in-flight grab,
    // restores overlay, and stops new frame requests
    {
      auto  backend       = std::make_unique<ChangingBackend>();
      auto* rawBackend    = backend.get();
      rawBackend->delayMs = 180;
      Application app(Options{}, std::move(backend), nullptr);
      app.startCapture();
      QTRY_VERIFY_WITH_TIMEOUT(app.m_overlay->isVisible(), 2000);
      SelectionResult sel;
      sel.mode        = SelectionMode::Rect;
      sel.logicalRect = QRectF(60, 60, 240, 160);
      app.m_overlay->beginAnnotating(sel);
      const QColor initialColor
          = app.m_overlay->annotatedCapture().image.pixelColor(10, 10);

      app.m_overlay->setAutoRefreshEnabled(true);
      QVERIFY(app.m_overlay->autoRefreshEnabled());

      // Trigger one async refresh so a capture is in flight
      app.refreshOverlayFrame();
      QVERIFY(app.m_refreshInFlight);
      QTRY_VERIFY_WITH_TIMEOUT(rawBackend->captures >= 2, 1000);
      const int capturesWhenStopped = rawBackend->captures;

      // Stop continuous refresh before async grab completes (simulates pressing
      // Shift+F5 again mid-capture)
      app.m_overlay->setAutoRefreshEnabled(false);
      QVERIFY(!app.m_overlay->autoRefreshEnabled());
      QVERIFY(!app.m_refreshInFlight);
      QVERIFY(app.m_overlay->isVisible());
      QVERIFY(!app.m_overlay->isBlanked());

      // Wait for in-flight callback and more than one 500ms period to verify:
      // 1) Late stale frame is discarded without overwriting the frozen image;
      // 2) no further captures are issued
      QTest::qWait(700);
      QCOMPARE(rawBackend->captures, capturesWhenStopped);
      QCOMPARE(app.m_overlay->annotatedCapture().image.pixelColor(10, 10),
               initialColor);
      app.m_overlay->stopSelection();
    }
  }

  void recordingCountdownRejectsConcurrentRequest() {
    // PP02 regression: a second startRecordingRequest arriving during an active
    // countdown must be rejected without mutating the pending countdown
    // request.
    auto backend = std::make_unique<ChangingBackend>();
    Settings().setRecordCountdownSeconds(4);
    Application app(Options{}, std::move(backend), nullptr);

    SelectionResult firstSel;
    firstSel.mode        = SelectionMode::Rect;
    firstSel.logicalRect = QRectF(40, 50, 320, 200);
    QVERIFY(app.recording()->beginRecording(firstSel));

    RecordingRequest secondReq;
    secondReq.hasRect = true;
    secondReq.rect    = QRectF(400, 100, 160, 120);
    secondReq.seconds = 1;
    secondReq.saveTo  = m_config.filePath(QStringLiteral("second.mp4"));
    secondReq.quitWhenFinished = true;
    QVERIFY(!app.recording()->startRecordingRequest(secondReq));
    QVERIFY(!app.recording()->lastRecordError().isEmpty());

    app.recording()->cancelRecordingCountdown();
    QVERIFY(!QFile::exists(secondReq.saveTo));
  }

  void openSettingsDialogRetranslatesOnLanguageSwitch() {
    // PP10 regression: switching uiLanguage while SettingsDialog is open must
    // immediately replace/retranslate the visible window and preserve page
    // index.
    i18n::resetLanguage();
    QVERIFY(i18n::installLanguage(QStringLiteral("en")));
    Settings().setUiLanguage(QStringLiteral("en"));

    Application app(Options{}, std::make_unique<ChangingBackend>(), nullptr);
    app.openSettings();
    QVERIFY(app.m_settingsDialog != nullptr);
    auto* dlg1 = qobject_cast<SettingsDialog*>(app.m_settingsDialog);
    QVERIFY(dlg1 != nullptr);
    dlg1->setCurrentPageIndex(4);
    QCOMPARE(dlg1->windowTitle(), QStringLiteral("PinPix Settings"));

    app.m_settings->setUiLanguage(QStringLiteral("zh_CN"));
    QTRY_VERIFY_WITH_TIMEOUT(
        app.m_settingsDialog != nullptr && app.m_settingsDialog != dlg1,
        2000);
    auto* dlg2 = qobject_cast<SettingsDialog*>(app.m_settingsDialog);
    QVERIFY(dlg2 != nullptr);
    QCOMPARE(dlg2->windowTitle(), QStringLiteral("PinPix 设置"));
    QCOMPARE(dlg2->currentPageIndex(), 4);

    dlg2->close();
    i18n::resetLanguage();
  }

  void multiOutputWaylandAllScreensCapturesRightAndCrossSeamAccurately() {
    // PP14 regression: per-output overlays on dual-monitor mixed-scale setup
    // must capture right-screen pixels accurately and composite cross-seam
    // selections at the highest intersecting output scale.
    class DualOutputBackend : public CaptureBackend {
    public:
      QString      name() const override { return QStringLiteral("dual-test"); }
      Capabilities capabilities() const override {
        return CapCurrentOutput | CapPerOutputOverlay | CapSelfExclusion;
      }
      bool                initialize(QString*) override { return true; }
      QVector<OutputInfo> outputs() const override {
        return {
            {QStringLiteral("LEFT-1"), QRect(0, 0, 800, 480), 1.0},
            {QStringLiteral("RIGHT-2"), QRect(800, 0, 640, 480), 1.5},
        };
      }
      QRect currentOutputGeometry() const override {
        return QRect(0, 0, 800, 480);
      }
      QVector<WindowInfo> windows() const override { return {}; }
      void captureWindow(const WindowInfo&, ImageCallback cb) override {
        if (cb) { cb({}); }
      }
      void captureRect(const QRectF& logicalRect, ImageCallback cb) override {
        CaptureImage res;
        if (logicalRect == QRectF(0, 0, 800, 480)) {
          res.scale = 1.0;
          res.image = QImage(800, 480, QImage::Format_ARGB32);
          res.image.fill(QColor(220, 40, 40));  // Red left screen
        } else if (logicalRect == QRectF(800, 0, 640, 480)) {
          res.scale = 1.5;
          res.image = QImage(960, 720, QImage::Format_ARGB32);
          res.image.fill(QColor(40, 180, 70));  // Green right screen
        }
        if (cb) { cb(res); }
      }
    };

    Options opts;
    opts.allScreens = true;
    opts.noCopy     = true;
    Application app(opts, std::make_unique<DualOutputBackend>(), nullptr);
    app.startCapture();
    QTRY_VERIFY_WITH_TIMEOUT(app.m_overlay->isVisible(), 2000);
    QCOMPARE(int(app.m_extraOverlays.size()), 1);
    Overlay* rightOv = app.m_extraOverlays[0].get();
    QVERIFY(rightOv->isVisible());
    QCOMPARE(app.m_overlay->virtualGeometry(), QRect(0, 0, 800, 480));
    QCOMPARE(rightOv->virtualGeometry(), QRect(800, 0, 640, 480));

    // 1) Drag completely on RIGHT-2 (surface-local 100,80 -> 300,200 => logical
    // 900,80 200x120) must export green right-screen pixels at 1.5x (300x180).
    app.setActiveOverlay(rightOv);
    SelectionResult rightSel;
    rightSel.mode        = SelectionMode::Rect;
    rightSel.logicalRect = QRectF(900, 80, 200, 120);
    app.handleSelection(rightSel);
    QVERIFY(rightOv->isAnnotating());
    const CaptureImage rightCap = rightOv->annotatedCapture();
    QVERIFY(rightCap.ok());
    QCOMPARE(rightCap.image.size(), QSize(300, 180));
    QCOMPARE(rightCap.image.pixelColor(150, 90), QColor(40, 180, 70));

    // 2) Cross-seam selection (logical 700,100 200x100: 100px on LEFT-1 red,
    // 100px on RIGHT-2 green) must composite at maxScale=1.5 -> 300x150 with
    // red left half and green right half.
    const CaptureImage crossCap
        = app.composeMultiOutputRect(QRectF(700, 100, 200, 100));
    QVERIFY(crossCap.ok());
    QCOMPARE(crossCap.scale, 1.5);
    QCOMPARE(crossCap.image.size(), QSize(300, 150));
    QCOMPARE(crossCap.image.pixelColor(50, 75), QColor(220, 40, 40));
    QCOMPARE(crossCap.image.pixelColor(250, 75), QColor(40, 180, 70));

    app.stopAllOverlays();
  }

  void hotkeyControllerNeverWipesNativeBindingOnForeignOrUnconfirmedPortal() {
    // PP03 regression: native backend hotkey must remain intact across 3
    // consecutive restarts when no portal confirmation is received, and
    // foreground-app ignore rules must block ignored apps cleanly.
    class HotkeyBackendStub : public CaptureBackend {
    public:
      QString      name() const override { return QStringLiteral("hk-test"); }
      Capabilities capabilities() const override { return CapNativeHotkey; }
      bool         initialize(QString*) override { return true; }
      QVector<OutputInfo> outputs() const override {
        return {{QStringLiteral("OUT-1"), QRect(0, 0, 800, 600), 1.0}};
      }
      QVector<WindowInfo> windows() const override { return wins; }
      void captureWindow(const WindowInfo&, ImageCallback cb) override {
        if (cb) { cb({}); }
      }
      void captureRect(const QRectF&, ImageCallback cb) override {
        if (cb) { cb({}); }
      }
      bool setHotkey(const QKeySequence& seq, QString*) override {
        lastHotkey = seq.toString(QKeySequence::NativeText);
        if (lastHotkey.isEmpty()) { ++clearCalls; }
        return true;
      }
      bool setActionHotkeys(const QMap<QString, QKeySequence>& actions,
                            QString*) override {
        lastActions = actions;
        if (actions.isEmpty()) { ++clearCalls; }
        if (actions.contains(QStringLiteral("capture"))) {
          lastHotkey = actions.value(QStringLiteral("capture"))
                           .toString(QKeySequence::NativeText);
        } else if (actions.isEmpty()) {
          lastHotkey.clear();
        }
        return true;
      }
      QString hotkeyStatus() const override { return lastHotkey; }

      QVector<WindowInfo>         wins;
      QString                     lastHotkey;
      QMap<QString, QKeySequence> lastActions;
      int                         clearCalls = 0;
    };

    const QString seq = QStringLiteral("Ctrl+Alt+Shift+F11");
    Settings().setHotkey(seq);
    Settings().setIgnoredApps({QStringLiteral("org.example.IgnoredApp")});

    for (int run = 0; run < 3; ++run) {
      HotkeyBackendStub backend;
      Settings          settings;
      HotkeyController  hk(&settings, &backend);
      hk.apply(settings.hotkey());
      QCOMPARE(backend.lastHotkey, seq);
      QCOMPARE(backend.clearCalls, 0);
      QCOMPARE(settings.hotkey(), seq);
    }

    // Verify foreground ignore rule honors active window appId
    auto       stub = std::make_unique<HotkeyBackendStub>();
    auto*      raw  = stub.get();
    WindowInfo ignoredWin;
    ignoredWin.id      = QStringLiteral("w1");
    ignoredWin.appId   = QStringLiteral("org.example.IgnoredApp");
    ignoredWin.visible = true;
    ignoredWin.normal  = true;
    ignoredWin.active  = true;
    raw->wins          = {ignoredWin};
    Application app(Options{}, std::move(stub), nullptr);
    QVERIFY(app.isForegroundAppIgnored(QStringLiteral("capture")));
    raw->wins[0].appId = QStringLiteral("org.example.AllowedApp");
    QVERIFY(!app.isForegroundAppIgnored(QStringLiteral("capture")));
  }

  void lowSpaceStopSignalReleasesRecordingStateCleanly() {
    // PP01 regression: emitting GifRecorder::stoppedForSpace must stop timers,
    // emit recordingStateChanged(false), and notify the user synchronously.
    auto        backend = std::make_unique<ChangingBackend>();
    Application app(Options{}, std::move(backend), nullptr);
    QSignalSpy  stateSpy(app.recording(),
                         &RecordingController::recordingStateChanged);
    QSignalSpy  noteSpy(app.recording(),
                        &RecordingController::notificationRequested);
    QVERIFY(app.recording()->recorder() != nullptr);
    emit app.recording()->recorder()->stoppedForSpace(794LL * 1024 * 1024);
    QCOMPARE(stateSpy.count(), 1);
    QCOMPARE(stateSpy.first().at(0).toBool(), false);
    QCOMPARE(noteSpy.count(), 1);
    QVERIFY(noteSpy.first().at(0).toString().contains(QStringLiteral("794")));
  }

private:
  QTemporaryDir m_config;
};

}  // namespace pinpix

QTEST_MAIN(pinpix::TestApplication)
#include "tst_application.moc"
