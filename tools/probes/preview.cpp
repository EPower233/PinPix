// Render the real widgets on Qt's offscreen platform using only a generated
// scene. Usage: pinpix_preview OUTPUT_DIR
#include "editor/EditorWindow.h"
#include "editor/LayerPanel.h"
#include "overlay/Overlay.h"
#include "pin/PinCard.h"
#include "pin/PinContent.h"
#include "pin/PinTools.h"
#include "pin/PinWindow.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QIcon>
#include <QInputMethodEvent>
#include <QLinearGradient>
#include <QListView>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QRandomGenerator>
#include <QSettings>
#include <QTemporaryDir>
#include <QTextStream>
#include <QtTest>
#include <cmath>

using namespace pinpix;

namespace {

const QRect  screenRect(0, 0, 1600, 1000);
const QRect  window(44, 26, 1512, 948);
const QRect  page(44, 120, 1512, 854);
const QRect  panel(140, 184, 1320, 624);
const QRect  artwork(164, 208, 832, 576);
const QColor ink("#193e42"), muted("#5b7579"), sea("#146459"), coral("#ff4944");

void check(bool ok, const char* message) {
  if (!ok) { qFatal("preview: %s", message); }
}

QFont type(int px, QFont::Weight weight = QFont::Normal) {
  QFont f(QStringLiteral("Noto Sans CJK SC"));
  f.setPixelSize(px);
  f.setWeight(weight);
  return f;
}

void label(QPainter&      p,
           QRect          box,
           const QString& value,
           int            size,
           QColor         color    = ink,
           QFont::Weight  weight   = QFont::Normal,
           bool           centered = false) {
  p.setFont(type(size, weight));
  p.setPen(color);
  check(p.fontMetrics().horizontalAdvance(value) <= box.width(),
        "Synthetic label overflows");
  p.drawText(box,
             Qt::AlignVCenter | (centered ? Qt::AlignHCenter : Qt::AlignLeft),
             value);
}

void rounded(QPainter& p, QRectF area, const QColor& color, int radius = 12) {
  p.setPen(Qt::NoPen);
  p.setBrush(color);
  p.drawRoundedRect(area, radius, radius);
}

void polygon(QPainter& p, const QColor& color, QPolygonF points) {
  p.setPen(Qt::NoPen);
  p.setBrush(color);
  p.drawPolygon(points);
}

void pine(QPainter& p, double x, double y, double h, QColor color) {
  p.save();
  p.translate(x, y);
  p.scale(h / 100, h / 100);
  polygon(p, color, {{-1, 0},    {-2, -20},  {-22, -16}, {-13, -26}, {-19, -25},
                     {-10, -41}, {-16, -40}, {-8, -54},  {-13, -52}, {-6, -68},
                     {-9, -66},  {0, -100},  {8, -70},   {5, -71},   {12, -56},
                     {6, -59},   {16, -43},  {10, -46},  {17, -32},  {12, -33},
                     {22, -18},  {3, -21},   {2, 0}});
  p.restore();
}

// A small, original travel illustration. All points are in postcard
// coordinates.
QImage landscape() {
  QImage   image(artwork.size(), QImage::Format_RGB32);
  QPainter p(&image);
  p.setRenderHint(QPainter::Antialiasing);
  QRandomGenerator rng(270315);
  QLinearGradient  sky(0, 0, 0, 320);
  sky.setColorAt(0, QColor("#98c9ce"));
  sky.setColorAt(0.58, QColor("#f4d6b5"));
  sky.setColorAt(1, QColor("#ffd489"));
  p.fillRect(image.rect(), sky);
  p.setPen(Qt::NoPen);
  p.setBrush(QColor("#fff2cd"));
  p.drawEllipse(QPointF(616, 113), 65, 65);
  for (const auto& r : QVector<QRectF>{{485, 131, 174, 3},
                                       {534, 143, 192, 2},
                                       {666, 80, 139, 3},
                                       {681, 88, 72, 2},
                                       {47, 74, 128, 3},
                                       {18, 81, 98, 2}}) {
    rounded(p, r, QColor(255, 240, 216, 150), 2);
  }

  polygon(p,
          QColor("#d8957b"),
          {{0, 200},
           {80, 172},
           {170, 205},
           {245, 165},
           {460, 214},
           {515, 192},
           {539, 196},
           {596, 167},
           {616, 174},
           {702, 132},
           {755, 158},
           {832, 123},
           {832, 354},
           {0, 354}});
  polygon(p,
          QColor("#a96d66"),
          {{546, 231},
           {693, 146},
           {702, 132},
           {707, 156},
           {682, 197},
           {751, 173},
           {832, 147},
           {832, 290},
           {567, 286}});
  polygon(p,
          QColor("#718697"),
          {{0, 142},
           {88, 184},
           {164, 124},
           {190, 137},
           {254, 79},
           {274, 87},
           {311, 48},
           {350, 96},
           {373, 105},
           {433, 182},
           {468, 152},
           {520, 199},
           {614, 230},
           {705, 192},
           {832, 177},
           {832, 366},
           {0, 356}});
  polygon(p,
          QColor("#435e76"),
          {{0, 142},
           {88, 184},
           {164, 124},
           {132, 192},
           {212, 157},
           {303, 65},
           {311, 48},
           {284, 152},
           {231, 212},
           {298, 183},
           {406, 250},
           {207, 320},
           {0, 305}});
  polygon(p,
          QColor("#ffe2be"),
          {{244, 112},
           {311, 48},
           {350, 96},
           {373, 105},
           {420, 168},
           {352, 119},
           {362, 153},
           {326, 122},
           {336, 151},
           {304, 97},
           {288, 123},
           {296, 86},
           {263, 114},
           {270, 94}});
  polygon(p,
          QColor("#f2b08b"),
          {{316, 62},
           {350, 96},
           {373, 105},
           {420, 168},
           {350, 117},
           {362, 153},
           {329, 113}});
  polygon(p,
          QColor("#f4d9bc"),
          {{118, 160},
           {164, 124},
           {190, 137},
           {208, 123},
           {194, 156},
           {173, 144},
           {178, 169},
           {155, 145}});
  polygon(p,
          QColor("#386974"),
          {{0, 193},
           {96, 221},
           {138, 212},
           {181, 222},
           {202, 214},
           {330, 261},
           {450, 302},
           {540, 346},
           {0, 356}});
  polygon(p,
          QColor("#428185"),
          {{832, 168},
           {740, 185},
           {702, 214},
           {648, 225},
           {600, 250},
           {541, 258},
           {387, 316},
           {832, 348}});
  polygon(p,
          QColor("#256669"),
          {{832, 228},
           {762, 255},
           {704, 254},
           {638, 280},
           {594, 286},
           {493, 316},
           {335, 353},
           {832, 352}});

  QLinearGradient water(0, 307, 0, 576);
  water.setColorAt(0, QColor("#bde1cf"));
  water.setColorAt(1, QColor("#398f91"));
  p.fillRect(0, 307, 832, 269, water);
  for (int i = 0; i < 340; ++i) {
    const int x = rng.bounded(827), y = 309 + rng.bounded(265);
    p.fillRect(x,
               y,
               rng.bounded(6, 62),
               1,
               QColor(252, 255, 215, rng.bounded(22, 124)));
  }
  polygon(p,
          QColor("#164a50"),
          {{0, 215},
           {142, 257},
           {210, 261},
           {310, 292},
           {422, 312},
           {290, 317},
           {333, 327},
           {355, 351},
           {0, 362}});
  for (int i = 0; i < 128; ++i) {
    const int x = rng.bounded(355);
    pine(p,
         x,
         254 + x * .213 + rng.bounded(26),
         rng.bounded(16, 54),
         QColor("#164a50"));
  }

  polygon(p,
          QColor("#bc6538"),
          {{832, 289},
           {701, 327},
           {626, 351},
           {559, 377},
           {509, 397},
           {551, 408},
           {465, 432},
           {554, 457},
           {832, 463}});
  polygon(p,
          QColor("#efaa57"),
          {{832, 294},
           {729, 335},
           {636, 364},
           {515, 396},
           {617, 411},
           {485, 430},
           {587, 440},
           {832, 420}});
  for (int i = 0; i < 110; ++i) {
    const int x = 607 + rng.bounded(226);
    const int y = qRound(364 - (x - 607) * .22) + rng.bounded(18);
    pine(p,
         x,
         y,
         rng.bounded(21, 78),
         i % 3 ? QColor("#185652") : QColor("#27776b"));
  }
  // Timber cabin, warm windows and a lit edge along the roof.
  p.fillRect(591, 384, 83, 32, QColor("#8e3f2a"));
  polygon(p,
          QColor("#f7d194"),
          {{590, 385}, {611, 358}, {634, 385}, {634, 416}, {590, 416}});
  polygon(p,
          QColor("#472e31"),
          {{582, 387},
           {610, 352},
           {656, 352},
           {682, 387},
           {631, 387},
           {610, 361},
           {588, 387}});
  polygon(p,
          QColor("#d65432"),
          {{610, 352}, {659, 352}, {685, 385}, {636, 385}});
  p.fillRect(601, 393, 12, 23, QColor("#462e32"));
  p.fillRect(617, 392, 9, 10, QColor("#fff7cf"));
  for (int x : {641, 660}) { p.fillRect(x, 393, 8, 11, QColor("#fbe7a0")); }
  p.fillRect(641, 342, 8, 19, QColor("#583a35"));
  p.fillRect(638, 342, 14, 4, QColor("#9d5340"));

  polygon(p,
          QColor("#103d43"),
          {{0, 355},
           {178, 391},
           {288, 430},
           {411, 518},
           {514, 535},
           {728, 428},
           {832, 406},
           {832, 576},
           {0, 576}});
  for (int i = 0; i < 42; ++i) {
    const int x = 691 + rng.bounded(150);
    pine(p, x, 496 + rng.bounded(90), rng.bounded(82, 192), QColor("#164b48"));
  }
  for (int x : {29, 71, 103, 768, 814}) {
    pine(p, x, 580, x < 90 || x > 760 ? 290 : 165, QColor("#0b323a"));
  }
  for (int i = 0; i < 170; ++i) {
    const int x = rng.bounded(837);
    const int y = 580 - rng.bounded(30);
    pine(p,
         x,
         590,
         (x < 275 || x > 583) ? rng.bounded(28, 111) : 590 - y,
         i % 3 ? QColor("#0a3038") : QColor("#0b3941"));
  }
  p.end();
  // Fixed seed gives the illustration a light paper texture without moving hard
  // edges.
  for (int y = 0; y < image.height(); ++y) {
    auto* row = reinterpret_cast<QRgb*>(image.scanLine(y));
    for (int x = 0; x < image.width(); ++x) {
      const int n = rng.bounded(7) - 3;
      row[x]      = qRgb(qBound(0, qRed(row[x]) + n, 255),
                         qBound(0, qGreen(row[x]) + n, 255),
                         qBound(0, qBlue(row[x]) + n, 255));
    }
  }
  return image;
}

QImage wallpaper() {
  QImage   image(screenRect.size(), QImage::Format_RGB32);
  QPainter p(&image);
  p.setRenderHint(QPainter::Antialiasing);
  QLinearGradient g(0, 0, 1510, 1000);
  g.setColorAt(0, QColor("#112b43"));
  g.setColorAt(.57, QColor("#235968"));
  g.setColorAt(1, QColor("#4a9795"));
  p.fillRect(image.rect(), g);
  for (int i = 0; i < 4; ++i) {
    QPainterPath ribbon;
    ribbon.moveTo(-10, 570 + 90 * i);
    ribbon
        .cubicTo(570, 1050 + 70 * i, 1190, -420 + 140 * i, 1680, 120 + 118 * i);
    ribbon.lineTo(1680, 1020);
    ribbon.lineTo(-10, 1020);
    ribbon.closeSubpath();
    p.fillPath(ribbon, QColor(5, 26, 61, 32));
  }
  return image;
}

QImage workspace(const QImage& landscape) {
  auto     image = wallpaper();
  QPainter p(&image);
  p.setRenderHint(QPainter::Antialiasing);
  QPainterPath clip;
  clip.addRoundedRect(window, 18, 18);
  p.setClipPath(clip);
  p.fillRect(window, Qt::white);
  p.fillRect(page, QColor("#e8efee"));
  rounded(p, {139, 49, 48, 48}, sea, 13);
  polygon(p,
          Qt::white,
          {{146, 83}, {160, 58}, {171, 76}, {177, 66}, {183, 83}});
  label(p, {203, 44, 118, 56}, QStringLiteral("行迹"), 27, ink, QFont::Bold);
  label(p,
        {391, 44, 120, 58},
        QStringLiteral("发现路线"),
        18,
        sea,
        QFont::DemiBold);
  label(p, {532, 44, 116, 58}, QStringLiteral("我的行程"), 18, muted);
  label(p, {671, 44, 104, 58}, QStringLiteral("收藏夹"), 18, muted);
  rounded(p, {391, 115, 72, 5}, sea, 2);
  rounded(p, {1252, 49, 208, 46}, QColor("#e4f2ef"), 23);
  label(p,
        {1252, 49, 208, 46},
        QStringLiteral("＋   新建行程"),
        16,
        sea,
        QFont::Medium,
        true);
  label(p,
        {1190, 127, 270, 51},
        QStringLiteral("周末精选     /     01    －    04"),
        14,
        muted,
        QFont::Medium,
        true);

  rounded(p, panel, Qt::white, 16);
  p.save();
  QPainterPath artClip;
  artClip.addRoundedRect(artwork, 12, 12);
  p.setClipPath(artClip);
  p.drawImage(artwork.topLeft(), landscape);
  p.restore();

  constexpr int left  = 1042;
  constexpr int width = 374;
  rounded(p, {left, 223, 101, 34}, QColor("#ffeedb"), 17);
  label(p,
        {left, 223, 101, 34},
        QStringLiteral("秋日徒步"),
        15,
        QColor("#a2501f"),
        QFont::DemiBold,
        true);
  label(p,
        {left, 267, width, 65},
        QStringLiteral("云岫山环线"),
        39,
        ink,
        QFont::Bold);
  label(p,
        {left, 337, width, 30},
        QStringLiteral("沿湖穿过针叶林，在林间小屋稍作休整。"),
        18,
        muted);
  label(p,
        {left, 368, width, 30},
        QStringLiteral("翻过山脊，回望整片河谷。"),
        18,
        muted);
  const QStringList names{QStringLiteral("全程"),
                          QStringLiteral("用时"),
                          QStringLiteral("累计爬升")};
  const QStringList values{QStringLiteral("12.8 km"),
                           QStringLiteral("4.5 h"),
                           QStringLiteral("680 m")};
  for (int i = 0; i < 3; ++i) {
    const int x = left + 128 * i;
    label(p, {x, 426, 120, 26}, names[i], 16, muted);
    label(p, {x, 451, 122, 42}, values[i], 25, ink, QFont::DemiBold);
  }
  p.fillRect(left, 515, width, 1, QColor("#dae6e6"));
  label(p,
        {left, 535, 171, 31},
        QStringLiteral("海拔变化"),
        18,
        ink,
        QFont::DemiBold);
  label(p, {1266, 535, 152, 31}, QStringLiteral("最高点  1,460 m"), 15, muted);
  QPainterPath skyline({1042, 650});
  skyline.lineTo(1071, 634);
  skyline.lineTo(1094, 641);
  skyline.lineTo(1131, 609);
  skyline.lineTo(1155, 620);
  skyline.lineTo(1197, 588);
  skyline.lineTo(1220, 602);
  skyline.lineTo(1249, 579);
  skyline.lineTo(1289, 620);
  skyline.lineTo(1321, 612);
  skyline.lineTo(1361, 637);
  skyline.lineTo(1389, 629);
  skyline.lineTo(1416, 650);
  QPainterPath area = skyline;
  area.lineTo(1416, 663);
  area.lineTo(left, 663);
  area.closeSubpath();
  QLinearGradient fill(0, 579, 0, 663);
  fill.setColorAt(0, QColor("#88c8b9"));
  fill.setColorAt(1, QColor("#eaf6f2"));
  p.fillPath(area, fill);
  p.setBrush(Qt::NoBrush);
  p.setPen(QPen(sea, 3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
  p.drawPath(skyline);
  p.setPen(QPen(Qt::white, 2));
  p.setBrush(sea);
  p.drawEllipse(QPointF(1249, 579), 6, 6);
  rounded(p, {left, 705, width, 58}, sea, 12);
  label(p,
        {left, 705, width, 58},
        QStringLiteral("加入行程"),
        18,
        Qt::white,
        QFont::DemiBold,
        true);

  for (int i = 0; i < 4; ++i) {
    rounded(p,
            {qreal(754 + (i ? 41 + 18 * (i - 1) : 0)), 907, i ? 8.0 : 30.0, 8},
            i ? QColor("#b8caca") : sea,
            4);
  }
  return image;
}

void save(const QDir& out, const QString& name, const QImage& image) {
  check(image.size() == screenRect.size(), "Unexpected output size");
  const QString path = out.filePath(name);
  check(image.convertToFormat(QImage::Format_RGB32).save(path, "PNG"),
        "PNG write failed");
  QTextStream(stdout) << path << "  " << image.width() << " x "
                      << image.height() << Qt::endl;
}

QImage grab(QWidget& widget) {
  QApplication::processEvents();
  QImage result = widget.grab().toImage();
  check(result.size() == screenRect.size() && result.devicePixelRatio() == 1,
        "Check the widget size or device pixel ratio");
  return result;
}

void movePointer(QWidget& target, QPoint point, bool down = false) {
  QMouseEvent move(QEvent::MouseMove,
                   QPointF(point),
                   QPointF(target.mapToGlobal(point)),
                   Qt::NoButton,
                   down ? Qt::LeftButton : Qt::NoButton,
                   Qt::NoModifier);
  QApplication::sendEvent(&target, &move);
}

void drag(QWidget& target, QPoint start, QPoint end) {
  QTest::mousePress(&target, Qt::LeftButton, Qt::NoModifier, start);
  movePointer(target, end, true);
  QTest::mouseRelease(&target, Qt::LeftButton, Qt::NoModifier, end);
}

void activate(Overlay& overlay, Qt::Key key, int width, QColor color = coral) {
  QTest::keyClick(&overlay, key);
  overlay.setAnnotationWidth(width);
  overlay.setAnnotationColor(color);
}

void focusArt(Overlay& overlay) {
  movePointer(overlay, artwork.topLeft() + QPoint(410, 63));
  // Wait for the actual visual detector, then use its hierarchy. No injected
  // regions.
  const auto&   smart = overlay.smartSelection();
  QElapsedTimer timer;
  timer.start();
  int level = -1;
  while (timer.elapsed() < 4000 && level < 0) {
    QTest::qWait(10);
    const auto candidates = smart.candidates();
    for (int i = 0; i < candidates.size(); ++i) {
      if (candidates.at(i).kind == SmartSelection::Kind::Element
          && candidates.at(i).rect == artwork) {
        level = i;
      }
    }
  }
  for (const auto& item : smart.candidates()) {
    qInfo() << "candidate" << int(item.kind) << item.rect;
  }
  check(level >= 0, "The real detector missed the landscape control");
  for (int i = smart.index(); i < level; ++i) {
    QTest::keyClick(&overlay, Qt::Key_Plus);
  }
  check(smart.current().rect == artwork && smart.count() >= 3,
        "Expected nested selection");
}

LayeredImage overlayViews(const QDir& out, const QImage& scene) {
  Overlay overlay;
  overlay.setVirtualGeometry(screenRect);
  WindowInfo app;
  app.id             = QStringLiteral("preview-trails");
  app.frameGeometry  = window;
  app.clientGeometry = page;
  overlay.setWindows({app});
  overlay.setDetection({2, 0, false});
  overlay.setAnnotationEnabled(true);
  overlay.startSelection({scene, 1.0, {}});
  QApplication::processEvents();
  focusArt(overlay);
  save(out, QStringLiteral("01-selection.png"), grab(overlay));

  SelectionResult region;
  region.mode        = SelectionMode::Rect;
  region.logicalRect = panel;
  overlay.beginAnnotating(region);
  check(overlay.isAnnotating()
            && !overlay.toolbarRect().intersects(QRectF(panel))
            && QRectF(screenRect).contains(overlay.toolbarRect()),
        "Capture toolbar placement");
  const auto art = artwork.topLeft();
  activate(overlay, Qt::Key_3, 5);
  drag(overlay, art + QPoint(562, 333), art + QPoint(704, 438));
  activate(overlay, Qt::Key_4, 5);
  drag(overlay, art + QPoint(264, 460), art + QPoint(553, 394));
  activate(overlay, Qt::Key_8, 8);
  QTest::mouseClick(&overlay,
                    Qt::LeftButton,
                    Qt::NoModifier,
                    art + QPoint(117, 460));
  activate(overlay, Qt::Key_7, 6, Qt::white);
  QTest::mouseClick(&overlay,
                    Qt::LeftButton,
                    Qt::NoModifier,
                    art + QPoint(151, 441));
  QInputMethodEvent text;
  text.setCommitString(QStringLiteral("林间小屋"));
  QApplication::sendEvent(&overlay, &text);
  QTest::keyClick(&overlay, Qt::Key_Return);

  activate(overlay, Qt::Key_2, 4);
  drag(overlay, {1281, 417}, {1418, 500});
  QTest::keyClick(&overlay, Qt::Key_1);
  QTest::mouseClick(&overlay, Qt::LeftButton, Qt::NoModifier, {1150, 528});
  const auto layers = overlay.layeredCapture();
  check(layers.layers.count() == 5
            && layers.layers.at(3).text == QStringLiteral("林间小屋"),
        "Expected five committed annotation layers");
  qInfo() << overlay.annotationStatus() << overlay.toolbarRect();
  save(out, QStringLiteral("02-annotation.png"), grab(overlay));
  overlay.stopSelection();
  return layers;
}

void editorView(const QDir& out, LayeredImage source) {
  EditorWindow editor(source, QStringLiteral("云岫山环线.pinpix"));
  editor.resize(screenRect.size());
  editor.show();
  QApplication::processEvents();
  auto* canvas    = editor.canvas();
  auto* panelView = editor.findChild<LayerPanel*>();
  auto* list      = editor.findChild<QListView*>(QStringLiteral("layerList"));
  check(panelView && panelView->isVisible() && list && list->isVisible(),
        "Missing layer panel");
  canvas->selectAnnotation(3);
  canvas->setSelectedLocked(true);
  canvas->selectAnnotation(4);
  canvas->duplicateSelected();
  canvas->setSelectedVisible(false);
  canvas->selectAnnotation(0);
  canvas->setSelectedOpacity(.9);
  check(canvas->document().count() == 6 && canvas->selectedIndex() == 0
            && list->currentIndex().row() == 5,
        "Layer selection or ordering mismatch");
  save(out, QStringLiteral("03-editor.png"), grab(editor));
  editor.hide();
}

void place(PinWindow& pin, QPoint origin, double scale) {
  pin.setSurfaceForTest(screenRect);
  auto state    = pin.snapshot();
  state.topLeft = origin;
  state.zoom    = scale;
  pin.restoreState(state);
  pin.showPin();
  QApplication::processEvents();
  check(pin.pinRect().topLeft() == origin && screenRect.contains(pin.pinRect()),
        "Pin placement outside the preview");
}

QRect card(QImage&          desktop,
           const QMimeData& data,
           QPoint           origin,
           double           scale) {
  auto payload = std::make_shared<PinPayload>(pinPayload(&data));
  check(!payload->isNull(), "No card payload");
  PinWindow pin(payload->preview, {});
  pin.setPayload(payload);
  place(pin, origin, scale);
  auto* view = pin.findChild<PinCard*>();
  check(view && view->isVisible() && view->geometry() == pin.pinRect(),
        "Card is not visible");
  const auto snapshot = grab(pin);
  check(snapshot.pixelColor(0, 0).alpha() == 0,
        "Expected a transparent pin surface");
  QPainter p(&desktop);
  p.drawImage(QPoint(), snapshot);
  return pin.pinRect();
}

void desktopView(const QDir&         out,
                 const QImage&       art,
                 const LayeredImage& capture) {
  auto desktop = wallpaper();
  auto base    = LayeredImage::flat(art);
  for (int i : {2, 3}) {
    auto item = capture.layers.at(i);
    item.translate(panel.topLeft() - artwork.topLeft());
    base.layers.add(item);
  }
  PinWindow pin(base, {});
  place(pin, {103, 137}, 1.14);
  QTest::keyClick(&pin, Qt::Key_Space);
  QApplication::processEvents();
  auto* tools  = pin.findChild<PinTools*>();
  auto* canvas = pin.findChild<AnnotationCanvas*>();
  check(pin.isEditing() && canvas && tools && tools->isVisible(),
        "Missing inline annotation tools");
  auto point = [canvas](int x, int y) {
    return canvas->imageToWidgetForTest(QPoint(x, y)).toPoint();
  };
  QTest::keyClick(canvas, Qt::Key_3);
  canvas->setStrokeWidth(4);
  drag(*canvas, point(562, 333), point(704, 438));
  QTest::keyClick(canvas, Qt::Key_4);
  drag(*canvas, point(264, 460), point(553, 394));
  check(canvas->document().count() == 4
            && canvas->document().at(3).kind == ToolKind::Arrow,
        "Could not draw in the embedded canvas");
  check(!tools->geometry().intersects(pin.pinRect())
            && screenRect.contains(tools->geometry()),
        "Inline toolbar clipped or overlapping the artwork");
  {
    const auto picture = grab(pin);
    QPainter   composite(&desktop);
    composite.drawImage(QPoint(), picture);
  }
  QMimeData note;
  note.setHtml(
      QStringLiteral("<b>云岫山环线</b><br><br>"
                     "<b>07:30</b>　湖边集合<br>"
                     "<b>10:00</b>　林间小屋休整<br>"
                     "<b>12:00</b>　登上山脊<br><br>"
                     "记得带水壶和防风外套。"));
  const QRect textArea = card(desktop, note, {1110, 164}, 1.23);
  QMimeData   sample;
  sample.setText(QStringLiteral("#146459"));
  const QRect colorArea = card(desktop, sample, {1110, 486}, 1.21);
  check(!textArea.intersects(colorArea) && !textArea.intersects(pin.pinRect())
            && !colorArea.intersects(pin.pinRect())
            && !colorArea.intersects(tools->geometry()),
        "Desktop cards overlap");
  qInfo() << "Desktop surfaces" << pin.pinRect() << tools->geometry()
          << textArea << colorArea;
  save(out, QStringLiteral("04-pins.png"), desktop);
  pin.finishEditing(false);
  pin.hide();
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    QTextStream(stderr) << "Usage: pinpix_preview OUTPUT_DIR" << Qt::endl;
    return 2;
  }
  const auto    path = QDir(QString::fromLocal8Bit(argv[1])).absolutePath();
  QTemporaryDir home;
  if (!home.isValid() || !QDir().mkpath(path)) { return 1; }
  const auto root = QFile::encodeName(home.path());
  qputenv("HOME", root);
  qputenv("XDG_RUNTIME_DIR", root);
  qputenv("XDG_CONFIG_HOME", root + "/config");
  qputenv("XDG_CACHE_HOME", root + "/cache");
  qputenv("XDG_DATA_HOME", root + "/data");
  qputenv("XDG_STATE_HOME", root + "/state");
  qputenv("XDG_DATA_DIRS", "/usr/local/share:/usr/share");
  qputenv("QT_QPA_PLATFORM", "offscreen");
  qputenv("QT_SCALE_FACTOR", "1");
  qputenv("QT_SCREEN_SCALE_FACTORS", "1");
  qputenv("QT_ENABLE_HIGHDPI_SCALING", "0");
  qunsetenv("QT_QPA_PLATFORMTHEME");
  qunsetenv("QT_STYLE_OVERRIDE");
  qunsetenv("WAYLAND_DISPLAY");
  qunsetenv("DISPLAY");
  // Never let an output path be parsed as a Qt platform command-line option.
  int          guiArgc   = 1;
  char*        guiArgv[] = {argv[0], nullptr};
  QApplication app(guiArgc, guiArgv);
  Q_INIT_RESOURCE(kwinscript);
  check(app.platformName() == QStringLiteral("offscreen"),
        "Only offscreen rendering is allowed");
  app.setApplicationName(QStringLiteral("pinpix-preview"));
  app.setOrganizationName(QStringLiteral("preview"));
  app.setQuitOnLastWindowClosed(false);
  QSettings::setPath(QSettings::NativeFormat,
                     QSettings::UserScope,
                     home.path());
  app.setStyle(QStringLiteral("Fusion"));
  app.setFont(type(15));
  QIcon::setThemeName(QStringLiteral("breeze"));
  auto pal = app.palette();
  pal.setColor(QPalette::Window, QColor("#f5f8f8"));
  pal.setColor(QPalette::WindowText, ink);
  pal.setColor(QPalette::Base, Qt::white);
  pal.setColor(QPalette::Text, ink);
  pal.setColor(QPalette::AlternateBase, QColor("#e9f1f0"));
  pal.setColor(QPalette::Button, QColor("#eef4f4"));
  pal.setColor(QPalette::ButtonText, ink);
  pal.setColor(QPalette::Highlight, sea);
  pal.setColor(QPalette::HighlightedText, Qt::white);
  app.setPalette(pal);

  const QDir   out(path);
  const QImage art    = landscape();
  const auto   source = overlayViews(out, workspace(art));
  editorView(out, source);
  desktopView(out, art, source);
  return 0;
}
