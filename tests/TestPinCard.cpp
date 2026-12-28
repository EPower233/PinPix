#include "pin/PinCard.h"
#include "pin/PinContent.h"

#include <QMouseEvent>
#include <QSignalSpy>
#include <QWheelEvent>
#include <QtTest>

using namespace pinpix;

class TestPinCard : public QObject {
  Q_OBJECT

private slots:
  void safeRichText() {
    PinPayload content;
    content.html = QStringLiteral(
        "<html><head><style>@import "
        "url(https://invalid.example/unused);</style></head>"
        "<body><b onclick='forbidden()'>Alpha</b> &amp; "
        "<a href='file:///not-a-real-file'>Beta</a>"
        "<img alt='x > y' "
        "src='https://invalid.example/unused'><script>forbidden()</script></"
        "body></html>");
    QCOMPARE(pinHtmlText(content.html), QStringLiteral("Alpha & Beta"));
    PinCard     card(content);
    const QSize original = card.preferredSize();
    QSignalSpy  copies(&card, &PinCard::copyTextRequested);
    QSignalSpy  changes(&card, &PinCard::contentChanged);
    QTest::keyClick(&card, Qt::Key_C, Qt::ControlModifier);
    QCOMPARE(copies.size(), 1);
    QCOMPARE(copies.last().at(0).toString(), QStringLiteral("Alpha & Beta"));
    const auto safe = copies.last().at(1).toString();
    QVERIFY(safe.contains(QStringLiteral("font-weight:bold")));
    QVERIFY(safe.contains(QStringLiteral("&amp;")));
    QVERIFY(!safe.contains(QStringLiteral("https:")));
    QVERIFY(!safe.contains(QStringLiteral("file:")));
    QVERIFY(!safe.contains(QStringLiteral("forbidden")));
    QVERIFY(!safe.contains(QStringLiteral("<img")));
    QCOMPARE(pinHtmlText(safe), QStringLiteral("Alpha & Beta"));
    QTest::keyClick(&card, Qt::Key_C, Qt::ControlModifier | Qt::ShiftModifier);
    QCOMPARE(copies.size(), 2);
    QVERIFY(copies.last().at(1).toString().isEmpty());
    QTest::keyClick(&card, Qt::Key_F);
    QVERIFY(card.ignoreFormatting());
    QCOMPARE(changes.size(), 1);
    QCOMPARE(card.preferredSize(), original);
    card.copy();
    QVERIFY(copies.last().at(1).toString().isEmpty());
    QTest::keyClick(&card, Qt::Key_C, Qt::ControlModifier | Qt::AltModifier);
    QCOMPARE(copies.last().at(1).toString(), safe);
    QTest::keyClick(&card, Qt::Key_F);
    QVERIFY(!card.ignoreFormatting());
  }

  void conflictingMarkupUsesOriginal() {
    PinPayload content;
    content.text = QStringLiteral("plain <img src=x>\n原文 & 缩进");
    content.html = QStringLiteral("<b>unrelated</b>");
    PinCard    card(content);
    QSignalSpy copies(&card, &PinCard::copyTextRequested);
    card.copy(false, true);
    QCOMPARE(copies.size(), 1);
    QCOMPARE(copies.first().at(0).toString(), content.text);
    const auto html = copies.first().at(1).toString();
    QVERIFY(!html.contains(QStringLiteral("unrelated")));
    QVERIFY(!html.contains(QStringLiteral("<img")));
    QVERIFY(html.contains(QStringLiteral("&lt;img src=x&gt;")));
    QVERIFY(html.contains(QStringLiteral("<br>")));
    QVERIFY(
        pinHtmlText(QStringLiteral("<img src='file:///fake.png'>")).isEmpty());
    QVERIFY(pinHtmlText(QStringLiteral("<script>bad()</script>")).isEmpty());
    QVERIFY(pinHtmlText(QString(65537, 'x')).isEmpty());
    QVERIFY(pinHtmlText(QStringLiteral("<div>").repeated(72)
                        + QStringLiteral("text"))
                .isEmpty());
  }

  void readableOnDarkBackgroundPreservesCopyColor() {
    PinPayload content;
    content.html = QStringLiteral("<span style='color:#000000'>Sample</span>");
    PinCard card(content);
    auto    dark = card.palette();
    dark.setColor(QPalette::Base, Qt::black);
    dark.setColor(QPalette::Text, Qt::white);
    card.setPalette(dark);
    const auto image  = card.renderCard();
    int        bright = 0;
    for (int y = 44; y < image.height(); ++y) {
      for (int x = 0; x < image.width(); ++x) {
        bright += qGray(image.pixel(x, y)) > 80;
      }
    }
    QVERIFY(bright > 5);
    QSignalSpy copies(&card, &PinCard::copyTextRequested);
    card.copy();
    QCOMPARE(copies.size(), 1);
    QVERIFY(
        copies.first().at(1).toString().contains(QStringLiteral("#000000")));
  }

  void selectionAtDoubleSize() {
    PinPayload content;
    content.text = QStringLiteral("MMMMMMMMMMMM\nsecond line");
    PinCard card(content);
    card.resize(card.preferredSize() * 2);
    QSignalSpy   copies(&card, &PinCard::copyTextRequested);
    QSignalSpy   moves(&card, &PinCard::dragStarted);
    const QImage before = card.renderCard();
    QCOMPARE(before.size(), card.preferredSize());
    QTest::mousePress(&card, Qt::LeftButton, Qt::NoModifier, QPoint(34, 104));
    QTest::mouseRelease(&card,
                        Qt::LeftButton,
                        Qt::NoModifier,
                        QPoint(120, 104));
    QCOMPARE(moves.size(), 0);
    card.copy();
    QCOMPARE(copies.size(), 1);
    const auto selected = copies.first().at(0).toString();
    QVERIFY(!selected.isEmpty());
    QVERIFY(selected.size() < 12);
    QVERIFY(content.text.startsWith(selected));
    QCOMPARE(card.renderCard(), before);
    QTest::mouseDClick(&card, Qt::LeftButton, Qt::NoModifier, QPoint(58, 104));
    card.copy();
    QCOMPARE(copies.last().at(0).toString().trimmed(),
             QStringLiteral("MMMMMMMMMMMM"));
    QTest::keyClick(&card, Qt::Key_A, Qt::ControlModifier);
    card.copy();
    QCOMPARE(copies.last().at(0).toString(), content.text);
    QTest::keyClick(&card, Qt::Key_E);
    QVERIFY(!card.textSelectable());
    QTest::mouseClick(&card, Qt::LeftButton, Qt::NoModifier, QPoint(34, 104));
    QCOMPARE(moves.size(), 1);
    card.setTextSelectable(true);
    QVERIFY(card.textSelectable());
  }

  void longTextPagesKeepAllText() {
    PinPayload content;
    for (int i = 0; i < 120; ++i) {
      content.text += QStringLiteral("Line %1\n").arg(i);
    }
    PinCard card(content);
    QVERIFY(card.preferredSize().height() < 500);
    QSignalSpy changes(&card, &PinCard::contentChanged);
    QSignalSpy copies(&card, &PinCard::copyTextRequested);
    const auto before = card.renderCard();
    QTest::keyClick(&card, Qt::Key_PageDown);
    QCOMPARE(changes.size(), 1);
    QVERIFY(card.renderCard() != before);
    card.copy(true);
    QCOMPARE(copies.first().at(0).toString(), content.text);
    QTest::keyClick(&card, Qt::Key_PageUp);
    QCOMPARE(card.renderCard(), before);
    QTest::keyClick(&card, Qt::Key_PageUp);
    QCOMPARE(changes.size(), 2);
  }

  void multiFilePageSelectionAndPaths() {
    PinPayload content;
    for (int i = 0; i < 8; ++i) {
      content.files.append(
          QUrl::fromLocalFile(QStringLiteral("/imaginary/笔记 %1.txt").arg(i)));
    }
    const auto valid = content.files;
    content.files.append(QUrl(QStringLiteral("https://invalid.example/data")));
    content.files.append(QUrl(QStringLiteral("file://server/remote")));
    content.files.append(QUrl(QStringLiteral("file:///imaginary/bad?query")));
    PinCard    card(content);
    QSignalSpy urls(&card, &PinCard::copyFilesRequested);
    QSignalSpy paths(&card, &PinCard::copyTextRequested);
    QSignalSpy changes(&card, &PinCard::contentChanged);
    QTest::keyClick(&card, Qt::Key_C, Qt::ControlModifier);
    QCOMPARE(urls.size(), 1);
    QCOMPARE(urls.first().at(0).value<QList<QUrl>>(), valid);
    QTest::mouseClick(&card, Qt::LeftButton, Qt::NoModifier, QPoint(90, 112));
    QTest::keyClick(&card, Qt::Key_PageDown);
    QCOMPARE(changes.size(), 1);
    QTest::mouseClick(&card,
                      Qt::LeftButton,
                      Qt::ControlModifier,
                      QPoint(90, 66));
    card.copy();
    const QList<QUrl> selected{valid.at(1), valid.at(6)};
    QCOMPARE(urls.last().at(0).value<QList<QUrl>>(), selected);
    QTest::keyClick(&card, Qt::Key_C, Qt::ControlModifier | Qt::ShiftModifier);
    QCOMPARE(paths.size(), 1);
    QCOMPARE(paths.first().at(0).toString(),
             QStringLiteral("/imaginary/笔记 1.txt\n/imaginary/笔记 6.txt"));
    QVERIFY(paths.first().at(1).toString().isEmpty());
    QTest::mouseClick(&card,
                      Qt::LeftButton,
                      Qt::ShiftModifier,
                      QPoint(90, 112));
    card.copy();
    QCOMPARE(urls.last().at(0).value<QList<QUrl>>(), valid.mid(6));
    QTest::keyClick(&card, Qt::Key_A, Qt::ControlModifier);
    card.copy();
    QCOMPARE(urls.last().at(0).value<QList<QUrl>>(), valid);
    QTest::mouseDClick(&card, Qt::LeftButton, Qt::NoModifier, QPoint(90, 112));
    QCOMPARE(urls.size(), 4);
    QCOMPARE(paths.size(), 1);
  }

  void colorForms() {
    PinPayload content;
    content.color = QColor(10, 100, 240, 128);
    content.text  = QStringLiteral("#0A64F080");
    PinCard card(content);
    card.resize(card.preferredSize() * 2);
    QSignalSpy copies(&card, &PinCard::copyTextRequested);
    for (int i = 0; i < 4; ++i) {
      QTest::mouseClick(&card,
                        Qt::LeftButton,
                        Qt::NoModifier,
                        QPoint(212, (120 + i * 36) * 2));
    }
    QCOMPARE(copies.size(), 4);
    QCOMPARE(copies.at(0).at(0).toString(), content.text);
    QCOMPARE(copies.at(1).at(0).toString(),
             QStringLiteral("10, 100, 240, 0.502"));
    QVERIFY(copies.at(2).at(0).toString().contains('%'));
    QVERIFY(copies.at(3).at(0).toString().contains('%'));
    QVERIFY(copies.at(2).at(0) != copies.at(3).at(0));
    QCOMPARE(card.renderCard().size(), card.preferredSize());
    QTest::keyClick(&card, Qt::Key_C, Qt::ControlModifier);
    QCOMPARE(copies.last().at(0).toString(), content.text);
  }

  void parentGestures() {
    PinPayload content;
    content.text = QStringLiteral("temporary note");
    PinCard    card(content);
    QSignalSpy start(&card, &PinCard::dragStarted);
    QSignalSpy moved(&card, &PinCard::dragged);
    QSignalSpy finish(&card, &PinCard::dragFinished);
    QSignalSpy menu(&card, &PinCard::menuRequested);
    QSignalSpy wheel(&card, &PinCard::wheelRequested);
    QTest::mousePress(&card, Qt::LeftButton, Qt::NoModifier, QPoint(14, 14));
    QMouseEvent move(QEvent::MouseMove,
                     QPointF(44, 35),
                     QPointF(130, 211),
                     Qt::NoButton,
                     Qt::LeftButton,
                     Qt::NoModifier);
    QApplication::sendEvent(&card, &move);
    QTest::mouseRelease(&card, Qt::LeftButton, Qt::NoModifier, QPoint(44, 35));
    QCOMPARE(start.size(), 1);
    QCOMPARE(moved.size(), 1);
    QCOMPARE(moved.first().at(0).toPoint(), QPoint(130, 211));
    QCOMPARE(finish.size(), 1);
    QTest::mouseClick(&card, Qt::RightButton, Qt::NoModifier, QPoint(17, 16));
    QCOMPARE(menu.size(), 1);
    QWheelEvent scroll(QPointF(23, 15),
                       QPointF(141, 209),
                       {},
                       QPoint(0, 60),
                       Qt::NoButton,
                       Qt::ControlModifier,
                       Qt::ScrollUpdate,
                       false);
    QApplication::sendEvent(&card, &scroll);
    QCOMPARE(wheel.size(), 1);
    QCOMPARE(wheel.first().at(0).toPoint(), QPoint(141, 209));
    QCOMPARE(wheel.first().at(1).toDouble(), 0.5);
    QCOMPARE(wheel.first().at(2).value<Qt::KeyboardModifiers>(),
             Qt::ControlModifier);
  }
};

QTEST_MAIN(TestPinCard)
#include "TestPinCard.moc"
