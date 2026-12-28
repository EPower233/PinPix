#include "ocr/PaddleOcrOnnxEngine.h"

#include "ai/OnnxRuntimeLoader.h"
#include "i18n/I18n.h"
#include "util/Log.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QMutexLocker>
#include <QPainter>
#include <QQueue>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace pinpix {
namespace {

using ort::OrtMemoryInfo;
using ort::OrtSession;
using ort::OrtValue;

struct PaddleCache {
  QString                  modelDir;
  OrtSession*              detSession = nullptr;
  OrtSession*              recSession = nullptr;
  std::vector<std::string> detIn;
  std::vector<std::string> detOut;
  std::vector<std::string> recIn;
  std::vector<std::string> recOut;
  QStringList              dict;

  void clear(const ort::Runtime& rt) {
    if (rt.loaded()) {
      if (detSession) { rt.ReleaseSession(detSession); }
      if (recSession) { rt.ReleaseSession(recSession); }
    }
    detSession = nullptr;
    recSession = nullptr;
    detIn.clear();
    detOut.clear();
    recIn.clear();
    recOut.clear();
    dict.clear();
    modelDir.clear();
  }
};

QMutex      g_ppocrMutex;
PaddleCache g_ppocrCache;

QString pickExisting(const QDir& dir, const QStringList& names) {
  for (const QString& n : names) {
    const QString   p = dir.filePath(n);
    const QFileInfo fi(p);
    if (fi.exists() && !fi.isSymLink() && fi.isFile() && fi.size() > 0) {
      return p;
    }
  }
  return {};
}

QStringList parseDictText(const QString& raw) {
  QStringList       lines;
  const QStringList split = raw.split(QLatin1Char('\n'));
  lines.reserve(split.size() + 2);
  for (QString line : split) {
    if (line.endsWith(QLatin1Char('\r'))) { line.chop(1); }
    if (!line.isEmpty()) { lines.append(line); }
  }
  return lines;
}

QStringList loadDictionary(const ort::Runtime& rt,
                           const OrtSession*   recSess,
                           const QString&      modelDir) {
  // 1) Prefer reading embedded "character" custom metadata from RapidOCR ONNX
  // models
  const QString metaDict = rt.readCustomMetadata(recSess, "character");
  if (!metaDict.isEmpty()) {
    QStringList dict = parseDictText(metaDict);
    if (!dict.isEmpty()) { return dict; }
  }
  // 2) Fall back to external dictionary file in the model directory (for
  // manually converted PaddleOCR models)
  QDir          dir(modelDir);
  const QString dictPath = pickExisting(
      dir,
      {QStringLiteral("ppocr_keys_v1.txt"), QStringLiteral("dict.txt")});
  if (!dictPath.isEmpty()) {
    QFile f(dictPath);
    if (f.open(QIODevice::ReadOnly | QIODevice::Text)) {
      return parseDictText(QString::fromUtf8(f.readAll()));
    }
  }
  return {};
}

// DBNet preprocess: pad 16px white border to prevent edge text misses; cap long
// side at 1280, align up to multiple of 32; apply ImageNet mean/std
// normalization in BGR channel order per PaddleOCR spec.
QVector<float> preprocessDet(const QImage& src,
                             int           borderPad,
                             int&          padW,
                             int&          padH,
                             double&       scaleX,
                             double&       scaleY) {
  const QImage rgb        = src.convertToFormat(QImage::Format_RGB32);
  const int    paddedSrcW = rgb.width() + borderPad * 2;
  const int    paddedSrcH = rgb.height() + borderPad * 2;

  QImage canvas(paddedSrcW, paddedSrcH, QImage::Format_RGB32);
  canvas.fill(Qt::white);
  {
    QPainter p(&canvas);
    p.drawImage(borderPad, borderPad, rgb);
  }

  constexpr int kLimitSide = 1280;
  double        ratio      = 1.0;
  const int     maxSide    = qMax(paddedSrcW, paddedSrcH);
  if (maxSide > kLimitSide) { ratio = double(kLimitSide) / double(maxSide); }

  const int scaledW = qMax(32, qRound(paddedSrcW * ratio));
  const int scaledH = qMax(32, qRound(paddedSrcH * ratio));
  padW              = ((scaledW + 31) / 32) * 32;
  padH              = ((scaledH + 31) / 32) * 32;
  scaleX            = double(scaledW) / double(paddedSrcW);
  scaleY            = double(scaledH) / double(paddedSrcH);

  const QImage resized = (scaledW == paddedSrcW && scaledH == paddedSrcH)
                             ? canvas
                             : canvas
                                   .scaled(scaledW,
                                           scaledH,
                                           Qt::IgnoreAspectRatio,
                                           Qt::SmoothTransformation)
                                   .convertToFormat(QImage::Format_RGB32);

  constexpr float kMean[3] = {0.485f, 0.456f, 0.406f};
  constexpr float kStd[3]  = {0.229f, 0.224f, 0.225f};
  const int       plane    = padW * padH;
  QVector<float>  tensor(3 * plane);
  const float     fillVal[3] = {
      (1.0f - kMean[0]) / kStd[0],
      (1.0f - kMean[1]) / kStd[1],
      (1.0f - kMean[2]) / kStd[2],
  };
  for (int c = 0; c < 3; ++c) {
    std::fill_n(tensor.data() + c * plane, plane, fillVal[c]);
  }

  float* c0 = tensor.data();
  float* c1 = tensor.data() + plane;
  float* c2 = tensor.data() + 2 * plane;
  for (int y = 0; y < scaledH; ++y) {
    const auto* row = reinterpret_cast<const QRgb*>(resized.constScanLine(y));
    const int   rowOff = y * padW;
    for (int x = 0; x < scaledW; ++x) {
      const QRgb px = row[x];
      // PaddleOCR DBNet expects OpenCV BGR channel order by default
      c0[rowOff + x] = (qBlue(px) / 255.0f - kMean[0]) / kStd[0];
      c1[rowOff + x] = (qGreen(px) / 255.0f - kMean[1]) / kStd[1];
      c2[rowOff + x] = (qRed(px) / 255.0f - kMean[2]) / kStd[2];
    }
  }
  return tensor;
}

// PP-OCRv4 Rec preprocess: fixed height 48, aspect-preserving resize, BGR order
// normalized to [-1, 1]
QVector<float> preprocessRec(const QImage& crop, int& recW) {
  constexpr int kRecH = 48;
  const double  aspect
      = double(qMax(1, crop.width())) / double(qMax(1, crop.height()));
  const int scaledW = qBound(8, qRound(kRecH * aspect), 1600);
  recW              = qMax(48, ((scaledW + 7) / 8) * 8);

  const QImage   resized = crop.scaled(scaledW,
                                       kRecH,
                                       Qt::IgnoreAspectRatio,
                                       Qt::SmoothTransformation)
                               .convertToFormat(QImage::Format_RGB32);
  const int      plane   = kRecH * recW;
  QVector<float> tensor(3 * plane, 0.0f);
  float*         c0 = tensor.data();
  float*         c1 = tensor.data() + plane;
  float*         c2 = tensor.data() + 2 * plane;
  for (int y = 0; y < kRecH; ++y) {
    const auto* row = reinterpret_cast<const QRgb*>(resized.constScanLine(y));
    const int   off = y * recW;
    for (int x = 0; x < scaledW; ++x) {
      const QRgb px = row[x];
      c0[off + x]   = (qBlue(px) / 255.0f - 0.5f) / 0.5f;
      c1[off + x]   = (qGreen(px) / 255.0f - 0.5f) / 0.5f;
      c2[off + x]   = (qRed(px) / 255.0f - 0.5f) / 0.5f;
    }
  }
  return tensor;
}

}  // namespace

QString PaddleOcrOnnxEngine::defaultModelDir() {
  const QString env = qEnvironmentVariable("PINPIX_OCR_MODEL_DIR");
  if (!env.isEmpty()) { return env; }
  return ort::Runtime::modelsRootDir() + QStringLiteral("/ppocr");
}

QVector<OnnxModelFileSpec> PaddleOcrOnnxEngine::modelManifest() {
  return {
      {QStringLiteral("ch_PP-OCRv4_det_infer.onnx"),
       4745517,
       QStringLiteral(
           "d2a7720d45a54257208b1e13e36a8479894cb74155a5efe29462512d42f49da9"),
       {QStringLiteral("https://modelscope.cn/models/RapidAI/RapidOCR/resolve/"
                       "master/onnx/PP-OCRv4/det/ch_PP-OCRv4_det_mobile.onnx"),
        QStringLiteral("https://hf-mirror.com/SWHL/RapidOCR/resolve/main/"
                       "PP-OCRv4/ch_PP-OCRv4_det_infer.onnx"),
        QStringLiteral("https://huggingface.co/SWHL/RapidOCR/resolve/main/"
                       "PP-OCRv4/ch_PP-OCRv4_det_infer.onnx")}},
      {QStringLiteral("ch_PP-OCRv4_rec_infer.onnx"),
       10857958,
       QStringLiteral(
           "48fc40f24f6d2a207a2b1091d3437eb3cc3eb6b676dc3ef9c37384005483683b"),
       {QStringLiteral("https://modelscope.cn/models/RapidAI/RapidOCR/resolve/"
                       "master/onnx/PP-OCRv4/rec/ch_PP-OCRv4_rec_mobile.onnx"),
        QStringLiteral("https://hf-mirror.com/SWHL/RapidOCR/resolve/main/"
                       "PP-OCRv4/ch_PP-OCRv4_rec_infer.onnx"),
        QStringLiteral("https://huggingface.co/SWHL/RapidOCR/resolve/main/"
                       "PP-OCRv4/ch_PP-OCRv4_rec_infer.onnx")}},
  };
}

bool PaddleOcrOnnxEngine::verifyModelDirectory(const QString& modelDir,
                                               bool           verifyHash,
                                               QStringList*   missingOrBad) {
  QDir        dir(modelDir);
  QStringList bad;
  if (!dir.exists()) {
    bad << QStringLiteral("ch_PP-OCRv4_det_infer.onnx")
        << QStringLiteral("ch_PP-OCRv4_rec_infer.onnx");
    if (missingOrBad) { *missingOrBad = bad; }
    return false;
  }
  const QString det
      = pickExisting(dir,
                     {QStringLiteral("ch_PP-OCRv4_det_infer.onnx"),
                      QStringLiteral("ch_PP-OCRv4_det_mobile.onnx"),
                      QStringLiteral("ch_PP-OCRv4_det_server.onnx")});
  const QString rec
      = pickExisting(dir,
                     {QStringLiteral("ch_PP-OCRv4_rec_infer.onnx"),
                      QStringLiteral("ch_PP-OCRv4_rec_mobile.onnx"),
                      QStringLiteral("ch_PP-OCRv4_rec_server.onnx")});
  if (det.isEmpty()) { bad << QStringLiteral("ch_PP-OCRv4_det_infer.onnx"); }
  if (rec.isEmpty()) { bad << QStringLiteral("ch_PP-OCRv4_rec_infer.onnx"); }

  if (verifyHash && bad.isEmpty()) {
    for (const auto& spec : modelManifest()) {
      const QString   p = dir.filePath(spec.filename);
      const QFileInfo fi(p);
      if (!fi.exists() && !fi.isSymLink()) { continue; }
      if (fi.isSymLink() || !fi.isFile() || fi.size() != spec.expectedBytes
          || OnnxModelDownloader::cachedSha256(p) != spec.sha256Hex) {
        bad << (spec.filename + i18n::tr(" (SHA-256 verification failed)"));
      }
    }
  }
  if (missingOrBad) { *missingOrBad = bad; }
  return bad.isEmpty();
}

PaddleOcrStatus PaddleOcrOnnxEngine::probeStatus(
    const QString& modelDirOverride) {
  PaddleOcrStatus st;
  st.modelDir
      = modelDirOverride.isEmpty() ? defaultModelDir() : modelDirOverride;
  auto& rt            = ort::runtime();
  st.runtimeAvailable = rt.ensureLoaded();
  st.runtimeVersion   = rt.versionString();
  st.modelReady = verifyModelDirectory(st.modelDir, true, &st.missingFiles);
  return st;
}

QVector<QRect> PaddleOcrOnnxEngine::extractTextBoxes(const float* probMap,
                                                     int          mapW,
                                                     int          mapH,
                                                     double       scaleX,
                                                     double       scaleY,
                                                     int          origW,
                                                     int          origH,
                                                     int          borderPad,
                                                     float        binThresh,
                                                     float        boxThresh,
                                                     double       unclipRatio) {
  QVector<QRect> boxes;
  if (!probMap || mapW <= 0 || mapH <= 0 || scaleX <= 0.0 || scaleY <= 0.0) {
    return boxes;
  }

  const int       total = mapW * mapH;
  QVector<quint8> visited(total, 0);
  QQueue<int>     queue;

  static constexpr int dx[8] = {-1, 0, 1, -1, 1, -1, 0, 1};
  static constexpr int dy[8] = {-1, -1, -1, 0, 0, 1, 1, 1};

  for (int y = 0; y < mapH; ++y) {
    const int row = y * mapW;
    for (int x = 0; x < mapW; ++x) {
      const int idx = row + x;
      if (visited[idx] || probMap[idx] <= binThresh) { continue; }

      visited[idx] = 1;
      queue.enqueue(idx);
      int    minX = x, maxX = x, minY = y, maxY = y;
      int    count   = 0;
      double probSum = 0.0;

      while (!queue.isEmpty()) {
        const int cur = queue.dequeue();
        const int cx  = cur % mapW;
        const int cy  = cur / mapW;
        ++count;
        probSum += probMap[cur];
        if (cx < minX) { minX = cx; }
        if (cx > maxX) { maxX = cx; }
        if (cy < minY) { minY = cy; }
        if (cy > maxY) { maxY = cy; }

        for (int d = 0; d < 8; ++d) {
          const int nx = cx + dx[d];
          const int ny = cy + dy[d];
          if (nx < 0 || nx >= mapW || ny < 0 || ny >= mapH) { continue; }
          const int ni = ny * mapW + nx;
          if (!visited[ni] && probMap[ni] > binThresh) {
            visited[ni] = 1;
            queue.enqueue(ni);
          }
        }
      }

      const int    bw        = maxX - minX + 1;
      const int    bh        = maxY - minY + 1;
      const double meanScore = count > 0 ? (probSum / count) : 0.0;
      if (bw < 3 || bh < 3 || count < 8 || meanScore < boxThresh) { continue; }

      // Unclip DBNet shrunk core back to full character bounding box
      const double area      = double(bw) * double(bh);
      const double perimeter = 2.0 * (bw + bh);
      const double expand    = (area * unclipRatio) / qMax(1.0, perimeter);
      const double expX      = expand;
      const double expY      = expand * 1.18;

      const double x0 = (minX - expX) / scaleX - borderPad;
      const double y0 = (minY - expY) / scaleY - borderPad;
      const double x1 = (maxX + 1 + expX) / scaleX - borderPad;
      const double y1 = (maxY + 1 + expY) / scaleY - borderPad;

      const QRect rect = QRect(qFloor(x0),
                               qFloor(y0),
                               qCeil(x1) - qFloor(x0),
                               qCeil(y1) - qFloor(y0))
                             .intersected(QRect(0, 0, origW, origH));
      if (rect.width() >= 4 && rect.height() >= 6) { boxes.append(rect); }
    }
  }
  return sortReadingOrder(boxes);
}

QVector<QRect> PaddleOcrOnnxEngine::sortReadingOrder(
    const QVector<QRect>& boxes) {
  if (boxes.size() <= 1) { return boxes; }
  QVector<QRect> sorted = boxes;
  std::sort(sorted.begin(), sorted.end(), [](const QRect& a, const QRect& b) {
    if (a.top() != b.top()) { return a.top() < b.top(); }
    return a.left() < b.left();
  });

  // Group same-line boxes and sort left-to-right by X (same line criterion:
  // vertical center distance < 0.55 * smaller box height)
  QVector<QVector<QRect>> rows;
  for (const QRect& r : sorted) {
    bool placed = false;
    for (auto& row : rows) {
      const QRect& anchor = row.first();
      const int    minH   = qMax(8, qMin(anchor.height(), r.height()));
      const int    cyDiff = qAbs(anchor.center().y() - r.center().y());
      if (cyDiff <= qRound(minH * 0.55)) {
        row.append(r);
        placed = true;
        break;
      }
    }
    if (!placed) { rows.append({r}); }
  }

  QVector<QRect> out;
  out.reserve(boxes.size());
  for (auto& row : rows) {
    std::sort(row.begin(), row.end(), [](const QRect& a, const QRect& b) {
      return a.left() < b.left();
    });
    for (const QRect& r : row) { out.append(r); }
  }
  return out;
}

QString PaddleOcrOnnxEngine::decodeCtc(const float*       probs,
                                       int                timeSteps,
                                       int                numClasses,
                                       const QStringList& dict,
                                       double*            avgConfidence) {
  if (avgConfidence) { *avgConfidence = 0.0; }
  if (!probs || timeSteps <= 0 || numClasses <= 1) { return {}; }

  QString text;
  text.reserve(timeSteps);
  int    prevIdx = 0;
  double confSum = 0.0;
  int    emitted = 0;

  for (int t = 0; t < timeSteps; ++t) {
    const float* row     = probs + qsizetype(t) * numClasses;
    int          bestIdx = 0;
    float        bestVal = row[0];
    float        minVal  = row[0];
    for (int c = 1; c < numClasses; ++c) {
      if (row[c] > bestVal) {
        bestVal = row[c];
        bestIdx = c;
      }
      if (row[c] < minVal) { minVal = row[c]; }
    }

    if (bestIdx != 0 && bestIdx != prevIdx) {
      double prob = bestVal;
      // If model lacks built-in Softmax (values outside [0,1]), compute local
      // Softmax confidence
      if (bestVal > 1.01f || minVal < -0.01f) {
        double denom = 0.0;
        for (int c = 0; c < numClasses; ++c) {
          denom += std::exp(double(row[c] - bestVal));
        }
        prob = denom > 0.0 ? (1.0 / denom) : 0.0;
      }
      const int dictIdx = bestIdx - 1;
      if (dictIdx >= 0 && dictIdx < dict.size()) {
        text += dict.at(dictIdx);
        confSum += prob;
        ++emitted;
      } else if (dictIdx == dict.size()) {
        text += u' ';
        confSum += prob;
        ++emitted;
      }
    }
    prevIdx = bestIdx;
  }

  if (avgConfidence && emitted > 0) {
    *avgConfidence = qBound(0.0, (confSum / emitted) * 100.0, 100.0);
  }
  return text.trimmed();
}

void PaddleOcrOnnxEngine::releaseCachedSessions() {
  QMutexLocker lock(&g_ppocrMutex);
  g_ppocrCache.clear(ort::runtime());
}

OcrResult PaddleOcrOnnxEngine::recognize(const QImage&  image,
                                         const QString& modelDirOverride) {
  OcrResult res;
  res.languages = QStringLiteral("ppocr-v4");
  res.psm       = 3;
  if (image.isNull()) {
    res.error = i18n::tr("Empty image");
    return res;
  }

  QElapsedTimer timer;
  timer.start();
  const QString modelDir
      = modelDirOverride.isEmpty() ? defaultModelDir() : modelDirOverride;

  QMutexLocker lock(&g_ppocrMutex);
  auto&        rt = ort::runtime();
  if (!rt.ensureLoaded()) {
    res.error = i18n::tr("libonnxruntime.so not detected");
    return res;
  }
  QStringList missing;
  if (!verifyModelDirectory(modelDir, false, &missing)) {
    res.error = i18n::tr("PP-OCRv4 model not ready (missing: %1)")
                    .arg(missing.join(QStringLiteral(", ")));
    return res;
  }

  QString        err;
  OrtMemoryInfo* memInfo = rt.sharedCpuMemInfo(&err);
  if (!memInfo) {
    res.error = err;
    return res;
  }

  if (g_ppocrCache.modelDir != modelDir || !g_ppocrCache.detSession
      || !g_ppocrCache.recSession) {
    g_ppocrCache.clear(rt);
    QDir          dir(modelDir);
    const QString detPath
        = pickExisting(dir,
                       {QStringLiteral("ch_PP-OCRv4_det_infer.onnx"),
                        QStringLiteral("ch_PP-OCRv4_det_mobile.onnx"),
                        QStringLiteral("ch_PP-OCRv4_det_server.onnx")});
    const QString recPath
        = pickExisting(dir,
                       {QStringLiteral("ch_PP-OCRv4_rec_infer.onnx"),
                        QStringLiteral("ch_PP-OCRv4_rec_mobile.onnx"),
                        QStringLiteral("ch_PP-OCRv4_rec_server.onnx")});
    g_ppocrCache.detSession = rt.createSession(detPath, 4, &err);
    if (g_ppocrCache.detSession) {
      g_ppocrCache.recSession = rt.createSession(recPath, 4, &err);
    }
    if (!err.isEmpty() || !g_ppocrCache.detSession
        || !g_ppocrCache.recSession) {
      res.error = err;
      g_ppocrCache.clear(rt);
      return res;
    }
    if (err = rt.readSessionNames(g_ppocrCache.detSession,
                                  true,
                                  g_ppocrCache.detIn);
        !err.isEmpty()) {
      res.error = err;
      g_ppocrCache.clear(rt);
      return res;
    }
    if (err = rt.readSessionNames(g_ppocrCache.detSession,
                                  false,
                                  g_ppocrCache.detOut);
        !err.isEmpty()) {
      res.error = err;
      g_ppocrCache.clear(rt);
      return res;
    }
    if (err = rt.readSessionNames(g_ppocrCache.recSession,
                                  true,
                                  g_ppocrCache.recIn);
        !err.isEmpty()) {
      res.error = err;
      g_ppocrCache.clear(rt);
      return res;
    }
    if (err = rt.readSessionNames(g_ppocrCache.recSession,
                                  false,
                                  g_ppocrCache.recOut);
        !err.isEmpty()) {
      res.error = err;
      g_ppocrCache.clear(rt);
      return res;
    }
    g_ppocrCache.dict = loadDictionary(rt, g_ppocrCache.recSession, modelDir);
    if (g_ppocrCache.dict.isEmpty()) {
      res.error = i18n::tr(
          "Failed to load PP-OCRv4 dictionary (model metadata lacks "
          "'character' and ppocr_keys_v1.txt is missing)");
      g_ppocrCache.clear(rt);
      return res;
    }
    g_ppocrCache.modelDir = modelDir;
    SS_INFO() << "[ppocr-onnx] Session ready, dictSize="
              << g_ppocrCache.dict.size();
  }

  // 1) Run DBNet text detection
  constexpr int  kBorderPad = 16;
  int            padW = 0, padH = 0;
  double         scaleX = 1.0, scaleY = 1.0;
  QVector<float> detInput
      = preprocessDet(image, kBorderPad, padW, padH, scaleX, scaleY);
  const int64_t detShape[4] = {1, 3, padH, padW};
  OrtValue*     detInVal    = nullptr;
  err                       = rt.checkStatus(
      rt.CreateTensorWithDataAsOrtValue(memInfo,
                                        detInput.data(),
                                        size_t(detInput.size()) * sizeof(float),
                                        detShape,
                                        4,
                                        ort::kTensorFloat,
                                        &detInVal));
  if (!err.isEmpty()) {
    res.error = err;
    return res;
  }

  const char* detInName[1]  = {g_ppocrCache.detIn.front().c_str()};
  const char* detOutName[1] = {g_ppocrCache.detOut.front().c_str()};
  OrtValue*   detOutVal     = nullptr;
  err                       = rt.checkStatus(rt.Run(g_ppocrCache.detSession,
                                                    nullptr,
                                                    detInName,
                                                    &detInVal,
                                                    1,
                                                    detOutName,
                                                    1,
                                                    &detOutVal));
  rt.ReleaseValue(detInVal);
  if (!err.isEmpty() || !detOutVal) {
    res.error = i18n::tr("PP-OCRv4 detection inference failed: %1").arg(err);
    return res;
  }

  const QVector<int64_t> outShape = rt.valueShape(detOutVal, &err);
  void*                  detRaw   = nullptr;
  if (err.isEmpty()) {
    err = rt.checkStatus(rt.GetTensorMutableData(detOutVal, &detRaw));
  }
  QVector<QRect> rects;
  if (err.isEmpty() && detRaw && outShape.size() >= 4) {
    const int mapH = int(outShape[outShape.size() - 2]);
    const int mapW = int(outShape[outShape.size() - 1]);
    rects          = extractTextBoxes(static_cast<const float*>(detRaw),
                                      mapW,
                                      mapH,
                                      scaleX,
                                      scaleY,
                                      image.width(),
                                      image.height(),
                                      kBorderPad);
  }
  rt.ReleaseValue(detOutVal);
  if (!err.isEmpty()) {
    res.error = err;
    return res;
  }

  // Single-line small capture fallback: if detection yields no boxes on a thin
  // single line, pass whole image to recognizer
  if (rects.isEmpty() && image.height() <= 120 && image.width() >= 16) {
    rects.append(image.rect());
  }

  // 2) Run SVTR-LCNet CTC text recognition per box
  const QImage rgbSrc        = image.convertToFormat(QImage::Format_RGB32);
  const char*  recInName[1]  = {g_ppocrCache.recIn.front().c_str()};
  const char*  recOutName[1] = {g_ppocrCache.recOut.front().c_str()};

  int     lineNo      = 0;
  int     lastCenterY = -10000;
  int     lastH       = 16;
  QString assembled;

  for (const QRect& rect : std::as_const(rects)) {
    const QImage crop = rgbSrc.copy(rect);
    if (crop.isNull()) { continue; }
    int            recW        = 0;
    QVector<float> recInput    = preprocessRec(crop, recW);
    const int64_t  recShape[4] = {1, 3, 48, recW};
    OrtValue*      recInVal    = nullptr;
    err = rt.checkStatus(rt.CreateTensorWithDataAsOrtValue(
        memInfo,
        recInput.data(),
        size_t(recInput.size()) * sizeof(float),
        recShape,
        4,
        ort::kTensorFloat,
        &recInVal));
    if (!err.isEmpty()) { continue; }

    OrtValue* recOutVal = nullptr;
    err                 = rt.checkStatus(rt.Run(g_ppocrCache.recSession,
                                                nullptr,
                                                recInName,
                                                &recInVal,
                                                1,
                                                recOutName,
                                                1,
                                                &recOutVal));
    rt.ReleaseValue(recInVal);
    if (!err.isEmpty() || !recOutVal) { continue; }

    const QVector<int64_t> rShape = rt.valueShape(recOutVal);
    void*                  recRaw = nullptr;
    if (rShape.size() >= 3
        && rt.checkStatus(rt.GetTensorMutableData(recOutVal, &recRaw)).isEmpty()
        && recRaw) {
      const int     T    = int(rShape[rShape.size() - 2]);
      const int     C    = int(rShape[rShape.size() - 1]);
      double        conf = 0.0;
      const QString txt  = decodeCtc(static_cast<const float*>(recRaw),
                                     T,
                                     C,
                                     g_ppocrCache.dict,
                                     &conf);
      if (!txt.isEmpty() && conf >= 35.0) {
        const int  cy       = rect.center().y();
        const bool sameLine = (lineNo > 0)
                              && qAbs(cy - lastCenterY) <= qRound(
                                     qMin(lastH, rect.height()) * 0.55);
        if (!sameLine) {
          ++lineNo;
          lastCenterY = cy;
          lastH       = rect.height();
          if (!assembled.isEmpty()) { assembled += u'\n'; }
        } else {
          assembled += u' ';
        }
        assembled += txt;

        OcrTextBox box;
        box.box        = rect;
        box.text       = txt;
        box.block      = 1;
        box.paragraph  = 1;
        box.line       = lineNo;
        box.confidence = conf;
        res.boxes.append(std::move(box));
      }
    }
    rt.ReleaseValue(recOutVal);
  }

  res.text = assembled;
  for (const QString& l : assembled.split(u'\n')) {
    const QString t = l.trimmed();
    if (!t.isEmpty()) { res.lines << t; }
  }
  res.elapsedMs = timer.elapsed();
  res.ok        = true;
  SS_INFO() << "[ppocr-onnx] Recognition finished boxes=" << res.boxes.size()
            << "lines=" << res.lines.size() << "elapsed=" << res.elapsedMs
            << "ms";
  return res;
}

}  // namespace pinpix
