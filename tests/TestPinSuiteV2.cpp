#include "app/Application.h"
#include "backend/CaptureBackend.h"
#include "config/Settings.h"
#include "ocr/PinText.h"
#include "pin/PinCard.h"
#include "pin/PinContent.h"
#include "pin/PinManager.h"
#include "pin/PinWindow.h"
#include "util/LatexRenderer.h"

#include <QApplication>
#include <QMimeData>
#include <QPainter>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

namespace pinpix {
namespace {

class DummyBackend final : public CaptureBackend {
public:
  QString name() const override { return QStringLiteral("dummy"); }
  bool    initialize(QString*) override { return true; }
  bool    excludeOwnWindows(bool, QString*) override { return true; }
  QVector<OutputInfo> outputs() const override { return {}; }
  QVector<WindowInfo> windows() const override { return {}; }
  void                captureRect(const QRectF&, ImageCallback) override {}
  void captureWindow(const WindowInfo&, ImageCallback) override {}
};

QImage colorBlock(QColor c, QSize s = QSize(120, 80)) {
  QImage img(s, QImage::Format_ARGB32);
  img.fill(c);
  return img;
}

}  // namespace

class TestPinSuiteV2 : public QObject {
  Q_OBJECT

private slots:
  void initTestCase() {
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName(
        QStringLiteral("pinpix-pinsuitev2-test"));
    QCoreApplication::setOrganizationName(
        QStringLiteral("pinpix-pinsuitev2-test"));
  }

  void init() {
    QSettings().clear();
    QSettings().sync();
  }

  void latexDetectionRenderingAndCard() {
    // P05: LaTeX detection does not false-positive on plain text, currency, or
    // colors
    QVERIFY(LatexRenderer::isLatexExpression(
        QStringLiteral("$$\\frac{-b \\pm \\sqrt{b^2-4ac}}{2a}$$")));
    QVERIFY(LatexRenderer::isLatexExpression(QStringLiteral("$E = mc^2$")));
    QVERIFY(LatexRenderer::isLatexExpression(
        QStringLiteral("\\sum_{i=1}^{n} x_i^2")));
    QVERIFY(!LatexRenderer::isLatexExpression(QStringLiteral("hello world")));
    QVERIFY(!LatexRenderer::isLatexExpression(QStringLiteral("#a3f8")));
    QVERIFY(!LatexRenderer::isLatexExpression(QStringLiteral("$100")));
    QVERIFY(!LatexRenderer::isLatexExpression(QStringLiteral("<b>bold</b>")));

    const QString formula
        = QStringLiteral("\\frac{\\alpha + \\sqrt{x^2 + 1}}{\\sum_{i=1}^n i}");
    const QImage img = LatexRenderer::renderImage(formula);
    QVERIFY(!img.isNull());
    QVERIFY(img.width() >= 80 && img.height() >= 48);
    const QString svg = LatexRenderer::renderToSvg(formula);
    QVERIFY(svg.startsWith(QStringLiteral("<svg")));
    const QString mathml = LatexRenderer::toMathML(formula);
    QVERIFY(mathml.contains(QStringLiteral("<mfrac>")));
    QVERIFY(mathml.contains(QStringLiteral("<msqrt>")));
    const QString omml = LatexRenderer::toOmml(formula);
    QVERIFY(omml.contains(QStringLiteral("<m:f>")));
    QVERIFY(omml.contains(QStringLiteral("<m:rad>")));

    // Clipboard content auto-detected as a formula pin card
    QMimeData data;
    data.setText(QStringLiteral("$$\\int_0^1 x^2 dx = \\frac{1}{3}$$"));
    const PinPayload payload = pinPayload(&data);
    QVERIFY(!payload.isNull());
    QVERIFY(!payload.latex.isEmpty());
    PinCard card(payload);
    QVERIFY(card.isFormulaCard());
    QSignalSpy copyText(&card, &PinCard::copyTextRequested);
    card.copy();
    QCOMPARE(copyText.size(), 1);
    QCOMPARE(copyText.first().first().toString(), payload.latex);
  }

  void fileCardOpenSignals() {
    // P04: File card emits open-file/folder signals on double-click or shortcut
    PinPayload payload;
    payload.files = {QUrl::fromLocalFile(QStringLiteral("/tmp/a.txt")),
                     QUrl::fromLocalFile(QStringLiteral("/tmp/b.txt"))};
    PinCard card(payload);
    QVERIFY(card.isFileCard());
    QSignalSpy openFile(&card, &PinCard::openFileRequested);
    QSignalSpy openFolder(&card, &PinCard::openFolderRequested);
    QTest::keyClick(&card, Qt::Key_O);
    QCOMPARE(openFile.size(), 1);
    QCOMPARE(openFile.first().first().toUrl(), payload.files.first());
    QTest::keyClick(&card, Qt::Key_O, Qt::ShiftModifier);
    QCOMPARE(openFolder.size(), 1);
    QCOMPARE(openFolder.first().first().toUrl(), payload.files.first());
  }

  void pinTopmostFiltersEffectAndFloatingTextBar() {
    // P10, P15, P16, P18
    PinWindow pin(colorBlock(QColor(200, 100, 40)), QPoint(100, 100));
    pin.setSurfaceForTest(QRect(0, 0, 800, 600));
    pin.showPin();

    // P10: Always-on-top toggle
    QVERIFY(pin.isTopmost());
    pin.setTopmost(false);
    QVERIFY(!pin.isTopmost());
    pin.setTopmost(true);
    QVERIFY(pin.isTopmost());

    // P15: Filters
    PinImageFilter filter;
    filter.grayscale  = true;
    const QImage gray = applyPinImageFilter(pin.image(), filter);
    QCOMPARE(qRed(gray.pixel(10, 10)), qGreen(gray.pixel(10, 10)));
    QCOMPARE(qGreen(gray.pixel(10, 10)), qBlue(gray.pixel(10, 10)));

    filter.grayscale = false;
    filter.invert    = true;
    pin.setImageFilter(filter);
    // P18: Copy/render pin output includes filters and border
    const QImage effect = pin.renderEffectImage();
    QVERIFY(!effect.isNull());
    const QColor effCenter
        = effect.pixelColor(effect.width() / 2, effect.height() / 2);
    QCOMPARE(effCenter.red(), 55);
    QCOMPARE(effCenter.green(), 155);
    QCOMPARE(effCenter.blue(), 215);

    // P16: Floating action bar for pin text selection
    auto* pt = pin.findChild<PinText*>();
    QVERIFY(pt);
    QVERIFY(pt->setTsv("5\t1\t1\t1\t1\t1\t10\t10\t80\t30\t95\tHello\n",
                       pin.image().size()));
    QTest::keyClick(&pin, Qt::Key_T);
    QVERIFY(pin.textMode());
    QVERIFY(pin.textActionBarRect().isEmpty());
    pt->begin(QPointF(20, 20));
    QVERIFY(!pin.textActionBarRect().isEmpty());
    QSignalSpy  translateSpy(&pin, &PinWindow::translateRequested);
    const QRect bar = pin.textActionBarRect();
    QTest::mouseClick(&pin,
                      Qt::LeftButton,
                      Qt::NoModifier,
                      QPoint(bar.right() - 10, bar.center().y()));
    QCOMPARE(translateSpy.size(), 1);
    QCOMPARE(translateSpy.first().first().toString(), QStringLiteral("Hello"));
  }

  void pinGroupsMultiSelectAndHistorySettings() {
    // P20, P21, P23, P25
    Options opt;
    opt.noCopy = true;
    Application app(opt, std::make_unique<DummyBackend>(), nullptr);
    app.m_settings->setPinHistoryMaxCount(2);
    app.m_settings->setPinHistorySortOrder(QStringLiteral("created"));

    auto* p1
        = app.pinManager()->pinLayered(LayeredImage::flat(colorBlock(Qt::red)),
                                       QPoint(40, 40));
    auto* p2 = app.pinManager()->pinLayered(
        LayeredImage::flat(colorBlock(Qt::green)),
        QPoint(80, 80));
    auto* p3
        = app.pinManager()->pinLayered(LayeredImage::flat(colorBlock(Qt::blue)),
                                       QPoint(120, 120));
    QVERIFY(p1 && p2 && p3);

    // P21: Group creation and switching
    app.pinManager()->createPinGroup(QStringLiteral("工作"));
    app.pinManager()->movePinToGroup(p2, QStringLiteral("工作"));
    app.pinManager()->switchPinGroup(QStringLiteral("工作"));
    QVERIFY(!p1->isVisible());
    QVERIFY(p2->isVisible());
    QVERIFY(!p3->isVisible());

    // Switch back to All
    app.pinManager()->switchPinGroup({});
    QVERIFY(p1->isVisible() && p2->isVisible() && p3->isVisible());

    // P20: Solo current pin & multi-select hide
    app.pinManager()->hideOtherPins(p1);
    QVERIFY(p1->isVisible() && !p2->isVisible() && !p3->isVisible());
    app.pinManager()->switchPinGroup({});
    p1->setSelected(true);
    p3->setSelected(true);
    app.pinManager()->hideSelectedPins();
    QVERIFY(!p1->isVisible() && p2->isVisible() && !p3->isVisible());

    // P23: Closed history limit and clear
    p1->closePin();
    p2->closePin();
    p3->closePin();
    QCOMPARE(app.pinManager()->closedPins().size(), 2);
    app.pinManager()->clearPinHistory();
    QVERIFY(app.pinManager()->closedPins().isEmpty());
  }
};

}  // namespace pinpix

QTEST_MAIN(pinpix::TestPinSuiteV2)
#include "TestPinSuiteV2.moc"
