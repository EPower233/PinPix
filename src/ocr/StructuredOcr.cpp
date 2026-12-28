#include "ocr/StructuredOcr.h"

#include "i18n/I18n.h"
#include "ocr/FormulaOnnxEngine.h"

#include <QBuffer>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QUrl>

#include <algorithm>
#include <cmath>

namespace pinpix {
namespace {

QVector<int> detectGridLines(const QImage& gray, bool horizontal) {
  QVector<int> positions;
  if (gray.isNull()) { return positions; }
  const int primary   = horizontal ? gray.height() : gray.width();
  const int secondary = horizontal ? gray.width() : gray.height();
  if (primary < 20 || secondary < 20) { return positions; }

  const double threshold = 0.45;
  QVector<int> darkRuns;
  for (int p = 0; p < primary; ++p) {
    int dark = 0;
    for (int s = 0; s < secondary; ++s) {
      const uchar v
          = horizontal ? gray.constScanLine(p)[s] : gray.constScanLine(s)[p];
      if (v < 160) { ++dark; }
    }
    if (double(dark) / double(secondary) >= threshold) { darkRuns.append(p); }
  }
  // Merge adjacent pixel rows to obtain center coordinates
  for (int i = 0; i < darkRuns.size();) {
    int j = i;
    while (j + 1 < darkRuns.size()
           && darkRuns.at(j + 1) <= darkRuns.at(j) + 3) {
      ++j;
    }
    positions.append((darkRuns.at(i) + darkRuns.at(j)) / 2);
    i = j + 1;
  }
  return positions;
}

QVector<int> clusterCenters(const QVector<int>& values, int tolerance) {
  if (values.isEmpty()) { return {}; }
  QVector<int> sorted = values;
  std::sort(sorted.begin(), sorted.end());
  QVector<int> centers;
  int          sum    = sorted.first();
  int          count  = 1;
  int          anchor = sorted.first();
  for (int i = 1; i < sorted.size(); ++i) {
    if (sorted.at(i) - anchor <= tolerance) {
      sum += sorted.at(i);
      ++count;
    } else {
      centers.append(sum / count);
      sum    = sorted.at(i);
      count  = 1;
      anchor = sorted.at(i);
    }
  }
  centers.append(sum / count);
  return centers;
}

int nearestBucket(int value, const QVector<int>& anchors) {
  if (anchors.isEmpty()) { return 0; }
  int best     = 0;
  int bestDist = qAbs(value - anchors.first());
  for (int i = 1; i < anchors.size(); ++i) {
    const int d = qAbs(value - anchors.at(i));
    if (d < bestDist) {
      bestDist = d;
      best     = i;
    }
  }
  return best;
}

int intervalBucket(int center, const QVector<int>& lines) {
  if (lines.size() < 2) { return 0; }
  for (int i = 0; i + 1 < lines.size(); ++i) {
    if (center < lines.at(i + 1)) { return i; }
  }
  return lines.size() - 2;
}

QString normalizeMathToken(const QString& raw) {
  static const QPair<const char*, const char*> replacements[] = {
      {"±", "\\pm "},         {"×", "\\times "}, {"÷", "\\div "},
      {"≤", "\\leq "},        {"≥", "\\geq "},   {"≠", "\\neq "},
      {"≈", "\\approx "},     {"∞", "\\infty "}, {"∑", "\\sum "},
      {"∏", "\\prod "},       {"∫", "\\int "},   {"√", "\\sqrt"},
      {"∂", "\\partial "},    {"∇", "\\nabla "}, {"→", "\\rightarrow "},
      {"⇒", "\\Rightarrow "}, {"α", "\\alpha "}, {"β", "\\beta "},
      {"γ", "\\gamma "},      {"δ", "\\delta "}, {"θ", "\\theta "},
      {"λ", "\\lambda "},     {"μ", "\\mu "},    {"π", "\\pi "},
      {"σ", "\\sigma "},      {"ω", "\\omega "}, {"Δ", "\\Delta "},
      {"Σ", "\\Sigma "},      {"Ω", "\\Omega "}, {"−", "-"},
  };
  QString out = raw;
  for (const auto& [src, dst] : replacements) {
    out.replace(QString::fromUtf8(src), QString::fromLatin1(dst));
  }
  return out;
}

}  // namespace

// ── TableRecognizer (M23) ───────────────────────────────────────
TableGrid TableRecognizer::recognizeFromBoxes(
    const QImage&              image,
    const QVector<OcrTextBox>& boxes) {
  TableGrid grid;
  if (boxes.isEmpty()) { return grid; }

  QVector<int> hLines, vLines;
  if (!image.isNull()) {
    const QImage gray = image.convertToFormat(QImage::Format_Grayscale8);
    hLines            = detectGridLines(gray, true);
    vLines            = detectGridLines(gray, false);
  }

  int avgH = 0;
  for (const auto& b : boxes) { avgH += b.box.height(); }
  avgH = qMax(10, avgH / int(boxes.size()));

  const bool hasRuledRows = hLines.size() >= 3;
  const bool hasRuledCols = vLines.size() >= 3;

  QVector<int> rowAnchors, colAnchors;
  if (!hasRuledRows) {
    QVector<int> ys;
    ys.reserve(boxes.size());
    for (const auto& b : boxes) { ys.append(b.box.center().y()); }
    rowAnchors = clusterCenters(ys, qMax(8, avgH * 6 / 10));
  }
  if (!hasRuledCols) {
    QVector<int> xs;
    xs.reserve(boxes.size());
    for (const auto& b : boxes) { xs.append(b.box.left()); }
    colAnchors = clusterCenters(xs, qMax(24, avgH * 2));
  }

  grid.rows = hasRuledRows ? int(hLines.size()) - 1 : int(rowAnchors.size());
  grid.cols = hasRuledCols ? int(vLines.size()) - 1 : int(colAnchors.size());
  if (grid.rows <= 0 || grid.cols <= 0) { return {}; }
  grid.cells.resize(grid.rows);
  for (int r = 0; r < grid.rows; ++r) {
    grid.cells[r] = QStringList(grid.cols);
  }

  // Sort word boxes in reading order before populating cells
  QVector<OcrTextBox> sorted = boxes;
  std::sort(sorted.begin(),
            sorted.end(),
            [](const OcrTextBox& a, const OcrTextBox& b) {
              if (qAbs(a.box.center().y() - b.box.center().y()) > 8) {
                return a.box.center().y() < b.box.center().y();
              }
              return a.box.left() < b.box.left();
            });

  for (const auto& b : sorted) {
    const int r
        = qBound(0,
                 hasRuledRows ? intervalBucket(b.box.center().y(), hLines)
                              : nearestBucket(b.box.center().y(), rowAnchors),
                 grid.rows - 1);
    const int c
        = qBound(0,
                 hasRuledCols ? intervalBucket(b.box.center().x(), vLines)
                              : nearestBucket(b.box.left(), colAnchors),
                 grid.cols - 1);
    QString& cell = grid.cells[r][c];
    if (!cell.isEmpty()) { cell += u' '; }
    cell += b.text;
  }
  return grid;
}

TableGrid TableRecognizer::recognize(const QImage&      image,
                                     const QStringList& languages) {
  const OcrResult ocr = OcrEngine::recognizeTsv(image, languages);
  if (!ocr.ok || ocr.boxes.isEmpty()) { return {}; }
  return recognizeFromBoxes(image, ocr.boxes);
}

// ── DocumentRecognizer (M24) ────────────────────────────────────
DocumentLayout DocumentRecognizer::recognizeFromBoxes(
    const QImage&              image,
    const QVector<OcrTextBox>& boxes) {
  DocumentLayout layout;
  if (boxes.isEmpty()) { return layout; }

  // Merge word boxes into lines
  struct LineEntry {
    QRect   bounds;
    QString text;
    int     height = 0;
  };
  QVector<OcrTextBox> sorted = boxes;
  std::sort(sorted.begin(),
            sorted.end(),
            [](const OcrTextBox& a, const OcrTextBox& b) {
              if (a.block != b.block) { return a.block < b.block; }
              if (a.paragraph != b.paragraph) {
                return a.paragraph < b.paragraph;
              }
              if (a.line != b.line) { return a.line < b.line; }
              return a.box.left() < b.box.left();
            });

  QVector<LineEntry> lines;
  int                lastBlock = -1, lastPar = -1, lastLine = -1;
  for (const auto& b : sorted) {
    if (lines.isEmpty() || b.block != lastBlock || b.paragraph != lastPar
        || b.line != lastLine) {
      lines.append({b.box, b.text, b.box.height()});
    } else {
      lines.last().bounds = lines.last().bounds.united(b.box);
      lines.last().text += u' ' + b.text;
      lines.last().height = qMax(lines.last().height, b.box.height());
    }
    lastBlock = b.block;
    lastPar   = b.paragraph;
    lastLine  = b.line;
  }

  QVector<int> heights;
  for (const auto& l : lines) { heights.append(l.height); }
  std::sort(heights.begin(), heights.end());
  const int medianH = qMax(10, heights.at(heights.size() / 2));

  // Extract explicit ruled tables as Table blocks first if present
  if (!image.isNull()) {
    const QImage gray   = image.convertToFormat(QImage::Format_Grayscale8);
    const auto   hLines = detectGridLines(gray, true);
    const auto   vLines = detectGridLines(gray, false);
    if (hLines.size() >= 3 && vLines.size() >= 3) {
      const TableGrid table = TableRecognizer::recognizeFromBoxes(image, boxes);
      if (!table.isEmpty()) {
        DocumentBlock tb;
        tb.kind  = DocumentBlock::Kind::Table;
        tb.table = table;
        layout.blocks.append(std::move(tb));
        return layout;
      }
    }
  }

  // Classify into Heading / Paragraph
  QString    currentPara;
  int        prevBottom = -1;
  const auto flushPara  = [&]() {
    if (!currentPara.trimmed().isEmpty()) {
      DocumentBlock pb;
      pb.kind = DocumentBlock::Kind::Paragraph;
      pb.text = OcrTextTools::smartSpacing(currentPara.trimmed());
      layout.blocks.append(std::move(pb));
      currentPara.clear();
    }
  };

  for (const auto& line : lines) {
    if (line.height >= qRound(medianH * 1.35) && line.text.size() <= 80) {
      flushPara();
      DocumentBlock hb;
      hb.kind  = DocumentBlock::Kind::Heading;
      hb.level = line.height >= qRound(medianH * 1.75) ? 1 : 2;
      hb.text  = OcrTextTools::smartSpacing(line.text.trimmed());
      layout.blocks.append(std::move(hb));
      prevBottom = line.bounds.bottom();
      continue;
    }
    if (prevBottom >= 0 && line.bounds.top() - prevBottom > medianH * 1.4) {
      flushPara();
    }
    if (!currentPara.isEmpty()) { currentPara += u' '; }
    currentPara += line.text.trimmed();
    prevBottom = line.bounds.bottom();
  }
  flushPara();

  // Detect large non-text figure regions (height >= 60px, non-empty content, no
  // overlap with any text line)
  if (!image.isNull() && image.height() >= 120) {
    QRect allText;
    for (const auto& l : lines) {
      allText = allText.isNull() ? l.bounds : allText.united(l.bounds);
    }
    const int belowH = image.height() - allText.bottom() - 8;
    if (belowH >= 64) {
      const QImage candidate
          = image.copy(0, allText.bottom() + 4, image.width(), belowH);
      const QImage g     = candidate.convertToFormat(QImage::Format_Grayscale8);
      int          nonBg = 0;
      for (int y = 0; y < g.height(); y += 2) {
        for (int x = 0; x < g.width(); x += 2) {
          if (g.constScanLine(y)[x] < 230) { ++nonBg; }
        }
      }
      const int sampled = qMax(1, (g.width() / 2) * (g.height() / 2));
      if (double(nonBg) / double(sampled) >= 0.05) {
        DocumentBlock ib;
        ib.kind  = DocumentBlock::Kind::Image;
        ib.image = candidate;
        layout.blocks.append(std::move(ib));
      }
    }
  }

  return layout;
}

DocumentLayout DocumentRecognizer::recognize(const QImage&      image,
                                             const QStringList& languages) {
  const OcrResult ocr = OcrEngine::recognizeTsv(image, languages);
  if (!ocr.ok || ocr.boxes.isEmpty()) { return {}; }
  return recognizeFromBoxes(image, ocr.boxes);
}

// ── FormulaRecognizer (M25) ─────────────────────────────────────
QString FormulaRecognizer::recognizeFromBoxes(
    const QImage&              image,
    const QVector<OcrTextBox>& boxes) {
  if (boxes.isEmpty()) { return {}; }

  // Detect fraction bars (dark horizontal segments with aspect ratio >= 4)
  int fracY  = -1;
  int fracX0 = 0, fracX1 = 0;
  if (!image.isNull()) {
    const QImage gray    = image.convertToFormat(QImage::Format_Grayscale8);
    int          bestLen = 0;
    for (int y = 2; y < gray.height() - 2; ++y) {
      const uchar* row      = gray.constScanLine(y);
      int          runStart = -1;
      for (int x = 0; x <= gray.width(); ++x) {
        const bool dark = x < gray.width() && row[x] < 130;
        if (dark && runStart < 0) {
          runStart = x;
        } else if (!dark && runStart >= 0) {
          const int len = x - runStart;
          if (len >= qMax(24, gray.width() / 6) && len > bestLen) {
            // Verify word boxes exist both above and below
            bool above = false, below = false;
            for (const auto& b : boxes) {
              if (b.box.center().x() >= runStart - 6
                  && b.box.center().x() <= x + 6) {
                if (b.box.bottom() <= y + 2) { above = true; }
                if (b.box.top() >= y - 2) { below = true; }
              }
            }
            if (above && below) {
              bestLen = len;
              fracY   = y;
              fracX0  = runStart;
              fracX1  = x;
            }
          }
          runStart = -1;
        }
      }
    }
  }

  auto formatLinear = [](QVector<OcrTextBox> items) -> QString {
    if (items.isEmpty()) { return {}; }
    std::sort(items.begin(),
              items.end(),
              [](const OcrTextBox& a, const OcrTextBox& b) {
                return a.box.left() < b.box.left();
              });
    QVector<int> heights;
    for (const auto& b : items) { heights.append(b.box.height()); }
    std::sort(heights.begin(), heights.end());
    const int baseH    = qMax(8, heights.at(heights.size() / 2));
    int       baseMidY = items.first().box.center().y();

    QString out;
    for (int i = 0; i < items.size(); ++i) {
      const auto&   b   = items.at(i);
      const QString tok = normalizeMathToken(b.text);
      if (i > 0 && b.box.height() <= baseH * 0.78) {
        const int dy = b.box.center().y() - baseMidY;
        if (dy < -baseH * 0.25) {
          out += QStringLiteral("^{%1}").arg(tok);
          continue;
        }
        if (dy > baseH * 0.25) {
          out += QStringLiteral("_{%1}").arg(tok);
          continue;
        }
      }
      if (!out.isEmpty() && !out.endsWith(u' ')) { out += u' '; }
      out += tok;
      if (b.box.height() >= baseH * 0.8) { baseMidY = b.box.center().y(); }
    }
    return out.simplified();
  };

  if (fracY >= 0) {
    QVector<OcrTextBox> left, num, den, right;
    for (const auto& b : boxes) {
      if (b.box.right() < fracX0 - 4) {
        left.append(b);
      } else if (b.box.left() > fracX1 + 4) {
        right.append(b);
      } else if (b.box.center().y() < fracY) {
        num.append(b);
      } else {
        den.append(b);
      }
    }
    if (!num.isEmpty() && !den.isEmpty()) {
      QString res = formatLinear(left);
      if (!res.isEmpty()) { res += u' '; }
      res += QStringLiteral("\\frac{%1}{%2}")
                 .arg(formatLinear(num), formatLinear(den));
      const QString r = formatLinear(right);
      if (!r.isEmpty()) { res += u' ' + r; }
      return res.trimmed();
    }
  }

  return formatLinear(boxes);
}

FormulaRecognitionResult FormulaRecognizer::recognizeDetailed(
    const QImage&                    image,
    const FormulaRecognitionOptions& options,
    const QStringList&               languages) {
  FormulaRecognitionResult out;
  if (image.isNull()) {
    out.error = i18n::tr("Input image is empty");
    return out;
  }

  const QString mode     = options.engine.isEmpty() ? QStringLiteral("auto")
                                                    : options.engine.toLower();
  const bool    allowAll = (mode == QLatin1String("auto"));

  // 1) Tier 1: Native C++ ONNX neural network model (Pix2Text-MFR INT8 + KV)
  if (allowAll || mode == QLatin1String("onnx")) {
    const FormulaOnnxResult onnx
        = FormulaOnnxEngine::recognize(image, options.modelDir);
    if (onnx.ok) {
      out.latex       = onnx.latex;
      out.engine      = QStringLiteral("onnx");
      out.engineLabel = onnx.usedKvCache
                            ? QStringLiteral("Pix2Text-MFR ONNX (INT8+KV)")
                            : QStringLiteral("Pix2Text-MFR ONNX");
      out.elapsedMs   = onnx.elapsedMs;
      return out;
    }
    if (mode == QLatin1String("onnx")) {
      out.engine      = QStringLiteral("onnx");
      out.engineLabel = i18n::tr("Pix2Text-MFR ONNX (Not ready)");
      out.error       = onnx.error;
      return out;
    }
    out.error = onnx.error;
  }

  // 2) Tier 2: External CLI engine (user command with {image} placeholder; or
  // auto-detect rapid_latex_ocr / pix2tex in cli mode)
  if ((allowAll && !options.cliCommand.isEmpty())
      || mode == QLatin1String("cli")) {
    QString cmdLine = options.cliCommand.trimmed();
    if (cmdLine.isEmpty()) {
      for (const QString& bin :
           {QStringLiteral("rapid_latex_ocr"), QStringLiteral("pix2tex")}) {
        if (!QStandardPaths::findExecutable(bin).isEmpty()) {
          cmdLine = bin + QStringLiteral(" {image}");
          break;
        }
      }
    }
    if (!cmdLine.isEmpty()) {
      QElapsedTimer timer;
      timer.start();
      QTemporaryFile tmp(QDir::tempPath()
                         + QStringLiteral("/pinpix-formula-XXXXXX.png"));
      if (tmp.open()) {
        const QString imgPath = tmp.fileName();
        tmp.close();
        if (image.save(imgPath, "PNG")) {
          QStringList parts    = QProcess::splitCommand(cmdLine);
          bool        replaced = false;
          for (QString& arg : parts) {
            if (arg.contains(QStringLiteral("{image}"))) {
              arg.replace(QStringLiteral("{image}"), imgPath);
              replaced = true;
            }
          }
          if (!replaced) { parts.append(imgPath); }
          if (!parts.isEmpty()) {
            QProcess proc;
            proc.start(parts.first(), parts.mid(1));
            if (proc.waitForFinished(30000)
                && proc.exitStatus() == QProcess::NormalExit
                && proc.exitCode() == 0) {
              const QString tex = FormulaOnnxEngine::normalizeLatexOutput(
                  QString::fromUtf8(proc.readAllStandardOutput()));
              if (!tex.isEmpty()) {
                out.latex       = tex;
                out.engine      = QStringLiteral("cli");
                out.engineLabel = i18n::tr("External Formula Engine (%1)")
                                      .arg(QFileInfo(parts.first()).fileName());
                out.elapsedMs   = timer.elapsed();
                out.error.clear();
                return out;
              }
            } else if (mode == QLatin1String("cli")) {
              out.error
                  = i18n::tr("External formula CLI failed: %1")
                        .arg(QString::fromUtf8(proc.readAllStandardError())
                                 .left(200));
            }
          }
        }
      }
    } else if (mode == QLatin1String("cli")) {
      out.error = i18n::tr(
          "No external formula command configured, and rapid_latex_ocr / "
          "pix2tex not found in PATH");
    }
    if (mode == QLatin1String("cli")) {
      out.engine      = QStringLiteral("cli");
      out.engineLabel = i18n::tr("External Formula Engine");
      return out;
    }
  }

  // 3) Tier 3: Optional OpenAI-compatible vision API (local Ollama / LM Studio
  // / cloud; supports handwritten math)
  if ((allowAll && !options.vlmEndpoint.isEmpty())
      || mode == QLatin1String("vlm")) {
    if (!options.vlmEndpoint.isEmpty()) {
      QElapsedTimer timer;
      timer.start();
      QByteArray pngBytes;
      QBuffer    buf(&pngBytes);
      buf.open(QIODevice::WriteOnly);
      image.save(&buf, "PNG");
      const QString dataUrl = QStringLiteral("data:image/png;base64,")
                              + QString::fromLatin1(pngBytes.toBase64());

      QJsonArray content;
      content.append(QJsonObject{
          {QStringLiteral("type"), QStringLiteral("text")},
          {QStringLiteral("text"),
           QStringLiteral("Transcribe the mathematical formula in this image "
                          "into pure LaTeX code. Output ONLY the raw LaTeX "
                          "expression without $$ delimiters or explanations.")},
      });
      content.append(QJsonObject{
          {QStringLiteral("type"), QStringLiteral("image_url")},
          {QStringLiteral("image_url"),
           QJsonObject{{QStringLiteral("url"), dataUrl}}},
      });
      QJsonObject payload{
          {QStringLiteral("model"),
           options.vlmModel.isEmpty() ? QStringLiteral("qwen2.5vl")
                                      : options.vlmModel},
          {QStringLiteral("temperature"), 0.0},
          {QStringLiteral("messages"),
           QJsonArray{
               QJsonObject{{QStringLiteral("role"), QStringLiteral("user")},
                           {QStringLiteral("content"), content}},
           }},
      };

      QNetworkAccessManager nam;
      QNetworkRequest       req(QUrl(options.vlmEndpoint));
      req.setHeader(QNetworkRequest::ContentTypeHeader,
                    QStringLiteral("application/json"));
      if (!options.vlmApiKey.isEmpty()) {
        req.setRawHeader("Authorization",
                         ("Bearer " + options.vlmApiKey).toUtf8());
      }
      req.setTransferTimeout(30000);

      QEventLoop     loop;
      QNetworkReply* reply
          = nam.post(req,
                     QJsonDocument(payload).toJson(QJsonDocument::Compact));
      QObject::connect(reply,
                       &QNetworkReply::finished,
                       &loop,
                       &QEventLoop::quit);
      loop.exec();
      if (reply->error() == QNetworkReply::NoError) {
        const QJsonObject resp
            = QJsonDocument::fromJson(reply->readAll()).object();
        const QJsonArray choices
            = resp.value(QStringLiteral("choices")).toArray();
        if (!choices.isEmpty()) {
          const QString raw = choices.first()
                                  .toObject()
                                  .value(QStringLiteral("message"))
                                  .toObject()
                                  .value(QStringLiteral("content"))
                                  .toString();
          QString       tex = raw.trimmed();
          if (tex.startsWith(QStringLiteral("```"))) {
            const int nl = tex.indexOf(u'\n');
            if (nl > 0) { tex = tex.mid(nl + 1); }
            if (tex.endsWith(QStringLiteral("```"))) { tex.chop(3); }
          }
          tex = FormulaOnnxEngine::normalizeLatexOutput(tex);
          if (!tex.isEmpty()) {
            reply->deleteLater();
            out.latex  = tex;
            out.engine = QStringLiteral("vlm");
            out.engineLabel
                = i18n::tr("Vision Model API (%1)")
                      .arg(options.vlmModel.isEmpty() ? QStringLiteral("VLM")
                                                      : options.vlmModel);
            out.elapsedMs = timer.elapsed();
            out.error.clear();
            return out;
          }
        }
      } else if (mode == QLatin1String("vlm")) {
        out.error = i18n::tr("Vision Model API request failed: %1")
                        .arg(reply->errorString());
      }
      reply->deleteLater();
    } else if (mode == QLatin1String("vlm")) {
      out.error = i18n::tr("Vision model API URL is not configured");
    }
    if (mode == QLatin1String("vlm")) {
      out.engine      = QStringLiteral("vlm");
      out.engineLabel = i18n::tr("Vision Model API");
      return out;
    }
  }

  // 4) Tier 4: Zero-dependency Tesseract + geometric heuristic fallback
  QElapsedTimer timer;
  timer.start();
  const OcrResult ocr = OcrEngine::recognizeTsv(image, languages, 6);
  out.engine          = QStringLiteral("heuristic");
  out.engineLabel     = i18n::tr("Tesseract Geometric Heuristic");
  out.elapsedMs       = timer.elapsed();
  if (ocr.ok && !ocr.boxes.isEmpty()) {
    out.latex = recognizeFromBoxes(image, ocr.boxes);
  } else if (out.error.isEmpty()) {
    out.error = ocr.error;
  }
  return out;
}

QString FormulaRecognizer::recognize(const QImage&      image,
                                     const QStringList& languages) {
  return recognizeDetailed(image, {}, languages).latex;
}

}  // namespace pinpix
