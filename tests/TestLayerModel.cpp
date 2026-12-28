#include "editor/AnnotationDocument.h"
#include "editor/AnnotationRenderer.h"

#include <QFontMetricsF>
#include <QtMath>
#include <QtTest>

#include <utility>

using namespace pinpix;

namespace {

Annotation shape(const QColor& color = Qt::red,
                 ToolKind      kind  = ToolKind::Rectangle) {
  Annotation a;
  a.kind   = kind;
  a.points = {{10, 10}, {70, 70}};
  a.filled = true;
  a.color  = color;
  return a;
}

QImage background() {
  QImage image(100, 100, QImage::Format_ARGB32);
  image.fill(Qt::transparent);
  return image;
}

}  // namespace

class TestLayerModel : public QObject {
  Q_OBJECT

private slots:
  void layerOrderAndCopy() {
    AnnotationDocument doc;
    doc.reset({shape(), shape(Qt::green), shape(Qt::blue)});
    const auto top = [&] {
      return renderAnnotations(background(), doc.items()).pixelColor(40, 40);
    };
    QCOMPARE(top(), QColor(Qt::blue));
    QVERIFY(doc.moveLayer(0, 2));
    QCOMPARE(top(), QColor(Qt::red));
    QVERIFY(doc.undo());
    QCOMPARE(top(), QColor(Qt::blue));
    QVERIFY(doc.redo());
    QCOMPARE(top(), QColor(Qt::red));

    doc.setLocked(0, true);
    const auto old = doc.items();
    QCOMPARE(doc.duplicateLayer(0), 1);
    QVERIFY(doc.at(0).locked);
    QVERIFY(!doc.at(1).locked);
    QCOMPARE(doc.at(1).color, old.at(0).color);
    QCOMPARE(doc.at(1).points.first(),
             old.at(0).points.first() + QPointF(12, 12));
    const auto copied = doc.items();
    QVERIFY(doc.undo());
    QVERIFY(doc.items() == old);
    QVERIFY(doc.redo());
    QVERIFY(doc.items() == copied);
    QVERIFY(doc.moveLayer(3, 0));
    QCOMPARE(top(), QColor(Qt::blue));
  }

  void trackSelectionAcrossIdenticalLayerMoves() {
    for (int from = 0; from < 4; ++from) {
      for (int to = 0; to < 4; ++to) {
        if (from == to) { continue; }
        AnnotationDocument doc;
        doc.reset({shape(), shape(), shape(), shape()});
        QVERIFY(doc.moveLayer(from, to));
        QVector<int> identities{0, 1, 2, 3};
        identities.move(from, to);
        for (int original = -1; original < 4; ++original) {
          const int moved    = identities.indexOf(original);
          int       selected = moved;
          QVERIFY(doc.undo(&selected));
          QCOMPARE(selected, original);
          QVERIFY(doc.redo(&selected));
          QCOMPARE(selected, moved);
        }
      }
    }
  }

  void trackSelectionAcrossInsertionRemovalAndEdits() {
    AnnotationDocument doc;
    doc.reset({shape(), shape(), shape()});
    int selected = 1;
    QVERIFY(!doc.undo(&selected));
    QCOMPARE(selected, 1);
    doc.removeAt(0);
    QVERIFY(doc.undo(&selected));
    QCOMPARE(selected, 2);
    QVERIFY(doc.redo(&selected));
    QCOMPARE(selected, 1);
    QCOMPARE(doc.duplicateLayer(0, {}), 1);
    selected = 2;
    QVERIFY(doc.undo(&selected));
    QCOMPARE(selected, 1);
    QVERIFY(doc.redo(&selected));
    QCOMPARE(selected, 2);
    selected = 1;
    QVERIFY(doc.undo(&selected));
    QCOMPARE(selected, -1);
    QVERIFY(doc.redo(&selected));
    QCOMPARE(selected, -1);

    selected = 2;
    doc.setVisible(selected, false);
    Annotation moved = doc.at(selected);
    moved.translate({3, 2});
    doc.update(selected, moved);
    for (int i = 0; i < 2; ++i) {
      QVERIFY(doc.undo(&selected));
      QCOMPARE(selected, 2);
    }
    for (int i = 0; i < 2; ++i) {
      QVERIFY(doc.redo(&selected));
      QCOMPARE(selected, 2);
    }
    doc.add(shape());
    selected = 3;
    QVERIFY(doc.undo(&selected));
    QCOMPARE(selected, -1);
    selected = 0;
    QVERIFY(doc.redo(&selected));
    QCOMPARE(selected, 0);
    doc.clear();
    selected = -1;
    QVERIFY(doc.undo(&selected));
    QCOMPARE(selected, -1);
    selected = 1;
    QVERIFY(doc.redo(&selected));
    QCOMPARE(selected, -1);
  }

  void noChangePreservesHistory() {
    AnnotationDocument doc;
    doc.add(shape());
    doc.add(shape(Qt::green));
    QVERIFY(doc.undo());
    const int revision = doc.revision();
    QVERIFY(!doc.moveLayer(0, 0));
    QVERIFY(!doc.moveLayer(-1, 0));
    QVERIFY(!doc.moveLayer(0, doc.count()));
    QCOMPARE(doc.duplicateLayer(1), -1);
    doc.setLocked(-1, true);
    doc.setVisible(1, false);
    doc.setLocked(0, false);
    doc.setVisible(0, true);
    doc.update(0, doc.at(0));
    doc.removeAt(5);
    doc.translateAll({});
    QCOMPARE(doc.revision(), revision);
    QVERIFY(doc.canRedo());
    doc.setLocked(0, true);
    QVERIFY(!doc.canRedo());
    QVERIFY(doc.undo());
    QVERIFY(!doc.at(0).locked);
  }

  void lockAndVisibility() {
    AnnotationDocument doc;
    doc.reset({shape()});
    doc.setLocked(0, true);
    Annotation a = doc.at(0);
    QVERIFY(a.handles().isEmpty());
    QVERIFY(!a.hitTest({40, 40}));
    a.moveHandle(0, {50, 50});
    a.translate({4, 4});
    QVERIFY(a == doc.at(0));
    QCOMPARE(renderAnnotations(background(), {a}).pixelColor(40, 40), a.color);
    doc.setVisible(0, false);
    QCOMPARE(renderAnnotations(background(), doc.items()), background());
    doc.setLocked(0, false);
    QVERIFY(!doc.at(0).hitTest({40, 40}));
    QVERIFY(doc.at(0).handles().isEmpty());
    QVERIFY(doc.undo());
    QVERIFY(doc.undo());
    QVERIFY(doc.at(0).locked);
    QVERIFY(doc.at(0).visible);
    QVERIFY(doc.redo());
    QVERIFY(!doc.at(0).visible);
  }

  void coordinateChangesAcrossBothStacks() {
    AnnotationDocument doc;
    doc.add(shape());
    doc.setVisible(0, false);
    doc.setLocked(0, true);
    doc.translateAll({10, -2});
    QCOMPARE(doc.at(0).points.first(), QPointF(20, 8));
    doc.add(shape(Qt::blue));
    doc.removeAt(0);
    doc.clear();
    doc.translateAll({-20, 4});
    QVERIFY(doc.undo());
    QCOMPARE(doc.at(0).points.first(), QPointF(-10, 14));
    QVERIFY(doc.undo());
    QCOMPARE(doc.at(0).points.first(), QPointF(0, 12));
    QVERIFY(doc.at(0).locked && !doc.at(0).visible);
    QVERIFY(doc.undo());
    QVERIFY(doc.undo());
    QVERIFY(doc.undo());
    QVERIFY(doc.at(0).visible && !doc.at(0).locked);
    QCOMPARE(doc.at(0).points.first(), QPointF(0, 12));
    doc.translateAll({3, 7});
    for (int i = 0; i < 3; ++i) { QVERIFY(doc.redo()); }
    QCOMPARE(doc.at(0).points.first(), QPointF(3, 19));
    QCOMPARE(doc.at(1).points.first(), QPointF(-7, 21));
    QVERIFY(doc.redo());
    QVERIFY(doc.redo());
    QCOMPARE(doc.count(), 0);
    QVERIFY(doc.undo());
    QCOMPARE(doc.at(0).points.first(), QPointF(-7, 21));
  }

  void largeStrokeStyleChangesKeepOnePointBuffer() {
    AnnotationDocument doc;
    Annotation         stroke = shape(Qt::red, ToolKind::Pen);
    stroke.points.fill(QPointF(4, 5), 100000);
    doc.add(stroke);
    stroke           = {};
    const auto bytes = doc.estimatedBytes();
    QVERIFY(bytes >= 100000 * qsizetype(sizeof(QPointF)));
    for (int i = 0; i < AnnotationDocument::kMaxUndoDepth; ++i) {
      doc.setLocked(0, i % 2 == 0);
    }
    QVERIFY(doc.estimatedBytes() < bytes + 256 * 1024);
    const auto* buffer = doc.at(0).points.constData();
    for (int frame = 0; frame < 20; ++frame) { doc.translateAll({0.5, 1}); }
    QCOMPARE(doc.at(0).points.constData(), buffer);
    QCOMPARE(doc.at(0).points.last(), QPointF(14, 25));
    for (int i = 0; i < AnnotationDocument::kMaxUndoDepth; ++i) {
      QVERIFY(doc.undo());
    }
    QVERIFY(!doc.canUndo());
    QCOMPARE(doc.at(0).points.constData(), buffer);
    QCOMPARE(doc.at(0).points.first(), QPointF(14, 25));
  }

  void translatingLongStrokesKeepsCompactHistory() {
    AnnotationDocument doc;
    Annotation         stroke = shape(Qt::red, ToolKind::Pen);
    stroke.points.resize(10000);
    for (int i = 0; i < stroke.points.size(); ++i) {
      stroke.points[i] = QPointF(i, i % 50);
    }
    doc.reset({stroke});
    const auto bytes = doc.estimatedBytes();
    for (int i = 0; i < 50; ++i) {
      stroke.translate({3, -5});
      doc.update(0, stroke);
    }
    QVERIFY(doc.estimatedBytes() < bytes + 128 * 1024);
    const auto copy = doc;
    doc.translateAll({0.5, 2});
    for (int i = 0; i < 50; ++i) { QVERIFY(doc.undo()); }
    QCOMPARE(doc.at(0).points.last(), QPointF(9999.5, 51));
    QCOMPARE(copy.at(0).points.last(), QPointF(10149, -201));
    for (int i = 0; i < 50; ++i) { QVERIFY(doc.redo()); }
    QCOMPARE(doc.at(0).points.last(), QPointF(10149.5, -199));

    // Must save full prior geometry when the endpoint has an independent
    // change.
    Annotation edited = doc.at(0);
    edited.translate({2, 3});
    edited.points.last() += QPointF(1, 0);
    doc.update(0, edited);
    QVERIFY(doc.undo());
    QCOMPARE(doc.at(0).points.last(), QPointF(10149.5, -199));
    QVERIFY(doc.redo());
    QVERIFY(doc.at(0) == edited);
  }

  void historyBudgetEvictsOldestGeometry() {
    AnnotationDocument doc;
    Annotation         stroke = shape(Qt::red, ToolKind::Pen);
    stroke.points.fill(QPointF(1, 1), 65536);
    doc.reset({stroke});
    const auto original = doc.estimatedBytes();
    for (int i = 1; i <= 40; ++i) {
      stroke.points[0] = QPointF(i, 0);
      doc.update(0, stroke);
    }
    QVERIFY(doc.estimatedBytes()
            < original + AnnotationDocument::kMaxHistoryBytes + 65536);
    doc.translateAll({3, 2});
    int steps = 0;
    while (doc.undo()) {
      ++steps;
      QCOMPARE(doc.at(0).points.first(), QPointF(40 - steps + 3, 2));
    }
    QVERIFY(steps > 0 && steps < 40);
    while (doc.redo()) {}
    QCOMPARE(doc.at(0).points.first(), QPointF(43, 2));
    doc.reset({});
    QVERIFY(!doc.canUndo() && !doc.canRedo());
    QVERIFY(doc.estimatedBytes() < original);
  }

  void filledShapesAndOpacity() {
    for (auto kind : {ToolKind::Rectangle, ToolKind::Ellipse}) {
      Annotation a = shape(Qt::red, kind);
      QVERIFY(a.hitTest({40, 40}));
      a.opacity             = 0.5;
      const QImage rendered = renderAnnotations(background(), {a});
      QVERIFY(qAbs(rendered.pixelColor(40, 40).alpha() - 128) <= 1);
      if (kind == ToolKind::Ellipse) {
        QVERIFY(!a.hitTest({11, 11}, 0));
        QCOMPARE(rendered.pixelColor(11, 11).alpha(), 0);
      }
      a.filled = false;
      QVERIFY(!a.hitTest({40, 40}));
      QCOMPARE(renderAnnotations(background(), {a}).pixelColor(40, 40).alpha(),
               0);
      a.opacity = 0;
      QCOMPARE(renderAnnotations(background(), {a}), background());
    }
  }

  void arrowMidpointControlsCurve() {
    Annotation a = shape(Qt::green, ToolKind::Arrow);
    a.points     = {{10, 10}, {90, 10}};
    QCOMPARE(a.handles().size(), 3);
    QCOMPARE(a.handles().at(2), QPointF(50, 10));
    a.moveHandle(2, {50, 10});
    QCOMPARE(a.points.size(), 2);
    a.moveHandle(2, {50, 70});
    QCOMPARE(a.points.at(1), QPointF(90, 10));
    QVERIFY(a.bounds().contains(QPointF(50, 70)));
    QVERIFY(a.hitTest({50, 70}, 0));
    QVERIFY(!a.hitTest({50, 10}));
    const QImage rendered = renderAnnotations(background(), {a});
    QCOMPARE(rendered.pixelColor(50, 70), a.color);
    QCOMPARE(rendered.pixelColor(50, 10).alpha(), 0);
    a.moveHandle(1, {80, 30});
    a.translate({5, 0});
    QCOMPARE(a.handles().at(2), QPointF(55, 70));
    QVERIFY(a.hitTest({55, 70}, 0));
  }

  void strokeExtentsAndMultilineText() {
    for (auto kind : {ToolKind::Pen, ToolKind::Highlight}) {
      Annotation a = shape(Qt::red, kind);
      a.points     = {{40, 20}, {5, 8}, {75, 85}, {20, 15}};
      for (const auto& point : std::as_const(a.points)) {
        QVERIFY(a.bounds().contains(point));
      }
      a.points = {{40, 40}, {40, 40}};
      QVERIFY(renderAnnotations(background(), {a}).pixelColor(40, 40).alpha()
              > 0);
    }
    Annotation a = shape(Qt::red, ToolKind::Text);
    a.points     = {{10, 10}};
    a.text       = QStringLiteral("AB\r\n\r\nAB");
    const QFontMetricsF metrics(a.textFont());
    const double        third = 10 + 2 * metrics.lineSpacing();
    QVERIFY(a.bounds().bottom() > third);
    QVERIFY(a.hitTest({15, third + 5}));
    const auto result = renderAnnotations(background(), {a});
    int        ink    = 0;
    for (int y = qCeil(third); y < result.height(); ++y) {
      for (int x = 0; x < result.width(); ++x) {
        ink += qAlpha(result.pixel(x, y)) > 0;
      }
    }
    QVERIFY(ink > 0);
  }

  void orderedEffectsAndTransparentPixels() {
    for (auto kind : {ToolKind::Blur, ToolKind::Mosaic}) {
      Annotation effect  = shape(Qt::white, kind);
      effect.points      = {{0, 0}, {100, 100}};
      effect.width       = 16;
      Annotation bottom  = shape(Qt::red);
      bottom.points      = {{30, 30}, {32, 32}};
      const auto src     = background();
      const auto painted = renderAnnotations(src, {bottom});
      effect.visible     = false;
      QCOMPARE(renderAnnotations(src, {bottom, effect}), painted);
      QVERIFY(!effect.hitTest({40, 40}));
      effect.visible      = true;
      effect.locked       = true;
      const auto obscured = renderAnnotations(src, {bottom, effect});
      const int  alpha    = obscured.pixelColor(31, 31).alpha();
      QVERIFY(alpha > 0 && alpha < 100);
      QCOMPARE(renderAnnotations(src, {effect, bottom}), painted);
      effect.opacity = 0;
      QCOMPARE(renderAnnotations(src, {bottom, effect}), painted);
      effect.opacity = 0.5;
      const int partial
          = renderAnnotations(src, {bottom, effect}).pixelColor(31, 31).alpha();
      QVERIFY(partial > alpha && partial < 255);
    }
  }

  void clippedEffectAtFractionalScale() {
    QImage source = background();
    source.setDevicePixelRatio(2);
    for (int y = 0; y < source.height(); ++y) {
      for (int x = 0; x < source.width(); ++x) {
        source.setPixelColor(x, y, QColor((x % 2) * 255, y * 2, x * 2));
      }
    }
    Annotation effect   = shape(Qt::white, ToolKind::Mosaic);
    effect.points       = {{-10, 2.5}, {20.5, 32.25}};
    effect.width        = 8;
    const auto rendered = renderAnnotations(source, {effect}, 1.5);
    QCOMPARE(rendered.devicePixelRatio(), source.devicePixelRatio());
    const QRect area(0, 3, 31, 46);
    const auto  patch = regionEffectPatch(source, area, ToolKind::Mosaic, 12);
    for (int y = 0; y < source.height(); ++y) {
      for (int x = 0; x < source.width(); ++x) {
        QPoint pt(x, y);
        QCOMPARE(rendered.pixel(pt),
                 area.contains(pt) ? patch.pixel(pt - area.topLeft())
                                   : source.pixel(pt));
      }
    }
  }

  void oddBlurDimensionsAndHiddenRgb() {
    QImage source(401, 403, QImage::Format_ARGB32);
    source.fill(qRgba(255, 0, 0, 0));
    const auto patch
        = regionEffectPatch(source, source.rect(), ToolKind::Blur, 4);
    QCOMPARE(patch.size(), source.size());
    QCOMPARE(patch.pixel(0, 0), QRgb(0));
    QCOMPARE(patch.pixel(400, 402), QRgb(0));
    QVERIFY(regionEffectPatch(source, QRectF(0.5, 0.5, 0, 0), ToolKind::Blur, 3)
                .isNull());
  }
};

QTEST_MAIN(TestLayerModel)
#include "TestLayerModel.moc"
