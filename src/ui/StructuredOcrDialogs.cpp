// Structured OCR result dialogs (table edit/export, document layout
// Markdown/Word, formula recognition with live LaTeX preview)
#include "ui/StructuredOcrDialogs.h"

#include "i18n/I18n.h"
#include "ocr/FormulaOnnxEngine.h"
#include "ui/Theme.h"
#include "util/Clipboard.h"
#include "util/LatexRenderer.h"

#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHash>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTableWidget>
#include <QVBoxLayout>

namespace pinpix {

// ── TableResultDialog ───────────────────────────────────────────
TableResultDialog::TableResultDialog(const TableGrid& grid, QWidget* parent)
    : QDialog(parent) {
  setWindowTitle(i18n::tr("PinPix · Table Recognition (Editable)"));
  setWindowIcon(ui::appIcon());
  resize(760, 480);

  auto* root = new QVBoxLayout(this);
  m_table    = new QTableWidget(qMax(1, grid.rows), qMax(1, grid.cols), this);
  for (int r = 0; r < grid.cells.size(); ++r) {
    for (int c = 0; c < grid.cells.at(r).size(); ++c) {
      m_table->setItem(r, c, new QTableWidgetItem(grid.cells.at(r).at(c)));
    }
  }
  m_table->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
  m_table->horizontalHeader()->setStretchLastSection(true);
  root->addWidget(m_table, 1);

  auto* btns       = new QHBoxLayout();
  auto* addRowBtn  = new QPushButton(i18n::tr("+ Row"), this);
  auto* delRowBtn  = new QPushButton(i18n::tr("- Row"), this);
  auto* addColBtn  = new QPushButton(i18n::tr("+ Col"), this);
  auto* delColBtn  = new QPushButton(i18n::tr("- Col"), this);
  auto* copyTsvBtn = new QPushButton(i18n::tr("Copy as Table (TSV)"), this);
  auto* csvBtn     = new QPushButton(i18n::tr("Export CSV…"), this);
  auto* xlsxBtn    = new QPushButton(i18n::tr("Export Excel (.xlsx)…"), this);
  auto* closeBtn   = new QPushButton(i18n::tr("Close"), this);
  btns->addWidget(addRowBtn);
  btns->addWidget(delRowBtn);
  btns->addWidget(addColBtn);
  btns->addWidget(delColBtn);
  btns->addStretch(1);
  btns->addWidget(copyTsvBtn);
  btns->addWidget(csvBtn);
  btns->addWidget(xlsxBtn);
  btns->addWidget(closeBtn);
  root->addLayout(btns);

  connect(addRowBtn, &QPushButton::clicked, this, [this]() {
    m_table->insertRow(m_table->rowCount());
  });
  connect(delRowBtn, &QPushButton::clicked, this, [this]() {
    if (m_table->rowCount() > 1) {
      m_table->removeRow(m_table->currentRow() >= 0 ? m_table->currentRow()
                                                    : m_table->rowCount() - 1);
    }
  });
  connect(addColBtn, &QPushButton::clicked, this, [this]() {
    m_table->insertColumn(m_table->columnCount());
  });
  connect(delColBtn, &QPushButton::clicked, this, [this]() {
    if (m_table->columnCount() > 1) {
      m_table->removeColumn(m_table->currentColumn() >= 0
                                ? m_table->currentColumn()
                                : m_table->columnCount() - 1);
    }
  });
  connect(copyTsvBtn, &QPushButton::clicked, this, [this]() {
    Clipboard::copyText(currentGrid().toTsv());
  });
  connect(csvBtn, &QPushButton::clicked, this, [this]() {
    const QString path = QFileDialog::getSaveFileName(
        this,
        i18n::tr("Export CSV"),
        QDir::home().filePath(QStringLiteral("table.csv")),
        i18n::tr("CSV Spreadsheet (*.csv)"));
    if (path.isEmpty()) { return; }
    QSaveFile f(path);
    if (f.open(QIODevice::WriteOnly | QIODevice::Text)) {
      f.write("\xEF\xBB\xBF");  // UTF-8 BOM for Excel compatibility
      f.write(currentGrid().toCsv().toUtf8());
      f.commit();
    }
  });
  connect(xlsxBtn, &QPushButton::clicked, this, [this]() {
    const QString path = QFileDialog::getSaveFileName(
        this,
        i18n::tr("Export Excel"),
        QDir::home().filePath(QStringLiteral("table.xlsx")),
        i18n::tr("Excel Workbook (*.xlsx)"));
    if (path.isEmpty()) { return; }
    QString err;
    if (!OoxmlWriter::writeXlsx(path, currentGrid(), &err)) {
      QMessageBox::warning(this, i18n::tr("Export Failed"), err);
    }
  });
  connect(closeBtn, &QPushButton::clicked, this, &QDialog::accept);
}

TableGrid TableResultDialog::currentGrid() const {
  TableGrid g;
  g.rows = m_table->rowCount();
  g.cols = m_table->columnCount();
  g.cells.resize(g.rows);
  for (int r = 0; r < g.rows; ++r) {
    QStringList row;
    for (int c = 0; c < g.cols; ++c) {
      const auto* it = m_table->item(r, c);
      row << (it ? it->text() : QString());
    }
    g.cells[r] = std::move(row);
  }
  return g;
}

// ── DocumentResultDialog ────────────────────────────────────────
DocumentResultDialog::DocumentResultDialog(const DocumentLayout& doc,
                                           QWidget*              parent)
    : QDialog(parent), m_doc(doc) {
  setWindowTitle(i18n::tr("PinPix · Document Layout Recognition"));
  setWindowIcon(ui::appIcon());
  resize(740, 520);

  auto* root = new QVBoxLayout(this);
  m_editor   = new QPlainTextEdit(this);
  m_editor->setPlainText(doc.toMarkdown());
  root->addWidget(m_editor, 1);

  auto* btns     = new QHBoxLayout();
  auto* copyBtn  = new QPushButton(i18n::tr("Copy Markdown"), this);
  auto* mdBtn    = new QPushButton(i18n::tr("Export .md…"), this);
  auto* docxBtn  = new QPushButton(i18n::tr("Export Word (.docx)…"), this);
  auto* closeBtn = new QPushButton(i18n::tr("Close"), this);
  btns->addWidget(copyBtn);
  btns->addWidget(mdBtn);
  btns->addWidget(docxBtn);
  btns->addStretch(1);
  btns->addWidget(closeBtn);
  root->addLayout(btns);

  connect(copyBtn, &QPushButton::clicked, this, [this]() {
    Clipboard::copyText(m_editor->toPlainText());
  });
  connect(mdBtn, &QPushButton::clicked, this, [this]() {
    const QString path = QFileDialog::getSaveFileName(
        this,
        i18n::tr("Export Markdown"),
        QDir::home().filePath(QStringLiteral("document.md")),
        QStringLiteral("Markdown (*.md)"));
    if (path.isEmpty()) { return; }

    // 1) Parse only actual Markdown image syntax ![...](image_N.png), ignoring
    // plain body text mentions
    const QString   origText = m_editor->toPlainText();
    QVector<QImage> docImages;
    for (const auto& b : m_doc.blocks) {
      if (b.kind == DocumentBlock::Kind::Image && !b.image.isNull()) {
        docImages.append(b.image);
      }
    }

    static const QRegularExpression mdImgLinkRe(
        QStringLiteral(R"((!\[[^\]]*\]\()image_(\d+)\.png(\)))"));
    QVector<int> referencedIndices;
    auto         it = mdImgLinkRe.globalMatch(origText);
    while (it.hasNext()) {
      const auto m   = it.next();
      const int  idx = m.captured(2).toInt();
      if (idx >= 1 && idx <= docImages.size()
          && !referencedIndices.contains(idx)) {
        referencedIndices.append(idx);
      }
    }

    // 2) Plan conflict-free asset filenames for each referenced image (avoid
    // overwriting external images or other docs' assets)
    const QFileInfo mdInfo(path);
    const QDir      outDir = mdInfo.dir();
    QString         stem   = mdInfo.completeBaseName().trimmed();
    if (stem.isEmpty()) { stem = QStringLiteral("document"); }

    QHash<int, QString>    targetNameByIdx;
    QHash<int, QByteArray> pngBytesByIdx;
    QSet<QString>          reservedNames;
    QStringList            createdSidecars;
    auto                   rollbackSidecars = [&]() {
      for (const QString& p : createdSidecars) { QFile::remove(p); }
    };

    auto encodePng = [](const QImage& img) -> QByteArray {
      QByteArray bytes;
      QBuffer    buf(&bytes);
      buf.open(QIODevice::WriteOnly);
      if (!img.save(&buf, "PNG")) { return {}; }
      return bytes;
    };

    for (int idx : referencedIndices) {
      const QByteArray pngBytes = encodePng(docImages.at(idx - 1));
      if (pngBytes.isEmpty()) {
        QMessageBox::warning(
            this,
            i18n::tr("Export Failed"),
            i18n::tr("Failed to encode image_%1.png; document was not written.")
                .arg(idx));
        return;
      }
      pngBytesByIdx.insert(idx, pngBytes);

      const QString   defaultName = QStringLiteral("image_%1.png").arg(idx);
      const QString   defaultPath = outDir.filePath(defaultName);
      const QFileInfo existing(defaultPath);
      QString         chosenName;
      if (!existing.exists() && !existing.isSymLink()
          && !reservedNames.contains(defaultName)) {
        chosenName = defaultName;
      } else if (existing.isFile() && !existing.isSymLink()
                 && existing.size() == pngBytes.size()
                 && !reservedNames.contains(defaultName)) {
        QFile existingFile(defaultPath);
        if (existingFile.open(QIODevice::ReadOnly)
            && existingFile.readAll() == pngBytes) {
          chosenName = defaultName;  // Same document re-exported with
                                     // byte-identical asset: safe to reuse
        }
      }
      if (chosenName.isEmpty()) {
        // Assign document-scoped asset name: <stem>_image_<idx>.png,
        // incrementing suffix on collision
        for (int suffix = 0; suffix < 10000; ++suffix) {
          const QString cand
              = suffix == 0
                    ? QStringLiteral("%1_image_%2.png").arg(stem).arg(idx)
                    : QStringLiteral("%1_image_%2_%3.png")
                          .arg(stem)
                          .arg(idx)
                          .arg(suffix + 1);
          const QFileInfo candInfo(outDir.filePath(cand));
          if (!candInfo.exists() && !candInfo.isSymLink()
              && !reservedNames.contains(cand)) {
            chosenName = cand;
            break;
          }
          if (candInfo.isFile() && !candInfo.isSymLink()
              && candInfo.size() == pngBytes.size()
              && !reservedNames.contains(cand)) {
            QFile cf(candInfo.filePath());
            if (cf.open(QIODevice::ReadOnly) && cf.readAll() == pngBytes) {
              chosenName = cand;
              break;
            }
          }
        }
      }
      if (chosenName.isEmpty()) {
        QMessageBox::warning(
            this,
            i18n::tr("Export Failed"),
            i18n::tr("Could not allocate an available filename for "
                     "image_%1.png; document was not written.")
                .arg(idx));
        return;
      }
      reservedNames.insert(chosenName);
      targetNameByIdx.insert(idx, chosenName);
    }

    // 3) Write all new assets completely first; roll back and fail immediately
    // on any error so no broken .md is left behind
    for (int idx : referencedIndices) {
      const QString     fileName = targetNameByIdx.value(idx);
      const QString     imgPath  = outDir.filePath(fileName);
      const QByteArray& pngBytes = pngBytesByIdx.value(idx);
      const QFileInfo   fi(imgPath);
      if (fi.exists() && fi.isFile() && !fi.isSymLink()
          && fi.size() == pngBytes.size()) {
        QFile check(imgPath);
        if (check.open(QIODevice::ReadOnly) && check.readAll() == pngBytes) {
          continue;
        }
      }
      QSaveFile imgFile(imgPath);
      if (!imgFile.open(QIODevice::WriteOnly)
          || imgFile.write(pngBytes) != pngBytes.size() || !imgFile.commit()) {
        rollbackSidecars();
        QMessageBox::warning(this,
                             i18n::tr("Export Failed"),
                             i18n::tr("Failed to write sidecar image %1: %2")
                                 .arg(fileName, imgFile.errorString()));
        return;
      }
      createdSidecars.append(imgPath);
    }

    // 4) If asset filenames changed due to collision, rewrite Markdown image
    // links for export (without mutating editor text)
    QString outText;
    outText.reserve(origText.size() + 64);
    int  lastPos = 0;
    auto replIt  = mdImgLinkRe.globalMatch(origText);
    while (replIt.hasNext()) {
      const auto m = replIt.next();
      outText += origText.mid(lastPos, m.capturedStart() - lastPos);
      const int idx = m.captured(2).toInt();
      if (targetNameByIdx.contains(idx)) {
        outText += m.captured(1) + targetNameByIdx.value(idx) + m.captured(3);
      } else {
        outText += m.captured(0);
      }
      lastPos = m.capturedEnd();
    }
    outText += origText.mid(lastPos);

    // 5) Atomically commit main .md file only after all assets are flushed to
    // disk
    QSaveFile        f(path);
    const QByteArray mdUtf8 = outText.toUtf8();
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text)
        || f.write(mdUtf8) != mdUtf8.size() || !f.commit()) {
      rollbackSidecars();
      QMessageBox::warning(
          this,
          i18n::tr("Export Failed"),
          i18n::tr("Failed to write Markdown file: %1").arg(f.errorString()));
    }
  });
  connect(docxBtn, &QPushButton::clicked, this, [this]() {
    const QString path = QFileDialog::getSaveFileName(
        this,
        i18n::tr("Export Word Document"),
        QDir::home().filePath(QStringLiteral("document.docx")),
        i18n::tr("Word Document (*.docx)"));
    if (path.isEmpty()) { return; }
    QString err;
    if (!OoxmlWriter::writeDocx(path, currentDocument(), &err)) {
      QMessageBox::warning(this, i18n::tr("Export Failed"), err);
    }
  });
  connect(closeBtn, &QPushButton::clicked, this, &QDialog::accept);
}

DocumentLayout DocumentResultDialog::currentDocument() const {
  DocumentLayout out;
  if (!m_editor) { return m_doc; }

  // Collect figures from recognized document, mapping 1-based index to
  // image_N.png
  QVector<QImage> images;
  for (const auto& b : m_doc.blocks) {
    if (b.kind == DocumentBlock::Kind::Image && !b.image.isNull()) {
      images.append(b.image);
    }
  }

  static const QRegularExpression headingRe(
      QStringLiteral(R"(^(#{1,6})\s+(.*)$)"));
  static const QRegularExpression imageRe(
      QStringLiteral(R"(^!\[([^\]]*)\]\((?:[^)]*/)?image_(\d+)\.png\)\s*$)"));
  static const QRegularExpression tableSepRe(
      QStringLiteral(R"(^\|\s*:?-{2,}:?\s*(\|\s*:?-{2,}:?\s*)*\|?$)"));

  const QStringList lines = m_editor->toPlainText().split(u'\n');
  QStringList       paraBuf;
  auto              flushPara = [&]() {
    if (paraBuf.isEmpty()) { return; }
    DocumentBlock b;
    b.kind = DocumentBlock::Kind::Paragraph;
    b.text = paraBuf.join(u'\n').trimmed();
    if (!b.text.isEmpty()) { out.blocks.append(std::move(b)); }
    paraBuf.clear();
  };

  // Split table row per Markdown escape rules: preserve \| as literal pipe
  // inside cell instead of splitting columns
  auto parsePipeRow = [](const QString& line) -> QStringList {
    QString s = line.trimmed();
    if (s.startsWith(u'|')) { s.remove(0, 1); }
    // Strip only unescaped trailing pipe
    if (s.endsWith(u'|')) {
      int backslashes = 0;
      for (int k = s.size() - 2; k >= 0 && s.at(k) == u'\\'; --k) {
        ++backslashes;
      }
      if ((backslashes % 2) == 0) { s.chop(1); }
    }
    QStringList cells;
    QString     cur;
    for (int k = 0; k < s.size(); ++k) {
      const QChar ch = s.at(k);
      if (ch == u'\\' && k + 1 < s.size()
          && (s.at(k + 1) == u'|' || s.at(k + 1) == u'\\')) {
        cur.append(s.at(k + 1));
        ++k;
      } else if (ch == u'|') {
        cells.append(cur.trimmed());
        cur.clear();
      } else {
        cur.append(ch);
      }
    }
    cells.append(cur.trimmed());
    return cells;
  };

  for (int i = 0; i < lines.size(); ++i) {
    const QString trimmed = lines.at(i).trimmed();
    if (trimmed.isEmpty()) {
      flushPara();
      continue;
    }
    const auto hMatch = headingRe.match(trimmed);
    if (hMatch.hasMatch()) {
      flushPara();
      DocumentBlock b;
      b.kind  = DocumentBlock::Kind::Heading;
      b.level = qBound(1, int(hMatch.captured(1).size()), 3);
      b.text  = hMatch.captured(2).trimmed();
      out.blocks.append(std::move(b));
      continue;
    }
    const auto imgMatch = imageRe.match(trimmed);
    if (imgMatch.hasMatch()) {
      flushPara();
      const QString altText = imgMatch.captured(1).trimmed();
      const int     idx     = imgMatch.captured(2).toInt();
      if (idx >= 1 && idx <= images.size()) {
        DocumentBlock b;
        b.kind  = DocumentBlock::Kind::Image;
        b.image = images.at(idx - 1);
        out.blocks.append(std::move(b));
      } else {
        // Unresolvable external/missing image index: keep alt text so body
        // content is not silently dropped
        DocumentBlock b;
        b.kind = DocumentBlock::Kind::Paragraph;
        b.text = altText.isEmpty() ? trimmed : altText;
        out.blocks.append(std::move(b));
      }
      continue;
    }
    if (trimmed.startsWith(u'|') && i + 1 < lines.size()
        && tableSepRe.match(lines.at(i + 1).trimmed()).hasMatch()) {
      flushPara();
      TableGrid grid;
      grid.cells.append(parsePipeRow(trimmed));
      i += 2;  // Skip table header and separator rows
      while (i < lines.size() && lines.at(i).trimmed().startsWith(u'|')) {
        grid.cells.append(parsePipeRow(lines.at(i)));
        ++i;
      }
      --i;  // for-loop increment will advance ++i
      grid.rows = grid.cells.size();
      for (const auto& row : grid.cells) {
        grid.cols = qMax(grid.cols, int(row.size()));
      }
      for (auto& row : grid.cells) {
        while (row.size() < grid.cols) { row.append(QString()); }
      }
      DocumentBlock b;
      b.kind  = DocumentBlock::Kind::Table;
      b.table = std::move(grid);
      out.blocks.append(std::move(b));
      continue;
    }
    paraBuf.append(lines.at(i));
  }
  flushPara();
  return out;
}

// ── FormulaResultDialog ─────────────────────────────────────────
FormulaResultDialog::FormulaResultDialog(const QString& latex, QWidget* parent)
    : QDialog(parent) {
  FormulaRecognitionResult r;
  r.latex = latex;
  initUi(r, {}, {});
}

FormulaResultDialog::FormulaResultDialog(
    const FormulaRecognitionResult&  result,
    const QImage&                    sourceImage,
    const FormulaRecognitionOptions& options,
    QWidget*                         parent)
    : QDialog(parent) {
  initUi(result, sourceImage, options);
}

void FormulaResultDialog::initUi(const FormulaRecognitionResult&  result,
                                 const QImage&                    sourceImage,
                                 const FormulaRecognitionOptions& options) {
  m_sourceImage = sourceImage;
  m_options     = options;

  setWindowTitle(i18n::tr("PinPix · Math Formula Recognition"));
  setWindowIcon(ui::appIcon());
  resize(sourceImage.isNull() ? 680 : 760, 480);

  auto* root = new QVBoxLayout(this);

  // Top engine status bar + one-click offline neural model download button
  auto* topBar  = new QHBoxLayout();
  m_engineLabel = new QLabel(this);
  m_engineLabel->setObjectName(QStringLiteral("formulaEngineBanner"));
  m_engineLabel->setWordWrap(true);
  topBar->addWidget(m_engineLabel, 1);

  m_downloadModelBtn
      = new QPushButton(i18n::tr("Download Offline Neural Model (39 MB)"),
                        this);
  m_downloadModelBtn->setObjectName(QStringLiteral("downloadFormulaModel"));
  m_downloadModelBtn->setToolTip(i18n::tr(
      "Download MIT-licensed Pix2Text-MFR (INT8+KV) model locally for offline "
      "recognition of complex integrals, matrices, and multi-line formulas"));
  topBar->addWidget(m_downloadModelBtn);

  m_reRecognizeBtn = new QPushButton(i18n::tr("Re-recognize"), this);
  m_reRecognizeBtn->setObjectName(QStringLiteral("reRecognizeFormula"));
  m_reRecognizeBtn->setVisible(!m_sourceImage.isNull());
  topBar->addWidget(m_reRecognizeBtn);
  root->addLayout(topBar);

  m_downloadProgress = new QProgressBar(this);
  m_downloadProgress->setVisible(false);
  m_downloadProgress->setTextVisible(true);
  root->addWidget(m_downloadProgress);

  // Preview pane: side-by-side comparison when source image is present
  // (original formula vs live LaTeX render)
  auto* previewRow = new QHBoxLayout();
  if (!m_sourceImage.isNull()) {
    m_sourcePreview = new QLabel(this);
    m_sourcePreview->setAlignment(Qt::AlignCenter);
    m_sourcePreview->setMinimumHeight(140);
    m_sourcePreview->setFrameShape(QFrame::StyledPanel);
    m_sourcePreview->setPixmap(QPixmap::fromImage(
        m_sourceImage
            .scaled(320, 180, Qt::KeepAspectRatio, Qt::SmoothTransformation)));
    m_sourcePreview->setToolTip(i18n::tr("Original Formula Screenshot"));
    previewRow->addWidget(m_sourcePreview, 1);
  }

  m_preview = new QLabel(this);
  m_preview->setAlignment(Qt::AlignCenter);
  m_preview->setMinimumHeight(140);
  m_preview->setFrameShape(QFrame::StyledPanel);
  previewRow->addWidget(m_preview, 1);
  root->addLayout(previewRow, 1);

  m_latexEdit = new QPlainTextEdit(this);
  m_latexEdit->setObjectName(QStringLiteral("formulaLatexEdit"));
  m_latexEdit->setPlainText(result.latex);
  m_latexEdit->setMaximumHeight(110);
  root->addWidget(m_latexEdit);

  auto* btns       = new QHBoxLayout();
  auto* copyLatex  = new QPushButton(i18n::tr("Copy LaTeX"), this);
  auto* copyMathML = new QPushButton(i18n::tr("Copy MathML"), this);
  auto* copyOmml   = new QPushButton(i18n::tr("Copy Word OMML"), this);
  auto* copyImg    = new QPushButton(i18n::tr("Copy Formula Image"), this);
  auto* pinBtn     = new QPushButton(i18n::tr("Pin as Formula Card"), this);
  auto* closeBtn   = new QPushButton(i18n::tr("Close"), this);
  btns->addWidget(copyLatex);
  btns->addWidget(copyMathML);
  btns->addWidget(copyOmml);
  btns->addWidget(copyImg);
  btns->addWidget(pinBtn);
  btns->addStretch(1);
  btns->addWidget(closeBtn);
  root->addLayout(btns);

  m_downloader = new FormulaModelDownloader(this);
  connect(m_downloader,
          &FormulaModelDownloader::progressChanged,
          this,
          [this](qint64 rec, qint64 tot, const QString& file) {
            m_downloadProgress->setVisible(true);
            m_downloadProgress->setRange(0, int(qMax<qint64>(1, tot / 1024)));
            m_downloadProgress->setValue(int(rec / 1024));
            m_downloadProgress->setFormat(
                i18n::tr("Downloading %1 (%p%)").arg(file));
          });
  connect(m_downloader,
          &FormulaModelDownloader::finished,
          this,
          [this](bool ok, const QString& msg) {
            m_downloadProgress->setVisible(false);
            m_downloadModelBtn->setEnabled(true);
            if (ok) {
              m_downloadModelBtn->setVisible(false);
              if (!m_sourceImage.isNull()) {
                runReRecognize();
              } else {
                m_engineLabel->setText(msg);
              }
            } else {
              m_engineLabel->setText(
                  i18n::tr("Offline model download failed: %1").arg(msg));
            }
          });
  connect(m_downloadModelBtn, &QPushButton::clicked, this, [this]() {
    m_downloadModelBtn->setEnabled(false);
    m_downloadProgress->setVisible(true);
    m_downloadProgress->setRange(0, 0);
    m_downloader->startDownload(m_options.modelDir);
  });
  connect(m_reRecognizeBtn,
          &QPushButton::clicked,
          this,
          &FormulaResultDialog::runReRecognize);

  connect(m_latexEdit,
          &QPlainTextEdit::textChanged,
          this,
          &FormulaResultDialog::updatePreview);
  connect(copyLatex, &QPushButton::clicked, this, [this]() {
    Clipboard::copyText(currentLatex());
  });
  connect(copyMathML, &QPushButton::clicked, this, [this]() {
    Clipboard::copyText(LatexRenderer::toMathML(currentLatex()));
  });
  connect(copyOmml, &QPushButton::clicked, this, [this]() {
    Clipboard::copyText(LatexRenderer::toOmml(currentLatex()));
  });
  connect(copyImg, &QPushButton::clicked, this, [this]() {
    Clipboard::copyImage(LatexRenderer::renderImage(currentLatex()));
  });
  connect(pinBtn, &QPushButton::clicked, this, [this]() {
    emit pinFormulaRequested(currentLatex());
  });
  connect(closeBtn, &QPushButton::clicked, this, &QDialog::accept);

  refreshEngineBanner(result);
  updatePreview();
}

void FormulaResultDialog::refreshEngineBanner(
    const FormulaRecognitionResult& result) {
  const FormulaOnnxStatus st
      = FormulaOnnxEngine::probeStatus(m_options.modelDir);
  m_downloadModelBtn->setVisible(!st.modelReady);
  QString text;
  if (!result.engineLabel.isEmpty()) {
    text = i18n::tr("OCR Engine: %1 · %2 ms")
               .arg(result.engineLabel)
               .arg(result.elapsedMs);
    if (result.engine != QLatin1String("onnx") && !st.modelReady) {
      text += i18n::tr(
          "(Download offline neural model to recognize integrals, matrices, "
          "and complex formulas)");
    } else if (result.engine != QLatin1String("onnx") && !st.runtimeAvailable) {
      text += i18n::tr(
          "(libonnxruntime not detected; please install the system onnxruntime "
          "package)");
    }
  } else if (st.runtimeAvailable && st.modelReady) {
    text = i18n::tr("Offline neural model ready: Pix2Text-MFR ONNX");
  } else {
    text = i18n::tr(
        "Edit formula with live preview; copy as LaTeX / MathML / Word OMML");
  }
  m_engineLabel->setText(text);
}

void FormulaResultDialog::runReRecognize() {
  if (m_sourceImage.isNull()) { return; }
  const FormulaRecognitionResult res
      = FormulaRecognizer::recognizeDetailed(m_sourceImage, m_options);
  if (!res.latex.isEmpty()) { m_latexEdit->setPlainText(res.latex); }
  refreshEngineBanner(res);
}

QString FormulaResultDialog::currentLatex() const {
  return m_latexEdit->toPlainText().trimmed();
}

void FormulaResultDialog::updatePreview() {
  const QString src = currentLatex();
  if (src.isEmpty()) {
    m_preview->setPixmap({});
    m_preview->setText(i18n::tr("Enter or edit LaTeX formula"));
    return;
  }
  const QImage img = LatexRenderer::renderImage(src);
  if (!img.isNull()) {
    m_preview->setPixmap(QPixmap::fromImage(
        img.scaled(620, 200, Qt::KeepAspectRatio, Qt::SmoothTransformation)));
  }
}

}  // namespace pinpix
