// Pure C++ offline Chinese/English OCR engine (PP-OCRv4 Mobile ONNX: DBNet +
// SVTR-LCNet CTC).
//
// Highlights:
// - Shares OnnxRuntimeLoader (runtime QLibrary loading, zero compile-time
// linkage).
// - Compact 14.9 MB Apache-2.0 weights with ModelScope + HuggingFace mirrors
// and SHA-256 checks.
// - Reads the 6623-character dictionary embedded in ch_PP-OCRv4_rec_infer.onnx
// metadata,
//   falling back to an external ppocr_keys_v1.txt when present.
// - Pure C++ DBNet 8-connected components, unclip expansion, reading-order
// grouping,
//   and CTC greedy decoding with zero OpenCV dependency.
#pragma once

#include "ai/OnnxModelDownloader.h"
#include "ocr/OcrEngine.h"

#include <QImage>
#include <QRect>
#include <QString>
#include <QStringList>
#include <QVector>

namespace pinpix {

struct PaddleOcrStatus {
  bool        runtimeAvailable = false;
  QString     runtimeVersion;
  bool        modelReady = false;
  QString     modelDir;
  QStringList missingFiles;
};

class PaddleOcrOnnxEngine {
public:
  /// Default model directory (~/.local/share/pinpix/models/ppocr or
  /// $PINPIX_OCR_MODEL_DIR).
  static QString defaultModelDir();

  /// PP-OCRv4 Mobile offline weight manifest (14.9 MB, Apache-2.0, ModelScope +
  /// HF mirrors).
  static QVector<OnnxModelFileSpec> modelManifest();

  static PaddleOcrStatus probeStatus(const QString& modelDirOverride = {});
  static bool verifyModelDirectory(const QString& modelDir,
                                   bool           verifyHash   = false,
                                   QStringList*   missingOrBad = nullptr);

  /// Pure C++ DBNet probability-map post-processing (8-connected components +
  /// unclip + coordinate mapping).
  static QVector<QRect> extractTextBoxes(const float* probMap,
                                         int          mapW,
                                         int          mapH,
                                         double       scaleX,
                                         double       scaleY,
                                         int          origW,
                                         int          origH,
                                         int          borderPad   = 0,
                                         float        binThresh   = 0.30f,
                                         float        boxThresh   = 0.50f,
                                         double       unclipRatio = 1.6);

  /// Sort text boxes in natural reading order (top-to-bottom lines,
  /// left-to-right within each line).
  static QVector<QRect> sortReadingOrder(const QVector<QRect>& boxes);

  /// CTC greedy decoding (handles both softmax probabilities and raw logits).
  static QString decodeCtc(const float*       probs,
                           int                timeSteps,
                           int                numClasses,
                           const QStringList& dict,
                           double*            avgConfidence = nullptr);

  /// Run offline PP-OCRv4 recognition and return a standard OcrResult with
  /// pixel word boxes and confidence.
  static OcrResult recognize(const QImage&  image,
                             const QString& modelDirOverride = {});

  /// Release cached ONNX detection and recognition sessions.
  static void releaseCachedSessions();
};

}  // namespace pinpix
