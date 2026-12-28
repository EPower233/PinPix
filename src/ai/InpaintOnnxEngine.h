// Offline neural object removal and inpainting engine (LaMa 512x512 ONNX,
// Apache-2.0).
//
// Uses context-ROI cropping with 2px mask dilation for model context and
// strict mask-bounded writeback so unmasked pixels remain bit-exact, an
// 8-entry content-hash LRU cache for sub-millisecond repaints, and shared
// OnnxRuntimeLoader with zero compile-time ORT dependency.
#pragma once

#include "ai/OnnxModelDownloader.h"

#include <QImage>
#include <QRect>
#include <QString>
#include <QStringList>
#include <QVector>

namespace pinpix {

struct InpaintOnnxStatus {
  bool        runtimeAvailable = false;
  QString     runtimeVersion;
  bool        modelReady = false;
  QString     modelDir;
  QString     activeModelFile;
  QStringList missingFiles;
};

struct InpaintOnnxResult {
  bool    ok = false;
  QImage  image;
  QString error;
  qint64  elapsedMs = 0;
  bool    fromCache = false;
};

class InpaintOnnxEngine {
public:
  /// Default model directory (~/.local/share/pinpix/models/inpaint or
  /// $PINPIX_INPAINT_MODEL_DIR).
  static QString defaultModelDir();

  /// Big-LaMa INT8 512x512 offline weight manifest (62.7 MB, Apache-2.0, with
  /// SHA-256).
  static QVector<OnnxModelFileSpec> modelManifest();

  static InpaintOnnxStatus probeStatus(const QString& modelDirOverride = {});
  static bool verifyModelDirectory(const QString& modelDir,
                                   bool           verifyHash   = false,
                                   QStringList*   missingOrBad = nullptr);

  /// Low-overhead readiness check cached for 2 seconds, safe for paint hot
  /// paths.
  static bool isQuickReady();

  /// Computes a near-square context ROI padded around maskBounds.
  static QRect computeContextRoi(const QSize& imageSize,
                                 const QRect& maskBounds);

  /// Blends the repaired ROI back into source with feathered mask edges
  /// (unmasked pixels remain bit-exact).
  static QImage blendFeatheredPatch(const QImage& source,
                                    const QImage& mask,
                                    const QRect&  roi,
                                    const QImage& repairedRoi);

  /// Runs offline LaMa neural inpainting on source for the given mask.
  static InpaintOnnxResult inpaint(const QImage&  source,
                                   const QImage&  mask,
                                   const QString& modelDirOverride = {});

  static void releaseCachedSessions();
};

}  // namespace pinpix
