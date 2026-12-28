#include "editor/AnnotationCanvas.h"
#include "pin/PinTools.h"

#include <QAbstractButton>
#include <QLineEdit>
#include <QRegion>
#include <QtTest>

using namespace pinpix;

namespace {

struct Fixture {
  QWidget          surface;
  AnnotationCanvas canvas{&surface};
  PinTools         tools{&canvas, &surface};

  Fixture() {
    surface.resize(960, 640);
    canvas.setEmbedded(true);
    canvas.setGeometry(260, 130, 360, 240);
    QImage image(canvas.size(), QImage::Format_ARGB32);
    image.fill(Qt::white);
    canvas.setImage(image);
    tools.place(canvas.geometry(), surface.rect());
  }

  QAbstractButton* button(const QString& name) {
    return tools.findChild<QAbstractButton*>(name);
  }

  void click(const QString& name) {
    auto* target = button(name);
    QVERIFY2(target, qPrintable(name));
    QVERIFY2(target->isEnabled(), qPrintable(name));
    QTest::mouseClick(target, Qt::LeftButton);
  }
};

}  // namespace

class TestPinTools : public QObject {
  Q_OBJECT

private slots:
  void positionsAndReflow() {
    Fixture     f;
    auto&       tools = f.tools;
    const QRect surface(45, 30, 900, 600);
    QSignalSpy  changes(&tools, &PinTools::geometryChanged);
    const QRect high(50, 50, 230, 190);
    tools.place(high, surface);
    QVERIFY(tools.y() > high.bottom());
    QVERIFY(surface.contains(tools.geometry()));
    const int wideHeight = tools.height();
    tools.place(high, surface);
    QCOMPARE(changes.count(), 1);

    const QRect low(720, 420, 220, 200);
    tools.place(low, surface);
    QVERIFY(tools.geometry().bottom() < low.top());
    QVERIFY(surface.contains(tools.geometry()));
    const QRect tall(45, 30, 550, 600);
    tools.place(tall, surface);
    QVERIFY(tools.x() > tall.right());
    QVERIFY(tools.height() > wideHeight);
    QVERIFY(surface.contains(tools.geometry()));
    QCOMPARE(changes.count(), 3);

    const auto buttons = tools.findChildren<QAbstractButton*>();
    QCOMPARE(buttons.size(), 28);
    for (const QSize size : {QSize(1920, 1080),
                             QSize(580, 320),
                             QSize(320, 480),
                             QSize(200, 360),
                             QSize(160, 240),
                             QSize(1300, 60)}) {
      const QRect bounds(QPoint(20, 7), size);
      tools.place(bounds, bounds);
      QVERIFY(bounds.contains(tools.geometry()));
      QRegion occupied;
      for (auto* button : buttons) {
        QVERIFY(tools.rect().contains(button->geometry()));
        QVERIFY(!occupied.intersects(button->geometry()));
        occupied += button->geometry();
        QVERIFY(!button->isWindow());
        QCOMPARE(button->focusPolicy(), Qt::NoFocus);
        QVERIFY(!button->accessibleName().isEmpty());
        QVERIFY(!button->accessibleDescription().isEmpty());
      }
    }
  }

  void draggableAndClamped() {
    Fixture     f;
    const QRect bounds(25, 15, 880, 610);
    f.tools.place(f.canvas.geometry(), bounds);
    QSignalSpy   changes(&f.tools, &PinTools::geometryChanged);
    const QPoint grip(12, f.tools.height() / 2);
    QVERIFY(!f.tools.childAt(grip));
    QTest::mousePress(&f.tools, Qt::LeftButton, Qt::NoModifier, grip);
    const auto moveTo = [&](const QPoint& pos) {
      const QPoint global = f.surface.mapToGlobal(pos);
      QMouseEvent  move(QEvent::MouseMove,
                        f.tools.mapFromGlobal(global),
                        global,
                        Qt::NoButton,
                        Qt::LeftButton,
                        Qt::NoModifier);
      QCoreApplication::sendEvent(&f.tools, &move);
    };
    moveTo(QPoint(-300, -300));
    QCOMPARE(f.tools.pos(), bounds.topLeft());
    moveTo(QPoint(3000, 3000));
    QCOMPARE(f.tools.geometry().bottomRight(), bounds.bottomRight());
    QTest::mouseRelease(&f.tools, Qt::LeftButton, Qt::NoModifier, grip);
    moveTo(bounds.topLeft());
    f.tools.place(f.canvas.geometry(), bounds);
    QCOMPARE(f.tools.geometry().bottomRight(), bounds.bottomRight());
    QCOMPARE(changes.count(), 2);
  }

  void toolOrderAndChoice() {
    Fixture                        f;
    const std::array<ToolKind, 10> expected{ToolKind::Select,
                                            ToolKind::Rectangle,
                                            ToolKind::Ellipse,
                                            ToolKind::Arrow,
                                            ToolKind::Pen,
                                            ToolKind::Highlight,
                                            ToolKind::Text,
                                            ToolKind::Number,
                                            ToolKind::Mosaic,
                                            ToolKind::Blur};
    for (int i = 0; i < int(expected.size()); ++i) {
      const auto key  = QString::number((i + 1) % 10);
      const auto name = QStringLiteral("tool") + key;
      f.click(name);
      QCOMPARE(f.canvas.tool(), expected[i]);
      QVERIFY(f.button(name)->isChecked());
      QCOMPARE(f.button(name)->accessibleDescription(), key);
      f.tools.chooseTool(expected[(i + 1) % expected.size()]);
      QVERIFY(!f.button(name)->isChecked());
    }
    QCOMPARE(f.canvas.document().count(), 0);
  }

  void styleHistoryAndLock() {
    Fixture     f;
    const auto& doc = f.canvas.document();
    QVERIFY(!f.button(QStringLiteral("undo"))->isEnabled());
    QVERIFY(!f.button(QStringLiteral("redo"))->isEnabled());
    QVERIFY(!f.button(QStringLiteral("delete"))->isEnabled());
    f.click(QStringLiteral("color#3daeff"));
    f.click(QStringLiteral("width6"));
    f.tools.chooseTool(ToolKind::Arrow);
    f.canvas.handleMousePress(QPointF(30, 40), Qt::LeftButton);
    f.canvas.handleMouseRelease(QPointF(110, 120), Qt::LeftButton);
    QCOMPARE(doc.count(), 1);
    QCOMPARE(doc.at(0).color, QColor(61, 174, 255));
    QCOMPARE(doc.at(0).width, 6);
    f.canvas.selectAnnotation(0);
    f.click(QStringLiteral("width10"));
    QCOMPARE(doc.at(0).width, 10);
    f.click(QStringLiteral("undo"));
    QCOMPARE(doc.at(0).width, 6);
    QVERIFY(f.button(QStringLiteral("width6"))->isChecked());
    f.click(QStringLiteral("redo"));
    QCOMPARE(doc.at(0).width, 10);
    f.canvas.setSelectedLocked(true);
    QVERIFY(!f.button(QStringLiteral("delete"))->isEnabled());
    f.canvas.setSelectedLocked(false);
    f.click(QStringLiteral("delete"));
    QCOMPARE(doc.count(), 0);
    f.click(QStringLiteral("undo"));
    QCOMPARE(doc.count(), 1);
  }

  void stylePreservesDraftAndToolCommitsOnce() {
    Fixture f;
    f.surface.show();
    QCoreApplication::processEvents();
    f.click(QStringLiteral("tool7"));
    QCOMPARE(f.button(QStringLiteral("width6"))->accessibleDescription(),
             QStringLiteral("24 px"));
    f.canvas.handleMousePress(QPointF(45, 70), Qt::LeftButton);
    auto* edit = f.canvas.findChild<QLineEdit*>();
    QVERIFY(edit);
    QTest::keyClicks(edit, QStringLiteral("a 834"));
    f.click(QStringLiteral("undo"));
    QVERIFY(edit->text() != QStringLiteral("a 834"));
    f.click(QStringLiteral("redo"));
    QCOMPARE(edit->text(), QStringLiteral("a 834"));
    f.click(QStringLiteral("color#ffffff"));
    f.click(QStringLiteral("width6"));
    QVERIFY(f.canvas.isEditingText());
    QCOMPARE(f.surface.focusWidget(), edit);
    QCOMPARE(f.canvas.document().count(), 0);
    f.click(QStringLiteral("tool5"));
    QVERIFY(!f.canvas.isEditingText());
    QCOMPARE(f.canvas.document().count(), 1);
    const auto& text = f.canvas.document().at(0);
    QCOMPARE(text.kind, ToolKind::Text);
    QCOMPARE(text.text, QStringLiteral("a 834"));
    QCOMPARE(text.color, QColor(Qt::white));
    QCOMPARE(text.width, 6);
    QCOMPARE(f.canvas.tool(), ToolKind::Pen);
    QCOMPARE(f.button(QStringLiteral("width6"))->accessibleDescription(),
             QStringLiteral("6 px"));
  }

  void escapeReturnsToDocumentHistory() {
    Fixture f;
    f.tools.chooseTool(ToolKind::Text);
    f.canvas.handleMousePress(QPointF(40, 50), Qt::LeftButton);
    auto* edit = f.canvas.findChild<QLineEdit*>();
    QVERIFY(edit);
    QTest::keyClicks(edit, QStringLiteral("draft"));
    QVERIFY(f.button(QStringLiteral("undo"))->isEnabled());
    QTest::keyClick(edit, Qt::Key_Escape);
    QVERIFY(!f.canvas.isEditingText());
    QVERIFY(!f.button(QStringLiteral("undo"))->isEnabled());
    QCOMPARE(f.canvas.document().count(), 0);
  }

  void actionSignals() {
    Fixture    f;
    QSignalSpy accepted(&f.tools, &PinTools::accepted);
    QSignalSpy cancelled(&f.tools, &PinTools::cancelled);
    QSignalSpy editor(&f.tools, &PinTools::editorRequested);
    f.click(QStringLiteral("cancel"));
    QCOMPARE(cancelled.count(), 1);
    QCOMPARE(accepted.count(), 0);
    QCOMPARE(editor.count(), 0);
    for (const auto& name :
         {QStringLiteral("accept"), QStringLiteral("editor")}) {
      f.tools.chooseTool(ToolKind::Text);
      f.canvas.handleMousePress(QPointF(15, 15), Qt::LeftButton);
      auto* edit = f.canvas.findChild<QLineEdit*>();
      QVERIFY(edit);
      edit->setText(name);
      f.click(name);
      QVERIFY(!f.canvas.isEditingText());
      QVERIFY(f.canvas.document().count() > 0);
      QCOMPARE(f.canvas.document().items().last().text, name);
    }
    QCOMPARE(accepted.count(), 1);
    QCOMPARE(editor.count(), 1);
    QCOMPARE(cancelled.count(), 1);
  }
};

QTEST_MAIN(TestPinTools)
#include "TestPinTools.moc"
