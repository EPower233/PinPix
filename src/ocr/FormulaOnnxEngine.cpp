#include "ocr/FormulaOnnxEngine.h"

#include "ai/OnnxRuntimeLoader.h"
#include "i18n/I18n.h"
#include "util/Log.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QMutexLocker>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPainter>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUrl>
#include <QUuid>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace pinpix {
namespace {

using ort::OrtMemoryInfo;
using ort::OrtSession;
using ort::OrtValue;
using OrtRuntime = ort::Runtime;

struct CachedModelState {
  QString                  modelDir;
  OrtSession*              encoder     = nullptr;
  OrtSession*              decoder     = nullptr;
  OrtSession*              decoderPast = nullptr;
  std::vector<std::string> encInputNames;
  std::vector<std::string> encOutputNames;
  std::vector<std::string> decInputNames;
  std::vector<std::string> decOutputNames;
  std::vector<std::string> decPastInputNames;
  std::vector<std::string> decPastOutputNames;
  int                      numLayers = 0;
  FormulaBpeTokenizer      tokenizer;

  void clear(const OrtRuntime& rt) {
    if (rt.loaded()) {
      if (decoderPast) { rt.ReleaseSession(decoderPast); }
      if (decoder) { rt.ReleaseSession(decoder); }
      if (encoder) { rt.ReleaseSession(encoder); }
    }
    decoderPast = nullptr;
    decoder     = nullptr;
    encoder     = nullptr;
    modelDir.clear();
    encInputNames.clear();
    encOutputNames.clear();
    decInputNames.clear();
    decOutputNames.clear();
    decPastInputNames.clear();
    decPastOutputNames.clear();
    numLayers = 0;
  }
};

QMutex           g_onnxMutex;
CachedModelState g_cache;

QString pickExisting(const QDir& dir, const QStringList& candidates) {
  for (const QString& name : candidates) {
    const QString   p = dir.filePath(name);
    const QFileInfo fi(p);
    if (fi.exists() && !fi.isSymLink() && fi.isFile() && fi.size() > 0) {
      return p;
    }
  }
  return {};
}

bool anyEntryNamed(const QDir& dir, const QStringList& candidates) {
  for (const QString& name : candidates) {
    const QFileInfo fi(dir.filePath(name));
    if (fi.exists() || fi.isSymLink()) { return true; }
  }
  return false;
}

QMutex g_shaCacheMutex;
struct ShaCacheEntry {
  qint64  size    = -1;
  qint64  mtimeMs = -1;
  QString sha256;
};
QHash<QString, ShaCacheEntry> g_shaCache;

QString sha256OfFile(const QString& path) {
  const QFileInfo fi(path);
  if (!fi.exists() || fi.isSymLink() || !fi.isFile()) { return {}; }
  const qint64 sz = fi.size();
  const qint64 mt = fi.lastModified().toMSecsSinceEpoch();
  {
    QMutexLocker lock(&g_shaCacheMutex);
    const auto   it = g_shaCache.constFind(path);
    if (it != g_shaCache.constEnd() && it->size == sz && it->mtimeMs == mt) {
      return it->sha256;
    }
  }
  const QString digest = ort::Runtime::sha256OfFile(path);
  {
    QMutexLocker lock(&g_shaCacheMutex);
    if (g_shaCache.size() > 64) { g_shaCache.clear(); }
    g_shaCache.insert(path, {sz, mt, digest});
  }
  return digest;
}

constexpr char kPartMarkerName[] = ".pinpix-downloads.json";

QStringList loadManagedParts(const QDir& dir) {
  const QString   path = dir.filePath(QLatin1String(kPartMarkerName));
  const QFileInfo fi(path);
  if (!fi.exists() || fi.isSymLink() || !fi.isFile()) { return {}; }
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) { return {}; }
  const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
  QStringList         out;
  for (const QJsonValue& v :
       doc.object().value(QStringLiteral("parts")).toArray()) {
    const QString name = v.toString();
    if (!name.isEmpty() && QFileInfo(name).fileName() == name
        && !name.contains(QLatin1Char('/')) && !name.contains(QLatin1Char('\\'))
        && name.endsWith(QLatin1String(".part"))) {
      out.append(name);
    }
  }
  return out;
}

void saveManagedParts(const QDir& dir, const QStringList& parts) {
  const QString   path = dir.filePath(QLatin1String(kPartMarkerName));
  const QFileInfo fi(path);
  if (fi.exists() && (fi.isSymLink() || !fi.isFile())) { return; }
  if (parts.isEmpty()) {
    QFile::remove(path);
    return;
  }
  QJsonArray arr;
  for (const QString& name : parts) { arr.append(name); }
  QSaveFile out(path);
  if (out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    out.write(QJsonDocument(QJsonObject{{QStringLiteral("parts"), arr}})
                  .toJson(QJsonDocument::Compact));
    out.commit();
  }
}

void trackManagedPart(const QString& dirPath,
                      const QString& partFileName,
                      bool           add) {
  const QDir dir(dirPath);
  if (!dir.exists()) { return; }
  QStringList parts = loadManagedParts(dir);
  parts.removeAll(partFileName);
  if (add) { parts.append(partFileName); }
  saveManagedParts(dir, parts);
}

// GPT-2 ByteLevel Unicode -> raw byte table (exact inverse of transformers
// bytes_to_unicode()).
const QHash<char32_t, uchar>& gpt2UnicodeToByte() {
  static const QHash<char32_t, uchar> table = []() {
    QVector<int> bs;
    bs.reserve(256);
    for (int b = int('!'); b <= int('~'); ++b) { bs.append(b); }
    for (int b = 0xA1; b <= 0xAC; ++b) { bs.append(b); }
    for (int b = 0xAE; b <= 0xFF; ++b) { bs.append(b); }
    QVector<int> cs = bs;
    int          n  = 0;
    for (int b = 0; b < 256; ++b) {
      if (!bs.contains(b)) {
        bs.append(b);
        cs.append(256 + n);
        ++n;
      }
    }
    QHash<char32_t, uchar> inv;
    inv.reserve(256);
    for (int i = 0; i < bs.size(); ++i) {
      inv.insert(char32_t(cs.at(i)), uchar(bs.at(i)));
    }
    return inv;
  }();
  return table;
}

int argmaxLastStep(const OrtRuntime& rt, OrtValue* logitsVal, QString* error) {
  QString                err;
  const QVector<int64_t> dims = rt.valueShape(logitsVal, &err);
  if (!err.isEmpty()) {
    if (error) { *error = err; }
    return -1;
  }
  if (dims.size() < 2 || dims.last() <= 0) {
    if (error) { *error = i18n::tr("Invalid decoder logits dimensions"); }
    return -1;
  }
  const int64_t vocabSize = dims.last();
  int64_t       seqLen    = 1;
  for (int i = 0; i + 1 < dims.size(); ++i) {
    seqLen *= qMax<int64_t>(1, dims[i]);
  }

  void* rawData = nullptr;
  if (QString err
      = rt.checkStatus(rt.GetTensorMutableData(logitsVal, &rawData));
      !err.isEmpty()) {
    if (error) { *error = err; }
    return -1;
  }
  const float* logits
      = static_cast<const float*>(rawData) + (seqLen - 1) * vocabSize;
  int   bestId  = 0;
  float bestVal = logits[0];
  for (int64_t i = 1; i < vocabSize; ++i) {
    if (logits[i] > bestVal) {
      bestVal = logits[i];
      bestId  = int(i);
    }
  }
  return bestId;
}

}  // namespace

// ─────────────────────────────────────────────────────────────
// FormulaBpeTokenizer
// ─────────────────────────────────────────────────────────────

bool FormulaBpeTokenizer::loadFromFile(const QString& tokenizerJsonPath,
                                       QString*       error) {
  m_idToToken.clear();
  m_isSpecial.clear();
  m_padId = 0;
  m_bosId = 2;
  m_eosId = 2;

  QFile f(tokenizerJsonPath);
  if (!f.open(QIODevice::ReadOnly)) {
    if (error) {
      *error = i18n::tr("Failed to open dictionary file: %1")
                   .arg(tokenizerJsonPath);
    }
    return false;
  }
  QJsonParseError     jerr;
  const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &jerr);
  if (doc.isNull() || !doc.isObject()) {
    if (error) {
      *error = i18n::tr("Failed to parse tokenizer.json: %1")
                   .arg(jerr.errorString());
    }
    return false;
  }
  const QJsonObject root  = doc.object();
  const QJsonObject vocab = root.value(QStringLiteral("model"))
                                .toObject()
                                .value(QStringLiteral("vocab"))
                                .toObject();
  if (vocab.isEmpty()) {
    if (error) { *error = i18n::tr("tokenizer.json is missing model.vocab"); }
    return false;
  }

  int maxId = 0;
  for (auto it = vocab.constBegin(); it != vocab.constEnd(); ++it) {
    maxId = qMax(maxId, it.value().toInt(-1));
  }
  const QJsonArray added = root.value(QStringLiteral("added_tokens")).toArray();
  for (const QJsonValue& v : added) {
    maxId = qMax(maxId, v.toObject().value(QStringLiteral("id")).toInt(-1));
  }

  m_idToToken.resize(maxId + 1);
  m_isSpecial.fill(false, maxId + 1);
  for (auto it = vocab.constBegin(); it != vocab.constEnd(); ++it) {
    const int id = it.value().toInt(-1);
    if (id >= 0 && id <= maxId) { m_idToToken[id] = it.key(); }
  }
  for (const QJsonValue& v : added) {
    const QJsonObject obj     = v.toObject();
    const int         id      = obj.value(QStringLiteral("id")).toInt(-1);
    const QString     content = obj.value(QStringLiteral("content")).toString();
    if (id >= 0 && id <= maxId) {
      if (m_idToToken[id].isEmpty()) { m_idToToken[id] = content; }
      if (obj.value(QStringLiteral("special")).toBool(false)) {
        m_isSpecial[id] = true;
      }
      if (content == QLatin1String("<pad>")) {
        m_padId = id;
      } else if (content == QLatin1String("</s>")) {
        m_eosId = m_bosId = id;
      }
    }
  }
  return true;
}

QString FormulaBpeTokenizer::decode(const QVector<qint64>& tokenIds) const {
  if (m_idToToken.isEmpty()) { return {}; }
  const auto& u2b = gpt2UnicodeToByte();
  QByteArray  raw;
  raw.reserve(tokenIds.size() * 4);
  for (const qint64 id64 : tokenIds) {
    if (id64 < 0 || id64 >= m_idToToken.size()) { continue; }
    const int id = int(id64);
    if (m_isSpecial.at(id)) { continue; }
    const QString&    tok  = m_idToToken.at(id);
    const QList<uint> ucs4 = tok.toUcs4();
    for (const uint cp : ucs4) {
      auto it = u2b.constFind(char32_t(cp));
      if (it != u2b.constEnd()) {
        raw.append(char(it.value()));
      } else {
        raw.append(QString::fromUcs4(reinterpret_cast<const char32_t*>(&cp), 1)
                       .toUtf8());
      }
    }
  }
  return QString::fromUtf8(raw).trimmed();
}

// ─────────────────────────────────────────────────────────────
// FormulaOnnxEngine
// ─────────────────────────────────────────────────────────────

QString FormulaOnnxEngine::defaultModelDir() {
  const QString env = qEnvironmentVariable("PINPIX_FORMULA_MODEL_DIR");
  if (!env.isEmpty()) { return env; }
  return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
         + QStringLiteral("/models/formula");
}

QVector<FormulaModelFileSpec> FormulaOnnxEngine::modelManifest() {
  return {
      {QStringLiteral("encoder_model_quantized.onnx"),
       23895824,
       QStringLiteral(
           "7a1a0b2152f4b2fc0ab86ca1de47224724e4198ba237f3d75650175427184d12")},
      {QStringLiteral("decoder_model_quantized.onnx"),
       9294554,
       QStringLiteral(
           "e13b85a47701d8a45754a92109eea0e064d167808f34b64e3ee4a58d672d106d")},
      {QStringLiteral("decoder_with_past_model_quantized.onnx"),
       8021211,
       QStringLiteral(
           "8c872acc11d0d8dbb7a07f1da49942456c5cdd5c2fda90fdea2b56c7a35af8e1")},
      {QStringLiteral("tokenizer.json"),
       39161,
       QStringLiteral(
           "3e2ab757277d22639bec28c9d7972e352d3d1dba223051fa674002dc5ab64df3")},
      {QStringLiteral("LICENSE"),
       1150,
       QStringLiteral(
           "c00d38dadc10ef81cb2f7ec5d836b4c599e42db352a8c0fbbf137df0a3b1ab5e")},
  };
}

bool FormulaOnnxEngine::verifyModelDirectory(const QString& modelDir,
                                             bool           verifyHash,
                                             QStringList*   missingOrBad) {
  QDir dir(modelDir);
  if (!dir.exists()) {
    if (missingOrBad) {
      *missingOrBad = {QStringLiteral("encoder_model_quantized.onnx"),
                       QStringLiteral("decoder_model_quantized.onnx"),
                       QStringLiteral("tokenizer.json")};
    }
    return false;
  }

  // Support both quantized INT8 and manually placed FP32 models while rejecting
  // symlinks and empty files.
  const QString enc
      = pickExisting(dir,
                     {QStringLiteral("encoder_model_quantized.onnx"),
                      QStringLiteral("encoder_model.onnx")});
  const QString dec
      = pickExisting(dir,
                     {QStringLiteral("decoder_model_quantized.onnx"),
                      QStringLiteral("decoder_model.onnx")});
  const QString tok = pickExisting(dir, {QStringLiteral("tokenizer.json")});

  QStringList bad;
  if (enc.isEmpty()) { bad << QStringLiteral("encoder_model_quantized.onnx"); }
  if (dec.isEmpty()) { bad << QStringLiteral("decoder_model_quantized.onnx"); }
  if (tok.isEmpty()) { bad << QStringLiteral("tokenizer.json"); }

  if (bad.isEmpty()) {
    const auto manifest = modelManifest();
    auto findSpec = [&](const QString& name) -> const FormulaModelFileSpec* {
      for (const auto& s : manifest) {
        if (s.filename == name) { return &s; }
      }
      return nullptr;
    };
    auto checkManagedFile = [&](const QString& path) {
      const QFileInfo fi(path);
      const auto*     spec = findSpec(fi.fileName());
      if (!spec) { return; }
      if (fi.size() != spec->expectedBytes) {
        bad << (spec->filename + i18n::tr(" (file size mismatch)"));
      } else if (verifyHash && sha256OfFile(path) != spec->sha256Hex) {
        bad << (spec->filename + i18n::tr(" (SHA-256 verification failed)"));
      }
    };

    checkManagedFile(enc);
    checkManagedFile(dec);
    checkManagedFile(tok);
    const QString decPast = pickExisting(
        dir,
        {QStringLiteral("decoder_with_past_model_quantized.onnx")});
    if (!decPast.isEmpty()) { checkManagedFile(decPast); }

    // For custom non-manifest FP32 models, validate tokenizer.json structure so
    // unrelated JSON files are not accepted.
    if (bad.isEmpty() && !verifyHash) {
      FormulaBpeTokenizer probeTok;
      if (!probeTok.loadFromFile(tok)) {
        bad << QStringLiteral("tokenizer.json");
      }
    }
  }
  if (missingOrBad) { *missingOrBad = bad; }
  return bad.isEmpty();
}

int FormulaOnnxEngine::clearManagedFiles(const QString& modelDirOverride) {
  const QString targetDir
      = modelDirOverride.isEmpty() ? defaultModelDir() : modelDirOverride;
  if (targetDir.isEmpty()) { return 0; }
  QDir dir(targetDir);
  if (!dir.exists()) { return 0; }

  QStringList trackedParts = loadManagedParts(dir);
  bool        partsChanged = false;

  int removed = 0;
  for (const auto& spec : modelManifest()) {
    const QString name = QFileInfo(spec.filename).fileName();
    if (name.isEmpty() || name != spec.filename) { continue; }
    const QString   path = dir.filePath(name);
    const QFileInfo fi(path);
    // Only remove files whose size and SHA-256 match the manifest so custom
    // directories pointing to unrelated projects never lose their own
    // tokenizer.json, LICENSE, or weights.
    if (fi.exists() && !fi.isSymLink() && fi.isFile()
        && fi.size() == spec.expectedBytes
        && sha256OfFile(path) == spec.sha256Hex) {
      if (QFile::remove(path)) { ++removed; }
    }
  }
  const QStringList trackedSnapshot = trackedParts;
  for (const QString& partName : trackedSnapshot) {
    const QString   partPath = dir.filePath(partName);
    const QFileInfo partFi(partPath);
    if (partFi.exists() && !partFi.isSymLink() && partFi.isFile()) {
      if (QFile::remove(partPath)) {
        ++removed;
        trackedParts.removeAll(partName);
        partsChanged = true;
      }
    } else if (!partFi.exists() && !partFi.isSymLink()) {
      trackedParts.removeAll(partName);
      partsChanged = true;
    }
  }
  if (partsChanged) { saveManagedParts(dir, trackedParts); }
  return removed;
}

FormulaOnnxStatus FormulaOnnxEngine::probeStatus(
    const QString& modelDirOverride) {
  FormulaOnnxStatus st;
  st.modelDir
      = modelDirOverride.isEmpty() ? defaultModelDir() : modelDirOverride;
  auto& rt              = ort::runtime();
  st.runtimeAvailable   = rt.ensureLoaded();
  st.runtimeLibraryPath = rt.libraryPath();
  st.runtimeVersion     = rt.versionString();

  const QDir dir(st.modelDir);
  st.filesPresent
      = dir.exists()
        && (anyEntryNamed(dir,
                          {QStringLiteral("encoder_model_quantized.onnx"),
                           QStringLiteral("encoder_model.onnx"),
                           QStringLiteral("decoder_model_quantized.onnx"),
                           QStringLiteral("decoder_model.onnx")}));

  // Strictly verify file contents (with cached SHA-256) so dummy weights,
  // symlinks, or unrelated tokenizer.json files are rejected.
  st.modelReady = verifyModelDirectory(st.modelDir, true, &st.missingFiles);
  const QString enc
      = pickExisting(dir,
                     {QStringLiteral("encoder_model_quantized.onnx"),
                      QStringLiteral("encoder_model.onnx")});
  const QString dec
      = pickExisting(dir,
                     {QStringLiteral("decoder_model_quantized.onnx"),
                      QStringLiteral("decoder_model.onnx")});
  const bool usingQuantized
      = QFileInfo(enc).fileName()
            == QLatin1String("encoder_model_quantized.onnx")
        && QFileInfo(dec).fileName()
               == QLatin1String("decoder_model_quantized.onnx");
  st.modelVerified = st.modelReady && usingQuantized;
  const QString kvPath
      = pickExisting(dir,
                     {QStringLiteral("decoder_with_past_model_quantized.onnx"),
                      QStringLiteral("decoder_with_past_model.onnx")});
  st.hasKvCache = st.modelReady && !kvPath.isEmpty();
  return st;
}

QVector<float> FormulaOnnxEngine::preprocessImage(const QImage& image) {
  constexpr int  kSize = 384;
  QVector<float> tensor(3 * kSize * kSize,
                        1.0f);  // White background (255 / 127.5 - 1 = +1.0)
  if (image.isNull()) { return tensor; }

  // 1) Composite transparent images onto white.
  QImage rgb(image.size(), QImage::Format_RGB888);
  rgb.fill(Qt::white);
  {
    QPainter p(&rgb);
    p.drawImage(0, 0, image);
  }

  // 2) Invert dark-theme screenshots (border mean luminance < 110) to
  // black-on-white.
  const QImage gray      = rgb.convertToFormat(QImage::Format_Grayscale8);
  qint64       borderSum = 0;
  qint64       borderCnt = 0;
  for (int x = 0; x < gray.width(); ++x) {
    borderSum
        += gray.constScanLine(0)[x] + gray.constScanLine(gray.height() - 1)[x];
    borderCnt += 2;
  }
  for (int y = 0; y < gray.height(); ++y) {
    borderSum
        += gray.constScanLine(y)[0] + gray.constScanLine(y)[gray.width() - 1];
    borderCnt += 2;
  }
  if (borderCnt > 0 && (borderSum / borderCnt) < 110) {
    rgb.invertPixels(QImage::InvertRgb);
  }

  // 3) Trim excess white margins while keeping a 10 px safety border so large
  // selections stay legible.
  const QImage workGray = rgb.convertToFormat(QImage::Format_Grayscale8);
  int minX = workGray.width(), minY = workGray.height(), maxX = -1, maxY = -1;
  for (int y = 0; y < workGray.height(); ++y) {
    const uchar* row = workGray.constScanLine(y);
    for (int x = 0; x < workGray.width(); ++x) {
      if (row[x] < 240) {
        if (x < minX) { minX = x; }
        if (x > maxX) { maxX = x; }
        if (y < minY) { minY = y; }
        if (y > maxY) { maxY = y; }
      }
    }
  }
  QImage cropped = rgb;
  if (maxX >= minX && maxY >= minY) {
    const int   pad = 10;
    const int   x0  = qMax(0, minX - pad);
    const int   y0  = qMax(0, minY - pad);
    const int   x1  = qMin(rgb.width() - 1, maxX + pad);
    const int   y1  = qMin(rgb.height() - 1, maxY + pad);
    const QRect box(x0, y0, x1 - x0 + 1, y1 - y0 + 1);
    if (box.width() >= 8 && box.height() >= 8) { cropped = rgb.copy(box); }
  }

  // 4) Bilinear-resize to 384x384 and normalize with mean=0.5, std=0.5 (TrOCR
  // ViTImageProcessor).
  const QImage    resized = cropped
                                .scaled(kSize,
                                        kSize,
                                        Qt::IgnoreAspectRatio,
                                        Qt::SmoothTransformation)
                                .convertToFormat(QImage::Format_RGB888);
  const int       plane   = kSize * kSize;
  float*          chR     = tensor.data();
  float*          chG     = chR + plane;
  float*          chB     = chG + plane;
  constexpr float kScale  = 1.0f / 127.5f;
  for (int y = 0; y < kSize; ++y) {
    const uchar* src    = resized.constScanLine(y);
    const int    rowOff = y * kSize;
    for (int x = 0; x < kSize; ++x) {
      chR[rowOff + x] = src[x * 3 + 0] * kScale - 1.0f;
      chG[rowOff + x] = src[x * 3 + 1] * kScale - 1.0f;
      chB[rowOff + x] = src[x * 3 + 2] * kScale - 1.0f;
    }
  }
  return tensor;
}

QString FormulaOnnxEngine::normalizeLatexOutput(const QString& raw) {
  QString s = raw.trimmed();
  if (s.isEmpty()) { return s; }
  // Strip outer math delimiters and normalize spacing.
  if (s.startsWith(QStringLiteral("$$")) && s.endsWith(QStringLiteral("$$"))
      && s.size() > 4) {
    s = s.mid(2, s.size() - 4).trimmed();
  } else if (s.startsWith(u'$') && s.endsWith(u'$') && s.size() > 2) {
    s = s.mid(1, s.size() - 2).trimmed();
  }
  // Tighten redundant spaces around braces and scripts while keeping command
  // separators intact.
  static const QRegularExpression reOpenBrace(QStringLiteral("\\s*\\{\\s*"));
  static const QRegularExpression reCloseBrace(QStringLiteral("\\s*\\}"));
  static const QRegularExpression reSubSup(QStringLiteral("\\s*([_^])\\s*"));
  static const QRegularExpression reMultiSpace(QStringLiteral("\\s{2,}"));
  s.replace(reSubSup, QStringLiteral("\\1"));
  s.replace(reOpenBrace, QStringLiteral("{"));
  s.replace(reCloseBrace, QStringLiteral("}"));
  s.replace(QStringLiteral("~"), QStringLiteral(" "));
  s.replace(reMultiSpace, QStringLiteral(" "));
  return s.trimmed();
}

void FormulaOnnxEngine::releaseCachedSessions() {
  QMutexLocker lock(&g_onnxMutex);
  g_cache.clear(ort::runtime());
}

FormulaOnnxResult FormulaOnnxEngine::recognize(const QImage&  image,
                                               const QString& modelDirOverride,
                                               int            maxTokens) {
  FormulaOnnxResult res;
  if (image.isNull()) {
    res.error = i18n::tr("Input image is empty");
    return res;
  }

  QElapsedTimer timer;
  timer.start();
  const QString modelDir
      = modelDirOverride.isEmpty() ? defaultModelDir() : modelDirOverride;

  QMutexLocker lock(&g_onnxMutex);
  auto&        g_ort = ort::runtime();
  if (!g_ort.ensureLoaded()) {
    res.error = i18n::tr(
        "libonnxruntime.so not detected (please install the system onnxruntime "
        "package or place it in ~/.local/share/pinpix/lib/)");
    return res;
  }
  QStringList missing;
  if (!verifyModelDirectory(modelDir, false, &missing)) {
    res.error = i18n::tr("Offline formula model not ready (missing: %1)")
                    .arg(missing.join(QStringLiteral(", ")));
    return res;
  }

  QString        memErr;
  OrtMemoryInfo* memInfo = g_ort.sharedCpuMemInfo(&memErr);
  if (!memInfo) {
    res.error = memErr;
    return res;
  }

  // Lazily load and cache sessions.
  if (g_cache.modelDir != modelDir || !g_cache.encoder || !g_cache.decoder) {
    g_cache.clear(g_ort);
    QDir          dir(modelDir);
    const QString encPath
        = pickExisting(dir,
                       {QStringLiteral("encoder_model_quantized.onnx"),
                        QStringLiteral("encoder_model.onnx")});
    const QString decPath
        = pickExisting(dir,
                       {QStringLiteral("decoder_model_quantized.onnx"),
                        QStringLiteral("decoder_model.onnx")});
    const QString decPastPath = pickExisting(
        dir,
        {QStringLiteral("decoder_with_past_model_quantized.onnx"),
         QStringLiteral("decoder_with_past_model.onnx")});
    const QString tokPath = dir.filePath(QStringLiteral("tokenizer.json"));

    QString tokErr;
    if (!g_cache.tokenizer.loadFromFile(tokPath, &tokErr)) {
      res.error = tokErr;
      return res;
    }
    QString err;
    g_cache.encoder = g_ort.createSession(encPath, 4, &err);
    if (g_cache.encoder) {
      g_cache.decoder = g_ort.createSession(decPath, 4, &err);
    }
    if (g_cache.decoder && !decPastPath.isEmpty()) {
      g_cache.decoderPast = g_ort.createSession(decPastPath, 4, &err);
    }
    if (!err.isEmpty()) {
      res.error = err;
      g_cache.clear(g_ort);
      return res;
    }

    if (err
        = g_ort.readSessionNames(g_cache.encoder, true, g_cache.encInputNames);
        !err.isEmpty()) {
      res.error = err;
      g_cache.clear(g_ort);
      return res;
    }
    if (err = g_ort.readSessionNames(g_cache.encoder,
                                     false,
                                     g_cache.encOutputNames);
        !err.isEmpty()) {
      res.error = err;
      g_cache.clear(g_ort);
      return res;
    }
    if (err
        = g_ort.readSessionNames(g_cache.decoder, true, g_cache.decInputNames);
        !err.isEmpty()) {
      res.error = err;
      g_cache.clear(g_ort);
      return res;
    }
    if (err = g_ort.readSessionNames(g_cache.decoder,
                                     false,
                                     g_cache.decOutputNames);
        !err.isEmpty()) {
      res.error = err;
      g_cache.clear(g_ort);
      return res;
    }
    if (g_cache.decoderPast) {
      if (err = g_ort.readSessionNames(g_cache.decoderPast,
                                       true,
                                       g_cache.decPastInputNames);
          !err.isEmpty()) {
        res.error = err;
        g_cache.clear(g_ort);
        return res;
      }
      if (err = g_ort.readSessionNames(g_cache.decoderPast,
                                       false,
                                       g_cache.decPastOutputNames);
          !err.isEmpty()) {
        res.error = err;
        g_cache.clear(g_ort);
        return res;
      }
      // decoder_model outputs: logits + L * (dec.k, dec.v, enc.k, enc.v).
      if (g_cache.decOutputNames.size() > 1
          && (g_cache.decOutputNames.size() - 1) % 4 == 0) {
        g_cache.numLayers = int((g_cache.decOutputNames.size() - 1) / 4);
      }
    }
    g_cache.modelDir = modelDir;
  }

  // 1) Run vision encoder.
  QVector<float> pixelValues = preprocessImage(image);
  const int64_t  encShape[4] = {1, 3, 384, 384};
  OrtValue*      pixelTensor = nullptr;
  if (QString err = g_ort.checkStatus(g_ort.CreateTensorWithDataAsOrtValue(
          memInfo,
          pixelValues.data(),
          size_t(pixelValues.size()) * sizeof(float),
          encShape,
          4,
          ort::kTensorFloat,
          &pixelTensor));
      !err.isEmpty()) {
    res.error = err;
    return res;
  }

  const char* encIn[1]    = {g_cache.encInputNames.front().c_str()};
  const char* encOut[1]   = {g_cache.encOutputNames.front().c_str()};
  OrtValue*   hiddenState = nullptr;
  QString     runErr      = g_ort.checkStatus(g_ort.Run(g_cache.encoder,
                                                        nullptr,
                                                        encIn,
                                                        &pixelTensor,
                                                        1,
                                                        encOut,
                                                        1,
                                                        &hiddenState));
  g_ort.ReleaseValue(pixelTensor);
  if (!runErr.isEmpty() || !hiddenState) {
    res.error = i18n::tr("Encoder inference failed: %1").arg(runErr);
    return res;
  }

  auto releaseVec = [&g_ort](std::vector<OrtValue*>& vals) {
    for (OrtValue* v : vals) {
      if (v) { g_ort.ReleaseValue(v); }
    }
    vals.clear();
  };

  const int64_t   bosId = g_cache.tokenizer.bosTokenId();
  const int64_t   eosId = g_cache.tokenizer.eosTokenId();
  const int       limit = qBound(16, maxTokens, 512);
  QVector<qint64> generated;
  generated.reserve(limit + 1);
  generated.append(bosId);

  const bool useKv
      = g_cache.decoderPast != nullptr && g_cache.numLayers > 0
        && g_cache.decPastInputNames.size() == size_t(1 + g_cache.numLayers * 4)
        && g_cache.decPastOutputNames.size()
               == size_t(1 + g_cache.numLayers * 2);
  res.usedKvCache = useKv;

  if (useKv) {
    // Step 0: run decoder_model to generate the first token and all
    // decoder/encoder KV caches.
    int64_t       stepToken  = bosId;
    const int64_t idShape[2] = {1, 1};
    OrtValue*     idTensor   = nullptr;
    runErr                   = g_ort.checkStatus(
        g_ort.CreateTensorWithDataAsOrtValue(memInfo,
                                             &stepToken,
                                             sizeof(int64_t),
                                             idShape,
                                             2,
                                             ort::kTensorInt64,
                                             &idTensor));
    if (!runErr.isEmpty()) {
      g_ort.ReleaseValue(hiddenState);
      res.error = runErr;
      return res;
    }
    const char* dec0InNames[2]
        = {g_cache.decInputNames[0].c_str(), g_cache.decInputNames[1].c_str()};
    const OrtValue*          dec0InVals[2] = {idTensor, hiddenState};
    std::vector<const char*> dec0OutNames;
    dec0OutNames.reserve(g_cache.decOutputNames.size());
    for (const auto& n : g_cache.decOutputNames) {
      dec0OutNames.push_back(n.c_str());
    }
    std::vector<OrtValue*> dec0Outs(dec0OutNames.size(), nullptr);
    runErr = g_ort.checkStatus(g_ort.Run(g_cache.decoder,
                                         nullptr,
                                         dec0InNames,
                                         dec0InVals,
                                         2,
                                         dec0OutNames.data(),
                                         dec0OutNames.size(),
                                         dec0Outs.data()));
    g_ort.ReleaseValue(idTensor);
    g_ort.ReleaseValue(hiddenState);
    if (!runErr.isEmpty()) {
      releaseVec(dec0Outs);
      res.error
          = i18n::tr("Decoder initial step inference failed: %1").arg(runErr);
      return res;
    }

    int nextId = argmaxLastStep(g_ort, dec0Outs[0], &runErr);
    g_ort.ReleaseValue(dec0Outs[0]);
    dec0Outs[0] = nullptr;
    if (nextId < 0) {
      releaseVec(dec0Outs);
      res.error = runErr;
      return res;
    }
    generated.append(nextId);

    // Split encoder KV (constant across steps) and decoder KV (updated each
    // step).
    const int              L = g_cache.numLayers;
    std::vector<OrtValue*> decKv(size_t(L * 2), nullptr);
    std::vector<OrtValue*> encKv(size_t(L * 2), nullptr);
    for (int l = 0; l < L; ++l) {
      decKv[size_t(l * 2 + 0)] = dec0Outs[size_t(1 + l * 4 + 0)];
      decKv[size_t(l * 2 + 1)] = dec0Outs[size_t(1 + l * 4 + 1)];
      encKv[size_t(l * 2 + 0)] = dec0Outs[size_t(1 + l * 4 + 2)];
      encKv[size_t(l * 2 + 1)] = dec0Outs[size_t(1 + l * 4 + 3)];
    }

    std::vector<const char*> pastInNames;
    pastInNames.reserve(g_cache.decPastInputNames.size());
    for (const auto& n : g_cache.decPastInputNames) {
      pastInNames.push_back(n.c_str());
    }
    std::vector<const char*> pastOutNames;
    pastOutNames.reserve(g_cache.decPastOutputNames.size());
    for (const auto& n : g_cache.decPastOutputNames) {
      pastOutNames.push_back(n.c_str());
    }

    int repeatStreak = 0;
    int prevId       = nextId;
    for (int step = 1; step < limit && nextId != eosId; ++step) {
      stepToken              = nextId;
      OrtValue* stepIdTensor = nullptr;
      runErr                 = g_ort.checkStatus(
          g_ort.CreateTensorWithDataAsOrtValue(memInfo,
                                               &stepToken,
                                               sizeof(int64_t),
                                               idShape,
                                               2,
                                               ort::kTensorInt64,
                                               &stepIdTensor));
      if (!runErr.isEmpty()) { break; }

      std::vector<const OrtValue*> pastInVals;
      pastInVals.reserve(size_t(1 + L * 4));
      pastInVals.push_back(stepIdTensor);
      for (int l = 0; l < L; ++l) {
        pastInVals.push_back(decKv[size_t(l * 2 + 0)]);
        pastInVals.push_back(decKv[size_t(l * 2 + 1)]);
        pastInVals.push_back(encKv[size_t(l * 2 + 0)]);
        pastInVals.push_back(encKv[size_t(l * 2 + 1)]);
      }

      std::vector<OrtValue*> pastOuts(pastOutNames.size(), nullptr);
      runErr = g_ort.checkStatus(g_ort.Run(g_cache.decoderPast,
                                           nullptr,
                                           pastInNames.data(),
                                           pastInVals.data(),
                                           pastInVals.size(),
                                           pastOutNames.data(),
                                           pastOutNames.size(),
                                           pastOuts.data()));
      g_ort.ReleaseValue(stepIdTensor);
      if (!runErr.isEmpty()) {
        releaseVec(pastOuts);
        break;
      }

      nextId = argmaxLastStep(g_ort, pastOuts[0], &runErr);
      g_ort.ReleaseValue(pastOuts[0]);
      pastOuts[0] = nullptr;

      // Replace decoder KV cache.
      releaseVec(decKv);
      decKv.resize(size_t(L * 2), nullptr);
      for (int l = 0; l < L * 2; ++l) {
        decKv[size_t(l)] = pastOuts[size_t(1 + l)];
      }

      if (nextId < 0) { break; }
      generated.append(nextId);
      if (nextId == prevId) {
        if (++repeatStreak >= 14) { break; }
      } else {
        prevId       = nextId;
        repeatStreak = 0;
      }
    }
    releaseVec(decKv);
    releaseVec(encKv);
  } else {
    // Fallback path without KV cache (supports minimal encoder_model.onnx +
    // decoder_model.onnx directories).
    const char* decInNames[2]
        = {g_cache.decInputNames[0].c_str(), g_cache.decInputNames[1].c_str()};
    const char* decOutNames[1] = {g_cache.decOutputNames[0].c_str()};
    int         repeatStreak   = 0;
    int         prevId         = -1;
    for (int step = 0; step < limit; ++step) {
      const int64_t idShape[2] = {1, int64_t(generated.size())};
      OrtValue*     idTensor   = nullptr;
      runErr = g_ort.checkStatus(g_ort.CreateTensorWithDataAsOrtValue(
          memInfo,
          generated.data(),
          size_t(generated.size()) * sizeof(int64_t),
          idShape,
          2,
          ort::kTensorInt64,
          &idTensor));
      if (!runErr.isEmpty()) { break; }
      const OrtValue* decInVals[2] = {idTensor, hiddenState};
      OrtValue*       logitsVal    = nullptr;
      runErr = g_ort.checkStatus(g_ort.Run(g_cache.decoder,
                                           nullptr,
                                           decInNames,
                                           decInVals,
                                           2,
                                           decOutNames,
                                           1,
                                           &logitsVal));
      g_ort.ReleaseValue(idTensor);
      if (!runErr.isEmpty() || !logitsVal) { break; }
      const int nextId = argmaxLastStep(g_ort, logitsVal, &runErr);
      g_ort.ReleaseValue(logitsVal);
      if (nextId < 0) { break; }
      generated.append(nextId);
      if (nextId == eosId) { break; }
      if (nextId == prevId) {
        if (++repeatStreak >= 14) { break; }
      } else {
        prevId       = nextId;
        repeatStreak = 0;
      }
    }
    g_ort.ReleaseValue(hiddenState);
  }

  if (!runErr.isEmpty()) {
    res.error = runErr;
    return res;
  }

  res.tokenCount = int(generated.size());
  res.latex      = normalizeLatexOutput(g_cache.tokenizer.decode(generated));
  res.elapsedMs  = timer.elapsed();
  res.ok         = !res.latex.isEmpty();
  if (!res.ok) {
    res.error = i18n::tr(
        "Model output is empty. Please ensure the formula is clear and "
        "complete.");
  }
  return res;
}

// ─────────────────────────────────────────────────────────────
// FormulaModelDownloader
// ─────────────────────────────────────────────────────────────

FormulaModelDownloader::FormulaModelDownloader(QObject* parent)
    : QObject(parent), m_nam(new QNetworkAccessManager(this)) {}

FormulaModelDownloader::~FormulaModelDownloader() {
  m_cancelled = true;
  cleanupReply();
  cleanupActivePart();
  m_running = false;
}

void FormulaModelDownloader::startDownload(const QString& targetDir) {
  if (m_running) { return; }
  m_targetDir
      = targetDir.isEmpty() ? FormulaOnnxEngine::defaultModelDir() : targetDir;
  QDir().mkpath(m_targetDir);
  m_files          = FormulaOnnxEngine::modelManifest();
  m_fileIndex      = 0;
  m_mirrorIndex    = 0;
  m_completedBytes = 0;
  m_totalBytes     = 0;
  for (const auto& f : m_files) { m_totalBytes += f.expectedBytes; }
  m_running   = true;
  m_cancelled = false;
  downloadNextFile();
}

void FormulaModelDownloader::cancel() {
  const bool wasRunning = m_running;
  m_cancelled           = true;
  cleanupReply();
  cleanupActivePart();
  m_running = false;
  if (wasRunning) { emit finished(false, i18n::tr("Download cancelled")); }
}

void FormulaModelDownloader::cleanupActivePart() {
  if (!m_activePartPath.isEmpty()) {
    QFile::remove(m_activePartPath);
    if (!m_targetDir.isEmpty() && !m_activePartName.isEmpty()) {
      trackManagedPart(m_targetDir, m_activePartName, false);
    }
    m_activePartName.clear();
    m_activePartPath.clear();
  }
}

void FormulaModelDownloader::cleanupReply() {
  if (!m_reply) { return; }
  m_reply->disconnect(this);
  if (m_reply->isRunning()) { m_reply->abort(); }
  m_reply->deleteLater();
  m_reply = nullptr;
}

void FormulaModelDownloader::downloadNextFile() {
  if (m_cancelled) {
    m_running = false;
    emit finished(false, i18n::tr("Download cancelled"));
    return;
  }
  while (m_fileIndex < m_files.size()) {
    const auto&     spec      = m_files.at(m_fileIndex);
    const QString   finalPath = QDir(m_targetDir).filePath(spec.filename);
    const QFileInfo fi(finalPath);
    if (fi.exists() && !fi.isSymLink() && fi.isFile()
        && fi.size() == spec.expectedBytes
        && sha256OfFile(finalPath) == spec.sha256Hex) {
      m_completedBytes += spec.expectedBytes;
      emit progressChanged(m_completedBytes, m_totalBytes, spec.filename);
      ++m_fileIndex;
      continue;
    }
    m_mirrorIndex = 0;
    tryMirror(0);
    return;
  }

  m_running = false;
  FormulaOnnxEngine::releaseCachedSessions();
  emit progressChanged(m_totalBytes,
                       m_totalBytes,
                       i18n::tr("Verification complete"));
  emit finished(true,
                i18n::tr("Offline formula model ready (%1)").arg(m_targetDir));
}

void FormulaModelDownloader::tryMirror(int mirrorIndex) {
  static const QStringList kMirrors{
      QStringLiteral("https://modelscope.cn/models/a10031/pix2text-mfr-int8-kv/"
                     "resolve/master/"),
      QStringLiteral(
          "https://huggingface.co/allahurodrigues/pix2text-mfr-int8-kv/resolve/"
          "5898078734e94d1a83047245e43fe9c8d66ae202/"),
  };
  if (mirrorIndex >= kMirrors.size()) {
    m_running = false;
    emit finished(false,
                  i18n::tr("Failed to download %1: all mirrors unreachable or "
                           "verification failed")
                      .arg(m_files.at(m_fileIndex).filename));
    return;
  }
  m_mirrorIndex             = mirrorIndex;
  const auto&   spec        = m_files.at(m_fileIndex);
  const QString finalTarget = QDir(m_targetDir).filePath(spec.filename);
  if (QFileInfo(finalTarget).isSymLink()) {
    cleanupReply();
    m_running = false;
    emit finished(false,
                  i18n::tr("Refused to overwrite symbolic link model file: %1")
                      .arg(finalTarget));
    return;
  }
  // Use an exclusive unique per-attempt temp file so pre-existing unmanaged
  // .part files in custom model directories are never overwritten or deleted.
  const QString partName
      = QStringLiteral(".pinpix-dl-%1-%2.part")
            .arg(QCoreApplication::applicationPid())
            .arg(QUuid::createUuid().toString(QUuid::Id128).left(12));
  const QString   partPath = QDir(m_targetDir).filePath(partName);
  const QFileInfo existingPart(partPath);
  if (existingPart.exists() || existingPart.isSymLink()) {
    cleanupReply();
    m_running = false;
    emit finished(
        false,
        i18n::tr("Temporary download path collision: %1").arg(partPath));
    return;
  }

  auto outFile = std::make_shared<QFile>(partPath);
  if (!outFile->open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
    m_running = false;
    emit finished(false,
                  i18n::tr("Failed to write model file: %1 (%2)")
                      .arg(partPath, outFile->errorString()));
    return;
  }
  trackManagedPart(m_targetDir, partName, true);
  m_activePartName = partName;
  m_activePartPath = partPath;

  QNetworkRequest req(QUrl(kMirrors.at(mirrorIndex) + spec.filename));
  req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                   QNetworkRequest::NoLessSafeRedirectPolicy);
  req.setHeader(QNetworkRequest::UserAgentHeader,
                QStringLiteral("PinPix/1.0.0"));
  req.setTransferTimeout(60000);
  cleanupReply();
  m_reply = m_nam->get(req);

  connect(m_reply, &QNetworkReply::readyRead, this, [this, outFile]() {
    if (m_reply && outFile->isOpen()) { outFile->write(m_reply->readAll()); }
  });
  connect(m_reply,
          &QNetworkReply::downloadProgress,
          this,
          [this, spec](qint64 rec, qint64) {
            emit progressChanged(qMin(m_totalBytes, m_completedBytes + rec),
                                 m_totalBytes,
                                 spec.filename);
          });
  connect(m_reply,
          &QNetworkReply::finished,
          this,
          [this, outFile, spec, partName, partPath]() {
            if (m_reply && outFile->isOpen()) {
              outFile->write(m_reply->readAll());
              outFile->flush();
              outFile->close();
            }
            const bool netOk
                = m_reply && m_reply->error() == QNetworkReply::NoError;
            cleanupReply();
            if (m_activePartPath == partPath) {
              m_activePartName.clear();
              m_activePartPath.clear();
            }
            if (m_cancelled) {
              QFile::remove(partPath);
              trackManagedPart(m_targetDir, partName, false);
              m_running = false;
              emit finished(false, i18n::tr("Download cancelled"));
              return;
            }
            const QString finalPath = QDir(m_targetDir).filePath(spec.filename);
            if (netOk && !QFileInfo(finalPath).isSymLink()
                && QFileInfo(partPath).size() == spec.expectedBytes
                && sha256OfFile(partPath) == spec.sha256Hex) {
              const QByteArray src = QFile::encodeName(partPath);
              const QByteArray dst = QFile::encodeName(finalPath);
              if (std::rename(src.constData(), dst.constData()) == 0) {
                trackManagedPart(m_targetDir, partName, false);
                m_completedBytes += spec.expectedBytes;
                ++m_fileIndex;
                downloadNextFile();
                return;
              }
            }
            QFile::remove(partPath);
            trackManagedPart(m_targetDir, partName, false);
            tryMirror(m_mirrorIndex + 1);
          });
}

}  // namespace pinpix
