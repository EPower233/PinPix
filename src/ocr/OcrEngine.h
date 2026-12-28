// OCR engine backed by PP-OCRv4 ONNX (when installed) and system `tesseract`
// CLI.
//
// Tesseract receives PNG bytes on stdin and returns text/TSV on stdout,
// avoiding temporary files and compile-time dependency on tesseract development
// headers. Language packs (e.g. `chi_sim`, `eng`) are external runtime
// dependencies; missing packs are reported explicitly rather than silently
// returning empty text.
#pragma once

#include <QImage>
#include <QObject>
#include <QRect>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>

namespace pinpix {

struct OcrTextBox {
  QRect   box;
  QString text;
  int     block      = 0;
  int     paragraph  = 0;
  int     line       = 0;
  double  confidence = 0.0;
};

struct OcrResult {
  bool        ok = false;
  QString     text;   ///< Raw output preserving line breaks
  QStringList lines;  ///< Trimmed non-empty lines
  QVector<OcrTextBox>
          boxes;  ///< Word bounding boxes populated in TSV / PP-OCR mode
  QString error;
  QString languages;  ///< Effective language specification used
  int     psm       = 3;
  qint64  elapsedMs = 0;

  QString summary() const;
};

/// OCR text post-processing utilities.
namespace OcrTextTools {
QString mergeParagraphs(const QString& text);
QString smartSpacing(const QString& text);
QString normalizePunctuation(const QString& text, bool toHalfWidth);
QString sortVerticalReadingOrder(const QVector<OcrTextBox>& boxes);
}  // namespace OcrTextTools

class OcrEngine {
public:
  /// Check whether any local OCR backend (PP-OCRv4 ONNX or Tesseract CLI) is
  /// available and optionally return installed languages.
  static bool available(QStringList* languages = nullptr,
                        QString*     error     = nullptr);
  /// Check specifically whether the system `tesseract` CLI binary is available
  /// and optionally return its installed language packs.
  static bool tesseractAvailable(QStringList* languages = nullptr,
                                 QString*     error     = nullptr);
  /// Default language spec: "chi_sim+eng" when both are installed, whichever
  /// exists otherwise, or empty.
  static QString defaultLanguages(QString* error = nullptr);

  /// Synchronous recognition (for CLI and tests); empty languages uses
  /// defaultLanguages().
  static OcrResult recognize(const QImage&      image,
                             const QStringList& languages = {},
                             int                psm       = 3,
                             int                timeoutMs = 60000);
  /// Synchronous TSV recognition returning pixel-space word boxes for
  /// structured OCR and translation.
  static OcrResult           recognizeTsv(const QImage&      image,
                                          const QStringList& languages = {},
                                          int                psm       = 3,
                                          int                timeoutMs = 60000);
  static QVector<OcrTextBox> parseTsv(const QByteArray& tsv);
  /// Asynchronous recognition that keeps the GUI event loop responsive.
  static void recognizeAsync(const QImage&                         image,
                             const QStringList&                    languages,
                             int                                   psm,
                             QObject*                              owner,
                             std::function<void(const OcrResult&)> callback);
};

}  // namespace pinpix
