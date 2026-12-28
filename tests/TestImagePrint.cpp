#include "editor/EditorWindow.h"
#include "editor/ImagePrint.h"

#include <QAction>
#include <QFile>
#include <QPrinter>
#include <QTemporaryDir>
#include <QtTest>

using namespace pinpix;

class TestImagePrint : public QObject {
  Q_OBJECT

private slots:
  void fitsLandscapeAndFlattensTransparency() {
    QImage image(40, 20, QImage::Format_ARGB32);
    image.fill(Qt::transparent);
    for (int y = 0; y < image.height(); ++y) {
      for (int x = 20; x < image.width(); ++x) {
        image.setPixelColor(x, y, QColor(255, 0, 0, 128));
      }
    }
    image.setDevicePixelRatio(2.0);
    QImage page(80, 100, QImage::Format_RGB32);
    page.fill(Qt::black);
    QVERIFY(printImagePage(page, image));
    QCOMPARE(page.pixelColor(10, 29), QColor(Qt::black));
    QCOMPARE(page.pixelColor(10, 30), QColor(Qt::white));
    QCOMPARE(page.pixelColor(70, 69), QColor(255, 127, 127));
    QCOMPARE(page.pixelColor(70, 70), QColor(Qt::black));
    QCOMPARE(image.pixelColor(0, 0).alpha(), 0);
    QCOMPARE(image.devicePixelRatio(), 2.0);
  }

  void centersPortraitWithoutCropping() {
    QImage image(20, 40, QImage::Format_RGB32);
    image.fill(Qt::blue);
    QImage page(120, 60, QImage::Format_RGB32);
    page.fill(Qt::black);
    QVERIFY(printImagePage(page, image));
    QCOMPARE(page.pixelColor(44, 0), QColor(Qt::black));
    QCOMPARE(page.pixelColor(45, 0), QColor(Qt::blue));
    QCOMPARE(page.pixelColor(74, 59), QColor(Qt::blue));
    QCOMPARE(page.pixelColor(75, 59), QColor(Qt::black));
  }

  void pdfOutput() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QFile    pdf(dir.filePath(QStringLiteral("截图.pdf")));
    QPrinter printer(QPrinter::HighResolution);
    printer.setOutputFormat(QPrinter::PdfFormat);
    printer.setOutputFileName(pdf.fileName());
    QVERIFY(!printImagePage(printer, QImage()));
    QVERIFY(!pdf.exists());

    QImage image(320, 200, QImage::Format_ARGB32);
    image.fill(QColor(10, 80, 200, 128));
    QVERIFY(printImagePage(printer, image));
    QVERIFY(pdf.open(QIODevice::ReadOnly));
    const QByteArray data = pdf.readAll();
    QVERIFY(data.startsWith("%PDF-"));
    QVERIFY(data.contains("/Image"));
    QVERIFY(data.trimmed().endsWith("%%EOF"));
  }

  void editorShortcut() {
    QImage image(120, 60, QImage::Format_RGB32);
    image.fill(Qt::white);
    EditorWindow editor(image);
    int          count = 0;
    for (auto* action : editor.findChildren<QAction*>()) {
      if (action->shortcut() != QKeySequence(QStringLiteral("Ctrl+P"))) {
        continue;
      }
      ++count;
      QVERIFY(action->isEnabled());
      QVERIFY(action->text().contains(QStringLiteral("Print")));
      QVERIFY(action->toolTip().contains(QStringLiteral("PDF")));
    }
    QCOMPARE(count, 1);
  }
};

QTEST_MAIN(TestImagePrint)
#include "TestImagePrint.moc"
