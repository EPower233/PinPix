#include "editor/EditorWindow.h"
#include "editor/LayerPanel.h"
#include "editor/ProjectFile.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QDialog>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QMessageBox>
#include <QScopeGuard>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest>

using namespace pinpix;

namespace {

LayeredImage example() {
  LayeredImage image;
  image.base = QImage(180, 112, QImage::Format_ARGB32);
  image.base.fill(Qt::white);
  Annotation rect;
  rect.points  = {{10, 10}, {78, 61}};
  rect.width   = 6;
  rect.opacity = 0.6875;
  Annotation circle;
  circle.kind    = ToolKind::Ellipse;
  circle.points  = {{21, 22}, {89, 85}};
  circle.color   = Qt::blue;
  circle.width   = 9;
  circle.visible = false;
  circle.locked  = true;
  circle.filled  = true;
  image.layers.reset({rect, circle});
  return image;
}

QAction* shortcut(QWidget& window, const QString& sequence) {
  const QKeySequence key(sequence);
  for (auto* action : window.findChildren<QAction*>()) {
    if (action->shortcuts().contains(key)) { return action; }
  }
  return nullptr;
}

QByteArray readFile(const QString& path) {
  QFile file(path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

}  // namespace

class TestLayerEditor : public QObject {
  Q_OBJECT

private slots:
  void selectionAndControlSyncLeaveHistoryIntact() {
    const auto   original = example();
    EditorWindow editor(original, {});
    auto*        canvas = editor.canvas();
    auto* list    = editor.findChild<QListView*>(QStringLiteral("layerList"));
    auto* width   = editor.findChild<QSpinBox*>(QStringLiteral("layerWidth"));
    auto* opacity = editor.findChild<QSpinBox*>(QStringLiteral("layerOpacity"));
    auto* locked  = editor.findChild<QCheckBox*>(QStringLiteral("layerLocked"));
    auto* filled  = editor.findChild<QCheckBox*>(QStringLiteral("layerFilled"));
    QVERIFY(list && width && opacity && locked && filled);
    auto* model = list->model();
    QCOMPARE(model->rowCount(), 2);
    QSignalSpy changes(canvas, &AnnotationCanvas::documentChanged);

    list->setCurrentIndex(model->index(0, 0));
    QCOMPARE(canvas->selectedIndex(), 1);
    QVERIFY(!width->isEnabled());
    QVERIFY(!opacity->isEnabled());
    QVERIFY(locked->isChecked());
    QVERIFY(filled->isChecked());
    QCOMPARE(width->value(), 9);
    QCOMPARE(model->data(model->index(0, 0), Qt::CheckStateRole).toInt(),
             int(Qt::Unchecked));
    canvas->selectAnnotation(0);
    QCOMPARE(list->currentIndex().row(), 1);
    QVERIFY(width->isEnabled());
    QVERIFY(opacity->isEnabled());
    QCOMPARE(width->value(), 6);
    QCOMPARE(opacity->value(), 69);
    QCOMPARE(changes.size(), 0);
    QVERIFY(!canvas->document().canUndo());
    QVERIFY(!editor.hasUnsavedChanges());
    QVERIFY(canvas->document().items() == original.layers.items());

    width->setValue(84);
    QCOMPARE(canvas->document().at(0).width, 84);
    QCOMPARE(changes.size(), 1);
    QVERIFY(editor.hasUnsavedChanges());
    canvas->undo();
    QCOMPARE(width->value(), 6);
    QVERIFY(!editor.hasUnsavedChanges());
    QVERIFY(!canvas->document().canUndo());
    canvas->redo();
    QCOMPARE(width->value(), 84);
    filled->click();
    opacity->setValue(40);
    canvas->setColor(Qt::green);
    const auto& changed = canvas->document().at(0);
    QVERIFY(changed.filled);
    QCOMPARE(changed.opacity, 0.4);
    QCOMPARE(changed.color, QColor(Qt::green));
    QCOMPARE(original.layers.at(0).width, 6);
    QCOMPARE(original.layers.at(0).opacity, 0.6875);
  }

  void visibilityLockAndLayerOperations() {
    EditorWindow editor(example(), {});
    auto* list = editor.findChild<QListView*>(QStringLiteral("layerList"));
    auto* lock = editor.findChild<QCheckBox*>(QStringLiteral("layerLocked"));
    auto* up   = editor.findChild<QAction*>(QStringLiteral("layerUp"));
    auto* down = editor.findChild<QAction*>(QStringLiteral("layerDown"));
    auto* duplicate
        = editor.findChild<QAction*>(QStringLiteral("layerDuplicate"));
    auto* remove = editor.findChild<QAction*>(QStringLiteral("layerDelete"));
    QVERIFY(list && lock && up && down && duplicate && remove);
    auto*       canvas = editor.canvas();
    const auto& doc    = canvas->document();
    const auto  top    = list->model()->index(0, 0);
    QVERIFY(list->model()->setData(top, Qt::Checked, Qt::CheckStateRole));
    QCOMPARE(canvas->selectedIndex(), 1);
    QVERIFY(doc.at(1).visible);
    QVERIFY(!remove->isEnabled());
    QVERIFY(!up->isEnabled());
    QVERIFY(down->isEnabled());
    QVERIFY(duplicate->isEnabled());
    down->trigger();
    QCOMPARE(doc.at(0).kind, ToolKind::Ellipse);
    QCOMPARE(list->currentIndex().row(), 1);
    up->trigger();
    QCOMPARE(doc.at(1).kind, ToolKind::Ellipse);
    duplicate->trigger();
    QCOMPARE(doc.count(), 3);
    QCOMPARE(canvas->selectedIndex(), 2);
    QCOMPARE(list->currentIndex().row(), 0);
    QVERIFY(!doc.at(2).locked);
    QVERIFY(remove->isEnabled());
    remove->trigger();
    QCOMPARE(doc.count(), 2);
    QCOMPARE(canvas->selectedIndex(), -1);
    QVERIFY(!remove->isEnabled());
    canvas->selectAnnotation(1);
    lock->click();
    QVERIFY(!doc.at(1).locked);
    QVERIFY(remove->isEnabled());
    for (int i = 0; i < 6; ++i) { canvas->undo(); }
    QVERIFY(!doc.canUndo());
    QVERIFY(!editor.hasUnsavedChanges());
    QVERIFY(doc.items() == example().layers.items());
  }

  void projectAndExportStaySeparate() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto project = dir.filePath(QStringLiteral("工程.pinpix"));
    const auto png     = dir.filePath(QStringLiteral("导出.png"));
    auto       image   = example();
    image.base.setText(QStringLiteral("Private"),
                       QStringLiteral("遮挡前的注释"));
    image.scale = 1.25;
    QVERIFY(image.reorient(QTransform().rotate(90)));
    EditorWindow editor(image, {});
    auto*        canvas = editor.canvas();
    canvas->selectAnnotation(0);
    canvas->setSelectedFilled(true);
    QVERIFY(editor.hasUnsavedChanges());
    QSignalSpy exported(&editor, &EditorWindow::savedTo);
    QString    error;
    QVERIFY2(editor.exportImageFile(png, &error), qPrintable(error));
    QCOMPARE(exported.size(), 1);
    QVERIFY(editor.hasUnsavedChanges());
    QCOMPARE(editor.savedPath(), png);
    QVERIFY(editor.projectPath().isEmpty());
    QVERIFY(QImage(png).text(QStringLiteral("Private")).isEmpty());
    QCOMPARE(QImage(png).convertToFormat(QImage::Format_ARGB32),
             canvas->renderedImage());
    QVERIFY2(editor.saveProjectFile(project, &error), qPrintable(error));
    QCOMPARE(exported.size(), 1);
    QVERIFY(!editor.hasUnsavedChanges());
    QCOMPARE(editor.projectPath(), project);
    QCOMPARE(editor.savedPath(), png);
    const auto data = readFile(project);
    QVERIFY(!data.isEmpty());
    const auto pngData = readFile(png);
    QVERIFY(!editor.saveProjectFile(png, &error));
    QCOMPARE(readFile(png), pngData);
    canvas->setSelectedOpacity(0.5);
    QVERIFY(!editor.exportImageFile(project, &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(editor.saveToDefaultPath(), png);
    QCOMPARE(readFile(project), data);
    QVERIFY(editor.hasUnsavedChanges());
    canvas->undo();
    QVERIFY(!editor.hasUnsavedChanges());
    QVERIFY2(editor.openProjectFile(project, &error), qPrintable(error));
    QVERIFY(editor.savedPath().isEmpty());
    QCOMPARE(editor.projectPath(), project);
    QCOMPARE(canvas->layeredImage().orientation, image.orientation);
    QCOMPARE(canvas->layeredImage().scale, image.scale);
    QVERIFY(canvas->document().at(0).filled);
    QVERIFY(!canvas->document().at(1).visible);
    QVERIFY(canvas->document().at(1).locked);
    QVERIFY(!canvas->document().canUndo());
    QVERIFY(!canvas->document().canRedo());
    QVERIFY(!editor.hasUnsavedChanges());
    QCOMPARE(canvas->selectedIndex(), -1);
  }

  void invalidAndCancelledOpenKeepDocument() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto next  = dir.filePath(QStringLiteral("next.pinpix"));
    const auto image = example();
    QVERIFY(saveProject(next, LayeredImage::flat(image.base)));
    EditorWindow editor(image, {});
    QString      error;
    QVERIFY(
        !editor.openProjectFile(dir.filePath(QStringLiteral("missing.pinpix")),
                                &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(editor.canvas()->document().items() == image.layers.items());
    editor.canvas()->selectAnnotation(0);
    editor.canvas()->setStrokeWidth(11);
    bool asked = false;
    QTimer::singleShot(0, &editor, [&] {
      if (auto* box = editor.findChild<QMessageBox*>()) {
        asked = true;
        box->reject();
      }
    });
    QVERIFY(!editor.openProjectFile(next, &error));
    QVERIFY(asked);
    QVERIFY(error.isEmpty());
    QVERIFY(editor.hasUnsavedChanges());
    QCOMPARE(editor.canvas()->document().at(0).width, 11);
    QVERIFY(editor.canvas()->document().canUndo());
    QVERIFY(editor.projectPath().isEmpty());
  }

  void pinAndApplyIncludePendingText() {
    EditorWindow editor(example(), {});
    editor.setAttribute(Qt::WA_DeleteOnClose, false);
    auto* pin   = shortcut(editor, QStringLiteral("Ctrl+T"));
    auto* apply = shortcut(editor, QStringLiteral("Ctrl+Enter"));
    QVERIFY(pin && apply);
    QVERIFY(pin->isVisible());
    QVERIFY(!apply->isVisible());
    QCOMPARE(shortcut(editor, QStringLiteral("Ctrl+Return")), apply);
    QSignalSpy pins(&editor, &EditorWindow::pinRequested);
    QSignalSpy applied(&editor, &EditorWindow::applied);
    editor.show();
    editor.activateWindow();
    QCoreApplication::processEvents();
    QTest::keyClick(editor.canvas(), Qt::Key_T, Qt::ControlModifier);
    QCOMPARE(pins.size(), 1);
    QVERIFY(editor.isVisible());
    const auto before = qvariant_cast<LayeredImage>(pins.at(0).at(0));
    QCOMPARE(before.layers.count(), 2);
    editor.setApplyEnabled(true);
    QVERIFY(apply->isVisible());
    QVERIFY(!pin->isVisible());
    auto* canvas = editor.canvas();
    canvas->setTool(ToolKind::Text);
    canvas->handleMousePress(canvas->imageToWidgetForTest({22, 18}),
                             Qt::LeftButton);
    auto* line = canvas->findChild<QLineEdit*>();
    QVERIFY(line && canvas->isEditingText());
    line->setText(QStringLiteral("正在编辑 "));
    QTest::keyClicks(line, "123");
    QTest::keyClick(line, Qt::Key_Return, Qt::ControlModifier);
    QCOMPARE(applied.size(), 1);
    QVERIFY(!editor.isVisible());
    const auto result = qvariant_cast<LayeredImage>(applied.at(0).at(0));
    QCOMPARE(result.layers.count(), 3);
    QCOMPARE(result.layers.at(2).text, QStringLiteral("正在编辑 123"));
    QVERIFY(!result.layers.at(1).visible);
    QVERIFY(result.layers.canUndo());
    QCOMPARE(before.layers.count(), 2);
    QVERIFY(!editor.hasUnsavedChanges());
  }

  void pendingMaskBlocksDelivery_data() {
    QTest::addColumn<QString>("tool");
    QTest::newRow("mosaic") << QStringLiteral("0");
    QTest::newRow("blur") << QStringLiteral("9");
  }

  void pendingMaskBlocksDelivery() {
    QFETCH(QString, tool);
    if (QGuiApplication::platformName() != QLatin1String("offscreen")) {
      QSKIP("Clipboard checks require the isolated offscreen platform");
    }
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto path    = qgetenv("PATH");
    const auto restore = qScopeGuard([path] { qputenv("PATH", path); });
    qputenv("PATH", dir.path().toUtf8());  // Do not invoke desktop wl-copy
    auto*         clipboard = QGuiApplication::clipboard();
    const QString sentinel  = QStringLiteral("unchanged");
    clipboard->setText(sentinel);

    QImage base(180, 112, QImage::Format_ARGB32);
    for (int y = 0; y < base.height(); ++y) {
      for (int x = 0; x < base.width(); ++x) {
        base.setPixelColor(x, y, x % 2 ? Qt::black : Qt::white);
      }
    }
    EditorWindow editor(base);
    editor.setAttribute(Qt::WA_DeleteOnClose, false);
    editor.show();
    editor.activateWindow();
    QCoreApplication::processEvents();
    const auto png     = dir.filePath(QStringLiteral("existing.png"));
    const auto project = dir.filePath(QStringLiteral("existing.pinpix"));
    QVERIFY(editor.exportImageFile(png));
    QVERIFY(editor.saveProjectFile(project));
    const auto oldPng     = readFile(png);
    const auto oldProject = readFile(project);
    auto*      canvas     = editor.canvas();
    auto*      mask       = shortcut(editor, tool);
    auto*      arrow      = shortcut(editor, QStringLiteral("2"));
    auto* status = editor.findChild<QLabel*>(QStringLiteral("editorStatus"));
    QVERIFY(mask && arrow && status);
    mask->trigger();
    QVERIFY(isRegionEffect(canvas->tool()));
    QSignalSpy saved(&editor, &EditorWindow::savedTo);
    QSignalSpy copied(&editor, &EditorWindow::copiedToClipboard);
    QSignalSpy pins(&editor, &EditorWindow::pinRequested);
    QSignalSpy applied(&editor, &EditorWindow::applied);
    // Close any stray file/print dialog during regression runs so tests fail
    // with assertions rather than hanging.
    int    dialogs = 0;
    QTimer watchdog;
    connect(&watchdog, &QTimer::timeout, &editor, [&] {
      if (auto* dialog
          = qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
        ++dialogs;
        dialog->reject();
      }
    });
    watchdog.start(10);

    const auto start = canvas->imageToWidgetForTest({20, 24});
    const auto end   = canvas->imageToWidgetForTest({140, 96});
    QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, start.toPoint());
    QVERIFY(canvas->isGestureActive());
    canvas->handleMouseMove(end);
    QTest::keyClick(canvas, Qt::Key_C, Qt::ControlModifier);
    QVERIFY(status->text().contains(QStringLiteral("Release")));
    QVERIFY(status->text().contains(QStringLiteral("Esc")));
    QTest::keyClick(canvas, Qt::Key_T, Qt::ControlModifier);
    for (const auto& key :
         {"Ctrl+S", "Ctrl+Shift+S", "Ctrl+Alt+S", "Ctrl+P", "Ctrl+O"}) {
      auto* action = shortcut(editor, QString::fromLatin1(key));
      QVERIFY(action);
      action->trigger();
    }
    arrow->trigger();
    QVERIFY(mask->isChecked());
    QVERIFY(!arrow->isChecked());
    QVERIFY(isRegionEffect(canvas->tool()));
    editor.setApplyEnabled(true);
    QTest::keyClick(canvas, Qt::Key_Return, Qt::ControlModifier);
    QVERIFY(!editor.close());
    QVERIFY(editor.isVisible());
    QVERIFY(canvas->isGestureActive());
    QCOMPARE(canvas->document().count(), 0);
    QVERIFY(!editor.hasUnsavedChanges());
    QString error;
    QVERIFY(!editor.exportImageFile(png, &error));
    QVERIFY(error.contains(QStringLiteral("Release")));
    QVERIFY(!editor.saveProjectFile(project, &error));
    QVERIFY(!editor.openProjectFile(project, &error));
    QVERIFY(error.contains(QStringLiteral("Release")));
    QVERIFY(editor.saveToDefaultPath().isEmpty());
    QCOMPARE(readFile(png), oldPng);
    QCOMPARE(readFile(project), oldProject);
    QCOMPARE(clipboard->text(), sentinel);
    QCOMPARE(dialogs, 0);
    QCOMPARE(copied.count() + saved.count() + pins.count() + applied.count(),
             0);

    QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, end.toPoint());
    QVERIFY(!canvas->isGestureActive());
    QCOMPARE(canvas->document().count(), 1);
    QVERIFY(editor.hasUnsavedChanges());
    QCOMPARE(copied.count() + saved.count() + pins.count() + applied.count(),
             0);
    const auto expected = canvas->renderedImage();
    QVERIFY(expected.pixel(80, 60) != base.pixel(80, 60));
    QTest::keyClick(canvas, Qt::Key_C, Qt::ControlModifier);
    QCOMPARE(copied.count(), 1);
    QCOMPARE(clipboard->image().convertToFormat(QImage::Format_ARGB32),
             expected);
    QCOMPARE(editor.saveToDefaultPath(), png);
    QCOMPARE(QImage(png).convertToFormat(QImage::Format_ARGB32), expected);
    QVERIFY(editor.saveProjectFile(project));
    LayeredImage reopened;
    QVERIFY(loadProject(project, &reopened));
    QCOMPARE(reopened.render(), expected);
    editor.setApplyEnabled(false);
    QTest::keyClick(canvas, Qt::Key_T, Qt::ControlModifier);
    QCOMPARE(pins.count(), 1);
    QCOMPARE(qvariant_cast<LayeredImage>(pins.first().first()).render(),
             expected);
    editor.setApplyEnabled(true);
    QTest::keyClick(canvas, Qt::Key_Return, Qt::ControlModifier);
    QCOMPARE(applied.count(), 1);
    QCOMPARE(qvariant_cast<LayeredImage>(applied.first().first()).render(),
             expected);
  }

  void compactWindowAndShortcuts() {
    EditorWindow editor(example(), {});
    editor.resize(760, 440);
    editor.show();
    QCoreApplication::processEvents();
    auto* panel = editor.findChild<LayerPanel*>();
    QVERIFY(panel && panel->isVisible());
    QVERIFY(panel->width() > 0);
    QVERIFY(editor.canvas()->width() > 240);
    QVERIFY(editor.width() <= 760);
    auto* toggle = shortcut(editor, QStringLiteral("F7"));
    QVERIFY(toggle);
    toggle->trigger();
    QVERIFY(!panel->isVisible());
    toggle->trigger();
    QVERIFY(panel->isVisible());
    for (int i = 0; i < 10; ++i) {
      QVERIFY(shortcut(editor, QString::number(i)));
    }
    QVERIFY(shortcut(editor, QStringLiteral("Ctrl+O")));
    QVERIFY(shortcut(editor, QStringLiteral("Ctrl+S")));
    QVERIFY(shortcut(editor, QStringLiteral("Ctrl+Shift+S")));
    QVERIFY(shortcut(editor, QStringLiteral("Ctrl+P")));
    QVERIFY(shortcut(editor, QStringLiteral("Ctrl+C")));
    QVERIFY(shortcut(editor, QStringLiteral("Ctrl+D")));
  }
};

QTEST_MAIN(TestLayerEditor)
#include "TestLayerEditor.moc"
