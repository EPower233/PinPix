#include "ui/TranslateWindow.h"

#include "i18n/I18n.h"
#include "ui/Theme.h"
#include "util/Clipboard.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QTabWidget>
#include <QVBoxLayout>

namespace pinpix {

// ── TranslateWindow ─────────────────────────────────────────────
TranslateWindow::TranslateWindow(const QString&             sourceText,
                                 const QImage&              sourceImage,
                                 const QVector<OcrTextBox>& boxes,
                                 QWidget*                   parent)
    : QDialog(parent),
      m_translator(new Translator(this)),
      m_sourceImage(sourceImage),
      m_boxes(boxes) {
  setWindowTitle(i18n::tr("PinPix · Translate & In-Place Image Translation"));
  setWindowIcon(ui::appIcon());
  resize(780, 520);

  auto* root    = new QVBoxLayout(this);
  auto* top     = new QHBoxLayout();
  m_engineCombo = new QComboBox(this);
  m_engineCombo->addItem(i18n::tr("Local Offline Dictionary (Default)"),
                         QStringLiteral("offline"));
  m_engineCombo->addItem(QStringLiteral("LibreTranslate HTTP"),
                         QStringLiteral("libretranslate"));
  m_engineCombo->addItem(i18n::tr("OpenAI-Compatible API"),
                         QStringLiteral("openai"));
  m_targetLangCombo = new QComboBox(this);
  m_targetLangCombo->addItem(i18n::tr("Simplified Chinese (zh)"),
                             QStringLiteral("zh"));
  m_targetLangCombo->addItem(QStringLiteral("English (en)"),
                             QStringLiteral("en"));
  m_targetLangCombo->addItem(i18n::tr("Japanese (ja)"), QStringLiteral("ja"));
  auto* runBtn   = new QPushButton(i18n::tr("Translate"), this);
  auto* speakBtn = new QPushButton(i18n::tr("Read Translation Aloud"), this);
  top->addWidget(new QLabel(i18n::tr("Engine"), this));
  top->addWidget(m_engineCombo);
  top->addWidget(new QLabel(i18n::tr("Target Language"), this));
  top->addWidget(m_targetLangCombo);
  top->addWidget(runBtn);
  top->addWidget(speakBtn);
  top->addStretch(1);
  root->addLayout(top);

  auto* tabs    = new QTabWidget(this);
  auto* textTab = new QWidget(tabs);
  auto* textLay = new QHBoxLayout(textTab);
  m_sourceEdit  = new QPlainTextEdit(textTab);
  m_sourceEdit->setPlainText(sourceText);
  m_resultEdit = new QPlainTextEdit(textTab);
  textLay->addWidget(m_sourceEdit, 1);
  textLay->addWidget(m_resultEdit, 1);
  tabs->addTab(textTab, i18n::tr("Side-by-Side Text"));

  auto* imgTab = new QWidget(tabs);
  auto* imgLay = new QVBoxLayout(imgTab);
  m_imagePreview
      = new QLabel(i18n::tr("Automatically render in-place translated image "
                            "when source word boxes are available"),
                   imgTab);
  m_imagePreview->setAlignment(Qt::AlignCenter);
  imgLay->addWidget(m_imagePreview, 1);
  auto* imgBtns    = new QHBoxLayout();
  auto* copyImgBtn = new QPushButton(i18n::tr("Copy Translated Image"), imgTab);
  auto* pinImgBtn  = new QPushButton(i18n::tr("Pin Translated Image"), imgTab);
  auto* saveImgBtn
      = new QPushButton(i18n::tr("Save Translated Image…"), imgTab);
  imgBtns->addWidget(copyImgBtn);
  imgBtns->addWidget(pinImgBtn);
  imgBtns->addWidget(saveImgBtn);
  imgBtns->addStretch(1);
  imgLay->addLayout(imgBtns);
  tabs->addTab(imgTab, i18n::tr("In-place Image Translation"));
  root->addWidget(tabs, 1);

  auto* bottom      = new QHBoxLayout();
  m_statusLabel     = new QLabel(this);
  auto* copyTextBtn = new QPushButton(i18n::tr("Copy Translation"), this);
  auto* closeBtn    = new QPushButton(i18n::tr("Close"), this);
  bottom->addWidget(m_statusLabel, 1);
  bottom->addWidget(copyTextBtn);
  bottom->addWidget(closeBtn);
  root->addLayout(bottom);

  connect(runBtn,
          &QPushButton::clicked,
          this,
          &TranslateWindow::runTranslation);
  connect(speakBtn, &QPushButton::clicked, this, [this]() {
    QString err;
    if (!Translator::speak(m_resultEdit->toPlainText(),
                           m_targetLangCombo->currentData().toString(),
                           &err)) {
      m_statusLabel->setText(err);
    }
  });
  connect(copyTextBtn, &QPushButton::clicked, this, [this]() {
    Clipboard::copyText(m_resultEdit->toPlainText());
  });
  connect(copyImgBtn, &QPushButton::clicked, this, [this]() {
    if (!m_translatedImage.isNull()) {
      Clipboard::copyImage(m_translatedImage);
    }
  });
  connect(pinImgBtn, &QPushButton::clicked, this, [this]() {
    if (!m_translatedImage.isNull()) {
      emit pinImageRequested(m_translatedImage);
    }
  });
  connect(saveImgBtn, &QPushButton::clicked, this, [this]() {
    if (!m_translatedImage.isNull()) {
      emit saveImageRequested(m_translatedImage);
    }
  });
  connect(closeBtn, &QPushButton::clicked, this, &QDialog::accept);

  if (!sourceText.trimmed().isEmpty()) { runTranslation(); }
}

void TranslateWindow::runTranslation() {
  TranslationConfig cfg;
  cfg.engine     = m_engineCombo->currentData().toString();
  cfg.targetLang = m_targetLangCombo->currentData().toString();
  cfg.endpoint
      = QSettings().value(QStringLiteral("translate/endpoint")).toString();
  cfg.apiKey = QSettings().value(QStringLiteral("translate/apiKey")).toString();

  m_statusLabel->setText(i18n::tr("Translating…"));
  m_translator->translateAsync(
      m_sourceEdit->toPlainText(),
      cfg,
      [this, target = cfg.targetLang](const TranslationResult& res) {
        if (!res.ok) {
          m_statusLabel->setText(res.error);
          return;
        }
        m_resultEdit->setPlainText(res.translatedText);
        m_statusLabel->setText(
            res.error.isEmpty()
                ? i18n::tr("Translation complete (%1)").arg(res.engineUsed)
                : res.error);

        // If source image and word boxes are present, automatically render
        // in-place translated image (M27)
        if (!m_sourceImage.isNull() && !m_boxes.isEmpty()) {
          // Group word boxes by line and translate line-by-line
          QVector<TranslatedBox> tBoxes;
          int                    lb = -1, lp = -1, ll = -1;
          QRect                  lineRect;
          QString                lineText;
          const auto             flushLine = [&]() {
            if (lineText.trimmed().isEmpty() || lineRect.isEmpty()) { return; }
            const auto tr = Translator::translateOffline(lineText, target);
            tBoxes.append(
                {lineRect, lineText, tr.ok ? tr.translatedText : lineText});
            lineRect = {};
            lineText.clear();
          };
          for (const auto& b : m_boxes) {
            if (lb >= 0
                && (b.block != lb || b.paragraph != lp || b.line != ll)) {
              flushLine();
            }
            lineRect = lineRect.isNull() ? b.box : lineRect.united(b.box);
            if (!lineText.isEmpty()) { lineText += u' '; }
            lineText += b.text;
            lb = b.block;
            lp = b.paragraph;
            ll = b.line;
          }
          flushLine();
          m_translatedImage
              = Translator::renderTranslatedImage(m_sourceImage, tBoxes);
          if (!m_translatedImage.isNull()) {
            m_imagePreview->setPixmap(QPixmap::fromImage(
                m_translatedImage.scaled(680,
                                         340,
                                         Qt::KeepAspectRatio,
                                         Qt::SmoothTransformation)));
          }
        }
      });
}

}  // namespace pinpix
