#include "ocr/PinText.h"

#include "i18n/I18n.h"
#include "ocr/PaddleOcrOnnxEngine.h"

#include <QBuffer>
#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QImage>
#include <QPainter>
#include <QProcess>
#include <QPromise>
#include <QSettings>
#include <QStringTokenizer>
#include <QThreadPool>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <utility>

namespace pinpix {

namespace {
constexpr qsizetype kMaxTsv   = 2 * 1024 * 1024;
constexpr int       kMaxWords = 24000;

// Multiple pins may be open concurrently; isolate OCR from global thread pool,
// capping concurrency and per-subprocess threads.
class OcrPool : public QThreadPool {
public:
  OcrPool() { setMaxThreadCount(2); }
};

struct OcrOutput {
  QSize      size;
  QByteArray tsv;
  QString    error;
};

OcrOutput tryPaddleOcrTsv(const QImage& image) {
  const QString env
      = qEnvironmentVariable("PINPIX_OCR_ENGINE").trimmed().toLower();
  const QString cfg = env.isEmpty() ? QSettings()
                                          .value(QStringLiteral("ocr/engine"),
                                                 QStringLiteral("auto"))
                                          .toString()
                                          .trimmed()
                                          .toLower()
                                    : env;
  if (cfg == QLatin1String("tesseract")) { return {}; }
  const PaddleOcrStatus st = PaddleOcrOnnxEngine::probeStatus();
  if (!st.runtimeAvailable || !st.modelReady) { return {}; }
  const OcrResult pp = PaddleOcrOnnxEngine::recognize(image);
  if (!pp.ok || pp.boxes.isEmpty()) { return {}; }

  QByteArray tsv
      = "level\tpage_num\tblock_num\tpar_num\tline_num\tword_"
        "num\tleft\ttop\twidth\theight\tconf\ttext\n";
  int wordNum = 0;
  for (const OcrTextBox& b : pp.boxes) {
    const QString clean
        = QString(b.text).replace(u'\t', u' ').replace(u'\n', u' ').trimmed();
    if (clean.isEmpty() || b.box.isEmpty()) { continue; }
    tsv += QStringLiteral("5\t1\t%1\t%2\t%3\t%4\t%5\t%6\t%7\t%8\t%9\t%10\n")
               .arg(b.block)
               .arg(b.paragraph)
               .arg(b.line)
               .arg(++wordNum)
               .arg(b.box.left())
               .arg(b.box.top())
               .arg(b.box.width())
               .arg(b.box.height())
               .arg(qRound(b.confidence))
               .arg(clean)
               .toUtf8();
  }
  return {image.size(), tsv, {}};
}

OcrOutput runTesseract(const QImage&              image,
                       const QString&             binary,
                       const QPromise<OcrOutput>& job) {
  // Upscale small-font captures up to 2x; cap both total pixels and longest
  // side for long captures.
  const double scale
      = std::min({2.0,
                  12000.0 / qMax(image.width(), image.height()),
                  std::sqrt(8000000.0 / image.width() / image.height())});
  const QSize size(qMax(1, qRound(image.width() * scale)),
                   qMax(1, qRound(image.height() * scale)));
  QByteArray  input;
  {
    QImage canvas(size, QImage::Format_RGB32);
    if (canvas.isNull()) {
      return {{}, {}, i18n::tr("Out of memory; cannot recognize pin")};
    }
    canvas.fill(Qt::white);
    QPainter painter(&canvas);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.drawImage(canvas.rect(), image, image.rect());
    painter.end();
    QBuffer buffer(&input);
    if (!buffer.open(QIODevice::WriteOnly)
        || !canvas.save(&buffer, "PNG", 90)) {
      return {{}, {}, i18n::tr("Failed to encode pin image")};
    }
  }
  if (job.isCanceled()) { return {}; }

  QProcess process;
  auto     env = QProcessEnvironment::systemEnvironment();
  env.insert(QStringLiteral("OMP_THREAD_LIMIT"), QStringLiteral("2"));
  process.setProcessEnvironment(env);
  process.setStandardErrorFile(QProcess::nullDevice());
  // Tesseract still runs if only one language is installed; PSM 11 suits sparse
  // UI text.
  process.start(binary,
                {QStringLiteral("stdin"),
                 QStringLiteral("stdout"),
                 QStringLiteral("-l"),
                 QStringLiteral("chi_sim+eng"),
                 QStringLiteral("--psm"),
                 QStringLiteral("11"),
                 QStringLiteral("--dpi"),
                 QStringLiteral("300"),
                 QStringLiteral("tsv")});
  auto stop = [&process](const QString& error) {
    if (process.state() != QProcess::NotRunning) {
      process.kill();
      process.waitForFinished(2000);
    }
    return OcrOutput{{}, {}, error};
  };
  if (!process.waitForStarted(3000)) {
    return stop(
        i18n::tr("Failed to start Tesseract. Please check the installation."));
  }
  if (process.write(input) != input.size()) {
    return stop(i18n::tr("Failed to pass pin image to Tesseract"));
  }
  process.closeWriteChannel();
  input.clear();

  QElapsedTimer timer;
  timer.start();
  // Wait only on background thread; kill and reap subprocess on the same thread
  // on cancel, timeout, or bad output.
  while (process.state() != QProcess::NotRunning) {
    process.waitForFinished(75);
    if (job.isCanceled()) { return stop({}); }
    if (timer.elapsed() >= 45000) {
      return stop(
          i18n::tr("Recognition timed out; try narrowing the pin region"));
    }
    if (process.bytesAvailable() > kMaxTsv) {
      return stop(i18n::tr("Too much text; please reduce the pin area"));
    }
  }
  if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
    return {{},
            {},
            i18n::tr("Recognition failed; check Tesseract and chi_sim / eng "
                     "language packs")};
  }
  return {size, process.readAllStandardOutput(), {}};
}

bool needsSpace(QChar left, QChar right, qreal gap, qreal height) {
  if (QStringView(u"([{（【「『《〈‘“").contains(left)
      || QStringView(u",.!?:;%)]}，。！？、：；％）】」』》〉’”")
             .contains(right)) {
    return false;
  }
  const bool leftHan  = left.script() == QChar::Script_Han;
  const bool rightHan = right.script() == QChar::Script_Han;
  if ((leftHan && rightHan) || (left.unicode() >= 0x3000 && left.isPunct())
      || (right.unicode() >= 0x3000 && right.isPunct())) {
    return false;
  }
  // Insert spaces between CJK and Latin only when a clear gap exists in the
  // source image.
  if (leftHan || rightHan) {
    return gap > height * 0.22 && !left.isPunct() && !right.isPunct();
  }
  return true;
}
}  // namespace

PinText::PinText(QObject* parent) : QObject(parent) {}

PinText::~PinText() {
  if (m_job) { m_job->cancel(); }
}

void PinText::reset(const QSize& imageSize) {
  if (m_job) {
    m_job->cancel();
    m_job->deleteLater();
    m_job = nullptr;
  }
  m_imageSize = imageSize;
  m_anchor.reset();
  m_selected.clear();
  m_words.clear();
}

void PinText::recognize(const QImage& image) {
  reset(image.size());
  if (image.isNull()) {
    emit failed(i18n::tr("Pin is empty"));
    return;
  }

  auto* watcher = new QFutureWatcher<OcrOutput>(this);
  m_job         = watcher;
  connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
    if (watcher != m_job) { return; }
    m_job = nullptr;
    watcher->deleteLater();
    const auto result = watcher->result();
    if (!result.error.isEmpty()) {
      emit failed(result.error);
    } else {
      load(result.tsv, result.size);
    }
  });
  auto job = std::make_shared<QPromise<OcrOutput>>();
  job->start();
  watcher->setFuture(job->future());
  QString binary = qEnvironmentVariable("PINPIX_TESSERACT");
  if (binary.isEmpty()) { binary = QStringLiteral("tesseract"); }
  static OcrPool pool;
  // Background task captures by value only; closing pin never dereferences
  // PinWindow or PinText.
  pool.start([image, binary, job] {
    if (!job->isCanceled()) {
      OcrOutput pp = tryPaddleOcrTsv(image);
      if (!pp.tsv.isEmpty()) {
        job->addResult(std::move(pp));
      } else {
        job->addResult(runTesseract(image, binary, *job));
      }
    }
    job->finish();
  });
}

bool PinText::setTsv(const QByteArray& tsv, const QSize& imageSize) {
  reset(imageSize);
  return load(tsv, imageSize);
}

bool PinText::load(const QByteArray& tsv, const QSize& ocrSize) {
  if (ocrSize.isEmpty() || tsv.size() > kMaxTsv) {
    emit failed(i18n::tr("Invalid recognition output size"));
    return false;
  }
  const auto scale
      = QTransform::fromScale(qreal(m_imageSize.width()) / ocrSize.width(),
                              qreal(m_imageSize.height()) / ocrSize.height());
  const QRectF       bounds{QPointF(), QSizeF(ocrSize)};
  const QString      raw = QString::fromUtf8(tsv);
  std::array<int, 4> lastLine{};
  int                line = 0;
  for (const QStringView row : QStringView(raw).tokenize(u'\n')) {
    if (!row.startsWith(u"5\t") || row.size() > 4096) { continue; }
    const auto fields = row.split(u'\t');
    if (fields.size() != 12 || fields[11].trimmed().isEmpty()) { continue; }
    // level / page / block / paragraph / line / word / x / y / w / h / conf /
    // text
    std::array<int, 10> n{};
    bool                valid = true;
    for (int i = 1; i <= 9 && valid; ++i) { n[i] = fields[i].toInt(&valid); }
    if (!valid || n[8] <= 0 || n[9] <= 0) { continue; }
    const QRectF box
        = scale.mapRect(QRectF(n[6], n[7], n[8], n[9]).intersected(bounds));
    if (box.isEmpty()) { continue; }
    const std::array id{n[1], n[2], n[3], n[4]};
    if (!m_words.isEmpty()) {
      auto& prev = m_words.last().box;
      // Sparse mode occasionally splits one line into multiple blocks; merge
      // only horizontally adjacent blocks on the same page with close
      // baselines.
      const bool aligned = id[0] == lastLine[0] && id[1] != lastLine[1]
                           && box.left() >= prev.right()
                           && std::abs(box.center().y() - prev.center().y())
                                  < 0.35 * qMin(box.height(), prev.height());
      if (id != lastLine && !aligned) {
        ++line;
      } else if (box.left() > prev.left() && box.left() < prev.right()) {
        prev.setRight(box.left());  // CJK word boxes occasionally overlap the
                                    // immediately following word.
      }
    }
    lastLine = id;
    if (m_words.size() >= kMaxWords) {
      m_words.clear();
      emit failed(i18n::tr("Too much text; please reduce the pin area"));
      return false;
    }
    m_words.append({fields[11].trimmed().toString(), box, line});
  }
  if (m_words.isEmpty()) {
    emit failed(i18n::tr("No text recognized"));
    return false;
  }
  m_selected.resize(m_words.size());
  emit changed();
  return true;
}

void PinText::begin(const QPointF& point) {
  if (!ready()) { return; }
  m_anchor = point;
  extend(point);
}

void PinText::extend(const QPointF& point) {
  if (!m_anchor) { return; }
  // Single clicks and strictly horizontal/vertical drags also hit text.
  const QRectF area
      = QRectF(*m_anchor, point).normalized().adjusted(-0.5, -0.5, 0.5, 0.5);
  QBitArray selected(m_words.size());
  for (qsizetype i = 0; i < m_words.size(); ++i) {
    const auto& box = m_words.at(i).box;
    if (point == *m_anchor) {
      if (box.contains(point)) {
        selected.setBit(i);
        break;
      }
    } else if (area.intersects(box)) {
      selected.setBit(i);
    }
  }
  if (m_selected != selected) {
    m_selected = std::move(selected);
    emit changed();
  }
}

void PinText::clearSelection() {
  m_anchor.reset();
  if (m_selected.count(true)) {
    m_selected.fill(false);
    emit changed();
  }
}

QString PinText::text(bool selectedOnly) const {
  QString     result;
  const Word* previous = nullptr;
  for (qsizetype i = 0; i < m_words.size(); ++i) {
    if (selectedOnly && !m_selected.testBit(i)) { continue; }
    const Word& word = m_words.at(i);
    if (previous) {
      if (previous->line != word.line) {
        result += u'\n';
      } else if (needsSpace(previous->text.back(),
                            word.text.front(),
                            word.box.left() - previous->box.right(),
                            qMin(previous->box.height(), word.box.height()))) {
        result += u' ';
      }
    }
    result += word.text;
    previous = &word;
  }
  return result;
}

QString PinText::selectedText() const {
  return text(true);
}
QString PinText::allText() const {
  return text(false);
}

void PinText::paint(QPainter& p, const QRect& target) const {
  if (!ready() || target.isEmpty()) { return; }
  QTransform map;
  map.translate(target.x(), target.y());
  map.scale(qreal(target.width()) / m_imageSize.width(),
            qreal(target.height()) / m_imageSize.height());
  p.save();
  p.setClipRect(target, Qt::IntersectClip);
  const QColor highlight(46, 151, 255, 95);
  const QPen   underline(QColor(32, 146, 240, 175), 1);
  const QPen   active(QColor(12, 126, 239), 2);
  for (qsizetype i = 0; i < m_words.size(); ++i) {
    const QRectF box      = map.mapRect(m_words.at(i).box);
    const bool   selected = m_selected.testBit(i);
    if (selected) { p.fillRect(box, highlight); }
    p.setPen(selected ? active : underline);
    const qreal y = qMin(qreal(target.bottom()), box.bottom() + 1);
    p.drawLine(QPointF(box.left(), y), QPointF(box.right(), y));
  }
  p.restore();
}

}  // namespace pinpix
