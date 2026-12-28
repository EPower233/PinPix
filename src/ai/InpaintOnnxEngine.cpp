#include "ai/InpaintOnnxEngine.h"

#include "ai/OnnxRuntimeLoader.h"
#include "i18n/I18n.h"
#include "util/Log.h"

#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QMutex>
#include <QMutexLocker>

#include <algorithm>
#include <deque>
#include <string>
#include <utility>
#include <vector>

namespace pinpix {
namespace {

using ort::OrtMemoryInfo;
using ort::OrtSession;
using ort::OrtValue;

struct InpaintCache {
  QString                  modelPath;
  OrtSession*              session = nullptr;
  std::vector<std::string> inNames;
  std::vector<std::string> outNames;
  int                      inputSize = 512;

  // 8-entry content-hash LRU cache for sub-millisecond repaints, zooms, and
  // exports.
  std::deque<std::pair<QByteArray, QImage>> patchLru;

  // Throttled readiness check cache.
  QElapsedTimer quickTimer;
  bool          quickChecked = false;
  bool          quickReady   = false;

  void clear(const ort::Runtime& rt) {
    if (rt.loaded() && session) { rt.ReleaseSession(session); }
    session = nullptr;
    modelPath.clear();
    inNames.clear();
    outNames.clear();
    inputSize = 512;
    patchLru.clear();
    quickChecked = false;
    quickReady   = false;
  }
};

QMutex       g_inpaintMutex;
InpaintCache g_inpaintCache;

QString findInpaintModel(const QString& modelDir) {
  QDir dir(modelDir);
  if (!dir.exists()) { return {}; }
  static const QStringList preferred{
      QStringLiteral("lama_int8.onnx"),
      QStringLiteral("agit-sqrtmid.onnx"),
      QStringLiteral("lama_fp32.onnx"),
      QStringLiteral("lama.onnx"),
      QStringLiteral("LaMa-Dilated.onnx"),
      QStringLiteral("model.onnx"),
  };
  for (const QString& n : preferred) {
    const QString   p = dir.filePath(n);
    const QFileInfo fi(p);
    if (fi.exists() && !fi.isSymLink() && fi.isFile() && fi.size() > 0) {
      return p;
    }
  }
  const QStringList any = dir.entryList({QStringLiteral("*.onnx")},
                                        QDir::Files | QDir::NoSymLinks,
                                        QDir::Name);
  for (const QString& n : any) {
    const QString   p = dir.filePath(n);
    const QFileInfo fi(p);
    if (fi.exists() && !fi.isSymLink() && fi.isFile() && fi.size() > 0) {
      return p;
    }
  }
  return {};
}

QRect maskBoundingBox(const QImage& grayMask) {
  int minX = grayMask.width(), minY = grayMask.height();
  int maxX = -1, maxY = -1;
  for (int y = 0; y < grayMask.height(); ++y) {
    const uchar* row = grayMask.constScanLine(y);
    for (int x = 0; x < grayMask.width(); ++x) {
      if (row[x] > 16) {
        if (x < minX) { minX = x; }
        if (x > maxX) { maxX = x; }
        if (y < minY) { minY = y; }
        if (y > maxY) { maxY = y; }
      }
    }
  }
  if (maxX < minX || maxY < minY) { return {}; }
  return QRect(minX, minY, maxX - minX + 1, maxY - minY + 1);
}

QImage dilateBinaryMask(const QImage& gray, int radius) {
  const int w = gray.width();
  const int h = gray.height();
  QImage    out(w, h, QImage::Format_Grayscale8);
  out.fill(0);
  for (int y = 0; y < h; ++y) {
    uchar* dst = out.scanLine(y);
    for (int x = 0; x < w; ++x) {
      bool      hit = false;
      const int y0  = qMax(0, y - radius);
      const int y1  = qMin(h - 1, y + radius);
      const int x0  = qMax(0, x - radius);
      const int x1  = qMin(w - 1, x + radius);
      for (int ny = y0; ny <= y1 && !hit; ++ny) {
        const uchar* row = gray.constScanLine(ny);
        for (int nx = x0; nx <= x1; ++nx) {
          if (row[nx] > 16) {
            hit = true;
            break;
          }
        }
      }
      dst[x] = hit ? 255 : 0;
    }
  }
  return out;
}

QByteArray computePatchKey(const QImage&  roiRgb,
                           const QImage&  roiMask,
                           const QString& modelPath) {
  QCryptographicHash h(QCryptographicHash::Sha256);
  h.addData(modelPath.toUtf8());
  const int w  = roiRgb.width();
  const int ht = roiRgb.height();
  h.addData(QByteArrayView(reinterpret_cast<const char*>(&w), sizeof(w)));
  h.addData(QByteArrayView(reinterpret_cast<const char*>(&ht), sizeof(ht)));
  for (int y = 0; y < ht; ++y) {
    h.addData(
        QByteArrayView(reinterpret_cast<const char*>(roiRgb.constScanLine(y)),
                       w * 4));
    h.addData(
        QByteArrayView(reinterpret_cast<const char*>(roiMask.constScanLine(y)),
                       w));
  }
  return h.result();
}

}  // namespace

QString InpaintOnnxEngine::defaultModelDir() {
  const QString env = qEnvironmentVariable("PINPIX_INPAINT_MODEL_DIR");
  if (!env.isEmpty()) { return env; }
  return ort::Runtime::modelsRootDir() + QStringLiteral("/inpaint");
}

QVector<OnnxModelFileSpec> InpaintOnnxEngine::modelManifest() {
  return {
      {QStringLiteral("lama_int8.onnx"),
       65722413,
       QStringLiteral(
           "5075643b6d700eb318994be7a7d6b350e44bf28a0631a25b66ce56f79c94d670"),
       {QStringLiteral(
           "https://modelscope.cn/models/Feng94/video-subtitle-removal-int8/"
           "resolve/master/agit-sqrtmid.onnx")}},
  };
}

bool InpaintOnnxEngine::verifyModelDirectory(const QString& modelDir,
                                             bool           verifyHash,
                                             QStringList*   missingOrBad) {
  const QString found = findInpaintModel(modelDir);
  if (found.isEmpty()) {
    if (missingOrBad) { *missingOrBad = {QStringLiteral("lama_int8.onnx")}; }
    return false;
  }
  if (verifyHash) {
    const auto manifest = modelManifest();
    if (QFileInfo(found).fileName() == manifest.first().filename) {
      if (QFileInfo(found).size() != manifest.first().expectedBytes
          || OnnxModelDownloader::cachedSha256(found)
                 != manifest.first().sha256Hex) {
        if (missingOrBad) {
          *missingOrBad = {manifest.first().filename
                           + i18n::tr(" (SHA-256 verification failed)")};
        }
        return false;
      }
    }
  }
  if (missingOrBad) { missingOrBad->clear(); }
  return true;
}

InpaintOnnxStatus InpaintOnnxEngine::probeStatus(
    const QString& modelDirOverride) {
  InpaintOnnxStatus st;
  st.modelDir
      = modelDirOverride.isEmpty() ? defaultModelDir() : modelDirOverride;
  auto& rt            = ort::runtime();
  st.runtimeAvailable = rt.ensureLoaded();
  st.runtimeVersion   = rt.versionString();
  st.activeModelFile  = findInpaintModel(st.modelDir);
  st.modelReady = verifyModelDirectory(st.modelDir, true, &st.missingFiles);
  if (!st.modelReady) { st.activeModelFile.clear(); }
  return st;
}

bool InpaintOnnxEngine::isQuickReady() {
  QMutexLocker lock(&g_inpaintMutex);
  if (g_inpaintCache.quickChecked && g_inpaintCache.quickTimer.isValid()
      && g_inpaintCache.quickTimer.elapsed() < 2000) {
    return g_inpaintCache.quickReady;
  }
  auto& rt = ort::runtime();
  g_inpaintCache.quickReady
      = rt.ensureLoaded() && !findInpaintModel(defaultModelDir()).isEmpty();
  g_inpaintCache.quickChecked = true;
  g_inpaintCache.quickTimer.restart();
  return g_inpaintCache.quickReady;
}

QRect InpaintOnnxEngine::computeContextRoi(const QSize& imageSize,
                                           const QRect& maskBounds) {
  if (imageSize.isEmpty() || maskBounds.isEmpty()) { return {}; }
  const int pad
      = qBound(48, qMax(maskBounds.width(), maskBounds.height()) / 2, 192);
  QRect roi = maskBounds.adjusted(-pad, -pad, pad, pad);
  // Expand to a near-square to minimize aspect distortion when scaling to
  // LaMa's 512x512 input.
  const int    side = qMax(roi.width(), roi.height());
  const QPoint c    = roi.center();
  roi               = QRect(c.x() - side / 2, c.y() - side / 2, side, side);
  // Shift inward to preserve size when overhanging image edges, then clip to
  // image bounds.
  if (roi.left() < 0) { roi.moveLeft(0); }
  if (roi.top() < 0) { roi.moveTop(0); }
  if (roi.right() >= imageSize.width()) {
    roi.moveRight(imageSize.width() - 1);
  }
  if (roi.bottom() >= imageSize.height()) {
    roi.moveBottom(imageSize.height() - 1);
  }
  return roi.intersected(QRect(QPoint(0, 0), imageSize));
}

QImage InpaintOnnxEngine::blendFeatheredPatch(const QImage& source,
                                              const QImage& mask,
                                              const QRect&  roi,
                                              const QImage& repairedRoi) {
  if (source.isNull() || mask.isNull() || repairedRoi.isNull()
      || roi.size() != repairedRoi.size()) {
    return source;
  }
  QImage       out     = source.convertToFormat(QImage::Format_ARGB32);
  const QImage gray    = mask.convertToFormat(QImage::Format_Grayscale8);
  const QImage rep     = repairedRoi.convertToFormat(QImage::Format_ARGB32);
  const QImage origRoi = gray.copy(roi);
  const int    rw      = roi.width();
  const int    rh      = roi.height();

  // Strictly confine writeback to the original user mask so every unmasked
  // pixel remains bit-exact (matching the header contract), while
  // soft/feathered alpha values inside the mask blend smoothly.
  for (int y = 0; y < rh; ++y) {
    auto*        dstRow  = reinterpret_cast<QRgb*>(out.scanLine(roi.top() + y));
    const auto*  repRow  = reinterpret_cast<const QRgb*>(rep.constScanLine(y));
    const uchar* maskRow = origRoi.constScanLine(y);
    for (int x = 0; x < rw; ++x) {
      const uchar alpha = maskRow[x];
      if (alpha == 0) { continue; }
      const int  dx     = roi.left() + x;
      const QRgb origPx = dstRow[dx];
      const QRgb repPx  = repRow[x];
      if (alpha == 255) {
        dstRow[dx]
            = qRgba(qRed(repPx), qGreen(repPx), qBlue(repPx), qAlpha(origPx));
      } else {
        const double t = double(alpha) / 255.0;
        const int    r = qRound(qRed(origPx) * (1.0 - t) + qRed(repPx) * t);
        const int    g = qRound(qGreen(origPx) * (1.0 - t) + qGreen(repPx) * t);
        const int    b = qRound(qBlue(origPx) * (1.0 - t) + qBlue(repPx) * t);
        dstRow[dx]     = qRgba(r, g, b, qAlpha(origPx));
      }
    }
  }
  return out;
}

void InpaintOnnxEngine::releaseCachedSessions() {
  QMutexLocker lock(&g_inpaintMutex);
  g_inpaintCache.clear(ort::runtime());
}

InpaintOnnxResult InpaintOnnxEngine::inpaint(const QImage&  source,
                                             const QImage&  mask,
                                             const QString& modelDirOverride) {
  InpaintOnnxResult res;
  if (source.isNull() || mask.isNull() || source.size() != mask.size()) {
    res.error = i18n::tr("Invalid image or mask dimensions");
    return res;
  }

  QElapsedTimer timer;
  timer.start();
  const QImage grayMask = mask.convertToFormat(QImage::Format_Grayscale8);
  const QRect  bounds   = maskBoundingBox(grayMask);
  if (bounds.isEmpty()) {
    res.image = source;
    res.ok    = true;
    return res;
  }

  const QString modelDir
      = modelDirOverride.isEmpty() ? defaultModelDir() : modelDirOverride;
  const QString modelPath = findInpaintModel(modelDir);
  if (modelPath.isEmpty()) {
    res.error = i18n::tr("Offline LaMa inpaint model not ready (dir: %1)")
                    .arg(modelDir);
    return res;
  }

  const QRect  roi     = computeContextRoi(source.size(), bounds);
  const QImage roiRgb  = source.copy(roi).convertToFormat(QImage::Format_RGB32);
  const QImage roiMask = dilateBinaryMask(grayMask.copy(roi), 2);
  const QByteArray cacheKey = computePatchKey(roiRgb, roiMask, modelPath);

  QMutexLocker lock(&g_inpaintMutex);
  for (auto it = g_inpaintCache.patchLru.begin();
       it != g_inpaintCache.patchLru.end();
       ++it) {
    if (it->first == cacheKey) {
      const QImage cachedPatch = it->second;
      res.image     = blendFeatheredPatch(source, grayMask, roi, cachedPatch);
      res.ok        = true;
      res.fromCache = true;
      res.elapsedMs = timer.elapsed();
      return res;
    }
  }

  auto& rt = ort::runtime();
  if (!rt.ensureLoaded()) {
    res.error = i18n::tr("libonnxruntime.so not detected");
    return res;
  }
  QString        err;
  OrtMemoryInfo* memInfo = rt.sharedCpuMemInfo(&err);
  if (!memInfo) {
    res.error = err;
    return res;
  }

  if (g_inpaintCache.modelPath != modelPath || !g_inpaintCache.session) {
    g_inpaintCache.clear(rt);
    g_inpaintCache.session = rt.createSession(modelPath, 4, &err);
    if (!g_inpaintCache.session) {
      res.error = err;
      return res;
    }
    if (err = rt.readSessionNames(g_inpaintCache.session,
                                  true,
                                  g_inpaintCache.inNames);
        !err.isEmpty() || g_inpaintCache.inNames.size() < 2) {
      res.error = err.isEmpty()
                      ? i18n::tr("LaMa model is missing image/mask dual inputs")
                      : err;
      g_inpaintCache.clear(rt);
      return res;
    }
    if (err = rt.readSessionNames(g_inpaintCache.session,
                                  false,
                                  g_inpaintCache.outNames);
        !err.isEmpty() || g_inpaintCache.outNames.empty()) {
      res.error = err.isEmpty()
                      ? i18n::tr("LaMa model produced no output tensor")
                      : err;
      g_inpaintCache.clear(rt);
      return res;
    }
    const QVector<int64_t> inShape
        = rt.sessionInputShape(g_inpaintCache.session, 0);
    if (inShape.size() >= 4 && inShape[2] > 0) {
      g_inpaintCache.inputSize = int(inShape[2]);
    }
    g_inpaintCache.modelPath = modelPath;
    SS_INFO() << "[inpaint-onnx] LaMa session ready" << modelPath
              << "size=" << g_inpaintCache.inputSize;
  }

  const int    S = g_inpaintCache.inputSize;
  const QImage scaledRgb
      = roiRgb.scaled(S, S, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
            .convertToFormat(QImage::Format_RGB32);
  const QImage scaledMask
      = roiMask.scaled(S, S, Qt::IgnoreAspectRatio, Qt::FastTransformation)
            .convertToFormat(QImage::Format_Grayscale8);

  const int      plane = S * S;
  QVector<float> imgTensor(3 * plane);
  QVector<float> maskTensor(plane);
  float*         rP = imgTensor.data();
  float*         gP = imgTensor.data() + plane;
  float*         bP = imgTensor.data() + 2 * plane;
  for (int y = 0; y < S; ++y) {
    const auto* row = reinterpret_cast<const QRgb*>(scaledRgb.constScanLine(y));
    const uchar* mRow = scaledMask.constScanLine(y);
    const int    off  = y * S;
    for (int x = 0; x < S; ++x) {
      const QRgb px       = row[x];
      rP[off + x]         = qRed(px) / 255.0f;
      gP[off + x]         = qGreen(px) / 255.0f;
      bP[off + x]         = qBlue(px) / 255.0f;
      maskTensor[off + x] = (mRow[x] > 16) ? 1.0f : 0.0f;
    }
  }

  const int64_t imgShape[4]  = {1, 3, S, S};
  const int64_t maskShape[4] = {1, 1, S, S};
  OrtValue*     imgVal       = nullptr;
  OrtValue*     maskVal      = nullptr;
  err                        = rt.checkStatus(rt.CreateTensorWithDataAsOrtValue(
      memInfo,
      imgTensor.data(),
      size_t(imgTensor.size()) * sizeof(float),
      imgShape,
      4,
      ort::kTensorFloat,
      &imgVal));
  if (err.isEmpty()) {
    err = rt.checkStatus(rt.CreateTensorWithDataAsOrtValue(
        memInfo,
        maskTensor.data(),
        size_t(maskTensor.size()) * sizeof(float),
        maskShape,
        4,
        ort::kTensorFloat,
        &maskVal));
  }
  if (!err.isEmpty() || !imgVal || !maskVal) {
    if (imgVal) { rt.ReleaseValue(imgVal); }
    if (maskVal) { rt.ReleaseValue(maskVal); }
    res.error = err;
    return res;
  }

  // Bind image and mask according to model input naming (defaults to 0=image,
  // 1=mask).
  const bool swapped
      = QString::fromStdString(g_inpaintCache.inNames[0])
            .contains(QLatin1String("mask"), Qt::CaseInsensitive);
  const char* inNames[2]
      = {g_inpaintCache.inNames[0].c_str(), g_inpaintCache.inNames[1].c_str()};
  const OrtValue* inVals[2]
      = {swapped ? maskVal : imgVal, swapped ? imgVal : maskVal};
  const char* outNames[1] = {g_inpaintCache.outNames.front().c_str()};
  OrtValue*   outVal      = nullptr;

  err = rt.checkStatus(rt.Run(g_inpaintCache.session,
                              nullptr,
                              inNames,
                              inVals,
                              2,
                              outNames,
                              1,
                              &outVal));
  rt.ReleaseValue(imgVal);
  rt.ReleaseValue(maskVal);
  if (!err.isEmpty() || !outVal) {
    res.error = i18n::tr("LaMa inpainting inference failed: %1").arg(err);
    return res;
  }

  void* rawOut = nullptr;
  err          = rt.checkStatus(rt.GetTensorMutableData(outVal, &rawOut));
  if (err.isEmpty() && rawOut) {
    const auto* outData = static_cast<const float*>(rawOut);
    // Auto-detect output value range: [0..1] vs [0..255].
    float     maxSample    = 0.0f;
    const int strideSample = qMax(1, (3 * plane) / 1024);
    for (int i = 0; i < 3 * plane; i += strideSample) {
      maxSample = qMax(maxSample, outData[i]);
    }
    const float scale = (maxSample <= 2.0f) ? 255.0f : 1.0f;

    QImage       out512(S, S, QImage::Format_RGB32);
    const float* oR = outData;
    const float* oG = outData + plane;
    const float* oB = outData + 2 * plane;
    for (int y = 0; y < S; ++y) {
      auto*     dst = reinterpret_cast<QRgb*>(out512.scanLine(y));
      const int off = y * S;
      for (int x = 0; x < S; ++x) {
        const int r = qBound(0, qRound(oR[off + x] * scale), 255);
        const int g = qBound(0, qRound(oG[off + x] * scale), 255);
        const int b = qBound(0, qRound(oB[off + x] * scale), 255);
        dst[x]      = qRgb(r, g, b);
      }
    }
    const QImage repairedRoi = (roi.size() == QSize(S, S))
                                   ? out512
                                   : out512.scaled(roi.size(),
                                                   Qt::IgnoreAspectRatio,
                                                   Qt::SmoothTransformation);

    if (g_inpaintCache.patchLru.size() >= 8) {
      g_inpaintCache.patchLru.pop_front();
    }
    g_inpaintCache.patchLru.emplace_back(cacheKey, repairedRoi);

    res.image = blendFeatheredPatch(source, grayMask, roi, repairedRoi);
    res.ok    = true;
  } else {
    res.error = err;
  }
  rt.ReleaseValue(outVal);
  res.elapsedMs = timer.elapsed();
  if (res.ok) {
    SS_INFO() << "[inpaint-onnx] LaMa inpaint completed roi=" << roi
              << "elapsed=" << res.elapsedMs << "ms";
  }
  return res;
}

}  // namespace pinpix
