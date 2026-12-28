#include "ocr/FormulaOnnxEngine.h"
#include "ocr/OcrEngine.h"
#include "ocr/QrReader.h"
#include "ocr/StructuredOcr.h"
#include "ocr/Translator.h"
#include "overlay/Overlay.h"
#include "ui/OcrWindow.h"
#include "ui/StructuredOcrDialogs.h"
#include "util/LatexRenderer.h"
#include "util/OoxmlWriter.h"

#include <ZXing/BitMatrix.h>
#include <ZXing/MultiFormatWriter.h>
#include <QFile>
#include <QPainter>
#include <QPlainTextEdit>
#include <QProcess>
#include <QSplitter>
#include <QTemporaryDir>
#include <QtTest>

using namespace pinpix;

class TestOcrStructuredTranslate : public QObject {
  Q_OBJECT

private slots:
  void ocrPostProcessingAndSideBySideWindow() {
    // M18: Paragraph merge, CJK-Latin smart spacing, half-width punctuation,
    // vertical reading order
    const QString merged = OcrTextTools::mergeParagraphs(
        QStringLiteral("第一行内容\n续行内容\n\n第二段"));
    QCOMPARE(merged, QStringLiteral("第一行内容续行内容\n\n第二段"));

    const QString spaced
        = OcrTextTools::smartSpacing(QStringLiteral("你 好KDE6测试123完成"));
    QCOMPARE(spaced, QStringLiteral("你好 KDE6 测试 123 完成"));

    const QString half = OcrTextTools::normalizePunctuation(
        QStringLiteral("你好，世界！（测试）"),
        true);
    QCOMPARE(half, QStringLiteral("你好,世界!(测试)"));

    const QVector<OcrTextBox> vertBoxes{
        {QRect(120, 10, 20, 20), QStringLiteral("春"), 1, 1, 1, 95},
        {QRect(120, 40, 20, 20), QStringLiteral("眠"), 1, 1, 2, 95},
        {QRect(40, 10, 20, 20), QStringLiteral("不"), 1, 1, 3, 95},
        {QRect(40, 40, 20, 20), QStringLiteral("觉"), 1, 1, 4, 95},
    };
    QCOMPARE(OcrTextTools::sortVerticalReadingOrder(vertBoxes),
             QStringLiteral("春眠\n不觉"));

    // M17: OcrWindow side-by-side view receives source image and word boxes
    OcrWindow win;
    QImage    src(200, 100, QImage::Format_ARGB32);
    src.fill(Qt::white);
    win.setSourceImage(src, vertBoxes);
    OcrResult r;
    r.ok    = true;
    r.text  = QStringLiteral("访问 https://pinpix.local 查看");
    r.lines = {r.text};
    r.boxes = vertBoxes;
    win.setResult(r);
    QCOMPARE(win.text(), r.text);
  }

  void multiFormatBarcodes1DAnd2D() {
    // M22: 1D Code128 + 2D DataMatrix decoding with format name and bounding
    // box
    auto renderCode
        = [](ZXing::BarcodeFormat fmt, const QString& val, int w, int h) {
            ZXing::MultiFormatWriter writer(fmt);
            writer.setMargin(12);
            const auto bits = writer.encode(val.toStdWString(), w, h);
            QImage im(bits.width(), bits.height(), QImage::Format_Grayscale8);
            for (int y = 0; y < im.height(); ++y) {
              for (int x = 0; x < im.width(); ++x) {
                im.scanLine(y)[x] = bits.get(x, y) ? 0 : 255;
              }
            }
            return im;
          };

    const QImage   code128 = renderCode(ZXing::BarcodeFormat::Code128,
                                        QStringLiteral("PINPIX-2026"),
                                        360,
                                        120);
    const QrResult r1      = decodeQr(code128);
    QCOMPARE(r1.texts, QStringList{QStringLiteral("PINPIX-2026")});
    QVERIFY(!r1.items.isEmpty());
    // ZXing 2.x returns "Code128"; ZXing 3.x returns "Code 128"
    QString fmt1 = r1.items.first().format;
    fmt1.remove(QLatin1Char(' '));
    QVERIFY2(fmt1.contains(QStringLiteral("Code128"), Qt::CaseInsensitive),
             qPrintable(r1.items.first().format));
    QVERIFY(r1.items.first().boundingRect.isValid());

    const QImage   dm = renderCode(ZXing::BarcodeFormat::DataMatrix,
                                   QStringLiteral("DM-42"),
                                   200,
                                   200);
    const QrResult r2 = decodeQr(dm);
    QCOMPARE(r2.texts, QStringList{QStringLiteral("DM-42")});
    QVERIFY(!r2.items.isEmpty());
    QString fmt2 = r2.items.first().format;
    fmt2.remove(QLatin1Char(' '));
    QVERIFY2(fmt2.contains(QStringLiteral("DataMatrix"), Qt::CaseInsensitive),
             qPrintable(r2.items.first().format));
  }

  void tableDocumentFormulaAndOoxmlExport() {
    // M23: Ruled table recognition + native .xlsx export
    QImage tblImg(300, 180, QImage::Format_RGB32);
    tblImg.fill(Qt::white);
    {
      QPainter p(&tblImg);
      p.setPen(QPen(Qt::black, 2));
      for (int y : {10, 65, 120, 170}) { p.drawLine(10, y, 290, y); }
      for (int x : {10, 150, 290}) { p.drawLine(x, 10, x, 170); }
    }
    const QVector<OcrTextBox> tblBoxes{
        {QRect(25, 25, 60, 20), QStringLiteral("名称"), 1, 1, 1, 95},
        {QRect(170, 25, 60, 20), QStringLiteral("数量"), 1, 1, 1, 95},
        {QRect(25, 80, 60, 20), QStringLiteral("苹果"), 1, 1, 2, 95},
        {QRect(170, 80, 40, 20), QStringLiteral("12"), 1, 1, 2, 95},
        {QRect(25, 135, 60, 20), QStringLiteral("香蕉"), 1, 1, 3, 95},
        {QRect(170, 135, 40, 20), QStringLiteral("8"), 1, 1, 3, 95},
    };
    const TableGrid grid
        = TableRecognizer::recognizeFromBoxes(tblImg, tblBoxes);
    QCOMPARE(grid.rows, 3);
    QCOMPARE(grid.cols, 2);
    QCOMPARE(grid.cells.at(1).at(0), QStringLiteral("苹果"));
    QCOMPARE(grid.cells.at(2).at(1), QStringLiteral("8"));
    QVERIFY(grid.toCsv().contains(QStringLiteral("苹果,12")));

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString       err;
    const QString xlsxPath = dir.filePath(QStringLiteral("out.xlsx"));
    QVERIFY2(OoxmlWriter::writeXlsx(xlsxPath, grid, &err), qPrintable(err));
    QFile xf(xlsxPath);
    QVERIFY(xf.open(QIODevice::ReadOnly));
    const QByteArray xbytes = xf.readAll();
    QVERIFY(xbytes.startsWith("PK\x03\x04"));  // Standard ZIP magic header
    QVERIFY(xbytes.contains("xl/worksheets/sheet1.xml"));

    // M24: Document layout (heading + paragraph + figure) recognition + native
    // .docx export
    QImage docImg(300, 260, QImage::Format_RGB32);
    docImg.fill(Qt::white);
    {
      QPainter p(&docImg);
      p.fillRect(QRect(40, 150, 220, 90),
                 QColor(40, 120, 200));  // Figure block below
    }
    const QVector<OcrTextBox> docBoxes{
        {QRect(20, 10, 180, 34), QStringLiteral("年度报告"), 1, 1, 1, 96},
        {QRect(20, 60, 240, 18),
         QStringLiteral("第一段正文内容。"),
         1,
         2,
         2,
         95},
        {QRect(20, 90, 240, 18),
         QStringLiteral("第二行正文继续。"),
         1,
         2,
         3,
         95},
    };
    const DocumentLayout doc
        = DocumentRecognizer::recognizeFromBoxes(docImg, docBoxes);
    QVERIFY(doc.blocks.size() >= 3);
    QCOMPARE(doc.blocks.at(0).kind, DocumentBlock::Kind::Heading);
    QCOMPARE(doc.blocks.at(1).kind, DocumentBlock::Kind::Paragraph);
    QCOMPARE(doc.blocks.last().kind, DocumentBlock::Kind::Image);
    QVERIFY(doc.toMarkdown().contains(QStringLiteral("# 年度报告")));

    const QString docxPath = dir.filePath(QStringLiteral("out.docx"));
    QVERIFY2(OoxmlWriter::writeDocx(docxPath, doc, &err), qPrintable(err));
    QFile df(docxPath);
    QVERIFY(df.open(QIODevice::ReadOnly));
    const QByteArray dbytes = df.readAll();
    QVERIFY(dbytes.startsWith("PK\x03\x04"));
    QVERIFY(dbytes.contains("word/document.xml"));
    QVERIFY(dbytes.contains("word/media/image1.png"));

    // M25: Fraction bar + sub/superscript formula structure recovery +
    // MathML/OMML
    QImage fImg(200, 120, QImage::Format_RGB32);
    fImg.fill(Qt::white);
    {
      QPainter p(&fImg);
      p.setPen(QPen(Qt::black, 3));
      p.drawLine(40, 60, 160, 60);  // Fraction bar
    }
    const QVector<OcrTextBox> fBoxes{
        {QRect(75, 20, 24, 28), QStringLiteral("a"), 1, 1, 1, 95},
        {QRect(102, 14, 14, 16), QStringLiteral("2"), 1, 1, 1, 95},
        {QRect(85, 72, 24, 28), QStringLiteral("b"), 1, 1, 2, 95},
    };
    const QString latex = FormulaRecognizer::recognizeFromBoxes(fImg, fBoxes);
    QVERIFY2(latex.contains(QStringLiteral("\\frac")), qPrintable(latex));
    QVERIFY2(latex.contains(QStringLiteral("^{2}")), qPrintable(latex));
    QVERIFY(LatexRenderer::toMathML(latex).contains(QStringLiteral("<mfrac>")));
    QVERIFY(LatexRenderer::toOmml(latex).contains(QStringLiteral("<m:f>")));
  }

  void offlineTranslationAndInPlaceImageTranslation() {
    // M26: Offline dictionary translation
    const auto trZh
        = Translator::translateOffline(QStringLiteral("Hello World"),
                                       QStringLiteral("zh"));
    QVERIFY(trZh.ok);
    QCOMPARE(trZh.translatedText, QStringLiteral("你好，世界"));

    const auto trEn = Translator::translateOffline(QStringLiteral("截图设置"),
                                                   QStringLiteral("en"));
    QVERIFY(trEn.ok);
    QVERIFY(trEn.translatedText.contains(QStringLiteral("Screenshot")));
    QVERIFY(trEn.translatedText.contains(QStringLiteral("Settings")));

    // M27: In-place image translation preserves background color and replaces
    // text-region pixels
    QImage src(220, 80, QImage::Format_ARGB32);
    src.fill(QColor(240, 245, 250));
    {
      QPainter p(&src);
      p.setPen(Qt::red);
      p.fillRect(QRect(20, 20, 120, 30),
                 Qt::red);  // Simulate original text ink to be painted over
    }
    const QImage translated
        = Translator::renderTranslatedImage(src,
                                            {{QRect(20, 20, 120, 30),
                                              QStringLiteral("Hello"),
                                              QStringLiteral("你好")}});
    QVERIFY(!translated.isNull());
    // Original red ink block is replaced with the sampled light gray-blue
    // background
    QVERIFY(translated.pixelColor(22, 22).red() > 200);
    QVERIFY(translated.pixelColor(22, 22).blue() > 200);
  }

  void overlayAutoDetectsBarcodeOnAnnotate() {
    // M21: Entering annotation stage asynchronously scans selection for QR
    // codes and highlights toolbar badge
    ZXing::MultiFormatWriter writer(ZXing::BarcodeFormat::QRCode);
    writer.setMargin(8);
    const auto bits
        = writer.encode(std::wstring(L"https://pinpix.local/auto-qr"),
                        180,
                        180);
    QImage qr(bits.width(), bits.height(), QImage::Format_ARGB32);
    for (int y = 0; y < qr.height(); ++y) {
      for (int x = 0; x < qr.width(); ++x) {
        qr.setPixelColor(x, y, bits.get(x, y) ? Qt::black : Qt::white);
      }
    }

    QImage screen(320, 260, QImage::Format_ARGB32);
    screen.fill(Qt::white);
    {
      QPainter p(&screen);
      p.drawImage(60, 40, qr);
    }

    Overlay overlay;
    overlay.setVirtualGeometry(QRect(0, 0, 320, 260));
    SelectionResult sel;
    sel.mode        = SelectionMode::Rect;
    sel.logicalRect = QRectF(30, 20, 240, 220);
    overlay.beginAnnotating(sel, screen, 1.0);
    QTRY_VERIFY_WITH_TIMEOUT(overlay.detectedBarcodeCount() >= 1, 5000);
    QCOMPARE(overlay.detectedBarcodes().first().text,
             QStringLiteral("https://pinpix.local/auto-qr"));
    overlay.stopSelection();
    QCOMPARE(overlay.detectedBarcodeCount(), 0);
  }

  void formulaOnnxTokenizerPreprocessAndCascade() {
    // 1) BPE ByteLevel decoder unit test (minimal valid tokenizer.json)
    QTemporaryDir td;
    QVERIFY(td.isValid());
    const QString tokPath = td.filePath(QStringLiteral("tokenizer.json"));
    {
      QFile f(tokPath);
      QVERIFY(f.open(QIODevice::WriteOnly));
      f.write(
          "{\"added_tokens\":["
          "{\"id\":0,\"content\":\"<pad>\",\"special\":true},"
          "{\"id\":1,\"content\":\"<s>\",\"special\":true},"
          "{\"id\":2,\"content\":\"</s>\",\"special\":true}],"
          "\"model\":{\"vocab\":{"
          "\"<pad>\":0,\"<s>\":1,\"</s>\":2,"
          "\"\\\\frac\":5,\"\xC4\xA0{\":6,\"a\":7,\"}\":8,\"{\":9,\"b\":10}}}");
    }
    FormulaBpeTokenizer tok;
    QString             err;
    QVERIFY2(tok.loadFromFile(tokPath, &err), qPrintable(err));
    QCOMPARE(tok.bosTokenId(), 2);
    QCOMPARE(tok.eosTokenId(), 2);
    const QString decoded = tok.decode({2, 5, 6, 7, 8, 9, 10, 8, 2});
    QCOMPARE(decoded, QStringLiteral("\\frac {a}{b}"));
    QCOMPARE(FormulaOnnxEngine::normalizeLatexOutput(
                 QStringLiteral("$$ \\frac { a } { b ^ { 2 } } $$")),
             QStringLiteral("\\frac{a}{b^{2}}"));

    // 2) Image preprocessing: verify 3x384x384 NCHW range [-1, 1] and
    // dark-background auto-inversion
    QImage darkFormula(240, 100, QImage::Format_RGB32);
    darkFormula.fill(QColor(20, 22, 26));
    {
      QPainter p(&darkFormula);
      p.setPen(Qt::white);
      p.setFont(QFont(QStringLiteral("DejaVu Serif"), 32));
      p.drawText(darkFormula.rect(), Qt::AlignCenter, QStringLiteral("x + y"));
    }
    const QVector<float> tensor
        = FormulaOnnxEngine::preprocessImage(darkFormula);
    QCOMPARE(tensor.size(), 3 * 384 * 384);
    QVERIFY2(tensor.first() > 0.7f,
             qPrintable(QString::number(tensor.first())));
    bool hasDarkInk = false;
    for (float v : tensor) {
      QVERIFY(v >= -1.01f && v <= 1.01f);
      if (v < -0.2f) { hasDarkInk = true; }
    }
    QVERIFY(hasDarkInk);

    // 3) External CLI cascade hook verification
    FormulaRecognitionOptions cliOpts;
    cliOpts.engine     = QStringLiteral("cli");
    cliOpts.cliCommand = QStringLiteral("/bin/echo \\int_0^1 x^2 dx");
    const FormulaRecognitionResult cliRes
        = FormulaRecognizer::recognizeDetailed(darkFormula, cliOpts);
    QVERIFY2(cliRes.ok(), qPrintable(cliRes.error));
    QCOMPARE(cliRes.engine, QStringLiteral("cli"));
    QVERIFY(cliRes.latex.contains(QStringLiteral("\\int_0^1")));

    // 4) If local ONNX Runtime + model are present, verify real pure-C++ neural
    // inference
    const FormulaOnnxStatus st = FormulaOnnxEngine::probeStatus();
    if (st.runtimeAvailable && st.modelReady) {
      const QImage rendered
          = LatexRenderer::renderImage(QStringLiteral("\\frac{a+b}{c^2+1}"));
      FormulaRecognitionOptions onnxOpts;
      onnxOpts.engine = QStringLiteral("onnx");
      const FormulaRecognitionResult onnxRes
          = FormulaRecognizer::recognizeDetailed(rendered, onnxOpts);
      QVERIFY2(onnxRes.ok(), qPrintable(onnxRes.error));
      QCOMPARE(onnxRes.engine, QStringLiteral("onnx"));
      QVERIFY2(onnxRes.latex.contains(QStringLiteral("\\frac")),
               qPrintable(onnxRes.latex));
    }
  }

  void documentExportValidDocxNamespaceEditsAndReverseOcrClick() {
    // M24: DOCX namespace compliance + export includes live editor edits and
    // original figures
    QTemporaryDir td;
    QVERIFY(td.isValid());
    DocumentLayout doc;
    DocumentBlock  h;
    h.kind  = DocumentBlock::Kind::Heading;
    h.level = 1;
    h.text  = QStringLiteral("Monthly Report");
    doc.blocks.append(h);

    DocumentBlock p;
    p.kind = DocumentBlock::Kind::Paragraph;
    p.text = QStringLiteral("Sales increased.");
    doc.blocks.append(p);

    DocumentBlock img;
    img.kind  = DocumentBlock::Kind::Image;
    img.image = QImage(40, 30, QImage::Format_ARGB32);
    img.image.fill(QColor(60, 120, 200));
    doc.blocks.append(img);

    DocumentResultDialog dlg(doc);
    auto*                edit = dlg.findChild<QPlainTextEdit*>();
    QVERIFY(edit);
    edit->setPlainText(edit->toPlainText() + QStringLiteral("\nRevision 7842"));

    const DocumentLayout editedDoc = dlg.currentDocument();
    QCOMPARE(editedDoc.blocks.size(), 4);
    QCOMPARE(editedDoc.blocks.at(2).kind, DocumentBlock::Kind::Image);
    QVERIFY(!editedDoc.blocks.at(2).image.isNull());
    QCOMPARE(editedDoc.blocks.at(3).text, QStringLiteral("Revision 7842"));

    const QString docxPath = td.filePath(QStringLiteral("edited.docx"));
    QString       err;
    QVERIFY2(OoxmlWriter::writeDocx(docxPath, editedDoc, &err),
             qPrintable(err));

    // Verify with system python3 that ZIP integrity, WordprocessingML
    // namespaces, edited text, and PNG all exist
    QProcess py;
    py.start(
        QStringLiteral("python3"),
        {QStringLiteral("-c"),
         QStringLiteral(
             "import sys, zipfile, xml.etree.ElementTree as ET\n"
             "with zipfile.ZipFile(sys.argv[1]) as z:\n"
             "    assert z.testzip() is None\n"
             "    raw = z.read('word/document.xml')\n"
             "    assert "
             "b'http://schemas.openxmlformats.org/wordprocessingml/2006/main' "
             "in raw\n"
             "    assert b'/2006/wordprocessingml/main' not in raw\n"
             "    root = ET.fromstring(raw)\n"
             "    ns = {'w': "
             "'http://schemas.openxmlformats.org/wordprocessingml/2006/main'}\n"
             "    body = root.find('w:body', ns)\n"
             "    assert body is not None\n"
             "    texts = [t.text for t in body.findall('.//w:t', ns) if "
             "t.text]\n"
             "    assert 'Revision 7842' in texts, texts\n"
             "    assert any(n.startswith('word/media/') for n in "
             "z.namelist())\n"),
         docxPath});
    QVERIFY(py.waitForFinished(5000));
    QCOMPARE(py.exitCode(), 0);

    // M17: Clicking a later word then an earlier word in OcrWindow must select
    // the earlier word properly
    QImage src(320, 140, QImage::Format_RGB32);
    src.fill(Qt::white);
    OcrResult ocrRes;
    ocrRes.ok    = true;
    ocrRes.text  = QStringLiteral("Hello World\nSave File");
    ocrRes.lines = {QStringLiteral("Hello World"), QStringLiteral("Save File")};
    ocrRes.boxes = {
        {QRect(20, 20, 80, 30), QStringLiteral("Hello"), 1, 1, 1, 95},
        {QRect(110, 20, 80, 30), QStringLiteral("World"), 1, 1, 1, 95},
        {QRect(20, 80, 80, 30), QStringLiteral("Save"), 1, 1, 2, 95},
        {QRect(110, 80, 80, 30), QStringLiteral("File"), 1, 1, 2, 95},
    };
    OcrWindow ocrWin;
    ocrWin.resize(900, 420);
    ocrWin.setSourceImage(src, ocrRes.boxes);
    ocrWin.setResult(ocrRes);
    ocrWin.show();
    QApplication::processEvents();
    auto* ocrEdit  = ocrWin.findChild<QPlainTextEdit*>();
    auto* splitter = ocrWin.findChild<QSplitter*>();
    QVERIFY(ocrEdit && splitter);
    QWidget* imgView = splitter->widget(0);
    QVERIFY(imgView);
    imgView->grab();
    const QRect  avail = imgView->rect().adjusted(8, 8, -8, -8);
    const double z     = qMin(1.0,
                              qMin(double(avail.width()) / src.width(),
                                   double(avail.height()) / src.height()));
    const QPoint origin
        = avail.center()
          - QPoint(qRound(z * src.width()) / 2, qRound(z * src.height()) / 2);
    auto clickBox = [&](int idx) {
      const QRect b = ocrRes.boxes.at(idx).box;
      const QRect mapped(origin + b.topLeft() * z, b.size() * z);
      QTest::mouseClick(imgView,
                        Qt::LeftButton,
                        Qt::NoModifier,
                        mapped.center());
      QApplication::processEvents();
      return ocrEdit->textCursor().selectedText();
    };
    QCOMPARE(clickBox(2), QStringLiteral("Save"));
    QCOMPARE(clickBox(0), QStringLiteral("Hello"));

    // R06: Substrings (Discount/Count), case (SAVE/Save), and cross-block line
    // resets must resolve accurately
    OcrResult subRes;
    subRes.ok    = true;
    subRes.text  = QStringLiteral("Discount\nCount");
    subRes.lines = {QStringLiteral("Discount"), QStringLiteral("Count")};
    subRes.boxes = {
        {QRect(20, 20, 140, 30), QStringLiteral("Discount"), 1, 1, 1, 95},
        {QRect(20, 80, 100, 30), QStringLiteral("Count"), 2, 1, 1, 95},
    };
    OcrWindow subWin;
    subWin.resize(900, 420);
    subWin.setSourceImage(src, subRes.boxes);
    subWin.setResult(subRes);
    subWin.show();
    QApplication::processEvents();
    auto* subEdit  = subWin.findChild<QPlainTextEdit*>();
    auto* subSplit = subWin.findChild<QSplitter*>();
    QVERIFY(subEdit && subSplit);
    QWidget* subView = subSplit->widget(0);
    subView->grab();
    const QRect  sAvail = subView->rect().adjusted(8, 8, -8, -8);
    const double sz     = qMin(1.0,
                               qMin(double(sAvail.width()) / src.width(),
                                    double(sAvail.height()) / src.height()));
    const QPoint sOrigin
        = sAvail.center()
          - QPoint(qRound(sz * src.width()) / 2, qRound(sz * src.height()) / 2);
    const QRect box1(sOrigin + subRes.boxes.at(1).box.topLeft() * sz,
                     subRes.boxes.at(1).box.size() * sz);
    QTest::mouseClick(subView, Qt::LeftButton, Qt::NoModifier, box1.center());
    QApplication::processEvents();
    QCOMPARE(subEdit->textCursor().selectionStart(), 9);
    QCOMPARE(subEdit->textCursor().selectedText(), QStringLiteral("Count"));

    // R07: Single-column tables and escaped pipes A\|B roundtrip + unresolvable
    // images keep alt text
    DocumentLayout tblDoc;
    DocumentBlock  tb;
    tb.kind        = DocumentBlock::Kind::Table;
    tb.table.rows  = 2;
    tb.table.cols  = 2;
    tb.table.cells = {{QStringLiteral("Name"), QStringLiteral("Value")},
                      {QStringLiteral("A|B"), QStringLiteral("17")}};
    tblDoc.blocks.append(tb);
    DocumentResultDialog tblDlg(tblDoc);
    const DocumentLayout parsedTbl = tblDlg.currentDocument();
    QCOMPARE(parsedTbl.blocks.size(), 1);
    QCOMPARE(parsedTbl.blocks.first().table.cols, 2);
    QCOMPARE(parsedTbl.blocks.first().table.cells, tb.table.cells);

    DocumentLayout singleCol;
    DocumentBlock  sb;
    sb.kind        = DocumentBlock::Kind::Table;
    sb.table.rows  = 2;
    sb.table.cols  = 1;
    sb.table.cells = {{QStringLiteral("单列")}, {QStringLiteral("蓝色")}};
    singleCol.blocks.append(sb);
    DocumentResultDialog scDlg(singleCol);
    const DocumentLayout parsedSc = scDlg.currentDocument();
    QCOMPARE(parsedSc.blocks.size(), 1);
    QCOMPARE(parsedSc.blocks.first().kind, DocumentBlock::Kind::Table);
    QCOMPARE(parsedSc.blocks.first().table.cells, sb.table.cells);

    // R08: XLSX preserves leading-zero IDs and >53-bit integers as shared
    // strings
    TableGrid idGrid;
    idGrid.rows  = 3;
    idGrid.cols  = 2;
    idGrid.cells = {
        {QStringLiteral("普通"), QStringLiteral("123")},
        {QStringLiteral("工号"), QStringLiteral("001234")},
        {QStringLiteral("长号"), QStringLiteral("9007199254740993")},
    };
    const QString xlsxPath = td.filePath(QStringLiteral("ids.xlsx"));
    QVERIFY2(OoxmlWriter::writeXlsx(xlsxPath, idGrid, &err), qPrintable(err));
    QProcess pyXlsx;
    pyXlsx.start(
        QStringLiteral("python3"),
        {QStringLiteral("-c"),
         QStringLiteral(
             "import sys, zipfile, xml.etree.ElementTree as ET\n"
             "with zipfile.ZipFile(sys.argv[1]) as z:\n"
             "    ss = [''.join(s.itertext()) for s in "
             "ET.fromstring(z.read('xl/sharedStrings.xml'))]\n"
             "    cells = {c.get('r'): (c.get('t', 'n'), c.findtext('{*}v')) "
             "for c in "
             "ET.fromstring(z.read('xl/worksheets/sheet1.xml')).findall('.//"
             "{*}c')}\n"
             "    assert cells['B1'] == ('n', '123'), cells['B1']\n"
             "    assert cells['B2'][0] == 's' and ss[int(cells['B2'][1])] == "
             "'001234', cells['B2']\n"
             "    assert cells['B3'][0] == 's' and ss[int(cells['B3'][1])] == "
             "'9007199254740993', cells['B3']\n"),
         xlsxPath});
    QVERIFY(pyXlsx.waitForFinished(5000));
    QCOMPARE(pyXlsx.exitCode(), 0);
  }
};

QTEST_MAIN(TestOcrStructuredTranslate)
#include "TestOcrStructuredTranslate.moc"
