#include "ai/BgRemovalOnnxEngine.h"

#include "ai/OnnxRuntimeLoader.h"
#include "i18n/I18n.h"
#include "util/Log.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QMutex>
#include <QMutexLocker>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace pinpix {
namespace {

using ort::OrtMemoryInfo;
using ort::OrtSession;
using ort::OrtValue;

struct BgRemovalCache {
  QString                  modelPath;
  OrtSession*              session = nullptr;
  std::vector<std::string> inNames;
  std::vector<std::string> outNames;
  int                      inputH = 320;
  int                      inputW = 320;

  void clear(const ort::Runtime& rt) {
    if (rt.loaded() && session) { rt.ReleaseSession(session); }
    session = nullptr;
    modelPath.clear();
    inNames.clear();
    outNames.clear();
    inputH = 320;
    inputW = 320;
  }
};

QMutex         g_bgMutex;
BgRemovalCache g_bgCache;

QString findModelFile(const QString& modelDir) {
  QDir dir(modelDir);
  if (!dir.exists()) { return {}; }
  static const QStringList preferred{
      QStringLiteral("isnet_general_int8.onnx"),
      QStringLiteral("model_quantized.onnx"),
      QStringLiteral("silueta.onnx"),
      QStringLiteral("u2netp.onnx"),
      QStringLiteral("u2net.onnx"),
      QStringLiteral("rmbg.onnx"),
  };
  for (const QString& name : preferred) {
    const QString   p = dir.filePath(name);
    const QFileInfo fi(p);
    if (fi.exists() && !fi.isSymLink() && fi.isFile() && fi.size() > 0) {
      return p;
    }
  }
  const QStringList any = dir.entryList({QStringLiteral("*.onnx")},
                                        QDir::Files | QDir::NoSymLinks,
                                        QDir::Name);
  for (const QString& name : any) {
    const QString   p = dir.filePath(name);
    const QFileInfo fi(p);
    if (fi.exists() && !fi.isSymLink() && fi.isFile() && fi.size() > 0) {
      return p;
    }
  }
  return {};
}

QVector<float> preprocessSaliency(const QImage& src, int targetW, int targetH) {
  const QImage   resized = src.scaled(targetW,
                                      targetH,
                                      Qt::IgnoreAspectRatio,
                                      Qt::SmoothTransformation)
                               .convertToFormat(QImage::Format_RGB32);
  const int      plane   = targetW * targetH;
  QVector<float> tensor(3 * plane);
  float*         rPlane = tensor.data();
  float*         gPlane = tensor.data() + plane;
  float*         bPlane = tensor.data() + 2 * plane;

  // 1024x1024 (ISNet/RMBG): (px - 128) / 256;
  // 320x320 (U2-Net/U2-Netp/Silueta): ImageNet RGB mean/std normalization.
  const bool      isHighResMatting = (targetH >= 768 || targetW >= 768);
  constexpr float kMean[3]         = {0.485f, 0.456f, 0.406f};
  constexpr float kStd[3]          = {0.229f, 0.224f, 0.225f};

  for (int y = 0; y < targetH; ++y) {
    const auto* row = reinterpret_cast<const QRgb*>(resized.constScanLine(y));
    const int   off = y * targetW;
    if (isHighResMatting) {
      for (int x = 0; x < targetW; ++x) {
        const QRgb px   = row[x];
        rPlane[off + x] = (qRed(px) - 128.0f) / 256.0f;
        gPlane[off + x] = (qGreen(px) - 128.0f) / 256.0f;
        bPlane[off + x] = (qBlue(px) - 128.0f) / 256.0f;
      }
    } else {
      for (int x = 0; x < targetW; ++x) {
        const QRgb px   = row[x];
        rPlane[off + x] = (qRed(px) / 255.0f - kMean[0]) / kStd[0];
        gPlane[off + x] = (qGreen(px) / 255.0f - kMean[1]) / kStd[1];
        bPlane[off + x] = (qBlue(px) / 255.0f - kMean[2]) / kStd[2];
      }
    }
  }
  return tensor;
}

}  // namespace

QString BgRemovalOnnxEngine::defaultModelDir() {
  const QString env = qEnvironmentVariable("PINPIX_BGREMOVAL_MODEL_DIR");
  if (!env.isEmpty()) { return env; }
  return ort::Runtime::modelsRootDir() + QStringLiteral("/bgremoval");
}

QVector<OnnxModelFileSpec> BgRemovalOnnxEngine::modelManifest() {
  return {
      {QStringLiteral("isnet_general_int8.onnx"),
       44229662,
       QStringLiteral(
           "3b21a6706dc8d6e4ba9f5b31ebc6940f6c785b58862e27bb25daa9dd4424b87f"),
       {QStringLiteral("https://hf-mirror.com/xrds/isnet-general-onnx-int8/"
                       "resolve/main/onnx/model_quantized.onnx"),
        QStringLiteral("https://huggingface.co/xrds/isnet-general-onnx-int8/"
                       "resolve/main/onnx/model_quantized.onnx")}},
  };
}

QVector<OnnxModelFileSpec> BgRemovalOnnxEngine::lightweightManifest() {
  return {
      {QStringLiteral("u2netp.onnx"),
       4574861,
       QStringLiteral(
           "309c8469258dda742793dce0ebea8e6dd393174f89934733ecc8b14c76f4ddd8"),
       {QStringLiteral(
            "https://hf-mirror.com/edgetools/u2netp/resolve/main/u2netp.onnx"),
        QStringLiteral("https://huggingface.co/edgetools/u2netp/resolve/main/"
                       "u2netp.onnx")}},
  };
}

bool BgRemovalOnnxEngine::verifyModelDirectory(const QString& modelDir,
                                               bool           verifyHash,
                                               QStringList*   missingOrBad) {
  const QString found = findModelFile(modelDir);
  if (found.isEmpty()) {
    if (missingOrBad) {
      *missingOrBad = {i18n::tr("isnet_general_int8.onnx or u2netp.onnx")};
    }
    return false;
  }
  if (verifyHash) {
    const QString base = QFileInfo(found).fileName();
    for (const auto& list : {modelManifest(), lightweightManifest()}) {
      for (const auto& spec : list) {
        if (spec.filename == base) {
          if (QFileInfo(found).size() != spec.expectedBytes
              || OnnxModelDownloader::cachedSha256(found) != spec.sha256Hex) {
            if (missingOrBad) {
              *missingOrBad
                  = {base + i18n::tr(" (SHA-256 verification failed)")};
            }
            return false;
          }
        }
      }
    }
  }
  if (missingOrBad) { missingOrBad->clear(); }
  return true;
}

BgRemovalOnnxStatus BgRemovalOnnxEngine::probeStatus(
    const QString& modelDirOverride) {
  BgRemovalOnnxStatus st;
  st.modelDir
      = modelDirOverride.isEmpty() ? defaultModelDir() : modelDirOverride;
  auto& rt            = ort::runtime();
  st.runtimeAvailable = rt.ensureLoaded();
  st.runtimeVersion   = rt.versionString();
  st.activeModelFile  = findModelFile(st.modelDir);
  st.modelReady = verifyModelDirectory(st.modelDir, true, &st.missingFiles);
  if (!st.modelReady) { st.activeModelFile.clear(); }
  return st;
}

QImage BgRemovalOnnxEngine::saliencyToAlphaMask(const float* data,
                                                int          mapW,
                                                int          mapH,
                                                const QSize& targetSize) {
  if (!data || mapW <= 0 || mapH <= 0 || targetSize.isEmpty()) { return {}; }
  const int n    = mapW * mapH;
  float     minV = data[0], maxV = data[0];
  for (int i = 1; i < n; ++i) {
    if (data[i] < minV) { minV = data[i]; }
    if (data[i] > maxV) { maxV = data[i]; }
  }
  const bool needSigmoid = (minV < -0.05f || maxV > 1.05f);

  QVector<float> probs(n);
  float          pMin = 1.0f, pMax = 0.0f;
  for (int i = 0; i < n; ++i) {
    const float v
        = needSigmoid
              ? (1.0f / (1.0f + std::exp(-qBound(-30.0f, data[i], 30.0f))))
              : qBound(0.0f, data[i], 1.0f);
    probs[i] = v;
    if (v < pMin) { pMin = v; }
    if (v > pMax) { pMax = v; }
  }

  const float span = pMax - pMin;
  QImage      raw(mapW, mapH, QImage::Format_Grayscale8);
  for (int y = 0; y < mapH; ++y) {
    uchar*    dst = raw.scanLine(y);
    const int off = y * mapW;
    for (int x = 0; x < mapW; ++x) {
      const float norm
          = (span > 1e-4f) ? ((probs[off + x] - pMin) / span) : probs[off + x];
      // Suppress background noise below 0.04 and clamp above 0.96 while
      // preserving soft edges.
      float clean = norm;
      if (clean < 0.04f) {
        clean = 0.0f;
      } else if (clean > 0.96f) {
        clean = 1.0f;
      }
      dst[x] = uchar(qBound(0, qRound(clean * 255.0f), 255));
    }
  }
  return raw.size() == targetSize
             ? raw
             : raw.scaled(targetSize,
                          Qt::IgnoreAspectRatio,
                          Qt::SmoothTransformation)
                   .convertToFormat(QImage::Format_Grayscale8);
}

QImage BgRemovalOnnxEngine::applyAlphaWithRefine(const QImage& source,
                                                 const QImage& alphaMask,
                                                 const QImage& refineMask) {
  if (source.isNull() || alphaMask.isNull()
      || source.size() != alphaMask.size()) {
    return source;
  }
  QImage       out   = source.convertToFormat(QImage::Format_ARGB32);
  const QImage alpha = alphaMask.convertToFormat(QImage::Format_Grayscale8);
  const bool   hasRefine
      = !refineMask.isNull() && refineMask.size() == source.size();
  const QImage refine = hasRefine
                            ? refineMask.convertToFormat(QImage::Format_ARGB32)
                            : QImage();

  const int w = out.width();
  const int h = out.height();
  for (int y = 0; y < h; ++y) {
    auto*        dst  = reinterpret_cast<QRgb*>(out.scanLine(y));
    const uchar* aRow = alpha.constScanLine(y);
    const QRgb*  refRow
        = hasRefine ? reinterpret_cast<const QRgb*>(refine.constScanLine(y))
                    : nullptr;
    for (int x = 0; x < w; ++x) {
      int a = int(aRow[x]);
      if (refRow) {
        const int rg = qGreen(refRow[x]);
        const int rr = qRed(refRow[x]);
        if (rg > 128 && rr < 100) {
          a = 255;
        } else if (rr > 128 && rg < 100) {
          a = 0;
        }
      }
      const int origA  = qAlpha(dst[x]);
      const int finalA = (origA * a + 127) / 255;
      dst[x] = qRgba(qRed(dst[x]), qGreen(dst[x]), qBlue(dst[x]), finalA);
    }
  }
  return out;
}

void BgRemovalOnnxEngine::releaseCachedSessions() {
  QMutexLocker lock(&g_bgMutex);
  g_bgCache.clear(ort::runtime());
}

BgRemovalOnnxResult BgRemovalOnnxEngine::removeBackground(
    const QImage&  source,
    const QImage&  refineMask,
    const QString& modelDirOverride) {
  BgRemovalOnnxResult res;
  if (source.isNull()) {
    res.error = i18n::tr("Empty image");
    return res;
  }

  QElapsedTimer timer;
  timer.start();
  const QString modelDir
      = modelDirOverride.isEmpty() ? defaultModelDir() : modelDirOverride;
  const QString modelPath = findModelFile(modelDir);
  if (modelPath.isEmpty()) {
    res.error = i18n::tr("Offline background removal model not ready (dir: %1)")
                    .arg(modelDir);
    return res;
  }

  QMutexLocker lock(&g_bgMutex);
  auto&        rt = ort::runtime();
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

  if (g_bgCache.modelPath != modelPath || !g_bgCache.session) {
    g_bgCache.clear(rt);
    g_bgCache.session = rt.createSession(modelPath, 4, &err);
    if (!g_bgCache.session) {
      res.error = err;
      return res;
    }
    if (err = rt.readSessionNames(g_bgCache.session, true, g_bgCache.inNames);
        !err.isEmpty()) {
      res.error = err;
      g_bgCache.clear(rt);
      return res;
    }
    if (err = rt.readSessionNames(g_bgCache.session, false, g_bgCache.outNames);
        !err.isEmpty()) {
      res.error = err;
      g_bgCache.clear(rt);
      return res;
    }
    const QVector<int64_t> inShape = rt.sessionInputShape(g_bgCache.session, 0);
    if (inShape.size() >= 4 && inShape[2] > 0 && inShape[3] > 0) {
      g_bgCache.inputH = int(inShape[2]);
      g_bgCache.inputW = int(inShape[3]);
    } else {
      const bool isIsnet
          = QFileInfo(modelPath).fileName().contains(QLatin1String("isnet"),
                                                     Qt::CaseInsensitive)
            || QFileInfo(modelPath).fileName().contains(QLatin1String("rmbg"),
                                                        Qt::CaseInsensitive);
      g_bgCache.inputH = g_bgCache.inputW = isIsnet ? 1024 : 320;
    }
    g_bgCache.modelPath = modelPath;
    SS_INFO() << "[bgremoval-onnx] session ready" << modelPath
              << "input=" << g_bgCache.inputW << "x" << g_bgCache.inputH;
  }

  QVector<float> inputData
      = preprocessSaliency(source, g_bgCache.inputW, g_bgCache.inputH);
  const int64_t inShape[4] = {1, 3, g_bgCache.inputH, g_bgCache.inputW};
  OrtValue*     inVal      = nullptr;
  err                      = rt.checkStatus(rt.CreateTensorWithDataAsOrtValue(
      memInfo,
      inputData.data(),
      size_t(inputData.size()) * sizeof(float),
      inShape,
      4,
      ort::kTensorFloat,
      &inVal));
  if (!err.isEmpty()) {
    res.error = err;
    return res;
  }

  const char* inName[1]  = {g_bgCache.inNames.front().c_str()};
  const char* outName[1] = {g_bgCache.outNames.front().c_str()};
  OrtValue*   outVal     = nullptr;
  err                    = rt.checkStatus(rt.Run(g_bgCache.session,
                                                 nullptr,
                                                 inName,
                                                 &inVal,
                                                 1,
                                                 outName,
                                                 1,
                                                 &outVal));
  rt.ReleaseValue(inVal);
  if (!err.isEmpty() || !outVal) {
    res.error
        = i18n::tr("Smart background removal inference failed: %1").arg(err);
    return res;
  }

  const QVector<int64_t> outShape = rt.valueShape(outVal, &err);
  void*                  rawOut   = nullptr;
  if (err.isEmpty()) {
    err = rt.checkStatus(rt.GetTensorMutableData(outVal, &rawOut));
  }
  if (err.isEmpty() && rawOut && outShape.size() >= 3) {
    const int mapH = int(outShape[outShape.size() - 2]);
    const int mapW = int(outShape[outShape.size() - 1]);
    res.alphaMask  = saliencyToAlphaMask(static_cast<const float*>(rawOut),
                                         mapW,
                                         mapH,
                                         source.size());
    res.cutout     = applyAlphaWithRefine(source, res.alphaMask, refineMask);
    res.ok         = !res.cutout.isNull();
  } else {
    res.error
        = err.isEmpty()
              ? i18n::tr("Invalid background removal output tensor dimensions")
              : err;
  }
  rt.ReleaseValue(outVal);
  res.elapsedMs = timer.elapsed();
  if (res.ok) {
    SS_INFO() << "[bgremoval-onnx] completed" << source.size()
              << "elapsed=" << res.elapsedMs << "ms";
  }
  return res;
}

}  // namespace pinpix
