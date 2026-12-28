#include "ui/OcrWindow.h"

#include "i18n/I18n.h"
#include "ui/Theme.h"
#include "util/Clipboard.h"
#include "util/Log.h"

#include <QCloseEvent>
#include <QComboBox>
#include <QDesktopServices>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSplitter>
#include <QTextBlock>
#include <QTextStream>
#include <QUrl>
#include <QVBoxLayout>

namespace pinpix {

class OcrImageView final : public QWidget {
  Q_OBJECT

public:
  explicit OcrImageView(QWidget* parent = nullptr) : QWidget(parent) {
    setMinimumWidth(240);
  }

  void setData(const QImage& image, const QVector<OcrTextBox>& boxes) {
    m_image = image;
    m_boxes = boxes;
    m_boxLineIndices.clear();
    m_boxLineIndices.reserve(boxes.size());
    int lineIdx = -1;
    int lastB = -1, lastP = -1, lastL = -1;
    for (const auto& b : m_boxes) {
      if (b.block != lastB || b.paragraph != lastP || b.line != lastL) {
        ++lineIdx;
        lastB = b.block;
        lastP = b.paragraph;
        lastL = b.line;
      }
      m_boxLineIndices.append(lineIdx);
    }
    m_activeLine = -1;
    update();
  }

  void setActiveLine(int lineIndex) {
    if (m_activeLine != lineIndex) {
      m_activeLine = lineIndex;
      update();
    }
  }

signals:
  void boxClicked(int boxIndex);

protected:
  void paintEvent(QPaintEvent*) override {
    QPainter p(this);
    p.fillRect(rect(), palette().color(QPalette::Window).darker(108));
    if (m_image.isNull()) { return; }
    const QRect avail = rect().adjusted(8, 8, -8, -8);
    m_scale = qMin(1.0,
                   qMin(double(avail.width()) / double(m_image.width()),
                        double(avail.height()) / double(m_image.height())));
    const QSize sz(qMax(1, qRound(m_image.width() * m_scale)),
                   qMax(1, qRound(m_image.height() * m_scale)));
    m_drawRect = QRect(avail.center().x() - sz.width() / 2,
                       avail.center().y() - sz.height() / 2,
                       sz.width(),
                       sz.height());
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    p.drawImage(m_drawRect, m_image);

    for (int i = 0; i < m_boxes.size(); ++i) {
      const QRect  b = m_boxes.at(i).box;
      const QRectF r(m_drawRect.left() + b.left() * m_scale,
                     m_drawRect.top() + b.top() * m_scale,
                     b.width() * m_scale,
                     b.height() * m_scale);
      const bool   active = m_activeLine >= 0 && i < m_boxLineIndices.size()
                            && m_boxLineIndices.at(i) == m_activeLine;
      p.setPen(QPen(active ? QColor(255, 149, 0) : QColor(61, 174, 255, 140),
                    active ? 2 : 1));
      p.setBrush(active ? QColor(255, 149, 0, 50) : QColor(61, 174, 255, 22));
      p.drawRect(r);
    }
  }

  void mousePressEvent(QMouseEvent* event) override {
    if (event->button() != Qt::LeftButton || m_image.isNull() || m_scale <= 0) {
      return;
    }
    const QPoint imgPt(
        qRound((event->position().x() - m_drawRect.left()) / m_scale),
        qRound((event->position().y() - m_drawRect.top()) / m_scale));
    for (int i = 0; i < m_boxes.size(); ++i) {
      if (m_boxes.at(i).box.contains(imgPt)) {
        emit boxClicked(i);
        return;
      }
    }
  }

private:
  QImage              m_image;
  QVector<OcrTextBox> m_boxes;
  QVector<int>        m_boxLineIndices;
  QRect               m_drawRect;
  double              m_scale      = 1.0;
  int                 m_activeLine = -1;
};

OcrWindow::OcrWindow(QWidget* parent) : QWidget(parent) {
  setWindowTitle(i18n::tr("PinPix · Text Recognition (OCR)"));
  setWindowIcon(ui::appIcon());
  resize(880, 540);

  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(ui::spec::cardPadding,
                             ui::spec::cardPadding,
                             ui::spec::cardPadding,
                             ui::spec::cardPadding);
  layout->setSpacing(ui::spec::gap);

  // Top toolbar: language selector, text post-processing, and structured OCR /
  // translation actions.
  auto* toolRow = new QHBoxLayout();
  toolRow->setSpacing(6);
  m_langCombo = new QComboBox(this);
  m_langCombo->addItem(i18n::tr("Auto (ZH+EN)"), QStringLiteral("chi_sim+eng"));
  m_langCombo->addItem(i18n::tr("Simplified Chinese Only"),
                       QStringLiteral("chi_sim"));
  m_langCombo->addItem(i18n::tr("English Only"), QStringLiteral("eng"));
  QStringList installed;
  if (OcrEngine::available(&installed)) {
    for (const QString& lang : installed) {
      if (lang != QLatin1String("chi_sim") && lang != QLatin1String("eng")
          && lang != QLatin1String("osd") && m_langCombo->findData(lang) < 0) {
        m_langCombo->addItem(lang, lang);
      }
    }
  }
  auto* reOcrBtn   = new QPushButton(i18n::tr("Re-recognize"), this);
  auto* mergeBtn   = new QPushButton(i18n::tr("Merge Paragraphs"), this);
  auto* spaceBtn   = new QPushButton(i18n::tr("Smart Space"), this);
  auto* punctBtn   = new QPushButton(i18n::tr("Half-width punctuation"), this);
  auto* vertBtn    = new QPushButton(i18n::tr("Vertical Reflow"), this);
  auto* tableBtn   = new QPushButton(i18n::tr("Table"), this);
  auto* docBtn     = new QPushButton(i18n::tr("Document"), this);
  auto* formulaBtn = new QPushButton(i18n::tr("Formula"), this);
  auto* transBtn   = new QPushButton(i18n::tr("Translate"), this);
  toolRow->addWidget(m_langCombo);
  toolRow->addWidget(reOcrBtn);
  toolRow->addWidget(mergeBtn);
  toolRow->addWidget(spaceBtn);
  toolRow->addWidget(punctBtn);
  toolRow->addWidget(vertBtn);
  toolRow->addStretch(1);
  toolRow->addWidget(tableBtn);
  toolRow->addWidget(docBtn);
  toolRow->addWidget(formulaBtn);
  toolRow->addWidget(transBtn);
  layout->addLayout(toolRow);

  m_status = new QLabel(this);
  m_status->setTextInteractionFlags(Qt::TextSelectableByMouse);
  layout->addWidget(m_status);

  // Side-by-side image and text view (left pane stays hidden when no source
  // image is set).
  auto* splitter = new QSplitter(Qt::Horizontal, this);
  m_imageView    = new OcrImageView(splitter);
  m_imageView->hide();
  m_editor = new QPlainTextEdit(splitter);
  m_editor->setLineWrapMode(QPlainTextEdit::WidgetWidth);
  splitter->addWidget(m_imageView);
  splitter->addWidget(m_editor);
  splitter->setStretchFactor(0, 1);
  splitter->setStretchFactor(1, 1);
  layout->addWidget(splitter, 1);

  auto* buttons = new QHBoxLayout();
  buttons->setSpacing(ui::spec::gap);
  auto* copyAll = new QPushButton(i18n::tr("Copy All"), this);
  copyAll->setIcon(ui::iconCopy());
  auto* copySelection = new QPushButton(i18n::tr("Copy Selected"), this);
  m_openUrlBtn        = new QPushButton(i18n::tr("Open Link"), this);
  m_openUrlBtn->hide();
  auto* close = new QPushButton(i18n::tr("Close"), this);
  close->setIcon(ui::iconClose());
  buttons->addWidget(copyAll);
  buttons->addWidget(copySelection);
  buttons->addWidget(m_openUrlBtn);
  buttons->addStretch(1);
  buttons->addWidget(close);
  layout->addLayout(buttons);

  connect(copyAll, &QPushButton::clicked, this, &OcrWindow::copyAll);
  connect(copySelection,
          &QPushButton::clicked,
          this,
          &OcrWindow::copySelection);
  connect(m_openUrlBtn, &QPushButton::clicked, this, [this]() {
    if (!m_firstUrl.isEmpty()) { QDesktopServices::openUrl(QUrl(m_firstUrl)); }
  });
  connect(close, &QPushButton::clicked, this, &OcrWindow::close);
  connect(mergeBtn, &QPushButton::clicked, this, [this]() {
    m_editor->setPlainText(
        OcrTextTools::mergeParagraphs(m_editor->toPlainText()));
  });
  connect(spaceBtn, &QPushButton::clicked, this, [this]() {
    m_editor->setPlainText(OcrTextTools::smartSpacing(m_editor->toPlainText()));
  });
  connect(punctBtn, &QPushButton::clicked, this, [this]() {
    m_editor->setPlainText(
        OcrTextTools::normalizePunctuation(m_editor->toPlainText(), true));
  });
  connect(vertBtn, &QPushButton::clicked, this, [this]() {
    if (!m_boxes.isEmpty()) {
      m_editor->setPlainText(OcrTextTools::sortVerticalReadingOrder(m_boxes));
    }
  });
  connect(reOcrBtn, &QPushButton::clicked, this, [this]() {
    if (!m_sourceImage.isNull()) {
      const QStringList langs
          = m_langCombo->currentData().toString().split(u'+',
                                                        Qt::SkipEmptyParts);
      m_status->setText(
          i18n::tr("Re-recognizing with %1…").arg(langs.join(u'+')));
      emit reOcrRequested(m_sourceImage, langs);
    }
  });
  connect(tableBtn, &QPushButton::clicked, this, [this]() {
    if (!m_sourceImage.isNull()) { emit tableOcrRequested(m_sourceImage); }
  });
  connect(docBtn, &QPushButton::clicked, this, [this]() {
    if (!m_sourceImage.isNull()) { emit documentOcrRequested(m_sourceImage); }
  });
  connect(formulaBtn, &QPushButton::clicked, this, [this]() {
    if (!m_sourceImage.isNull()) { emit formulaOcrRequested(m_sourceImage); }
  });
  connect(transBtn, &QPushButton::clicked, this, [this]() {
    emit translateRequested(m_editor->toPlainText(), m_sourceImage, m_boxes);
  });
  connect(m_editor->document(),
          &QTextDocument::contentsChange,
          this,
          &OcrWindow::onDocumentContentsChange);
  connect(m_editor,
          &QPlainTextEdit::cursorPositionChanged,
          this,
          &OcrWindow::highlightCurrentLineBox);
  connect(m_imageView, &OcrImageView::boxClicked, this, [this](int idx) {
    if (idx < 0 || idx >= m_boxes.size()) { return; }
    if (idx < m_boxRanges.size()) {
      const auto range  = m_boxRanges.at(idx);
      const int  docLen = m_editor->document()->characterCount() - 1;
      if (range.first >= 0 && range.second > range.first
          && range.second <= docLen) {
        QTextCursor cursor = m_editor->textCursor();
        cursor.setPosition(range.first);
        cursor.setPosition(range.second, QTextCursor::KeepAnchor);
        m_editor->setTextCursor(cursor);
        if (idx < m_boxLineIndices.size()) {
          m_imageView->setActiveLine(m_boxLineIndices.at(idx));
        }
        return;
      }
    }
    // Fallback: if this box has no tracked range yet, run a case-sensitive
    // search within its line.
    const QString needle = m_boxes.at(idx).text;
    if (needle.isEmpty()) { return; }
    const int lineIdx
        = idx < m_boxLineIndices.size() ? m_boxLineIndices.at(idx) : -1;
    if (lineIdx >= 0) {
      const QTextBlock blk = m_editor->document()->findBlockByNumber(lineIdx);
      if (blk.isValid()) {
        const int rel = blk.text().indexOf(needle, 0, Qt::CaseSensitive);
        if (rel >= 0) {
          QTextCursor cursor = m_editor->textCursor();
          cursor.setPosition(blk.position() + rel);
          cursor.setPosition(blk.position() + rel + needle.size(),
                             QTextCursor::KeepAnchor);
          m_editor->setTextCursor(cursor);
          m_imageView->setActiveLine(lineIdx);
          return;
        }
      }
    }
  });
}

void OcrWindow::setSourceImage(const QImage&              image,
                               const QVector<OcrTextBox>& boxes) {
  m_sourceImage = image;
  if (!boxes.isEmpty()) { m_boxes = boxes; }
  m_imageView->setData(m_sourceImage, m_boxes);
  m_imageView->setVisible(!m_sourceImage.isNull());
  rebuildBoxRanges();
}

void OcrWindow::rebuildBoxRanges() {
  m_boxLineIndices.clear();
  m_boxRanges.clear();
  if (m_boxes.isEmpty() || !m_editor) { return; }

  m_boxLineIndices.reserve(m_boxes.size());
  m_boxRanges.reserve(m_boxes.size());

  int lineIdx = -1;
  int lastB = -1, lastP = -1, lastL = -1;
  int prevLineIdx         = -1;
  int searchOffsetInBlock = 0;

  for (const auto& b : m_boxes) {
    if (b.block != lastB || b.paragraph != lastP || b.line != lastL) {
      ++lineIdx;
      lastB = b.block;
      lastP = b.paragraph;
      lastL = b.line;
    }
    m_boxLineIndices.append(lineIdx);
    if (lineIdx != prevLineIdx) {
      prevLineIdx         = lineIdx;
      searchOffsetInBlock = 0;
    }

    const QTextBlock blk = m_editor->document()->findBlockByNumber(lineIdx);
    if (!blk.isValid() || b.text.isEmpty()) {
      m_boxRanges.append({-1, -1});
      continue;
    }
    const QString lineText = blk.text();
    int           rel      = -1;
    // Prefer a case-sensitive whole-word match on this line so substrings of
    // earlier words do not steal the range.
    int scan = searchOffsetInBlock;
    while (scan <= lineText.size() - b.text.size()) {
      const int hit = lineText.indexOf(b.text, scan, Qt::CaseSensitive);
      if (hit < 0) { break; }
      const bool leftOk = (hit == 0) || lineText.at(hit - 1).isSpace();
      const int  endHit = hit + b.text.size();
      const bool rightOk
          = (endHit == lineText.size()) || lineText.at(endHit).isSpace();
      if (leftOk && rightOk) {
        rel = hit;
        break;
      }
      if (rel < 0) { rel = hit; }
      scan = hit + 1;
    }
    if (rel >= 0) {
      const int start = blk.position() + rel;
      const int end   = start + b.text.size();
      m_boxRanges.append({start, end});
      searchOffsetInBlock = rel + b.text.size();
    } else {
      m_boxRanges.append({-1, -1});
    }
  }
}

void OcrWindow::onDocumentContentsChange(int position,
                                         int charsRemoved,
                                         int charsAdded) {
  if (m_rebuildingRanges || m_boxRanges.isEmpty()) { return; }
  const int delta      = charsAdded - charsRemoved;
  const int removedEnd = position + charsRemoved;
  const int docLen     = qMax(0, m_editor->document()->characterCount() - 1);
  for (auto& range : m_boxRanges) {
    if (range.first < 0) { continue; }
    if (removedEnd <= range.first) {
      range.first  = qBound(0, range.first + delta, docLen);
      range.second = qBound(range.first, range.second + delta, docLen);
    } else if (position >= range.second) {
      // Edit is after this range; leave unchanged.
    } else {
      // Edit overlaps this box; stretch or shrink its tracked span accordingly.
      range.first  = qBound(0, qMin(range.first, position), docLen);
      range.second = qBound(range.first,
                            qMax(range.first, range.second + delta),
                            docLen);
    }
  }
}

void OcrWindow::updateUrlButton() {
  static const QRegularExpression urlRe(
      QStringLiteral(R"(https?://[^\s<>"]+)"));
  const auto match = urlRe.match(m_editor->toPlainText());
  m_firstUrl       = match.hasMatch() ? match.captured(0) : QString();
  if (m_openUrlBtn) { m_openUrlBtn->setVisible(!m_firstUrl.isEmpty()); }
}

void OcrWindow::highlightCurrentLineBox() {
  if (!m_imageView || m_boxes.isEmpty()) { return; }
  const int blockNum = m_editor->textCursor().blockNumber();
  if (m_boxLineIndices.contains(blockNum)) {
    m_imageView->setActiveLine(blockNum);
  } else {
    m_imageView->setActiveLine(-1);
  }
}

void OcrWindow::setQrText(const QStringList& texts, const QString& message) {
  // Only show plain text. Reading a QR code must never navigate or copy
  // automatically.
  m_editor->setLineWrapMode(QPlainTextEdit::WidgetWidth);
  m_editor->setPlainText(texts.join(QStringLiteral("\n\n")));
  m_status->setWordWrap(true);
  m_status->setText(texts.isEmpty()
                        ? message
                        : i18n::tr("Recognized %1 distinct item(s) · Decoded "
                                   "locally, links will not open automatically")
                              .arg(texts.size()));
  for (auto* button : findChildren<QPushButton*>()) {
    if (button->text() == i18n::tr("Copy All")
        || button->text() == i18n::tr("Copy Selected")) {
      button->setEnabled(!texts.isEmpty());
    }
  }
  updateUrlButton();
}

void OcrWindow::setResult(const OcrResult& result) {
  if (!result.boxes.isEmpty()) {
    m_boxes = result.boxes;
    if (!m_sourceImage.isNull()) {
      m_imageView->setData(m_sourceImage, m_boxes);
    }
  }
  m_rebuildingRanges = true;
  m_editor->setPlainText(result.ok ? result.text : result.error);
  m_rebuildingRanges = false;
  rebuildBoxRanges();
  highlightCurrentLineBox();
  m_status->setText(
      result.ok ? i18n::tr("Recognition complete · %1 · %2 line(s)")
                      .arg(result.summary())
                      .arg(result.lines.size())
                : i18n::tr("Recognition failed · %1").arg(result.error));
  updateUrlButton();
  QTextStream(stdout) << "OCR_WINDOW ok=" << (result.ok ? 1 : 0)
                      << " lines=" << result.lines.size()
                      << " elapsedMs=" << result.elapsedMs << "\n";
  QTextStream(stdout).flush();
}

QString OcrWindow::text() const {
  return m_editor ? m_editor->toPlainText() : QString();
}

QString OcrWindow::statusText() const {
  return m_status ? m_status->text() : QString();
}

void OcrWindow::copyAll() {
  const QString text = m_editor->toPlainText();
  QString       error;
  const bool    ok = Clipboard::copyText(text, &error);
  QTextStream   out(stdout);
  out << (ok ? "OCR_COPY ok chars=" : "OCR_COPY_ERROR ")
      << (ok ? QString::number(text.size()) : error) << "\n";
  out.flush();
  m_status->setText(ok ? i18n::tr("Copied all %1 character(s)").arg(text.size())
                       : i18n::tr("Copy failed: %1").arg(error));
}

void OcrWindow::copySelection() {
  const QString selected = m_editor->textCursor().selectedText();
  if (selected.isEmpty()) {
    const QString line = m_editor->textCursor().block().text();
    QString       error;
    const bool    ok = Clipboard::copyText(line, &error);
    QTextStream   out(stdout);
    out << (ok ? "OCR_COPY_LINE ok chars=" : "OCR_COPY_LINE_ERROR ")
        << (ok ? QString::number(line.size()) : error) << "\n";
    out.flush();
    m_status->setText(
        ok ? i18n::tr("Copied current line (%1 character(s))").arg(line.size())
           : i18n::tr("Copy failed: %1").arg(error));
    return;
  }
  QString     error;
  const bool  ok = Clipboard::copyText(selected, &error);
  QTextStream out(stdout);
  out << (ok ? "OCR_COPY_SELECTION ok chars=" : "OCR_COPY_SELECTION_ERROR ")
      << (ok ? QString::number(selected.size()) : error) << "\n";
  out.flush();
  m_status->setText(
      ok ? i18n::tr("Copied %1 selected character(s)").arg(selected.size())
         : i18n::tr("Copy failed: %1").arg(error));
}

void OcrWindow::keyPressEvent(QKeyEvent* event) {
  if (event->key() == Qt::Key_Escape) {
    close();
    return;
  }
  if ((event->modifiers() & Qt::ControlModifier) && event->key() == Qt::Key_C
      && m_editor->textCursor().hasSelection()) {
    copySelection();
    return;
  }
  QWidget::keyPressEvent(event);
}

void OcrWindow::closeEvent(QCloseEvent* event) {
  emit closed();
  QWidget::closeEvent(event);
}

}  // namespace pinpix

#include "OcrWindow.moc"
