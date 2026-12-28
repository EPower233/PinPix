#include "app/Application.h"
#include "app/CaptureHistory.h"
#include "backend/CaptureBackend.h"
#include "config/Settings.h"
#include "editor/EditorWindow.h"
#include "pin/PinManager.h"
#include "pin/PinWindow.h"

#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QListWidget>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPushButton>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>
#include <QWheelEvent>
#include <QtTest>

#include <utility>

namespace pinpix {
namespace {

class SyntheticBackend final : public CaptureBackend {
public:
  QString name() const override { return QStringLiteral("synthetic"); }
  bool    initialize(QString*) override { return true; }
  bool    excludeOwnWindows(bool, QString*) override { return true; }
  QVector<WindowInfo> windows() const override { return {}; }
  QVector<OutputInfo> outputs() const override {
    return {{QStringLiteral("synthetic"), QRect(0, 0, 800, 600), 1.5}};
  }

  void captureWindow(const WindowInfo& window,
                     ImageCallback     callback) override {
    captureRect(window.frameGeometry, std::move(callback));
  }

  void captureRect(const QRectF& rect, ImageCallback callback) override {
    // Subsequent captures use different colors; confirm, edit, and restore must
    // never pick up the newer frame.
    QImage image((rect.size() * 1.5).toSize(), QImage::Format_ARGB32);
    image.fill(++captures == 1 ? QColor(23, 50, 90) : QColor(76, 152, 115));
    if (captures == 1) {
      image.setPixelColor(163, 192, Qt::yellow);
      firstFrame = image;
    }
    callback({image, 1.5, {}});
  }

  int    captures = 0;
  QImage firstFrame;
};

void drag(QWidget* widget, QPoint start, QPoint end) {
  QTest::mousePress(widget, Qt::LeftButton, Qt::NoModifier, start);
  QMouseEvent move(QEvent::MouseMove,
                   end,
                   widget->mapToGlobal(end),
                   Qt::NoButton,
                   Qt::LeftButton,
                   Qt::NoModifier);
  QCoreApplication::sendEvent(widget, &move);
  QTest::mouseRelease(widget, Qt::LeftButton, Qt::NoModifier, end);
}

void wheel(PinWindow* pin, int delta, Qt::KeyboardModifiers modifiers = {}) {
  const QPoint center = pin->pinRect().center();
  QWheelEvent  event(pin->mapFromGlobal(center),
                     center,
                     {},
                     QPoint(0, delta),
                     Qt::NoButton,
                     modifiers,
                     Qt::NoScrollPhase,
                     false);
  QCoreApplication::sendEvent(pin, &event);
}

void compareContent(const LayeredImage& actual, const LayeredImage& expected) {
  QCOMPARE(actual.base, expected.base);
  QCOMPARE(actual.scale, expected.scale);
  QCOMPARE(actual.orientation, expected.orientation);
  QVERIFY(actual.layers.items() == expected.layers.items());
  QCOMPARE(actual.layers.canUndo(), expected.layers.canUndo());
  QCOMPARE(actual.layers.canRedo(), expected.layers.canRedo());
  QCOMPARE(actual.render(), expected.render());
}

void compareState(const PinState& actual, const PinState& expected) {
  QCOMPARE(actual.topLeft, expected.topLeft);
  QCOMPARE(actual.zoom, expected.zoom);
  QCOMPARE(actual.opacity, expected.opacity);
  QCOMPARE(actual.locked, expected.locked);
  QCOMPARE(actual.border, expected.border);
  QCOMPARE(actual.thumbnail, expected.thumbnail);
  compareContent(actual.content, expected.content);
}

QDialog* historyBrowser() {
  for (QWidget* widget : QApplication::topLevelWidgets()) {
    if (widget->objectName() == QStringLiteral("captureHistoryBrowser")) {
      return qobject_cast<QDialog*>(widget);
    }
  }
  return nullptr;
}

LayeredImage sample(QColor color) {
  LayeredImage result;
  result.base = QImage(300, 180, QImage::Format_ARGB32);
  result.base.fill(color);
  result.scale = 1.5;
  Annotation mark;
  mark.points  = {{10, 12}, {88, 55}};
  mark.filled  = true;
  mark.opacity = .65;
  result.layers.add(mark);
  mark.kind    = ToolKind::Ellipse;
  mark.visible = false;
  mark.locked  = true;
  result.layers.add(mark);
  return result;
}

}  // namespace

class TestLayerWorkflow final : public QObject {
  Q_OBJECT

private:
  std::unique_ptr<Application> m_app;
  SyntheticBackend*            m_source = nullptr;

  LayeredImage prepareCapture(bool annotate = true) {
    // Mock backend returns a frozen frame synchronously; drive selection,
    // drawing, and undo via normal mouse/key events.
    m_app->startCapture();
    auto* overlay = m_app->m_overlay.get();
    if (!overlay->isVisible()) { return {}; }
    drag(overlay, {100, 120}, {340, 280});
    if (!overlay->isAnnotating()) { return {}; }
    if (annotate) {
      QTest::keyClick(overlay, Qt::Key_2);
      drag(overlay, {124, 148}, {220, 200});
      drag(overlay, {140, 215}, {248, 245});
      QTest::keyClick(overlay, Qt::Key_Z, Qt::ControlModifier);
    }
    return overlay->layeredCapture();
  }

private slots:
  void initTestCase() {
    QCOMPARE(QGuiApplication::platformName(), QStringLiteral("offscreen"));
    QCOMPARE(QDir::homePath(), qEnvironmentVariable("HOME"));
    QVERIFY(
        QSettings().fileName().startsWith(QDir::homePath() + QLatin1Char('/')));
    qRegisterMetaType<LayeredImage>();
  }

  void init() {
    QSettings().clear();
    Settings settings;
    settings.setCopyAfterCapture(false);
    settings.setAutoSaveAfterCapture(false);
    settings.setOpenEditorAfterCapture(false);
    settings.setPinRestoreSession(false);
    settings.setDetectionMode(0);
    settings.setAccessibleDetection(false);
    settings.setSaveDir(QDir::homePath());
    Options options;
    options.noCopy = true;
    auto backend   = std::make_unique<SyntheticBackend>();
    m_source       = backend.get();
    m_app = std::make_unique<Application>(options, std::move(backend), nullptr);
    QVERIFY(!m_app->isOneShot());
    QVERIFY(!m_app->m_router->isListening());
  }

  void cleanup() {
    // Application destructor also cleans up uncommitted editors on failure to
    // avoid save prompts.
    m_app.reset();
    m_source = nullptr;
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QVERIFY(!QApplication::activeModalWidget());
    for (auto* widget : QApplication::topLevelWidgets()) {
      QVERIFY(!qobject_cast<EditorWindow*>(widget));
      QVERIFY(!qobject_cast<PinWindow*>(widget));
      QVERIFY(!qobject_cast<Overlay*>(widget));
    }
  }

  void captureToEditorToPin() {
    const LayeredImage draft = prepareCapture();
    QVERIFY(!draft.isNull());
    QCOMPARE(draft.scale, 1.5);
    QCOMPARE(draft.base, m_source->firstFrame.copy(150, 180, 360, 240));
    QCOMPARE(draft.layers.count(), 1);
    QVERIFY(draft.layers.canUndo() && draft.layers.canRedo());
    QVERIFY(draft.render() != draft.base);
    QTest::keyClick(m_app->m_overlay.get(), Qt::Key_E);
    QVERIFY(!m_app->m_overlay->isVisible());
    QCOMPARE(m_source->captures, 1);
    compareContent(m_app->m_lastContent, draft);
    QCOMPARE(m_app->m_lastImage, draft.render());
    QVERIFY(m_app->pinManager()->pins().isEmpty());
    QTRY_COMPARE(m_app->m_openEditors.size(), 1);
    auto editor = m_app->m_openEditors.first();
    QVERIFY(editor);
    QTRY_VERIFY(editor->isActiveWindow());
    compareContent(editor->canvas()->layeredImage(), draft);
    // Pin the redone canvas and verify Ctrl+T forwards the current canvas
    // rather than the prior capture.
    editor->canvas()->redo();
    const LayeredImage updated = editor->canvas()->layeredImage();
    QCOMPARE(updated.layers.count(), 2);
    QSignalSpy requested(editor.data(), &EditorWindow::pinRequested);
    QTest::keyClick(editor->canvas(), Qt::Key_T, Qt::ControlModifier);
    QCOMPARE(requested.count(), 1);
    QCOMPARE(m_app->pinManager()->pins().size(), 1);
    auto pin = m_app->pinManager()->pins().first();
    QVERIFY(pin && pin->isVisible());
    compareContent(pin->layeredImage(), updated);
    QCOMPARE(pin->image(), updated.render());
    compareContent(m_app->m_lastContent, draft);
    QCOMPARE(m_app->m_lastImage, draft.render());
    editor->canvas()->undo();
    QVERIFY(!editor->hasUnsavedChanges());
    QVERIFY(editor->close());
    QTRY_VERIFY(editor.isNull());
    compareContent(pin->layeredImage(), updated);
    QCOMPARE(m_source->captures, 1);
    pin->closePin();
    QTRY_VERIFY(pin.isNull());
  }

  void editPinApplyAndCancel() {
    auto original = sample(Qt::darkCyan);
    QVERIFY(original.reorient(QTransform().rotate(90)));
    m_app->pinManager()->pinLayered(original, QPoint(48, 65));
    QCOMPARE(m_app->pinManager()->pins().size(), 1);
    auto pin = m_app->pinManager()->pins().first();
    QVERIFY(pin);
    wheel(pin, 120);
    const PinState before = pin->snapshot();
    QTest::keyClick(pin.data(), Qt::Key_E, Qt::ControlModifier);
    QTRY_COMPARE(m_app->m_openEditors.size(), 1);
    auto editor = m_app->m_openEditors.first();
    QVERIFY(editor && !pin->isVisible());
    QTRY_VERIFY(editor->isActiveWindow());
    compareContent(editor->canvas()->layeredImage(), original);
    editor->canvas()->selectAnnotation(0);
    editor->canvas()->setSelectedOpacity(.25);
    QVERIFY(editor->hasUnsavedChanges());
    const auto edited = editor->canvas()->layeredImage();
    QVERIFY(edited.render() != original.render());
    compareContent(pin->layeredImage(), original);
    QSignalSpy applied(editor.data(), &EditorWindow::applied);
    QTest::keyClick(editor->canvas(), Qt::Key_Return, Qt::ControlModifier);
    QCOMPARE(applied.count(), 1);
    QTRY_VERIFY(editor.isNull());
    QVERIFY(pin && pin->isVisible());
    QCOMPARE(m_app->pinManager()->pins().size(), 1);
    QCOMPARE(m_app->pinManager()->pins().first().data(), pin.data());
    QVERIFY(m_app->pinManager()->closedPins().isEmpty());
    PinState expected = before;
    expected.content  = edited;
    compareState(pin->snapshot(), expected);
    QCOMPARE(pin->image(), edited.render());

    // Changes stay within the editor; discard via Qt dialog without calling
    // native system dialogs.
    QTest::keyClick(pin.data(), Qt::Key_E, Qt::ControlModifier);
    QTRY_COMPARE(m_app->m_openEditors.size(), 1);
    editor = m_app->m_openEditors.first();
    QVERIFY(editor && !pin->isVisible());
    QSignalSpy cancelledApply(editor.data(), &EditorWindow::applied);
    editor->canvas()->selectAnnotation(0);
    editor->canvas()->setSelectedVisible(false);
    QVERIFY(editor->hasUnsavedChanges());
    compareState(pin->snapshot(), expected);
    bool   discarded = false;
    QTimer discard;
    connect(&discard, &QTimer::timeout, editor.data(), [&] {
      auto* box = editor->findChild<QMessageBox*>();
      if (!box || !box->isVisible()) { return; }
      discard.stop();
      for (auto* button : box->buttons()) {
        if (box->buttonRole(button) == QMessageBox::DestructiveRole) {
          discarded = true;
          button->click();
          return;
        }
      }
      box->reject();
    });
    discard.start(1);
    const bool closed = editor->close();
    discard.stop();
    QVERIFY(discarded && closed);
    QTRY_VERIFY(editor.isNull());
    QCOMPARE(cancelledApply.count(), 0);
    QVERIFY(pin && pin->isVisible());
    compareState(pin->snapshot(), expected);
    QCOMPARE(m_source->captures, 0);
    pin->closePin();
    QTRY_VERIFY(pin.isNull());
  }

  void historyReopensOlderLayeredVersion() {
    const auto older = prepareCapture();
    QCOMPARE(older.layers.count(), 1);
    QTest::keyClick(m_app->m_overlay.get(), Qt::Key_T, Qt::ControlModifier);
    QCOMPARE(m_app->pinManager()->pins().size(), 1);
    auto first = m_app->pinManager()->pins().first();
    QVERIFY(first);
    compareContent(first->layeredImage(), older);
    first->closePin();
    QTRY_VERIFY(first.isNull());
    const auto latest = prepareCapture(false);
    QVERIFY(!latest.isNull() && !latest.hasLayers());
    QTest::keyClick(m_app->m_overlay.get(), Qt::Key_Return);
    QCOMPARE(m_source->captures, 2);
    compareContent(m_app->m_lastContent, latest);
    QCOMPARE(m_app->m_lastImage, latest.render());
    QVERIFY(older.base != latest.base);

    auto*      history = m_app->m_history;
    QSignalSpy edits(history, &CaptureHistory::editLayersRequested);
    QSignalSpy pins(history, &CaptureHistory::pinLayersRequested);
    history->showBrowser();
    auto* browser = historyBrowser();
    QVERIFY(browser);
    auto* list = browser->findChild<QListWidget*>();
    auto* edit
        = browser->findChild<QPushButton*>(QStringLiteral("editCapture"));
    auto* pin = browser->findChild<QPushButton*>(QStringLiteral("pinCapture"));
    QVERIFY(list && edit && pin);
    QCOMPARE(list->count(), 2);
    list->setCurrentRow(1);
    edit->click();
    QCOMPARE(edits.count(), 1);
    QTRY_COMPARE(m_app->m_openEditors.size(), 1);
    auto editor = m_app->m_openEditors.first();
    QVERIFY(editor);
    compareContent(editor->canvas()->layeredImage(), older);
    QVERIFY(!editor->hasUnsavedChanges());
    QVERIFY(editor->close());
    QTRY_VERIFY(editor.isNull());
    history->showBrowser();
    list->setCurrentRow(1);
    pin->click();
    QCOMPARE(pins.count(), 1);
    QCOMPARE(m_app->pinManager()->pins().size(), 1);
    auto reopened = m_app->pinManager()->pins().first();
    QVERIFY(reopened && reopened->isVisible());
    compareContent(reopened->layeredImage(), older);
    compareContent(m_app->m_lastContent, latest);
    QCOMPARE(m_source->captures, 2);
    reopened->closePin();
    QTRY_VERIFY(reopened.isNull());
  }

  void restorePinsLastClosedFirst() {
    m_app->pinManager()->pinLayered(sample(Qt::blue), QPoint(40, 72));
    m_app->pinManager()->pinLayered(sample(Qt::darkGreen), QPoint(320, 140));
    QCOMPARE(m_app->pinManager()->pins().size(), 2);
    auto first  = m_app->pinManager()->pins().first();
    auto second = m_app->pinManager()->pins().last();
    QVERIFY(first && second);
    QTest::keyClick(first.data(), Qt::Key_R);
    wheel(first, 120);
    wheel(first, -120, Qt::ControlModifier);
    QTest::keyClick(first.data(), Qt::Key_M);
    QTest::keyClick(first.data(), Qt::Key_L);
    const PinState a = first->snapshot();
    QVERIFY(a.locked && !a.thumbnail.isEmpty());
    QVERIFY(a.zoom > 1 && a.opacity < 1);
    QVERIFY(!a.content.orientation.isIdentity());
    QTest::keyClick(second.data(), Qt::Key_H);
    wheel(second, -120);
    const PinState b = second->snapshot();
    QVERIFY(!b.locked && b.thumbnail.isEmpty() && b.zoom < 1);
    first->closePin();
    second->closePin();
    QTRY_VERIFY(first.isNull() && second.isNull());
    QVERIFY(m_app->pinManager()->pins().isEmpty());
    QCOMPARE(m_app->pinManager()->closedPins().size(), 2);
    m_app->pinManager()->restorePin();
    QCOMPARE(m_app->pinManager()->closedPins().size(), 1);
    QCOMPARE(m_app->pinManager()->pins().size(), 1);
    auto restoredB = m_app->pinManager()->pins().first();
    QVERIFY(restoredB && restoredB->isVisible());
    compareState(restoredB->snapshot(), b);
    m_app->pinManager()->restorePin();
    QVERIFY(m_app->pinManager()->closedPins().isEmpty());
    QCOMPARE(m_app->pinManager()->pins().size(), 2);
    auto restoredA = m_app->pinManager()->pins().last();
    QVERIFY(restoredA && restoredA->isVisible());
    compareState(restoredA->snapshot(), a);
    compareState(restoredB->snapshot(), b);
    QCOMPARE(m_source->captures, 0);
    restoredA->closePin();
    restoredB->closePin();
    QTRY_VERIFY(restoredA.isNull() && restoredB.isNull());
  }
};

}  // namespace pinpix

int main(int argc, char** argv) {
  // Isolate HOME before QApplication init; Application constructor also checks
  // recording cache.
  QTemporaryDir sandbox;
  if (!sandbox.isValid()) { return 2; }
  const auto home = QFile::encodeName(sandbox.path());
  for (const char* key : {"HOME",
                          "XDG_RUNTIME_DIR",
                          "XDG_CONFIG_HOME",
                          "XDG_CONFIG_DIRS",
                          "XDG_CACHE_HOME",
                          "XDG_DATA_HOME",
                          "XDG_STATE_HOME"}) {
    qputenv(key, home);
  }
  qputenv("QT_QPA_PLATFORM", "offscreen");
  qputenv("PINPIX_INPLACE_ANNOTATE", "1");
  qputenv("PINPIX_RECORD_POLLING", "1");
  qputenv("PINPIX_NO_FIRST_RUN_ASK", "1");
  qunsetenv("PINPIX_EDITOR_GRAB");
  QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
  QApplication app(argc, argv);
  app.setQuitOnLastWindowClosed(false);
  app.setOrganizationName(QStringLiteral("pinpix-layer-test"));
  app.setApplicationName(QStringLiteral("pinpix-layer-test"));
  QSettings::setPath(QSettings::NativeFormat,
                     QSettings::UserScope,
                     sandbox.path());
  pinpix::TestLayerWorkflow tests;
  return QTest::qExec(&tests, argc, argv);
}

#include "TestLayerWorkflow.moc"
