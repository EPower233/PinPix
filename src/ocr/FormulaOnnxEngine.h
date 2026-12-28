// Pure C++ offline neural math formula recognition engine (Pix2Text-MFR ONNX +
// KV-cache).
//
// Key design points:
// - Loads libonnxruntime.so dynamically at runtime via QLibrary and the frozen
// ORT C API vtable,
//   avoiding compile-time linkage dependencies across Linux distributions.
// - Supports both Pix2Text-MFR INT8 + KV-cache (39.3 MB, MIT) and standard FP32
// ONNX exports.
// - Includes a pure C++ GPT-2 ByteLevel BPE decoder, auto-cropping,
// dark-background inversion,
//   and repetition guards.
// - Includes a SHA-256 verified offline model downloader (ModelScope primary,
// HuggingFace fallback).
#pragma once

#include <QImage>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

class QNetworkAccessManager;
class QNetworkReply;

namespace pinpix {

struct FormulaModelFileSpec {
  QString filename;
  qint64  expectedBytes = 0;
  QString sha256Hex;
};

struct FormulaOnnxStatus {
  bool        runtimeAvailable = false;
  QString     runtimeLibraryPath;
  QString     runtimeVersion;
  bool        modelReady    = false;
  bool        modelVerified = false;
  bool        filesPresent  = false;
  bool        hasKvCache    = false;
  QString     modelDir;
  QStringList missingFiles;
};

struct FormulaOnnxResult {
  bool    ok = false;
  QString latex;
  QString error;
  qint64  elapsedMs   = 0;
  int     tokenCount  = 0;
  bool    usedKvCache = false;
};

/// Pure C++ GPT-2 / RoBERTa ByteLevel BPE decoder for HuggingFace
/// tokenizer.json.
class FormulaBpeTokenizer {
public:
  bool loadFromFile(const QString& tokenizerJsonPath, QString* error = nullptr);
  bool isLoaded() const { return !m_idToToken.isEmpty(); }
  int  vocabSize() const { return int(m_idToToken.size()); }
  int  bosTokenId() const { return m_bosId; }
  int  eosTokenId() const { return m_eosId; }
  int  padTokenId() const { return m_padId; }

  /// Decode generated token IDs into a clean UTF-8 LaTeX string.
  QString decode(const QVector<qint64>& tokenIds) const;

private:
  QVector<QString> m_idToToken;
  QVector<bool>    m_isSpecial;
  int              m_padId = 0;
  int m_bosId = 2;  // TrOCR / Pix2Text-MFR decoder_start_token_id = 2 (</s>)
  int m_eosId = 2;
};

/// Thread-safe native C++ ONNX Runtime formula recognition engine with cached
/// sessions.
class FormulaOnnxEngine {
public:
  /// Default model directory (~/.local/share/pinpix/models/formula or
  /// $PINPIX_FORMULA_MODEL_DIR).
  static QString defaultModelDir();

  /// Pix2Text-MFR INT8 + KV offline weight manifest (MIT, 39.3 MB total,
  /// SHA-256 verified).
  static QVector<FormulaModelFileSpec> modelManifest();

  /// Probe ONNX Runtime availability and offline model readiness.
  static FormulaOnnxStatus probeStatus(const QString& modelDirOverride = {});

  /// Verify all required model files exist in modelDir (and check SHA-256 when
  /// verifyHash is true).
  static bool verifyModelDirectory(const QString& modelDir,
                                   bool           verifyHash   = false,
                                   QStringList*   missingOrBad = nullptr);

  /// Remove only manifest-managed model files and tracked .part files, leaving
  /// unrelated files intact.
  static int clearManagedFiles(const QString& modelDirOverride = {});

  /// Preprocess a formula image: auto-invert dark backgrounds, trim excess
  /// white margins with a 10 px safety border, bilinear-resize to 384x384, and
  /// normalize (mean=0.5, std=0.5) to planar NCHW float32.
  static QVector<float> preprocessImage(const QImage& image);

  /// Normalize whitespace and outer delimiters in Pix2Text-MFR LaTeX output.
  static QString normalizeLatexOutput(const QString& raw);

  /// Run offline formula recognition (reuses cached OrtSession instances across
  /// calls).
  static FormulaOnnxResult recognize(const QImage&  image,
                                     const QString& modelDirOverride = {},
                                     int            maxTokens        = 256);

  /// Release cached in-memory ONNX sessions.
  static void releaseCachedSessions();
};

/// Asynchronous offline model downloader (ModelScope primary + HuggingFace
/// fallback, atomic write + SHA-256).
class FormulaModelDownloader : public QObject {
  Q_OBJECT

public:
  explicit FormulaModelDownloader(QObject* parent = nullptr);
  ~FormulaModelDownloader() override;

  void startDownload(const QString& targetDir = {});
  void cancel();
  bool isRunning() const { return m_running; }

signals:
  void progressChanged(qint64         receivedBytes,
                       qint64         totalBytes,
                       const QString& currentFile);
  void finished(bool ok, const QString& message);

private:
  void downloadNextFile();
  void tryMirror(int mirrorIndex);
  void cleanupReply();
  void cleanupActivePart();

  QNetworkAccessManager*        m_nam   = nullptr;
  QNetworkReply*                m_reply = nullptr;
  QVector<FormulaModelFileSpec> m_files;
  QString                       m_targetDir;
  QString                       m_activePartName;
  QString                       m_activePartPath;
  int                           m_fileIndex      = 0;
  int                           m_mirrorIndex    = 0;
  qint64                        m_completedBytes = 0;
  qint64                        m_totalBytes     = 0;
  bool                          m_running        = false;
  bool                          m_cancelled      = false;
};

}  // namespace pinpix
