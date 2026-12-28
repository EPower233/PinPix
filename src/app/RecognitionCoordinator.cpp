#include "app/RecognitionCoordinator.h"

#include "config/Settings.h"
#include "i18n/I18n.h"
#include "ocr/QrReader.h"
#include "ocr/StructuredOcr.h"
#include "ui/OcrWindow.h"
#include "ui/StructuredOcrDialogs.h"
#include "ui/TranslateWindow.h"
#include "util/Clipboard.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QFutureWatcher>
#include <QGuiApplication>
#include <QTextStream>
#include <QTimer>
#include <QtConcurrent/QtConcurrent>

namespace pinpix {

RecognitionCoordinator::RecognitionCoordinator(RecognitionHost host,
                                               QObject*        parent)
    : QObject(parent), m_host(std::move(host)) {}

void RecognitionCoordinator::copyOcr(const QImage& image) {
  if (m_copyOcrJob) { m_copyOcrJob->deleteLater(); }
  auto* job    = new QObject(this);
  m_copyOcrJob = job;
  connect(QGuiApplication::clipboard(), &QClipboard::dataChanged, job, [job] {
    job->setProperty("clipboardChanged", true);
  });
  const auto langs
      = m_host.ocrLangs.split(QLatin1Char('+'), Qt::SkipEmptyParts);
  OcrEngine::recognizeAsync(
      image,
      langs,
      3,
      job,
      [this, job](const OcrResult& result) {
        job->deleteLater();
        if (m_copyOcrJob != job) { return; }
        m_copyOcrJob = nullptr;
        QString error;
        if (job->property("clipboardChanged").toBool()) {
          error = i18n::tr("Clipboard updated; not overwritten.");
        } else if (!result.ok) {
          error = result.error;
        } else if (result.text.trimmed().isEmpty()) {
          error = i18n::tr("No text recognized; original clipboard preserved.");
        } else if (Clipboard::copyText(result.text, &error)) {
          emit notificationRequested(i18n::tr("Copied recognized text"));
        }
        if (!error.isEmpty()) { emit errorOccurred(error); }
        if (m_host.isOneShot()) {
          QCoreApplication::exit(error.isEmpty() ? 0 : 3);
        }
      });
}

void RecognitionCoordinator::startQr(const QImage& image) {
  auto* window = new OcrWindow();
  window->setAttribute(Qt::WA_DeleteOnClose);
  window->setWindowTitle(i18n::tr("PinPix · QR & Barcode Recognition"));
  window->setSourceImage(image);
  window->setQrText({}, i18n::tr("Recognizing locally…"));
  connect(window, &OcrWindow::closed, this, [this]() {
    if (m_host.isOneShot()) { QCoreApplication::quit(); }
  });
  window->show();
  window->raise();
  window->activateWindow();
  auto* watcher = new QFutureWatcher<QrResult>(window);
  connect(watcher,
          &QFutureWatcher<QrResult>::finished,
          window,
          [watcher, window]() {
            const auto  result = watcher->result();
            QStringList display;
            for (const auto& it : result.items) {
              const QString line
                  = it.format.isEmpty() || it.format == QLatin1String("QRCode")
                        ? it.text
                        : QStringLiteral("[%1] %2").arg(it.format, it.text);
              if (!display.contains(line)) { display.append(line); }
            }
            window->setQrText(display.isEmpty() ? result.texts : display,
                              result.error);
            watcher->deleteLater();
          });
  watcher->setFuture(QtConcurrent::run([image]() { return decodeQr(image); }));
}

void RecognitionCoordinator::startOcr(const QImage& image, bool interactive) {
  QTextStream out(stdout);
  if (image.isNull()) {
    out << "OCR_ERROR empty image\n";
    out.flush();
    return;
  }
  QStringList languages;
  if (!m_host.ocrLangs.isEmpty()) {
    languages = m_host.ocrLangs.split(QLatin1Char('+'), Qt::SkipEmptyParts);
  }

  OcrEngine::recognizeAsync(
      image,
      languages,
      3,
      this,
      [this, image, interactive](const OcrResult& result) {
        if (!interactive) {
          QTextStream stream(stdout);
          if (result.ok) {
            stream << "OCR ok lang=" << result.languages
                   << " psm=" << result.psm << " lines=" << result.lines.size()
                   << " elapsedMs=" << result.elapsedMs << "\n";
            stream << "OCR_TEXT_BEGIN\n" << result.text << "OCR_TEXT_END\n";
          } else {
            stream << "OCR_ERROR " << result.error << "\n";
          }
          stream.flush();
          if (m_host.isOneShot()) { QCoreApplication::exit(result.ok ? 0 : 3); }
          return;
        }
        auto* window = new OcrWindow();
        window->setSourceImage(image, result.boxes);
        window->setResult(result);
        window->setAttribute(Qt::WA_DeleteOnClose, true);
        connect(window,
                &OcrWindow::reOcrRequested,
                this,
                [window](const QImage& img, const QStringList& langs) {
                  OcrEngine::recognizeAsync(
                      img,
                      langs,
                      3,
                      window,
                      [window](const OcrResult& r) { window->setResult(r); });
                });
        connect(window,
                &OcrWindow::tableOcrRequested,
                this,
                &RecognitionCoordinator::openTableOcr);
        connect(window,
                &OcrWindow::documentOcrRequested,
                this,
                &RecognitionCoordinator::openDocumentOcr);
        connect(window,
                &OcrWindow::formulaOcrRequested,
                this,
                &RecognitionCoordinator::openFormulaOcr);
        connect(window,
                &OcrWindow::translateRequested,
                this,
                &RecognitionCoordinator::openTranslator);
        connect(window, &OcrWindow::closed, this, [this]() {
          if (m_host.isOneShot()) { QCoreApplication::quit(); }
        });
        window->show();
        window->raise();
        window->activateWindow();

        auto* tsvWatcher = new QFutureWatcher<OcrResult>(window);
        connect(tsvWatcher,
                &QFutureWatcher<OcrResult>::finished,
                window,
                [tsvWatcher, window, image]() {
                  const auto tsvRes = tsvWatcher->result();
                  if (tsvRes.ok && !tsvRes.boxes.isEmpty()) {
                    window->setSourceImage(image, tsvRes.boxes);
                  }
                  tsvWatcher->deleteLater();
                });
        tsvWatcher->setFuture(QtConcurrent::run(
            [image,
             languages = result.languages.split(u'+', Qt::SkipEmptyParts)]() {
              return OcrEngine::recognizeTsv(image, languages);
            }));

        if (qEnvironmentVariable("PINPIX_INPLACE_DEMO_ACTION")
            == QLatin1String("ocr")) {
          QTimer::singleShot(700, window, [window]() {
            window->copyAll();
            window->copySelection();
            QTimer::singleShot(300,
                               QCoreApplication::instance(),
                               &QCoreApplication::quit);
          });
        }
      });
}

void RecognitionCoordinator::openTableOcr(const QImage& image) {
  if (image.isNull()) { return; }
  const TableGrid grid = TableRecognizer::recognize(image);
  if (grid.isEmpty()) {
    emit errorOccurred(
        i18n::tr("No table content detected. Please ensure text is clear and "
                 "Tesseract language packs are installed."));
    return;
  }
  auto* dlg = new TableResultDialog(grid);
  dlg->setAttribute(Qt::WA_DeleteOnClose, true);
  dlg->show();
  dlg->raise();
  dlg->activateWindow();
}

void RecognitionCoordinator::openDocumentOcr(const QImage& image) {
  if (image.isNull()) { return; }
  const DocumentLayout doc = DocumentRecognizer::recognize(image);
  if (doc.isEmpty()) {
    emit errorOccurred(i18n::tr("No document content recognized."));
    return;
  }
  auto* dlg = new DocumentResultDialog(doc);
  dlg->setAttribute(Qt::WA_DeleteOnClose, true);
  dlg->show();
  dlg->raise();
  dlg->activateWindow();
}

void RecognitionCoordinator::openFormulaOcr(const QImage& image) {
  if (image.isNull()) { return; }
  FormulaRecognitionOptions opts;
  opts.engine      = m_host.settings->formulaEngine();
  opts.modelDir    = m_host.settings->formulaModelDir();
  opts.cliCommand  = m_host.settings->formulaCliCommand();
  opts.vlmEndpoint = m_host.settings->formulaVlmEndpoint();
  opts.vlmModel    = m_host.settings->formulaVlmModel();
  opts.vlmApiKey   = m_host.settings->formulaVlmApiKey();
  const FormulaRecognitionResult res
      = FormulaRecognizer::recognizeDetailed(image, opts);
  auto* dlg = new FormulaResultDialog(res, image, opts);
  dlg->setAttribute(Qt::WA_DeleteOnClose, true);
  connect(dlg,
          &FormulaResultDialog::pinFormulaRequested,
          this,
          [this](const QString& formula) {
            if (formula.isEmpty()) { return; }
            Clipboard::copyText(QStringLiteral("$$%1$$").arg(formula));
            emit pinClipboardRequested();
          });
  dlg->show();
  dlg->raise();
  dlg->activateWindow();
}

void RecognitionCoordinator::openTranslator(const QString&             text,
                                            const QImage&              image,
                                            const QVector<OcrTextBox>& boxes) {
  auto* dlg = new TranslateWindow(text, image, boxes);
  dlg->setAttribute(Qt::WA_DeleteOnClose, true);
  connect(dlg,
          &TranslateWindow::pinImageRequested,
          this,
          &RecognitionCoordinator::pinImageRequested);
  connect(dlg,
          &TranslateWindow::saveImageRequested,
          this,
          &RecognitionCoordinator::saveImageRequested);
  dlg->show();
  dlg->raise();
  dlg->activateWindow();
}

int RecognitionCoordinator::runOcrCli(const QString& path) const {
  const QImage image(path);
  if (image.isNull()) {
    QTextStream(stderr) << "OCR_ERROR failed to read " << path << "\n";
    return 2;
  }
  QStringList languages;
  if (!m_host.ocrLangs.isEmpty()) {
    languages = m_host.ocrLangs.split(QLatin1Char('+'), Qt::SkipEmptyParts);
  }
  const OcrResult result = OcrEngine::recognize(image, languages);
  QTextStream     out(stdout);
  if (!result.ok) {
    out << "OCR_ERROR " << result.error << "\n";
    return 3;
  }
  out << "OCR ok lang=" << result.languages << " psm=" << result.psm
      << " lines=" << result.lines.size() << " elapsedMs=" << result.elapsedMs
      << "\n";
  out << "OCR_TEXT_BEGIN\n" << result.text << "OCR_TEXT_END\n";
  out.flush();
  return 0;
}

int RecognitionCoordinator::runFormulaCli(const QString& path) const {
  const QImage image(path);
  if (image.isNull()) {
    QTextStream(stderr) << "FORMULA_ERROR failed to read " << path << "\n";
    return 2;
  }
  FormulaRecognitionOptions opts;
  opts.engine      = m_host.formulaEngine.isEmpty()
                         ? m_host.settings->formulaEngine()
                         : m_host.formulaEngine;
  opts.modelDir    = m_host.formulaModelDir.isEmpty()
                         ? m_host.settings->formulaModelDir()
                         : m_host.formulaModelDir;
  opts.cliCommand  = m_host.settings->formulaCliCommand();
  opts.vlmEndpoint = m_host.settings->formulaVlmEndpoint();
  opts.vlmModel    = m_host.settings->formulaVlmModel();
  opts.vlmApiKey   = m_host.settings->formulaVlmApiKey();
  const FormulaRecognitionResult res
      = FormulaRecognizer::recognizeDetailed(image, opts);
  QTextStream out(stdout);
  if (!res.ok()) {
    out << "FORMULA_ERROR engine=" << res.engine << " " << res.error << "\n";
    out.flush();
    return 3;
  }
  out << "FORMULA ok engine=" << res.engine << " label=\"" << res.engineLabel
      << "\" elapsedMs=" << res.elapsedMs << "\n";
  out << "FORMULA_LATEX_BEGIN\n" << res.latex << "\nFORMULA_LATEX_END\n";
  out.flush();
  return 0;
}

}  // namespace pinpix
