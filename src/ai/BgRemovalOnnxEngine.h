// Offline neural background removal engine (supports ISNet-General INT8 /
// U2-Netp / Silueta ONNX).
//
// Reads model input dimensions [1, 3, H, W] dynamically (supporting both
// 1024x1024 ISNet/RMBG and 320x320 U2-Net/Silueta), produces soft-edge alpha
// masks compatible with manual refine masks, and shares OnnxRuntimeLoader with
// zero compile-time ORT dependency.
#pragma once

#include "ai/OnnxModelDownloader.h"

#include <QImage>
#include <QString>
#include <QStringList>
#include <QVector>

namespace pinpix {

struct BgRemovalOnnxStatus {
  bool        runtimeAvailable = false;
  QString     runtimeVersion;
  bool        modelReady = false;
  QString     modelDir;
  QString     activeModelFile;
  QStringList missingFiles;
};

struct BgRemovalOnnxResult {
  bool    ok = false;
  QImage  cutout;
  QImage  alphaMask;  ///< Grayscale8 alpha mask matching source dimensions.
  QString error;
  qint64  elapsedMs = 0;
};

class BgRemovalOnnxEngine {
public:
  /// Default model directory (~/.local/share/pinpix/models/bgremoval or
  /// $PINPIX_BGREMOVAL_MODEL_DIR).
  static QString defaultModelDir();

  /// Default high-precision model manifest (ISNet-General INT8, 42.2 MB, MIT).
  static QVector<OnnxModelFileSpec> modelManifest();

  /// Lightweight model manifest (U2-Netp, 4.4 MB, Apache-2.0).
  static QVector<OnnxModelFileSpec> lightweightManifest();

  static BgRemovalOnnxStatus probeStatus(const QString& modelDirOverride = {});
  static bool verifyModelDirectory(const QString& modelDir,
                                   bool           verifyHash   = false,
                                   QStringList*   missingOrBad = nullptr);

  /// Converts a raw saliency float map into a smooth [0..255] Grayscale8 mask
  /// (handles logits or probabilities).
  static QImage saliencyToAlphaMask(const float* data,
                                    int          mapW,
                                    int          mapH,
                                    const QSize& targetSize);

  /// Applies alphaMask and an optional manual refineMask (green > 128 keeps
  /// foreground, red > 128 erases).
  static QImage applyAlphaWithRefine(const QImage& source,
                                     const QImage& alphaMask,
                                     const QImage& refineMask = {});

  /// Runs offline neural background removal (reuses cached ONNX session).
  static BgRemovalOnnxResult removeBackground(const QImage&  source,
                                              const QImage&  refineMask = {},
                                              const QString& modelDirOverride
                                              = {});

  static void releaseCachedSessions();
};

}  // namespace pinpix
