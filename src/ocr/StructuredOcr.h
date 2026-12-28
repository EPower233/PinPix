// Structured recognition engines and result dialogs: table (M23), document
// layout (M24), and math formula (M25)
#pragma once

#include "ocr/OcrEngine.h"
#include "util/OoxmlWriter.h"

#include <QImage>
#include <QString>
#include <QVector>

namespace pinpix {

class TableRecognizer {
public:
  /// Reconstruct table structure via horizontal/vertical line projection + OCR
  /// word boxes, or whitespace clustering for borderless tables
  static TableGrid recognizeFromBoxes(const QImage&              image,
                                      const QVector<OcrTextBox>& boxes);
  /// End-to-end recognition (internally invokes OcrEngine::recognizeTsv)
  static TableGrid recognize(const QImage&      image,
                             const QStringList& languages = {});
};

class DocumentRecognizer {
public:
  /// Reconstruct word boxes and non-text figure regions into heading /
  /// paragraph / table / figure blocks
  static DocumentLayout recognizeFromBoxes(const QImage&              image,
                                           const QVector<OcrTextBox>& boxes);
  static DocumentLayout recognize(const QImage&      image,
                                  const QStringList& languages = {});
};

struct FormulaRecognitionOptions {
  QString engine
      = QStringLiteral("auto");  ///< auto | onnx | cli | vlm | heuristic
  QString modelDir;
  QString cliCommand;
  QString vlmEndpoint;
  QString vlmModel;
  QString vlmApiKey;
};

struct FormulaRecognitionResult {
  QString latex;
  QString engine;       ///< onnx | cli | vlm | heuristic
  QString engineLabel;  ///< User-facing engine name
  qint64  elapsedMs = 0;
  QString error;
  bool    ok() const { return !latex.trimmed().isEmpty(); }
};

class FormulaRecognizer {
public:
  /// Reconstruct LaTeX from word box spatial layout (fraction bars,
  /// sub/superscript baseline offsets, math symbols) as zero-dependency
  /// fallback
  static QString recognizeFromBoxes(const QImage&              image,
                                    const QVector<OcrTextBox>& boxes);
  /// Four-tier cascade: 1) offline ONNX neural net -> 2) local CLI hook -> 3)
  /// vision API -> 4) Tesseract heuristic
  static FormulaRecognitionResult recognizeDetailed(
      const QImage&                    image,
      const FormulaRecognitionOptions& options   = {},
      const QStringList&               languages = {});
  static QString recognize(const QImage&      image,
                           const QStringList& languages = {});
};

}  // namespace pinpix
