// Settings dialog "AI & Recognition" page: manages PP-OCRv4, ISNet matting,
// LaMa inpainting, and Pix2Text-MFR formula models.
#include "ui/SettingsDialog.h"

#include "ai/BgRemovalOnnxEngine.h"
#include "ai/InpaintOnnxEngine.h"
#include "ai/OnnxModelDownloader.h"
#include "i18n/I18n.h"
#include "ocr/FormulaOnnxEngine.h"
#include "ocr/PaddleOcrOnnxEngine.h"

#include <QComboBox>
#include <QDir>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QProgressBar>
#include <QPushButton>

#include <functional>

namespace pinpix {

QWidget* SettingsDialog::buildAiPage(QWidget* parent) {
  QFormLayout* form = nullptr;
  QWidget*     page
      = makePage(i18n::tr("AI & Recognition"),
                 i18n::tr("Local offline ONNX neural vision suite: "
                          "high-accuracy Chinese/English OCR, smart background "
                          "removal, object inpainting, and formula-to-LaTeX."),
                 parent,
                 &form);

  auto wireOnnxDownloader = [&](OnnxModelDownloader*&             dl,
                                QProgressBar*                     bar,
                                QPushButton*                      btn,
                                QPushButton*                      clearBtn,
                                QLabel*                           statusLbl,
                                const QString&                    dir,
                                const QVector<OnnxModelFileSpec>& manifest,
                                const QVector<OnnxModelFileSpec>& clearManifest,
                                const QString&                    label,
                                std::function<void()>             releaseFn) {
    dl = new OnnxModelDownloader(this);
    connect(dl,
            &OnnxModelDownloader::progressChanged,
            this,
            [bar](qint64 rec, qint64 tot, const QString& file) {
              bar->setVisible(true);
              bar->setRange(0, int(qMax<qint64>(1, tot / 1024)));
              bar->setValue(int(rec / 1024));
              bar->setFormat(i18n::tr("Downloading %1 (%p%)").arg(file));
            });
    connect(
        dl,
        &OnnxModelDownloader::finished,
        this,
        [this, bar, btn, statusLbl, releaseFn](bool ok, const QString& msg) {
          bar->setVisible(false);
          btn->setEnabled(true);
          releaseFn();
          refreshFormulaStatus();
          if (!ok) {
            statusLbl->setText(i18n::tr("Download failed: %1").arg(msg));
          }
        });
    connect(btn,
            &QPushButton::clicked,
            this,
            [dl, bar, btn, dir, manifest, label]() {
              btn->setEnabled(false);
              bar->setVisible(true);
              bar->setRange(0, 0);
              dl->startDownload(dir, manifest, label);
            });
    connect(clearBtn,
            &QPushButton::clicked,
            this,
            [this, dl, bar, btn, dir, clearManifest, releaseFn]() {
              if (dl) { dl->cancel(); }
              btn->setEnabled(true);
              bar->setVisible(false);
              releaseFn();
              OnnxModelDownloader::removeManagedFiles(dir, clearManifest);
              refreshFormulaStatus();
            });
  };

  // 1) PP-OCRv4 high-accuracy Chinese/English OCR
  m_ocrEngineCombo = makeCompactCombo(page, QStringLiteral("ocrEngine"));
  m_ocrEngineCombo->addItem(i18n::tr("Auto (Prefer PP-OCRv4 ONNX)"),
                            QStringLiteral("auto"));
  m_ocrEngineCombo->addItem(i18n::tr("PP-OCRv4 Offline Model"),
                            QStringLiteral("ppocr"));
  m_ocrEngineCombo->addItem(i18n::tr("Tesseract Only"),
                            QStringLiteral("tesseract"));
  form->addRow(i18n::tr("OCR Engine"), m_ocrEngineCombo);

  m_ppocrStatusLabel = hintLabel(QString(), page);
  m_ppocrStatusLabel->setObjectName(QStringLiteral("ppocrModelStatus"));
  form->addRow(QStringLiteral("PP-OCRv4"), m_ppocrStatusLabel);

  auto* ppocrRow = new QHBoxLayout();
  ppocrRow->setSpacing(6);
  m_ppocrDownloadBtn
      = new QPushButton(i18n::tr("Download PP-OCRv4 (15 MB)"), page);
  m_ppocrDownloadBtn->setObjectName(QStringLiteral("ppocrDownloadModel"));
  auto* ppocrClearBtn = new QPushButton(i18n::tr("Clear"), page);
  ppocrRow->addWidget(m_ppocrDownloadBtn);
  ppocrRow->addWidget(ppocrClearBtn);
  ppocrRow->addStretch(1);
  form->addRow(QString(), ppocrRow);
  m_ppocrDownloadBar = new QProgressBar(page);
  m_ppocrDownloadBar->setVisible(false);
  form->addRow(QString(), m_ppocrDownloadBar);

  // 2) ISNet-INT8 / U2-Netp smart background matting (S42)
  m_bgRemovalEngineCombo
      = makeCompactCombo(page, QStringLiteral("bgRemovalEngine"));
  m_bgRemovalEngineCombo->addItem(i18n::tr("Auto (Prefer Offline ONNX)"),
                                  QStringLiteral("auto"));
  m_bgRemovalEngineCombo->addItem(i18n::tr("Legacy Edge Flood Fill Only"),
                                  QStringLiteral("classic"));
  form->addRow(i18n::tr("Smart Background Removal"), m_bgRemovalEngineCombo);

  m_bgRemovalStatusLabel = hintLabel(QString(), page);
  m_bgRemovalStatusLabel->setObjectName(QStringLiteral("bgRemovalModelStatus"));
  form->addRow(i18n::tr("Background Removal Model"), m_bgRemovalStatusLabel);

  auto* bgRow = new QHBoxLayout();
  bgRow->setSpacing(6);
  m_bgRemovalDownloadBtn
      = new QPushButton(i18n::tr("Download ISNet-INT8 (42 MB)"), page);
  m_bgRemovalDownloadBtn->setObjectName(
      QStringLiteral("bgRemovalDownloadModel"));
  auto* bgClearBtn = new QPushButton(i18n::tr("Clear"), page);
  bgRow->addWidget(m_bgRemovalDownloadBtn);
  bgRow->addWidget(bgClearBtn);
  bgRow->addStretch(1);
  form->addRow(QString(), bgRow);
  m_bgRemovalDownloadBar = new QProgressBar(page);
  m_bgRemovalDownloadBar->setVisible(false);
  form->addRow(QString(), m_bgRemovalDownloadBar);

  // 3) Big-LaMa INT8 smart object removal (S41)
  m_inpaintEngineCombo
      = makeCompactCombo(page, QStringLiteral("inpaintEngine"));
  m_inpaintEngineCombo->addItem(i18n::tr("Auto (Prefer Offline LaMa Inpaint)"),
                                QStringLiteral("auto"));
  m_inpaintEngineCombo->addItem(i18n::tr("Legacy Texture Inpainting Only"),
                                QStringLiteral("classic"));
  form->addRow(i18n::tr("Object Inpaint"), m_inpaintEngineCombo);

  m_inpaintStatusLabel = hintLabel(QString(), page);
  m_inpaintStatusLabel->setObjectName(QStringLiteral("inpaintModelStatus"));
  form->addRow(i18n::tr("Inpainting Model"), m_inpaintStatusLabel);

  auto* inpRow = new QHBoxLayout();
  inpRow->setSpacing(6);
  m_inpaintDownloadBtn
      = new QPushButton(i18n::tr("Download LaMa-INT8 (63 MB)"), page);
  m_inpaintDownloadBtn->setObjectName(QStringLiteral("inpaintDownloadModel"));
  auto* inpClearBtn = new QPushButton(i18n::tr("Clear"), page);
  inpRow->addWidget(m_inpaintDownloadBtn);
  inpRow->addWidget(inpClearBtn);
  inpRow->addStretch(1);
  form->addRow(QString(), inpRow);
  m_inpaintDownloadBar = new QProgressBar(page);
  m_inpaintDownloadBar->setVisible(false);
  form->addRow(QString(), m_inpaintDownloadBar);

  // 4) Pix2Text-MFR INT8+KV formula recognition (M25)
  m_formulaEngineCombo
      = makeCompactCombo(page, QStringLiteral("formulaEngine"));
  m_formulaEngineCombo->addItem(i18n::tr("Auto (Prefer Offline ONNX)"),
                                QStringLiteral("auto"));
  m_formulaEngineCombo->addItem(i18n::tr("Offline ONNX Model Only"),
                                QStringLiteral("onnx"));
  m_formulaEngineCombo->addItem(i18n::tr("External CLI Engine"),
                                QStringLiteral("cli"));
  m_formulaEngineCombo->addItem(i18n::tr("Vision Model API"),
                                QStringLiteral("vlm"));
  m_formulaEngineCombo->addItem(i18n::tr("Tesseract Heuristic"),
                                QStringLiteral("heuristic"));
  form->addRow(i18n::tr("Formula Recognition Engine"), m_formulaEngineCombo);

  m_formulaStatusLabel = hintLabel(QString(), page);
  m_formulaStatusLabel->setObjectName(QStringLiteral("formulaModelStatus"));
  form->addRow(i18n::tr("Offline Status"), m_formulaStatusLabel);

  auto* modelActionRow = new QHBoxLayout();
  modelActionRow->setSpacing(6);
  m_formulaDownloadBtn
      = new QPushButton(i18n::tr("Download Offline Model (39 MB)"), page);
  m_formulaDownloadBtn->setObjectName(QStringLiteral("formulaDownloadModel"));
  auto* clearModelBtn = new QPushButton(i18n::tr("Clear Cache"), page);
  clearModelBtn->setObjectName(QStringLiteral("formulaClearModel"));
  modelActionRow->addWidget(m_formulaDownloadBtn);
  modelActionRow->addWidget(clearModelBtn);
  modelActionRow->addStretch(1);
  form->addRow(QString(), modelActionRow);

  m_formulaDownloadBar = new QProgressBar(page);
  m_formulaDownloadBar->setVisible(false);
  form->addRow(QString(), m_formulaDownloadBar);

  auto makeField = [&](const QString& obj, const QString& placeholder) {
    auto* edit = new QLineEdit(page);
    edit->setObjectName(obj);
    edit->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    edit->setPlaceholderText(placeholder);
    return edit;
  };
  m_formulaModelDirEdit
      = makeField(QStringLiteral("formulaModelDir"),
                  i18n::tr("Leave blank to use default path"));
  form->addRow(i18n::tr("Model Directory"), m_formulaModelDirEdit);
  m_formulaCliEdit = makeField(QStringLiteral("formulaCliCommand"),
                               i18n::tr("e.g. rapid_latex_ocr {image}"));
  form->addRow(i18n::tr("External Command"), m_formulaCliEdit);
  m_formulaVlmEndpointEdit
      = makeField(QStringLiteral("formulaVlmEndpoint"),
                  i18n::tr("OpenAI-Compatible Vision API (Optional)"));
  form->addRow(i18n::tr("Vision API"), m_formulaVlmEndpointEdit);
  m_formulaVlmModelEdit = makeField(QStringLiteral("formulaVlmModel"),
                                    QStringLiteral("qwen2.5vl"));
  form->addRow(i18n::tr("Vision Model"), m_formulaVlmModelEdit);
  m_formulaVlmKeyEdit
      = makeField(QStringLiteral("formulaVlmApiKey"),
                  i18n::tr("Leave blank for local Ollama / LM Studio"));
  m_formulaVlmKeyEdit->setEchoMode(QLineEdit::PasswordEchoOnEdit);
  form->addRow(QStringLiteral("API Key"), m_formulaVlmKeyEdit);

  const auto ppocrManifest = PaddleOcrOnnxEngine::modelManifest();
  wireOnnxDownloader(m_ppocrDownloader,
                     m_ppocrDownloadBar,
                     m_ppocrDownloadBtn,
                     ppocrClearBtn,
                     m_ppocrStatusLabel,
                     PaddleOcrOnnxEngine::defaultModelDir(),
                     ppocrManifest,
                     ppocrManifest,
                     i18n::tr("PP-OCRv4 Model"),
                     []() { PaddleOcrOnnxEngine::releaseCachedSessions(); });
  const auto bgManifest      = BgRemovalOnnxEngine::modelManifest();
  auto       bgClearManifest = bgManifest;
  bgClearManifest.append(BgRemovalOnnxEngine::lightweightManifest());
  wireOnnxDownloader(m_bgRemovalDownloader,
                     m_bgRemovalDownloadBar,
                     m_bgRemovalDownloadBtn,
                     bgClearBtn,
                     m_bgRemovalStatusLabel,
                     BgRemovalOnnxEngine::defaultModelDir(),
                     bgManifest,
                     bgClearManifest,
                     i18n::tr("ISNet-INT8 Background Removal Model"),
                     []() { BgRemovalOnnxEngine::releaseCachedSessions(); });
  const auto inpaintManifest = InpaintOnnxEngine::modelManifest();
  wireOnnxDownloader(m_inpaintDownloader,
                     m_inpaintDownloadBar,
                     m_inpaintDownloadBtn,
                     inpClearBtn,
                     m_inpaintStatusLabel,
                     InpaintOnnxEngine::defaultModelDir(),
                     inpaintManifest,
                     inpaintManifest,
                     i18n::tr("LaMa Object Erase Model"),
                     []() { InpaintOnnxEngine::releaseCachedSessions(); });

  m_formulaDownloader = new FormulaModelDownloader(this);
  connect(m_formulaDownloader,
          &FormulaModelDownloader::progressChanged,
          this,
          [this](qint64 rec, qint64 tot, const QString& file) {
            m_formulaDownloadBar->setVisible(true);
            m_formulaDownloadBar->setRange(0, int(qMax<qint64>(1, tot / 1024)));
            m_formulaDownloadBar->setValue(int(rec / 1024));
            m_formulaDownloadBar->setFormat(
                i18n::tr("Downloading %1 (%p%)").arg(file));
          });
  connect(m_formulaDownloader,
          &FormulaModelDownloader::finished,
          this,
          [this](bool ok, const QString& msg) {
            m_formulaDownloadBar->setVisible(false);
            m_formulaDownloadBtn->setEnabled(true);
            refreshFormulaStatus();
            if (!ok) {
              m_formulaStatusLabel->setText(
                  i18n::tr("Download failed: %1").arg(msg));
            }
          });
  connect(m_formulaDownloadBtn, &QPushButton::clicked, this, [this]() {
    m_formulaDownloadBtn->setEnabled(false);
    m_formulaDownloadBar->setVisible(true);
    m_formulaDownloadBar->setRange(0, 0);
    m_formulaDownloader->startDownload(m_settings->formulaModelDir());
  });
  connect(clearModelBtn, &QPushButton::clicked, this, [this]() {
    if (m_formulaDownloader) { m_formulaDownloader->cancel(); }
    m_formulaDownloadBtn->setEnabled(true);
    m_formulaDownloadBar->setVisible(false);
    FormulaOnnxEngine::releaseCachedSessions();
    const QString dir = m_formulaModelDirEdit
                            ? m_formulaModelDirEdit->text().trimmed()
                            : m_settings->formulaModelDir();
    FormulaOnnxEngine::clearManagedFiles(dir);
    refreshFormulaStatus();
  });
  return page;
}

void SettingsDialog::refreshFormulaStatus() {
  if (!m_formulaStatusLabel) { return; }
  const FormulaOnnxStatus st
      = FormulaOnnxEngine::probeStatus(m_settings->formulaModelDir());
  const QString rtText
      = st.runtimeAvailable
            ? i18n::tr("ONNX Runtime %1 available").arg(st.runtimeVersion)
            : i18n::tr("libonnxruntime.so not found");
  const QString modelText
      = st.modelVerified
            ? i18n::tr("Model verified and ready%1")
                  .arg(st.hasKvCache ? QStringLiteral("（INT8+KV）")
                                     : QString())
            : (st.modelReady
                   ? i18n::tr("Custom model found (hash unverified)")
                   : (st.filesPresent
                          ? i18n::tr("Files found but verification failed "
                                     "(re-verify or re-download)")
                          : i18n::tr("Offline model not downloaded")));
  m_formulaStatusLabel->setText(rtText + QStringLiteral(" · ") + modelText);
  if (m_formulaDownloadBtn) {
    m_formulaDownloadBtn->setText(
        st.modelReady ? i18n::tr("Verify / Re-download Model")
                      : i18n::tr("Download Offline Model (39 MB)"));
  }
  if (m_ppocrStatusLabel) {
    const PaddleOcrStatus pp = PaddleOcrOnnxEngine::probeStatus();
    m_ppocrStatusLabel->setText(
        pp.modelReady ? i18n::tr("Ready (det+rec 14.9 MB)")
                      : i18n::tr("Not downloaded (automatically prioritized "
                                 "over Tesseract once downloaded)"));
    if (m_ppocrDownloadBtn) {
      m_ppocrDownloadBtn->setText(pp.modelReady
                                      ? i18n::tr("Verify / Re-download")
                                      : i18n::tr("Download PP-OCRv4 (15 MB)"));
    }
  }
  if (m_bgRemovalStatusLabel) {
    const BgRemovalOnnxStatus bg = BgRemovalOnnxEngine::probeStatus();
    m_bgRemovalStatusLabel->setText(
        bg.modelReady ? i18n::tr("Ready (%1)")
                            .arg(QFileInfo(bg.activeModelFile).fileName())
                      : i18n::tr("Not downloaded (currently falling back to "
                                 "edge flood-fill removal)"));
    if (m_bgRemovalDownloadBtn) {
      m_bgRemovalDownloadBtn->setText(
          bg.modelReady ? i18n::tr("Verify / Re-download")
                        : i18n::tr("Download ISNet-INT8 (42 MB)"));
    }
  }
  if (m_inpaintStatusLabel) {
    const InpaintOnnxStatus inp = InpaintOnnxEngine::probeStatus();
    m_inpaintStatusLabel->setText(
        inp.modelReady ? i18n::tr("Ready (%1)")
                             .arg(QFileInfo(inp.activeModelFile).fileName())
                       : i18n::tr("Not downloaded (currently falling back to "
                                  "Telea texture inpainting)"));
    if (m_inpaintDownloadBtn) {
      m_inpaintDownloadBtn->setText(
          inp.modelReady ? i18n::tr("Verify / Re-download")
                         : i18n::tr("Download LaMa-INT8 (63 MB)"));
    }
  }
}

}  // namespace pinpix
