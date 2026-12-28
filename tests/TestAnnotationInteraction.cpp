#include "editor/AnnotationInteraction.h"

#include <QtTest>

#include <limits>

using namespace pinpix;

class TestAnnotationInteraction : public QObject {
  Q_OBJECT

private slots:
  void hitAndAltCopyHollowShape() {
    AnnotationDocument doc;
    Annotation         rect;
    rect.kind   = ToolKind::Rectangle;
    rect.points = {{10, 10}, {110, 90}};
    rect.filled = false;
    doc.add(rect);

    // Clicking the hollow center misses by default; Alt-duplicate allows
    // hitting from the center
    QCOMPARE(AnnotationInteraction::hitAnnotation(doc,
                                                  QPointF(60, 50),
                                                  5.0,
                                                  false,
                                                  ToolKind::Select),
             -1);
    QCOMPARE(AnnotationInteraction::hitAnnotation(doc,
                                                  QPointF(60, 50),
                                                  5.0,
                                                  true,
                                                  ToolKind::Select),
             0);
    QCOMPARE(AnnotationInteraction::hitAnnotation(doc,
                                                  QPointF(60, 50),
                                                  5.0,
                                                  true,
                                                  ToolKind::Rectangle),
             0);
    QCOMPARE(AnnotationInteraction::hitAnnotation(doc,
                                                  QPointF(60, 50),
                                                  5.0,
                                                  true,
                                                  ToolKind::Arrow),
             -1);

    // Locked or hidden layers are no longer hit-tested
    doc.setLocked(0, true);
    QCOMPARE(AnnotationInteraction::hitAnnotation(doc,
                                                  QPointF(10, 50),
                                                  5.0,
                                                  false,
                                                  ToolKind::Select),
             -1);
    doc.setLocked(0, false);
    QCOMPARE(AnnotationInteraction::hitAnnotation(doc,
                                                  QPointF(10, 50),
                                                  5.0,
                                                  false,
                                                  ToolKind::Select),
             0);
  }

  void handleAndRedactionGuards() {
    AnnotationDocument doc;
    Annotation         text;
    text.kind   = ToolKind::Text;
    text.points = {{20, 20}};
    text.text   = QStringLiteral("Secret");
    doc.add(text);

    Annotation mosaic;
    mosaic.kind   = ToolKind::Mosaic;
    mosaic.points = {{15, 15}, {120, 60}};
    doc.add(mosaic);

    QVERIFY(AnnotationInteraction::isCoveredByRegionEffect(doc, 0));
    QVERIFY(AnnotationInteraction::isTextObscuredByRegionEffect(doc, 0));

    // Hiding a mosaic/blur layer stops redacting
    doc.setVisible(1, false);
    QVERIFY(!AnnotationInteraction::isCoveredByRegionEffect(doc, 0));
    QVERIFY(!AnnotationInteraction::isTextObscuredByRegionEffect(doc, 0));

    // Handle hit-test
    Annotation arrow;
    arrow.kind   = ToolKind::Arrow;
    arrow.points = {{50, 50}, {150, 50}};
    doc.add(arrow);
    QCOMPARE(AnnotationInteraction::hitHandle(doc, 2, QPointF(51, 51), 5.0), 0);
    QCOMPARE(AnnotationInteraction::hitHandle(doc, 2, QPointF(149, 49), 5.0),
             1);
  }

  void axisAndNumbering() {
    QCOMPARE(
        AnnotationInteraction::constrainAxis(QPointF(10, 20), QPointF(60, 35)),
        QPointF(60, 20));
    QCOMPARE(
        AnnotationInteraction::constrainAxis(QPointF(10, 20), QPointF(18, 90)),
        QPointF(10, 90));

    AnnotationDocument doc;
    bool               overflow = false;
    QCOMPARE(AnnotationInteraction::nextNumberText(doc, &overflow),
             QStringLiteral("1"));
    QVERIFY(!overflow);

    Annotation n;
    n.kind   = ToolKind::Number;
    n.points = {{10, 10}};
    n.text   = QStringLiteral("4");
    doc.add(n);
    QCOMPARE(AnnotationInteraction::nextNumberText(doc, &overflow),
             QStringLiteral("5"));
    QVERIFY(!overflow);

    Annotation maxN = n;
    maxN.text       = QString::number(std::numeric_limits<quint64>::max());
    doc.add(maxN);
    QCOMPARE(AnnotationInteraction::nextNumberText(doc, &overflow), QString());
    QVERIFY(overflow);
  }
};

QTEST_MAIN(TestAnnotationInteraction)
#include "TestAnnotationInteraction.moc"
