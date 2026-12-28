#include "app/CaptureHistory.h"

#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QListWidget>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QtTest>

using namespace pinpix;

namespace {

QImage sample(int value, int width = 4) {
  QImage image(width, 4, QImage::Format_ARGB32);
  image.fill(qRgb(value, 120, 210));
  return image;
}

LayeredImage annotated() {
  LayeredImage result;
  result.base = QImage(24, 16, QImage::Format_ARGB32);
  result.base.fill(Qt::blue);
  result.scale = 1.25;
  Annotation mark;
  mark.points  = {{2, 2}, {14, 10}};
  mark.color   = Qt::red;
  mark.width   = 2;
  mark.filled  = true;
  mark.locked  = true;
  mark.opacity = 0.75;
  result.layers.add(mark);
  return result;
}

QDialog* browser() {
  for (auto* widget : QApplication::topLevelWidgets()) {
    if (widget->objectName() == QStringLiteral("captureHistoryBrowser")) {
      return qobject_cast<QDialog*>(widget);
    }
  }
  return nullptr;
}

}  // namespace

class TestCaptureHistory : public QObject {
  Q_OBJECT

private slots:
  void emptyAndLifetime() {
    QPointer<QDialog> dialog;
    {
      CaptureHistory history;
      history.add(QImage());
      QVERIFY(!browser());
      history.showBrowser();
      dialog = browser();
      QVERIFY(dialog);
      const auto* list = dialog->findChild<QListWidget*>();
      QVERIFY(list);
      QCOMPARE(list->count(), 0);
      const auto buttons = dialog->findChildren<QPushButton*>();
      QCOMPARE(buttons.size(), 6);
      for (auto* button : buttons) { QVERIFY(!button->isEnabled()); }
      history.showBrowser();
      QCOMPARE(browser(), dialog.data());
      history.add(sample(1));
      QCOMPARE(list->count(), 1);
      QVERIFY(!list->item(0)->icon().isNull());
      for (auto* button : buttons) { QVERIFY(button->isEnabled()); }
    }
    QVERIFY(dialog.isNull());
  }

  void independentSnapshotAndActions() {
    CaptureHistory history;
    QSignalSpy     copy(&history, &CaptureHistory::copyRequested);
    QSignalSpy     save(&history, &CaptureHistory::saveRequested);
    QSignalSpy     edit(&history, &CaptureHistory::editRequested);
    QSignalSpy     pin(&history, &CaptureHistory::pinRequested);
    QImage         original = sample(7);
    QImage         borrowed(original.bits(), 4, 4, original.format());
    history.add(borrowed);
    original.fill(Qt::red);
    history.add(sample(8));
    history.showBrowser();
    auto* dialog = browser();
    QVERIFY(dialog);
    auto* list = dialog->findChild<QListWidget*>();
    QVERIFY(list);
    QCOMPARE(list->currentRow(), 0);
    auto* copyButton
        = dialog->findChild<QPushButton*>(QStringLiteral("copyCapture"));
    auto* saveButton
        = dialog->findChild<QPushButton*>(QStringLiteral("saveCapture"));
    auto* editButton
        = dialog->findChild<QPushButton*>(QStringLiteral("editCapture"));
    auto* pinButton
        = dialog->findChild<QPushButton*>(QStringLiteral("pinCapture"));
    QVERIFY(copyButton && saveButton && editButton && pinButton);
    copyButton->click();
    QCOMPARE(copy.count(), 1);
    QCOMPARE(qvariant_cast<QImage>(copy.first().first()), sample(8));
    list->setCurrentRow(1);
    saveButton->click();
    QCOMPARE(save.count(), 1);
    QCOMPARE(qvariant_cast<QImage>(save.first().first()), sample(7));
    editButton->click();
    QCOMPARE(edit.count(), 1);
    QCOMPARE(qvariant_cast<QImage>(edit.first().first()), sample(7));
    QVERIFY(!dialog->isVisible());
    history.add(sample(9));
    history.showBrowser();
    QCOMPARE(list->count(), 3);
    pinButton->click();
    QCOMPARE(pin.count(), 1);
    QCOMPARE(qvariant_cast<QImage>(pin.first().first()), sample(9));
    QVERIFY(!dialog->isVisible());
  }

  void layeredActionsPreserveVersions() {
    CaptureHistory history;
    QSignalSpy     copy(&history, &CaptureHistory::copyRequested);
    QSignalSpy     save(&history, &CaptureHistory::saveRequested);
    QSignalSpy     edit(&history, &CaptureHistory::editRequested);
    QSignalSpy     pin(&history, &CaptureHistory::pinRequested);
    QSignalSpy     editLayers(&history, &CaptureHistory::editLayersRequested);
    QSignalSpy     pinLayers(&history, &CaptureHistory::pinLayersRequested);
    auto           content = annotated();
    content.layers.setVisible(0, false);
    QVERIFY(content.layers.undo());
    const QImage expected = content.render();
    QVERIFY(expected != content.base);
    QImage source = content.base;
    QImage flat   = expected;
    content.base  = QImage(source.bits(),
                           source.width(),
                           source.height(),
                           source.format());
    history.addLayered(
        content,
        QImage(flat.bits(), flat.width(), flat.height(), flat.format()));
    source.fill(Qt::yellow);
    flat.fill(Qt::yellow);
    content.layers.clear();
    history.showBrowser();
    auto* dialog = browser();
    QVERIFY(dialog);
    auto* list = dialog->findChild<QListWidget*>();
    auto* copyButton
        = dialog->findChild<QPushButton*>(QStringLiteral("copyCapture"));
    auto* saveButton
        = dialog->findChild<QPushButton*>(QStringLiteral("saveCapture"));
    auto* editButton
        = dialog->findChild<QPushButton*>(QStringLiteral("editCapture"));
    QVERIFY(list && copyButton && saveButton && editButton);
    QCOMPARE(list->count(), 1);
    QVERIFY(list->item(0)->text().contains(QStringLiteral("Editable")));
    copyButton->click();
    saveButton->click();
    QCOMPARE(copy.count(), 1);
    QCOMPARE(save.count(), 1);
    QCOMPARE(qvariant_cast<QImage>(copy.first().first()), expected);
    QCOMPARE(qvariant_cast<QImage>(save.first().first()), expected);
    editButton->click();
    QCOMPARE(edit.count(), 0);
    QCOMPARE(editLayers.count(), 1);
    auto restored = qvariant_cast<LayeredImage>(editLayers.first().first());
    QCOMPARE(restored.scale, 1.25);
    QCOMPARE(restored.layers.count(), 1);
    QVERIFY(restored.layers.at(0) == annotated().layers.at(0));
    QCOMPARE(restored.render(), expected);
    QVERIFY(restored.layers.canUndo());
    QVERIFY(restored.layers.redo());
    QVERIFY(!restored.layers.at(0).visible);
    QVERIFY(!dialog->isVisible());

    history.showBrowser();
    const QPoint center = list->visualItemRect(list->item(0)).center();
    QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier, center);
    QTest::mouseDClick(list->viewport(),
                       Qt::LeftButton,
                       Qt::NoModifier,
                       center);
    QCOMPARE(pin.count(), 0);
    QCOMPARE(pinLayers.count(), 1);
    const auto pinned = qvariant_cast<LayeredImage>(pinLayers.first().first());
    QCOMPARE(pinned.render(), expected);
    QVERIFY(pinned.layers.canRedo());
    QVERIFY(!dialog->isVisible());
  }

  void reclaimPreviewBeforeDroppingLayers() {
    const auto     content = annotated();
    const auto     flat    = content.render();
    CaptureHistory history(nullptr,
                           content.estimatedBytes() + flat.sizeInBytes());
    QSignalSpy     copy(&history, &CaptureHistory::copyRequested);
    QSignalSpy     edit(&history, &CaptureHistory::editRequested);
    QSignalSpy     editLayers(&history, &CaptureHistory::editLayersRequested);
    history.addLayered(content, flat);
    history.showBrowser();
    auto* dialog = browser();
    QVERIFY(dialog);
    auto* list = dialog->findChild<QListWidget*>();
    auto* mode = dialog->findChild<QComboBox*>();
    auto* copyButton
        = dialog->findChild<QPushButton*>(QStringLiteral("copyCapture"));
    auto* editButton
        = dialog->findChild<QPushButton*>(QStringLiteral("editCapture"));
    QVERIFY(list && mode && copyButton && editButton);
    history.add(sample(23));  // Fits only after evicting the preview cache.
    QCOMPARE(list->count(), 2);
    list->setCurrentRow(1);
    copyButton->click();
    QCOMPARE(copy.count(), 1);
    QCOMPARE(qvariant_cast<QImage>(copy.first().first()), flat);
    mode->setCurrentIndex(2);
    list->item(1)->setSelected(true);
    list->item(0)->setSelected(true);
    editButton->click();
    QCOMPARE(editLayers.count(), 0);
    QCOMPARE(edit.count(), 1);
    const auto joined = qvariant_cast<QImage>(edit.first().first());
    QCOMPARE(joined.size(), QSize(28, 16));
    QCOMPARE(joined.copy(flat.rect()), flat);
    QCOMPARE(qRed(joined.pixel(24, 0)), 23);
    history.showBrowser();
    list->setCurrentRow(1);
    editButton->click();
    QCOMPARE(editLayers.count(), 1);
    QCOMPARE(qvariant_cast<LayeredImage>(editLayers.first().first()).render(),
             flat);
  }

  void orientationAndFlatSignalRouting() {
    LayeredImage rotated = LayeredImage::flat(sample(17, 7));
    QVERIFY(rotated.reorient(QTransform().rotate(90)));
    CaptureHistory history(nullptr, rotated.estimatedBytes());
    QSignalSpy     copy(&history, &CaptureHistory::copyRequested);
    QSignalSpy     pin(&history, &CaptureHistory::pinRequested);
    QSignalSpy     pinLayers(&history, &CaptureHistory::pinLayersRequested);
    history.addLayered(
        rotated,
        {});  // No cached preview available; composite on demand.
    history.showBrowser();
    auto* dialog = browser();
    QVERIFY(dialog);
    auto* copyButton
        = dialog->findChild<QPushButton*>(QStringLiteral("copyCapture"));
    auto* pinButton
        = dialog->findChild<QPushButton*>(QStringLiteral("pinCapture"));
    QVERIFY(copyButton && pinButton);
    copyButton->click();
    QCOMPARE(copy.count(), 1);
    QCOMPARE(qvariant_cast<QImage>(copy.first().first()).size(), QSize(4, 7));
    pinButton->click();
    QCOMPARE(pinLayers.count(), 1);
    QCOMPARE(pin.count(), 0);
    QCOMPARE(qvariant_cast<LayeredImage>(pinLayers.first().first()).orientation,
             rotated.orientation);
    const QImage plain = sample(9);
    history.addLayered(LayeredImage::flat(plain), plain);
    history.showBrowser();
    pinButton->click();
    QCOMPARE(pinLayers.count(), 1);
    QCOMPARE(pin.count(), 1);
    QCOMPARE(qvariant_cast<QImage>(pin.first().first()), plain);
  }

  void sharedPreviewAndRedoOnlyDocument() {
    auto content = annotated();
    QVERIFY(content.layers.undo());
    QCOMPARE(content.layers.count(), 0);
    const QImage   plain = sample(8);
    CaptureHistory history(nullptr,
                           content.estimatedBytes() + plain.sizeInBytes());
    QSignalSpy     editLayers(&history, &CaptureHistory::editLayersRequested);
    history.add(plain);
    history.addLayered(content, content.base);
    history.showBrowser();
    auto* dialog = browser();
    QVERIFY(dialog);
    auto* list = dialog->findChild<QListWidget*>();
    auto* editButton
        = dialog->findChild<QPushButton*>(QStringLiteral("editCapture"));
    QVERIFY(list && editButton);
    QCOMPARE(list->count(), 2);
    editButton->click();
    QCOMPARE(editLayers.count(), 1);
    auto restored = qvariant_cast<LayeredImage>(editLayers.first().first());
    QVERIFY(restored.layers.redo());
    QCOMPARE(restored.render(), annotated().render());
  }

  void aliasedBaseAndClearLayeredHistory() {
    const auto     content = annotated();
    const auto     plain   = sample(12);
    CaptureHistory history(nullptr,
                           content.estimatedBytes() + plain.sizeInBytes());
    QSignalSpy     copy(&history, &CaptureHistory::copyRequested);
    history.add(plain);
    history.addLayered(content,
                       content.base);  // Must not return the raw base image as
                                       // preview when visible layers exist.
    history.showBrowser();
    auto* dialog = browser();
    QVERIFY(dialog);
    auto* list = dialog->findChild<QListWidget*>();
    auto* clear
        = dialog->findChild<QPushButton*>(QStringLiteral("clearHistory"));
    auto* copyButton
        = dialog->findChild<QPushButton*>(QStringLiteral("copyCapture"));
    auto* mode = dialog->findChild<QComboBox*>();
    QVERIFY(list && clear && copyButton && mode);
    QCOMPARE(list->count(), 2);
    copyButton->click();
    QCOMPARE(copy.count(), 1);
    QCOMPARE(qvariant_cast<QImage>(copy.first().first()), content.render());
    mode->setCurrentIndex(1);
    list->selectAll();
    clear->click();
    auto* box = dialog->findChild<QMessageBox*>();
    QVERIFY(box);
    QVERIFY(box->text().contains(QStringLiteral("latest result")));
    QVERIFY(box->text().contains(QStringLiteral("active pins")));
    for (auto* button : box->buttons()) {
      if (box->buttonRole(button) == QMessageBox::DestructiveRole) {
        button->click();
        break;
      }
    }
    QCOMPARE(list->count(), 0);
    QCOMPARE(mode->currentIndex(), 0);
    QVERIFY(!copyButton->isEnabled());
    history.addLayered(content, {});
    history.add(plain);
    QCOMPARE(list->count(), 2);
    copyButton->click();
    QCOMPARE(copy.count(), 2);
    QCOMPARE(qvariant_cast<QImage>(copy.last().first()), plain);
  }

  void joinInClickOrderAndEdit() {
    CaptureHistory history;
    QSignalSpy     copied(&history, &CaptureHistory::copyRequested);
    QSignalSpy     edited(&history, &CaptureHistory::editRequested);
    QImage         narrow = sample(1, 2);
    narrow.setDevicePixelRatio(2);
    narrow.setPixel(1, 3, qRgba(200, 100, 60, 128));
    history.add(narrow);
    history.add(sample(2));
    history.add(sample(3));
    history.showBrowser();
    auto* dialog = browser();
    QVERIFY(dialog);
    auto* list = dialog->findChild<QListWidget*>();
    auto* mode = dialog->findChild<QComboBox*>(QStringLiteral("historyMode"));
    auto* copy = dialog->findChild<QPushButton*>(QStringLiteral("copyCapture"));
    auto* edit = dialog->findChild<QPushButton*>(QStringLiteral("editCapture"));
    auto* remove
        = dialog->findChild<QPushButton*>(QStringLiteral("deleteCapture"));
    QVERIFY(list && mode && copy && edit && remove);
    mode->setCurrentIndex(1);
    QVERIFY(list->selectedItems().isEmpty());
    auto clickRow = [list](int row) {
      QTest::mouseClick(list->viewport(),
                        Qt::LeftButton,
                        Qt::NoModifier,
                        list->visualItemRect(list->item(row)).center());
    };
    clickRow(2);
    QVERIFY(!copy->isEnabled());
    clickRow(0);
    clickRow(1);
    QVERIFY(list->item(2)->text().contains(QStringLiteral("[1]")));
    QVERIFY(list->item(0)->text().contains(QStringLiteral("[2]")));
    QVERIFY(!remove->isEnabled());
    copy->click();
    QCOMPARE(copied.count(), 1);
    const auto vertical = qvariant_cast<QImage>(copied.first().first());
    QCOMPARE(vertical.size(), QSize(4, 12));
    QCOMPARE(vertical.pixel(1, 3), narrow.pixel(1, 3));
    QCOMPARE(qAlpha(vertical.pixel(2, 3)), 0);
    QCOMPARE(qRed(vertical.pixel(0, 4)), 3);
    QCOMPARE(qRed(vertical.pixel(0, 8)), 2);
    QVERIFY(dialog->isVisible());

    // Re-selecting moves the item to the end; toggling direction preserves
    // order.
    clickRow(0);
    clickRow(0);
    mode->setCurrentIndex(2);
    edit->click();
    QCOMPARE(edited.count(), 1);
    const auto horizontal = qvariant_cast<QImage>(edited.first().first());
    QCOMPARE(horizontal.size(), QSize(10, 4));
    QCOMPARE(horizontal.pixel(1, 3), narrow.pixel(1, 3));
    QCOMPARE(qRed(horizontal.pixel(2, 0)), 2);
    QCOMPARE(qRed(horizontal.pixel(6, 0)), 3);
    QVERIFY(!dialog->isVisible());
    history.showBrowser();
    QCOMPARE(mode->currentIndex(), 0);
    QCOMPARE(list->count(), 3);
    QCOMPARE(list->selectedItems().size(), 1);
    QVERIFY(remove->isEnabled());
  }

  void joinBudgetAndEviction() {
    CaptureHistory history(nullptr, 128);
    QSignalSpy     copied(&history, &CaptureHistory::copyRequested);
    history.add(sample(1, 2));
    history.add(sample(2, 6));
    history.showBrowser();
    auto* dialog = browser();
    QVERIFY(dialog);
    auto* list = dialog->findChild<QListWidget*>();
    auto* mode = dialog->findChild<QComboBox*>();
    auto* copy = dialog->findChild<QPushButton*>(QStringLiteral("copyCapture"));
    QVERIFY(list && mode && copy);
    mode->setCurrentIndex(1);
    list->item(1)->setSelected(true);
    list->item(0)->setSelected(true);
    QVERIFY(!copy->isEnabled());  // 6 × 8 × 4 > 128
    mode->setCurrentIndex(2);
    copy->click();  // 8 × 4 × 4 = 128
    QCOMPARE(copied.count(), 1);
    history.add(sample(3, 2));  // Oldest selected image is evicted; new image
                                // should not be auto-selected
    QCOMPARE(list->selectedItems().size(), 1);
    QVERIFY(!copy->isEnabled());
    list->item(0)->setSelected(true);
    copy->click();
    QCOMPARE(copied.count(), 2);
    const auto result = qvariant_cast<QImage>(copied.last().first());
    QCOMPARE(result.size(), QSize(8, 4));
    QCOMPARE(qRed(result.pixel(0, 0)), 2);
    QCOMPARE(qRed(result.pixel(6, 0)), 3);
    mode->setCurrentIndex(0);
    QCOMPARE(list->selectedItems().size(), 1);
  }

  void joinRasterLimit() {
    CaptureHistory history;
    history.add(sample(1, 16384));
    history.add(sample(2, 16384));
    history.showBrowser();
    auto* dialog = browser();
    QVERIFY(dialog);
    auto* list = dialog->findChild<QListWidget*>();
    auto* mode = dialog->findChild<QComboBox*>();
    auto* copy = dialog->findChild<QPushButton*>(QStringLiteral("copyCapture"));
    QVERIFY(list && mode && copy);
    mode->setCurrentIndex(2);
    list->selectAll();
    QVERIFY(!copy->isEnabled());
    mode->setCurrentIndex(1);
    QVERIFY(copy->isEnabled());
  }

  void limitsAndRemoval() {
    // Each 4x4 ARGB32 image is 64 bytes; use a tight budget to exercise real
    // eviction.
    CaptureHistory history(nullptr, 128);
    QSignalSpy     spy(&history, &CaptureHistory::copyRequested);
    history.add(sample(1));
    history.add(sample(2));
    history.showBrowser();
    auto* dialog = browser();
    QVERIFY(dialog);
    auto* list = dialog->findChild<QListWidget*>();
    auto* copy = dialog->findChild<QPushButton*>(QStringLiteral("copyCapture"));
    auto* remove
        = dialog->findChild<QPushButton*>(QStringLiteral("deleteCapture"));
    QVERIFY(list && copy && remove);
    QCOMPARE(list->count(), 2);
    history.add(sample(3));
    history.add(
        sample(4, 9));  // Oversized single entry must not wipe existing history
    QCOMPARE(list->count(), 2);
    list->setCurrentRow(1);
    copy->click();
    QCOMPARE(spy.count(), 1);
    QCOMPARE(qvariant_cast<QImage>(spy.first().first()), sample(2));
    remove->click();
    QCOMPARE(list->currentRow(), 0);
    history.add(sample(5));
    QCOMPARE(list->count(), 2);
    history.add(
        sample(6, 8));  // Fills budget exactly, evicting two entries at once
    QCOMPARE(list->count(), 1);
    copy->click();
    QCOMPARE(spy.count(), 2);
    QCOMPARE(qvariant_cast<QImage>(spy.last().first()), sample(6, 8));
    remove->click();
    QCOMPARE(list->count(), 0);
    QVERIFY(!copy->isEnabled());
  }

  void countAndKeyboard() {
    CaptureHistory history;
    QSignalSpy     copied(&history, &CaptureHistory::copyRequested);
    QSignalSpy     pinned(&history, &CaptureHistory::pinRequested);
    for (int i = 0; i < 35; ++i) { history.add(sample(i)); }
    history.showBrowser();
    auto* dialog = browser();
    QVERIFY(dialog);
    auto* list = dialog->findChild<QListWidget*>();
    QVERIFY(list);
    QCOMPARE(list->count(), 30);
    list->setFocus();
    QTRY_VERIFY(list->hasFocus());
    QTest::keyClick(list, Qt::Key_End);
    QCOMPARE(list->currentRow(), 29);
    QTest::keyClick(list, Qt::Key_C, Qt::ControlModifier);
    QTRY_COMPARE(copied.count(), 1);
    QCOMPARE(qvariant_cast<QImage>(copied.first().first()), sample(5));
    QTest::keyClick(list, Qt::Key_Delete);
    QTRY_COMPARE(list->count(), 29);
    QTest::keyClick(list, Qt::Key_Return);
    QTRY_COMPARE(pinned.count(), 1);
    QCOMPARE(qvariant_cast<QImage>(pinned.first().first()), sample(6));
    history.showBrowser();
    QTest::keyClick(dialog, Qt::Key_Escape);
    QVERIFY(!dialog->isVisible());
  }

  void confirmBeforeClearing() {
    CaptureHistory history(nullptr, 128);
    history.add(sample(1));
    history.add(sample(2));
    history.showBrowser();
    auto* dialog = browser();
    QVERIFY(dialog);
    auto* list = dialog->findChild<QListWidget*>();
    auto* clear
        = dialog->findChild<QPushButton*>(QStringLiteral("clearHistory"));
    QVERIFY(list && clear);
    clear->click();
    QPointer<QMessageBox> box = dialog->findChild<QMessageBox*>();
    QVERIFY(box && box->defaultButton());
    box->defaultButton()->click();
    QTRY_VERIFY(box.isNull());
    QCOMPARE(list->count(), 2);
    clear->click();
    box = dialog->findChild<QMessageBox*>();
    QVERIFY(box);
    history.add(sample(
        3));  // Pending confirmation is invalidated if a new capture arrives
    QTRY_VERIFY(box.isNull());
    QCOMPARE(list->count(), 2);
    clear->click();
    box = dialog->findChild<QMessageBox*>();
    QVERIFY(box);
    for (auto* button : box->buttons()) {
      if (box->buttonRole(button) == QMessageBox::DestructiveRole) {
        button->click();
        break;
      }
    }
    QCOMPARE(list->count(), 0);
    QVERIFY(!clear->isEnabled());
    history.add(sample(4, 8));
    QCOMPARE(list->count(), 1);
  }
};

QTEST_MAIN(TestCaptureHistory)
#include "TestCaptureHistory.moc"
