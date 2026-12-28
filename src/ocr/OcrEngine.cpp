#include "ocr/OcrEngine.h"

#include "i18n/I18n.h"
#include "ocr/PaddleOcrOnnxEngine.h"
#include "util/Log.h"

#include <QBuffer>
#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QProcess>
#include <QPromise>
#include <QRegularExpression>
#include <QSettings>
#include <QThreadPool>

#include <memory>
#include <utility>

namespace pinpix {

namespace {
QString tesseractBinary() {
  const QString override = qEnvironmentVariable("PINPIX_TESSERACT");
  return override.isEmpty() ? QStringLiteral("tesseract") : override;
}

/// Encode image as PNG bytes for tesseract stdin.
QByteArray encodePng(const QImage& image) {
  QByteArray bytes;
  QBuffer    buffer(&bytes);
  if (!buffer.open(QIODevice::WriteOnly)
      || !image.convertToFormat(QImage::Format_RGB32).save(&buffer, "PNG")) {
    return {};
  }
  return bytes;
}

QStringList parseLines(const QString& text) {
  QStringList lines;
  for (const QString& raw : text.split(QLatin1Char('\n'))) {
    const QString line = raw.trimmed();
    if (!line.isEmpty()) { lines << line; }
  }
  return lines;
}

// Tesseract can exit 0 yet miss an entire line on low-DPI, large-font
// single-line captures. Run a lightweight contrast check on empty wide results
// before retrying with PSM 7 so blank images are not hallucinated as stray
// punctuation.
bool retryAsSingleLine(const QImage& image, const OcrResult& result) {
  if (!result.ok || result.psm != 3 || !result.lines.isEmpty()
      || image.width() < 2LL * image.height()) {
    return false;
  }

  const QImage sample
      = image.scaled(1024, 256, Qt::KeepAspectRatio, Qt::FastTransformation)
            .convertToFormat(QImage::Format_Grayscale8);
  int first = -1;
  int last  = -1;
  for (int y = 0; y < sample.height(); ++y) {
    const uchar* row   = sample.constScanLine(y);
    int          light = 0;
    int          dark  = 255;
    for (int x = 0; x < sample.width(); ++x) {
      light = qMax(light, int(row[x]));
      dark  = qMin(dark, int(row[x]));
      if (light - dark >= 48) { break; }
    }
    if (light - dark < 48) { continue; }
    if (last >= 0 && y - last > qMax(2, sample.height() / 16)) {
      return false;  // Second distinct text band detected.
    }
    if (first < 0) { first = y; }
    last = y;
  }
  return first >= 0 && last - first >= 2;
}
}  // namespace

QString OcrResult::summary() const {
  if (!ok) { return i18n::tr("Failed: %1").arg(error); }
  return i18n::tr("lang=%1 psm=%2 lines=%3 elapsed=%4ms")
      .arg(languages)
      .arg(psm)
      .arg(lines.size())
      .arg(elapsedMs);
}

namespace {
using Job = QPromise<OcrResult>;

// Each job runs one local OCR process; reject new requests while both slots are
// busy instead of queueing images.
class RecognitionPool final : public QThreadPool {
public:
  RecognitionPool() { setMaxThreadCount(2); }
};

// Keep QProcess on its owning worker thread so closing a window reaps the child
// promptly without waiting for timeout.
bool waitForExit(QProcess& process, int timeoutMs, const Job* job) {
  const QDeadlineTimer deadline(timeoutMs);
  while (process.state() != QProcess::NotRunning) {
    if ((job && job->isCanceled()) || deadline.hasExpired()) {
      process.kill();
      process.waitForFinished(2000);
      return false;
    }
    const int remaining = int(deadline.remainingTime());
    const int slice = job && (remaining < 0 || remaining > 75) ? 75 : remaining;
    if (process.waitForFinished(slice)) { return true; }
    if (process.error() != QProcess::Timedout) { return false; }
  }
  return process.error() != QProcess::FailedToStart;
}

bool listLanguages(const QString& binary,
                   QStringList*   languages,
                   QString*       error,
                   const Job*     job) {
  QProcess process;
  process.start(binary, {QStringLiteral("--list-langs")});
  if (!waitForExit(process, 10000, job)
      || process.exitStatus() != QProcess::NormalExit
      || process.exitCode() != 0) {
    if (error) {
      *error = i18n::tr(
          "No usable Tesseract found. Please install tesseract and the "
          "required language packs");
    }
    return false;
  }
  if (languages) {
    languages->clear();
    const QString output
        = QString::fromLocal8Bit(process.readAllStandardOutput());
    const QRegularExpression re(QStringLiteral("^([a-z_]+)$"),
                                QRegularExpression::MultilineOption);
    auto                     it = re.globalMatch(output);
    while (it.hasNext()) { languages->append(it.next().captured(1)); }
  }
  if (error) { error->clear(); }
  return true;
}

QString resolveLanguages(const QString& binary,
                         QString*       error,
                         const Job*     job) {
  QStringList languages;
  QString     listError;
  if (!listLanguages(binary, &languages, &listError, job)) {
    if (error) { *error = listError; }
    return QString();
  }
  QStringList wanted;
  if (languages.contains(QLatin1String("chi_sim"))) {
    wanted << QStringLiteral("chi_sim");
  }
  if (languages.contains(QLatin1String("eng"))) {
    wanted << QStringLiteral("eng");
  }
  if (wanted.isEmpty()) {
    if (error) {
      *error = i18n::tr(
                   "Missing Tesseract language pack chi_sim or eng; available "
                   "locally: %1")
                   .arg(languages.join(QLatin1Char(',')));
    }
    return QString();
  }
  if (error) { error->clear(); }
  return wanted.join(QLatin1Char('+'));
}

bool shouldPreferPaddleOcr(const QStringList& languages) {
  const QString env
      = qEnvironmentVariable("PINPIX_OCR_ENGINE").trimmed().toLower();
  const QString cfg = env.isEmpty() ? QSettings()
                                          .value(QStringLiteral("ocr/engine"),
                                                 QStringLiteral("auto"))
                                          .toString()
                                          .trimmed()
                                          .toLower()
                                    : env;
  if (cfg == QLatin1String("tesseract")) { return false; }
  if (!languages.isEmpty()) {
    bool cjkOrEng = false;
    for (const QString& lang : languages) {
      if (lang == QLatin1String("chi_sim") || lang == QLatin1String("eng")
          || lang == QLatin1String("ppocr") || lang == QLatin1String("auto")) {
        cjkOrEng = true;
        break;
      }
    }
    if (!cjkOrEng) { return false; }
  }
  const PaddleOcrStatus st = PaddleOcrOnnxEngine::probeStatus();
  return st.runtimeAvailable && st.modelReady;
}

OcrResult recognizeImage(const QImage&      image,
                         const QStringList& languages,
                         int                psm,
                         int                timeoutMs,
                         const QString&     binary,
                         const Job*         job) {
  OcrResult result;
  result.psm = psm;
  if (image.isNull()) {
    result.error = i18n::tr("Empty image");
    return result;
  }
  if ((!job || !job->isCanceled()) && shouldPreferPaddleOcr(languages)) {
    const OcrResult pp = PaddleOcrOnnxEngine::recognize(image);
    if (pp.ok && !pp.lines.isEmpty()) { return pp; }
  }
  QStringList effective = languages;
  if (effective.isEmpty()) {
    QString       languageError;
    const QString resolved = resolveLanguages(binary, &languageError, job);
    if (resolved.isEmpty()) {
      result.error = languageError;
      return result;
    }
    effective = resolved.split(QLatin1Char('+'));
  }
  result.languages = effective.join(QLatin1Char('+'));

  QElapsedTimer timer;
  timer.start();
  if (job && job->isCanceled()) { return {}; }
  const QByteArray png = encodePng(image);
  if (png.isEmpty()) {
    result.error = i18n::tr("Failed to encode screenshot as PNG");
    return result;
  }
  const auto remaining = [&] {
    return timeoutMs < 0 ? -1
                         : int(qMax<qint64>(0, timeoutMs - timer.elapsed()));
  };
  for (const int mode : {psm, 7}) {
    if (job && job->isCanceled()) { return {}; }
    result.psm = mode;
    result.ok  = false;
    QProcess process;
    process.start(binary,
                  {QStringLiteral("-"),
                   QStringLiteral("-"),
                   QStringLiteral("-l"),
                   result.languages,
                   QStringLiteral("--psm"),
                   QString::number(mode)});
    if (!process.waitForStarted(timeoutMs < 0 ? 5000
                                              : qMin(5000, remaining()))) {
      result.error = i18n::tr("Failed to start tesseract");
      return result;
    }
    process.write(png);
    process.closeWriteChannel();
    if (!waitForExit(process, remaining(), job)) {
      result.error = i18n::tr("tesseract timed out (%1ms)").arg(timeoutMs);
      return result;
    }
    result.elapsedMs = timer.elapsed();
    if (process.exitStatus() != QProcess::NormalExit
        || process.exitCode() != 0) {
      result.error
          = i18n::tr("tesseract exit code %1: %2")
                .arg(process.exitCode())
                .arg(QString::fromLocal8Bit(process.readAllStandardError())
                         .trimmed());
      return result;
    }
    result.text  = QString::fromUtf8(process.readAllStandardOutput());
    result.lines = parseLines(result.text);
    result.ok    = true;
    if (!retryAsSingleLine(image, result) || remaining() == 0) { break; }
  }
  SS_INFO() << "[ocr] Recognition complete" << result.summary();
  return result;
}

}  // namespace

bool OcrEngine::tesseractAvailable(QStringList* languages, QString* error) {
  return listLanguages(tesseractBinary(), languages, error, nullptr);
}

bool OcrEngine::available(QStringList* languages, QString* error) {
  const bool            tessOk = tesseractAvailable(languages, error);
  const PaddleOcrStatus pp     = PaddleOcrOnnxEngine::probeStatus();
  if (pp.runtimeAvailable && pp.modelReady) {
    if (languages && !languages->contains(QLatin1String("ppocr-v4"))) {
      languages->prepend(QStringLiteral("ppocr-v4"));
    }
    if (!tessOk) {
      if (error) { error->clear(); }
      return true;
    }
  }
  return tessOk;
}

QString OcrEngine::defaultLanguages(QString* error) {
  return resolveLanguages(tesseractBinary(), error, nullptr);
}

OcrResult OcrEngine::recognize(const QImage&      image,
                               const QStringList& languages,
                               int                psm,
                               int                timeoutMs) {
  return recognizeImage(image,
                        languages,
                        psm,
                        timeoutMs,
                        tesseractBinary(),
                        nullptr);
}

QVector<OcrTextBox> OcrEngine::parseTsv(const QByteArray& tsv) {
  QVector<OcrTextBox>     boxes;
  const QList<QByteArray> rows = tsv.split('\n');
  for (int i = 1; i < rows.size(); ++i) {
    const QList<QByteArray> cols = rows.at(i).trimmed().split('\t');
    if (cols.size() < 12) { continue; }
    if (cols.at(0).toInt() != 5) { continue; }
    const QString text = QString::fromUtf8(cols.at(11)).trimmed();
    const int     w    = cols.at(8).toInt();
    const int     h    = cols.at(9).toInt();
    if (text.isEmpty() || w <= 0 || h <= 0) { continue; }
    OcrTextBox b;
    b.block      = cols.at(2).toInt();
    b.paragraph  = cols.at(3).toInt();
    b.line       = cols.at(4).toInt();
    b.box        = QRect(cols.at(6).toInt(), cols.at(7).toInt(), w, h);
    b.confidence = cols.at(10).toDouble();
    b.text       = text;
    boxes.append(std::move(b));
  }
  return boxes;
}

OcrResult OcrEngine::recognizeTsv(const QImage&      image,
                                  const QStringList& languages,
                                  int                psm,
                                  int                timeoutMs) {
  OcrResult result;
  result.psm = psm;
  if (image.isNull()) {
    result.error = i18n::tr("Empty image");
    return result;
  }
  if (shouldPreferPaddleOcr(languages)) {
    const OcrResult pp = PaddleOcrOnnxEngine::recognize(image);
    if (pp.ok && !pp.boxes.isEmpty()) { return pp; }
  }
  const QString binary    = tesseractBinary();
  QStringList   effective = languages;
  if (effective.isEmpty()) {
    QString       err;
    const QString resolved = resolveLanguages(binary, &err, nullptr);
    if (resolved.isEmpty()) {
      result.error = err;
      return result;
    }
    effective = resolved.split(QLatin1Char('+'));
  }
  result.languages     = effective.join(QLatin1Char('+'));
  const QByteArray png = encodePng(image);
  if (png.isEmpty()) {
    result.error = i18n::tr("Failed to encode screenshot as PNG");
    return result;
  }

  QElapsedTimer timer;
  timer.start();
  QProcess process;
  process.start(binary,
                {QStringLiteral("-"),
                 QStringLiteral("-"),
                 QStringLiteral("-l"),
                 result.languages,
                 QStringLiteral("--psm"),
                 QString::number(psm),
                 QStringLiteral("tsv")});
  if (!process.waitForStarted(qMin(5000, qMax(500, timeoutMs)))) {
    result.error = i18n::tr("Failed to start tesseract");
    return result;
  }
  process.write(png);
  process.closeWriteChannel();
  if (!waitForExit(process, timeoutMs, nullptr)) {
    result.error = i18n::tr("tesseract timed out (%1ms)").arg(timeoutMs);
    return result;
  }
  result.elapsedMs = timer.elapsed();
  if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
    result.error = i18n::tr("tesseract exit code %1").arg(process.exitCode());
    return result;
  }
  result.boxes = parseTsv(process.readAllStandardOutput());
  QString assembled;
  int     lastBlock = -1, lastPar = -1, lastLine = -1;
  for (const auto& b : result.boxes) {
    if (lastBlock >= 0) {
      if (b.block != lastBlock || b.paragraph != lastPar
          || b.line != lastLine) {
        assembled += u'\n';
      } else {
        assembled += u' ';
      }
    }
    assembled += b.text;
    lastBlock = b.block;
    lastPar   = b.paragraph;
    lastLine  = b.line;
  }
  result.text  = assembled;
  result.lines = parseLines(assembled);
  result.ok    = true;
  return result;
}

namespace OcrTextTools {

static bool isCjk(QChar c) {
  const ushort u = c.unicode();
  return (u >= 0x4E00 && u <= 0x9FFF) || (u >= 0x3400 && u <= 0x4DBF)
         || (u >= 0x3040 && u <= 0x30FF) || (u >= 0xAC00 && u <= 0xD7AF);
}

QString mergeParagraphs(const QString& text) {
  const QStringList rawLines = text.split(u'\n');
  QStringList       paragraphs;
  QString           current;
  for (const QString& raw : rawLines) {
    const QString line = raw.trimmed();
    if (line.isEmpty()) {
      if (!current.isEmpty()) {
        paragraphs.append(current);
        current.clear();
      }
      continue;
    }
    if (current.isEmpty()) {
      current = line;
    } else if (current.endsWith(u'-') && line.at(0).isLetter()) {
      current.chop(1);
      current += line;
    } else {
      const bool cjkJoin
          = isCjk(current.at(current.size() - 1)) && isCjk(line.at(0));
      current += cjkJoin ? line : (QStringLiteral(" ") + line);
    }
  }
  if (!current.isEmpty()) { paragraphs.append(current); }
  return paragraphs.join(QStringLiteral("\n\n"));
}

QString smartSpacing(const QString& text) {
  // Remove stray spaces between CJK characters and insert a single space
  // between CJK and ASCII alphanumerics.
  QString out;
  out.reserve(text.size() + 16);
  for (int i = 0; i < text.size(); ++i) {
    const QChar c = text.at(i);
    if (c == u' ' && !out.isEmpty() && i + 1 < text.size()
        && isCjk(out.at(out.size() - 1)) && isCjk(text.at(i + 1))) {
      continue;
    }
    if (!out.isEmpty() && c != u' ' && c != u'\n') {
      const QChar prev      = out.at(out.size() - 1);
      const bool  prevAlnum = prev.unicode() < 128 && prev.isLetterOrNumber();
      const bool  curAlnum  = c.unicode() < 128 && c.isLetterOrNumber();
      if ((isCjk(prev) && curAlnum) || (prevAlnum && isCjk(c))) { out += u' '; }
    }
    out += c;
  }
  return out;
}

QString normalizePunctuation(const QString& text, bool toHalfWidth) {
  static const QPair<QChar, QChar> pairs[] = {
      {QChar(0xFF0C), u','},
      {QChar(0x3002), u'.'},
      {QChar(0xFF01), u'!'},
      {QChar(0xFF1F), u'?'},
      {QChar(0xFF1B), u';'},
      {QChar(0xFF1A), u':'},
      {QChar(0xFF08), u'('},
      {QChar(0xFF09), u')'},
      {QChar(0x3010), u'['},
      {QChar(0x3011), u']'},
      {QChar(0x201C), u'"'},
      {QChar(0x201D), u'"'},
      {QChar(0x2018), u'\''},
      {QChar(0x2019), u'\''},
  };
  QString out = text;
  for (const auto& [full, half] : pairs) {
    out.replace(toHalfWidth ? full : half, toHalfWidth ? half : full);
  }
  return out;
}

QString sortVerticalReadingOrder(const QVector<OcrTextBox>& boxes) {
  if (boxes.isEmpty()) { return {}; }
  // Vertical reading order: bucket columns right-to-left by center X, then sort
  // top-to-bottom within each column.
  QVector<OcrTextBox> sorted = boxes;
  int                 avgW   = 0;
  for (const auto& b : sorted) { avgW += b.box.width(); }
  const int colTol = qMax(12, avgW / qMax(1, int(sorted.size())));
  std::sort(sorted.begin(),
            sorted.end(),
            [](const OcrTextBox& a, const OcrTextBox& b) {
              return a.box.center().x() > b.box.center().x();
            });
  QVector<QVector<OcrTextBox>> cols;
  for (const auto& b : sorted) {
    if (cols.isEmpty()
        || qAbs(cols.last().first().box.center().x() - b.box.center().x())
               > colTol) {
      cols.append({b});
    } else {
      cols.last().append(b);
    }
  }
  QStringList lines;
  for (auto& col : cols) {
    std::sort(col.begin(),
              col.end(),
              [](const OcrTextBox& a, const OcrTextBox& b) {
                return a.box.top() < b.box.top();
              });
    QString line;
    for (const auto& item : col) { line += item.text; }
    lines << line;
  }
  return lines.join(u'\n');
}

}  // namespace OcrTextTools

void OcrEngine::recognizeAsync(const QImage&                         image,
                               const QStringList&                    languages,
                               int                                   psm,
                               QObject*                              owner,
                               std::function<void(const OcrResult&)> callback) {
  if (!owner || !callback) { return; }

  auto* watcher = new QFutureWatcher<OcrResult>(owner);
  QObject::connect(owner,
                   &QObject::destroyed,
                   watcher,
                   &QFutureWatcherBase::cancel);
  QObject::connect(watcher,
                   &QFutureWatcherBase::finished,
                   owner,
                   [watcher, callback = std::move(callback)] {
                     watcher->deleteLater();
                     if (!watcher->isCanceled()) {
                       callback(watcher->result());
                     }
                   });

  auto job = std::make_shared<Job>();
  job->start();
  watcher->setFuture(job->future());
  static RecognitionPool pool;
  if (!pool.tryStart([image, languages, psm, binary = tesseractBinary(), job] {
        if (!job->isCanceled()) {
          job->addResult(
              recognizeImage(image, languages, psm, 60000, binary, job.get()));
        }
        job->finish();
      })) {
    OcrResult busy;
    busy.error = i18n::tr(
        "Two OCR tasks are already running; please try again shortly");
    job->addResult(busy);
    job->finish();
  }
}

}  // namespace pinpix
