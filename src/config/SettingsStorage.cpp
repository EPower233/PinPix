// Config storage, JSON import/export, autostart entry, auto-backup, and
// multi-format image saving
#include "config/Settings.h"

#include "i18n/I18n.h"
#include "util/Log.h"

#include <QColorSpace>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QImageWriter>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QProcess>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QUrl>

namespace pinpix {

namespace {

constexpr char kBackupManifestName[] = ".pinpix-backup-manifest.json";

struct ManagedBackupEntry {
  QString file;
  qint64  size = 0;
  QString sha256;
  qint64  createdMs = 0;
};

QString backupFileSha256(const QString& path) {
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) { return {}; }
  QCryptographicHash hash(QCryptographicHash::Sha256);
  if (!hash.addData(&f)) { return {}; }
  return QString::fromLatin1(hash.result().toHex());
}

QVector<ManagedBackupEntry> loadBackupManifest(const QDir& dir) {
  QVector<ManagedBackupEntry> entries;
  const QString manifestPath = dir.filePath(QLatin1String(kBackupManifestName));
  const QFileInfo fi(manifestPath);
  if (!fi.exists() || fi.isSymLink() || !fi.isFile()) { return entries; }
  QFile f(manifestPath);
  if (!f.open(QIODevice::ReadOnly)) { return entries; }
  const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
  if (!doc.isObject()) { return entries; }
  const QJsonArray arr
      = doc.object().value(QStringLiteral("entries")).toArray();
  entries.reserve(arr.size());
  for (const QJsonValue& v : arr) {
    if (!v.isObject()) { continue; }
    const QJsonObject  obj = v.toObject();
    ManagedBackupEntry e;
    e.file      = obj.value(QStringLiteral("file")).toString();
    e.size      = qint64(obj.value(QStringLiteral("size")).toDouble(-1));
    e.sha256    = obj.value(QStringLiteral("sha256")).toString();
    e.createdMs = qint64(obj.value(QStringLiteral("createdMs")).toDouble(0));
    if (!e.file.isEmpty() && QFileInfo(e.file).fileName() == e.file
        && e.size > 0 && e.sha256.size() == 64) {
      entries.append(std::move(e));
    }
  }
  return entries;
}

bool saveBackupManifest(const QDir&                        dir,
                        const QVector<ManagedBackupEntry>& entries) {
  const QString manifestPath = dir.filePath(QLatin1String(kBackupManifestName));
  const QFileInfo fi(manifestPath);
  if (fi.exists() && (fi.isSymLink() || !fi.isFile())) { return false; }
  QJsonArray arr;
  for (const ManagedBackupEntry& e : entries) {
    arr.append(QJsonObject{
        {QStringLiteral("file"), e.file},
        {QStringLiteral("size"), double(e.size)},
        {QStringLiteral("sha256"), e.sha256},
        {QStringLiteral("createdMs"), double(e.createdMs)},
    });
  }
  const QJsonObject root{
      {QStringLiteral("version"), 1},
      {QStringLiteral("entries"), arr},
  };
  QSaveFile out(manifestPath);
  if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) { return false; }
  const QByteArray payload = QJsonDocument(root).toJson(QJsonDocument::Compact);
  return out.write(payload) == payload.size() && out.commit();
}

}  // namespace

bool Settings::performAutoBackup(const QImage&  image,
                                 const QString& trigger,
                                 QString*       savedPath,
                                 QString*       error) const {
  if (!autoBackupEnabled() || image.isNull()) { return false; }
  const QStringList triggers = autoBackupTriggers();
  if (!triggers.isEmpty() && !triggers.contains(trigger, Qt::CaseInsensitive)) {
    return false;
  }
  const QString base = QStringLiteral("backup_%1_%2")
                           .arg(trigger,
                                QDateTime::currentDateTime().toString(
                                    QStringLiteral("yyyyMMdd_HHmmss")));
  const QString target
      = uniquePath(autoBackupDir(), base, QStringLiteral("png"));
  if (!saveImage(target, image, error)) { return false; }

  // Register backups written by this app in the managed manifest (with exact
  // byte size and SHA-256), ensuring age/count cleanup only counts and deletes
  // verified app backups without touching user images in the same folder.
  const QFileInfo fi(target);
  if (fi.exists() && !fi.isSymLink() && fi.isFile() && fi.size() > 0) {
    const QString sha = backupFileSha256(target);
    if (sha.size() == 64) {
      const QDir                  dir(autoBackupDir());
      QVector<ManagedBackupEntry> entries = loadBackupManifest(dir);
      entries.removeIf(
          [&](const ManagedBackupEntry& e) { return e.file == fi.fileName(); });
      entries.append(
          {fi.fileName(), fi.size(), sha, QDateTime::currentMSecsSinceEpoch()});
      saveBackupManifest(dir, entries);
    }
  }

  if (savedPath) { *savedPath = target; }
  cleanupAutoBackup();
  return true;
}

int Settings::cleanupAutoBackup() const {
  const QDir dir(autoBackupDir());
  if (!dir.exists()) { return 0; }
  const QVector<ManagedBackupEntry> manifest = loadBackupManifest(dir);
  if (manifest.isEmpty()) { return 0; }

  struct VerifiedEntry {
    ManagedBackupEntry entry;
    QString            absolutePath;
    QDateTime          mtime;
  };
  QVector<VerifiedEntry> verified;
  verified.reserve(manifest.size());
  bool manifestDirty = false;
  for (const ManagedBackupEntry& e : manifest) {
    const QString   fullPath = dir.filePath(e.file);
    const QFileInfo fi(fullPath);
    if (!fi.exists() || fi.isSymLink() || !fi.isFile() || fi.size() != e.size
        || backupFileSha256(fullPath) != e.sha256) {
      // Missing, user-replaced, or external symlink/same-name file: drop from
      // manifest and never delete from disk
      manifestDirty = true;
      continue;
    }
    verified.append({e, fullPath, fi.lastModified()});
  }

  std::sort(verified.begin(),
            verified.end(),
            [](const VerifiedEntry& a, const VerifiedEntry& b) {
              if (a.mtime != b.mtime) { return a.mtime > b.mtime; }
              return a.entry.createdMs > b.entry.createdMs;
            });

  int             removed  = 0;
  const int       days     = autoBackupRetentionDays();
  const int       maxFiles = autoBackupMaxFiles();
  const QDateTime cutoff
      = days > 0 ? QDateTime::currentDateTime().addDays(-days) : QDateTime();
  int                         kept = 0;
  QVector<ManagedBackupEntry> surviving;
  surviving.reserve(verified.size());
  for (const VerifiedEntry& v : std::as_const(verified)) {
    const bool expired = days > 0 && v.mtime < cutoff;
    const bool excess  = maxFiles > 0 && kept >= maxFiles;
    if (expired || excess) {
      if (QFile::remove(v.absolutePath)) {
        ++removed;
        manifestDirty = true;
      } else {
        surviving.append(v.entry);
      }
    } else {
      ++kept;
      surviving.append(v.entry);
    }
  }
  if (manifestDirty) { saveBackupManifest(dir, surviving); }
  return removed;
}

QString Settings::autostartDesktopFilePath() {
  const QString cfg
      = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
  const QString root
      = cfg.isEmpty() ? (QDir::homePath() + QStringLiteral("/.config")) : cfg;
  return QDir(root).filePath(QStringLiteral("autostart/pinpix.desktop"));
}

bool Settings::writeAutostartEntry(bool           enable,
                                   const QString& execPath,
                                   QString*       error) {
  const QString path = autostartDesktopFilePath();
  if (!enable) {
    if (!QFile::exists(path)) { return true; }
    if (!QFile::remove(path)) {
      if (error) {
        *error = i18n::tr("Failed to delete autostart file: %1").arg(path);
      }
      return false;
    }
    return true;
  }
  const QFileInfo fi(path);
  if (!QDir().mkpath(fi.absolutePath())) {
    if (error) {
      *error = i18n::tr("Failed to create autostart directory: %1")
                   .arg(fi.absolutePath());
    }
    return false;
  }
  QString bin = execPath.trimmed();
  if (bin.isEmpty()) { bin = QCoreApplication::applicationFilePath(); }
  if (bin.isEmpty()) { bin = QStringLiteral("pinpix"); }
  const QString content = QStringLiteral(
                              "[Desktop Entry]\n"
                              "Type=Application\n"
                              "Name=PinPix\n"
                              "Comment=Linux Wayland Screenshot & Pin Tool\n"
                              "Exec=%1\n"
                              "Icon=pinpix\n"
                              "Terminal=false\n"
                              "X-GNOME-Autostart-enabled=true\n"
                              "X-KDE-autostart-after=panel\n")
                              .arg(bin);
  QSaveFile     file(path);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Text)
      || file.write(content.toUtf8()) < 0 || !file.commit()) {
    if (error) {
      *error = i18n::tr("Failed to write autostart file: %1")
                   .arg(file.errorString());
    }
    return false;
  }
  return true;
}

bool Settings::isSensitiveKey(const QString& key) {
  return key.compare(QLatin1String("ocr/formulaVlmApiKey"), Qt::CaseInsensitive)
             == 0
         || key.contains(QLatin1String("apikey"), Qt::CaseInsensitive)
         || key.contains(QLatin1String("secret"), Qt::CaseInsensitive)
         || key.contains(QLatin1String("password"), Qt::CaseInsensitive);
}

namespace {

constexpr char kFormulaVlmEndpointKey[] = "ocr/formulaVlmEndpoint";
constexpr char kFormulaVlmModelKey[]    = "ocr/formulaVlmModel";
constexpr char kFormulaVlmApiKeyKey[]   = "ocr/formulaVlmApiKey";

QString normalizedServiceEndpoint(const QString& raw) {
  const QString trimmed = raw.trimmed();
  if (trimmed.isEmpty()) { return {}; }
  const QUrl url(trimmed);
  if (!url.isValid() || url.scheme().isEmpty() || url.host().isEmpty()) {
    return trimmed;
  }
  const QString scheme = url.scheme().toLower();
  const QString host   = url.host().toLower();
  int           port   = url.port(-1);
  if ((scheme == QLatin1String("http") && port == 80)
      || (scheme == QLatin1String("https") && port == 443)) {
    port = -1;
  }
  QString path = url.path();
  while (path.size() > 1 && path.endsWith(QLatin1Char('/'))) { path.chop(1); }
  QString out = scheme + QStringLiteral("://") + host;
  if (port >= 0) { out += QLatin1Char(':') + QString::number(port); }
  out += path;
  if (url.hasQuery()) { out += QLatin1Char('?') + url.query(); }
  return out;
}

bool isSameVlmService(const QString& localEndpoint,
                      const QString& importedEndpoint) {
  return normalizedServiceEndpoint(localEndpoint)
         == normalizedServiceEndpoint(importedEndpoint);
}

bool jsonHasKeyCaseInsensitive(const QJsonObject& obj, const QString& target) {
  for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
    if (it.key().compare(target, Qt::CaseInsensitive) == 0) { return true; }
  }
  return false;
}

QString jsonStringCaseInsensitive(const QJsonObject& obj,
                                  const QString&     target) {
  for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
    if (it.key().compare(target, Qt::CaseInsensitive) == 0) {
      return it.value().toString();
    }
  }
  return {};
}

bool parseSettingsJsonValues(const QByteArray& json,
                             QJsonObject*      valuesOut,
                             QString*          error) {
  if (error) { error->clear(); }
  QJsonParseError     pe;
  const QJsonDocument doc = QJsonDocument::fromJson(json, &pe);
  if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
    if (error) {
      *error = i18n::tr("Invalid config JSON format: %1").arg(pe.errorString());
    }
    return false;
  }
  const QJsonObject root = doc.object();
  if (root.value(QStringLiteral("schema")).toString()
          != QLatin1String("pinpix-settings")
      || !root.value(QStringLiteral("values")).isObject()) {
    if (error) { *error = i18n::tr("Not a valid PinPix configuration file"); }
    return false;
  }
  if (valuesOut) {
    *valuesOut = root.value(QStringLiteral("values")).toObject();
  }
  return true;
}

}  // namespace

bool Settings::hasExportableSecrets() const {
  QSettings s;
  for (const QString& key : s.allKeys()) {
    if (isSensitiveKey(key) && !s.value(key).toString().trimmed().isEmpty()) {
      return true;
    }
  }
  return false;
}

QByteArray Settings::exportToJson(QString* error, bool includeSecrets) const {
  if (error) { error->clear(); }
  QSettings   s;
  QJsonObject values;
  for (const QString& key : s.allKeys()) {
    if (!includeSecrets && isSensitiveKey(key)) { continue; }
    const QVariant v = s.value(key);
    if (v.metaType().id() == QMetaType::Bool) {
      values.insert(key, v.toBool());
    } else if (v.metaType().id() == QMetaType::Int
               || v.metaType().id() == QMetaType::LongLong) {
      values.insert(key, v.toLongLong());
    } else if (v.metaType().id() == QMetaType::Double) {
      values.insert(key, v.toDouble());
    } else if (v.metaType().id() == QMetaType::QStringList) {
      values.insert(key, QJsonArray::fromStringList(v.toStringList()));
    } else if (v.metaType().id() == QMetaType::QPoint) {
      const QPoint pt = v.toPoint();
      values.insert(
          key,
          QJsonObject{{QStringLiteral("__type"), QStringLiteral("point")},
                      {QStringLiteral("x"), pt.x()},
                      {QStringLiteral("y"), pt.y()}});
    } else {
      values.insert(key, v.toString());
    }
  }
  QJsonObject root{
      {QStringLiteral("schema"), QStringLiteral("pinpix-settings")},
      {QStringLiteral("version"), 1},
      {QStringLiteral("secretsIncluded"), includeSecrets},
      {QStringLiteral("values"), values},
  };
  return QJsonDocument(root).toJson(QJsonDocument::Indented);
}

bool Settings::exportToFile(const QString& path,
                            QString*       error,
                            bool           includeSecrets) const {
  const QByteArray bytes = exportToJson(error, includeSecrets);
  QSaveFile        file(path);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Text)
      || file.write(bytes) != bytes.size() || !file.commit()) {
    if (error) {
      *error = i18n::tr("Failed to export config: %1").arg(file.errorString());
    }
    return false;
  }
  return true;
}

bool Settings::inspectImportJson(const QByteArray& json,
                                 ImportPreview*    preview,
                                 QString*          error) const {
  QJsonObject values;
  if (!parseSettingsJsonValues(json, &values, error)) { return false; }
  const QString vlmEndpointKey = QLatin1String(kFormulaVlmEndpointKey);
  const QString vlmApiKeyKey   = QLatin1String(kFormulaVlmApiKeyKey);
  QSettings     s;
  const QString localKey      = s.value(vlmApiKeyKey).toString().trimmed();
  const QString localEndpoint = s.value(vlmEndpointKey).toString().trimmed();
  const QString importedEndpoint
      = jsonStringCaseInsensitive(values, vlmEndpointKey).trimmed();
  const bool importedHasKey = jsonHasKeyCaseInsensitive(values, vlmApiKeyKey);

  if (preview) {
    preview->localVlmEndpoint    = localEndpoint;
    preview->importedVlmEndpoint = importedEndpoint;
    preview->hasSecretServiceConflict
        = !localKey.isEmpty() && !importedHasKey
          && !isSameVlmService(localEndpoint, importedEndpoint);
  }
  return true;
}

bool Settings::inspectImportFile(const QString& path,
                                 ImportPreview* preview,
                                 QString*       error) const {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    if (error) {
      *error
          = i18n::tr("Failed to read config file: %1").arg(file.errorString());
    }
    return false;
  }
  return inspectImportJson(file.readAll(), preview, error);
}

bool Settings::importFromJson(const QByteArray& json,
                              QString*          error,
                              bool              preserveMissingSecrets) {
  return importFromJson(json,
                        preserveMissingSecrets
                            ? SecretImportPolicy::KeepLocalServiceGroup
                            : SecretImportPolicy::ClearOmittedSecrets,
                        error);
}

bool Settings::importFromJson(const QByteArray&  json,
                              SecretImportPolicy policy,
                              QString*           error) {
  QJsonObject values;
  if (!parseSettingsJsonValues(json, &values, error)) { return false; }

  const QString vlmEndpointKey = QLatin1String(kFormulaVlmEndpointKey);
  const QString vlmModelKey    = QLatin1String(kFormulaVlmModelKey);
  const QString vlmApiKeyKey   = QLatin1String(kFormulaVlmApiKeyKey);

  QSettings                s;
  const bool               hadLocalEndpoint = s.contains(vlmEndpointKey);
  const QString            localEndpoint = s.value(vlmEndpointKey).toString();
  const bool               hadLocalModel = s.contains(vlmModelKey);
  const QString            localModel    = s.value(vlmModelKey).toString();
  const QString            localVlmKey   = s.value(vlmApiKeyKey).toString();
  QHash<QString, QVariant> otherLocalSecrets;
  if (policy != SecretImportPolicy::ClearOmittedSecrets) {
    for (const QString& key : s.allKeys()) {
      if (isSensitiveKey(key)
          && key.compare(vlmApiKeyKey, Qt::CaseInsensitive) != 0) {
        const QVariant existing = s.value(key);
        if (!existing.toString().isEmpty()) {
          otherLocalSecrets.insert(key, existing);
        }
      }
    }
  }

  const QString importedEndpoint
      = jsonStringCaseInsensitive(values, vlmEndpointKey);
  const bool importedHasVlmKey
      = jsonHasKeyCaseInsensitive(values, vlmApiKeyKey);
  const bool sameService = isSameVlmService(localEndpoint, importedEndpoint);

  s.clear();
  for (auto it = values.constBegin(); it != values.constEnd(); ++it) {
    const QJsonValue& val = it.value();
    if (val.isBool()) {
      s.setValue(it.key(), val.toBool());
    } else if (val.isDouble()) {
      const double d = val.toDouble();
      if (qFuzzyCompare(d, double(qint64(d)))) {
        s.setValue(it.key(), qint64(d));
      } else {
        s.setValue(it.key(), d);
      }
    } else if (val.isArray()) {
      QStringList list;
      for (const QJsonValue& e : val.toArray()) { list.append(e.toString()); }
      s.setValue(it.key(), list);
    } else if (val.isObject()) {
      const QJsonObject o = val.toObject();
      if (o.value(QStringLiteral("__type")).toString()
          == QLatin1String("point")) {
        s.setValue(it.key(),
                   QPoint(o.value(QStringLiteral("x")).toInt(),
                          o.value(QStringLiteral("y")).toInt()));
      }
    } else {
      s.setValue(it.key(), val.toString());
    }
  }

  // Never pair an old local VLM API key with a different imported service
  // endpoint. Preserve automatically only when the service endpoint matches;
  // otherwise either keep the entire local VLM group intact (default) or apply
  // the new service with an empty key.
  if (!localVlmKey.trimmed().isEmpty() && !importedHasVlmKey
      && policy != SecretImportPolicy::ClearOmittedSecrets) {
    if (sameService) {
      s.setValue(vlmApiKeyKey, localVlmKey);
    } else if (policy == SecretImportPolicy::KeepLocalServiceGroup) {
      if (hadLocalEndpoint) {
        s.setValue(vlmEndpointKey, localEndpoint);
      } else {
        s.remove(vlmEndpointKey);
      }
      if (hadLocalModel) {
        s.setValue(vlmModelKey, localModel);
      } else {
        s.remove(vlmModelKey);
      }
      s.setValue(vlmApiKeyKey, localVlmKey);
    }
  }
  if (sameService && policy != SecretImportPolicy::ClearOmittedSecrets) {
    for (auto it = otherLocalSecrets.constBegin();
         it != otherLocalSecrets.constEnd();
         ++it) {
      if (!jsonHasKeyCaseInsensitive(values, it.key())) {
        s.setValue(it.key(), it.value());
      }
    }
  }
  s.sync();
  emit changed();
  return true;
}

bool Settings::importFromFile(const QString& path,
                              QString*       error,
                              bool           preserveMissingSecrets) {
  return importFromFile(path,
                        preserveMissingSecrets
                            ? SecretImportPolicy::KeepLocalServiceGroup
                            : SecretImportPolicy::ClearOmittedSecrets,
                        error);
}

bool Settings::importFromFile(const QString&     path,
                              SecretImportPolicy policy,
                              QString*           error) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    if (error) {
      *error
          = i18n::tr("Failed to read config file: %1").arg(file.errorString());
    }
    return false;
  }
  return importFromJson(file.readAll(), policy, error);
}

QString Settings::uniquePath(const QString& directory,
                             const QString& baseName,
                             const QString& suffix) const {
  QDir dir(directory);
  if (!dir.exists()) { dir.mkpath(QStringLiteral(".")); }

  QString candidate
      = dir.filePath(QStringLiteral("%1.%2").arg(baseName, suffix));
  if (!QFileInfo::exists(candidate)) { return candidate; }
  for (int i = 1; i < 10000; ++i) {
    candidate = dir.filePath(
        QStringLiteral("%1_%2.%3").arg(baseName).arg(i).arg(suffix));
    if (!QFileInfo::exists(candidate)) { return candidate; }
  }
  return dir.filePath(QStringLiteral("%1_%2.%3")
                          .arg(baseName)
                          .arg(QDateTime::currentMSecsSinceEpoch())
                          .arg(suffix));
}

QString Settings::defaultSavePath(const QString& suffix) const {
  QString base = filenameTemplate();
  base.replace(
      QStringLiteral("%1"),
      QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss")));
  base.replace(
      QStringLiteral("%d"),
      QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd")));
  base.replace(QStringLiteral("%t"),
               QDateTime::currentDateTime().toString(QStringLiteral("HHmmss")));
  return uniquePath(saveDir(), base, suffix);
}

bool Settings::saveImage(const QString& path,
                         const QImage&  image,
                         QString*       error,
                         int            quality) {
  if (error) { error->clear(); }
  if (image.isNull()) {
    if (error) { *error = i18n::tr("Empty image"); }
    return false;
  }
  const QFileInfo info(path);
  const QString   suffix = info.suffix().toLower();
  QByteArray      format;
  if (suffix.isEmpty() || suffix == QStringLiteral("png")) {
    format = "png";
  } else if (suffix == QStringLiteral("jpg")
             || suffix == QStringLiteral("jpeg")) {
    format = "jpeg";
  } else if (suffix == QStringLiteral("webp")) {
    format = "webp";
  } else if (suffix == QStringLiteral("bmp")) {
    format = "bmp";
  } else if (suffix == QStringLiteral("tif")
             || suffix == QStringLiteral("tiff")) {
    format = "tiff";
  } else if (suffix == QStringLiteral("avif")) {
    format = "avif";
  } else {
    if (error) {
      *error = i18n::tr(
                   "Unsupported image format .%1. Please use PNG, JPEG, WebP, "
                   "BMP, TIFF, or AVIF.")
                   .arg(suffix);
    }
    return false;
  }
  const QString name = QString::fromLatin1(format.toUpper());
  const int     q    = quality >= 0 ? qBound(1, quality, 100) : -1;

  // Prefer Qt plugin for AVIF; fall back to local ffmpeg encoding if Qt AVIF
  // plugin is unavailable.
  if (format == "avif"
      && !QImageWriter::supportedImageFormats().contains("avif")) {
    const QString ffmpeg
        = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
    if (ffmpeg.isEmpty()) {
      if (error) {
        *error = i18n::tr(
            "Missing AVIF encoder (neither Qt plugin nor ffmpeg is available)");
      }
      return false;
    }
    QTemporaryFile tmpPng(QDir::tempPath()
                          + QStringLiteral("/pinpix-avif-XXXXXX.png"));
    if (!tmpPng.open() || !image.save(&tmpPng, "PNG")) {
      if (error) {
        *error = i18n::tr("Failed to prepare temporary AVIF image");
      }
      return false;
    }
    tmpPng.flush();
    QTemporaryFile tmpAvif(QDir::tempPath()
                           + QStringLiteral("/pinpix-avif-out-XXXXXX.avif"));
    if (!tmpAvif.open()) {
      if (error) {
        *error = i18n::tr("Failed to prepare temporary AVIF image");
      }
      return false;
    }
    const QString tmpAvifPath = tmpAvif.fileName();
    tmpAvif.close();
    const int crf = q >= 0 ? qBound(0, qRound((100 - q) * 0.63), 63) : 26;
    auto      runAvifEncoder
        = [&](const QStringList& args, QString* errOut) -> bool {
      QProcess proc;
      proc.start(ffmpeg, args);
      if (!proc.waitForFinished(15000)
          || proc.exitStatus() != QProcess::NormalExit
          || proc.exitCode() != 0) {
        if (errOut) {
          *errOut = QString::fromUtf8(proc.readAllStandardError()).left(200);
        }
        return false;
      }
      const QFileInfo outFi(tmpAvifPath);
      return outFi.exists() && outFi.size() > 0;
    };
    QString ffmpegErr;
    bool    encoded = runAvifEncoder({QStringLiteral("-y"),
                                      QStringLiteral("-i"),
                                      tmpPng.fileName(),
                                      QStringLiteral("-frames:v"),
                                      QStringLiteral("1"),
                                      QStringLiteral("-c:v"),
                                      QStringLiteral("libsvtav1"),
                                      QStringLiteral("-crf"),
                                      QString::number(crf),
                                      tmpAvifPath},
                                     &ffmpegErr);
    if (!encoded) {
      encoded = runAvifEncoder({QStringLiteral("-y"),
                                QStringLiteral("-i"),
                                tmpPng.fileName(),
                                QStringLiteral("-frames:v"),
                                QStringLiteral("1"),
                                QStringLiteral("-c:v"),
                                QStringLiteral("libaom-av1"),
                                QStringLiteral("-still-picture"),
                                QStringLiteral("1"),
                                QStringLiteral("-crf"),
                                QString::number(crf),
                                tmpAvifPath},
                               &ffmpegErr);
    }
    if (!encoded) {
      if (error) {
        *error = i18n::tr("Failed to write AVIF image: %1").arg(ffmpegErr);
      }
      return false;
    }
    QFile encodedFile(tmpAvifPath);
    if (!encodedFile.open(QIODevice::ReadOnly)) {
      if (error) {
        *error = i18n::tr("Failed to save file: %1 (%2)")
                     .arg(path, encodedFile.errorString());
      }
      return false;
    }
    const QByteArray avifBytes = encodedFile.readAll();
    encodedFile.close();
    if (avifBytes.isEmpty()) {
      if (error) {
        *error = i18n::tr("Failed to write AVIF image: %1")
                     .arg(QStringLiteral("empty output"));
      }
      return false;
    }
    QDir().mkpath(info.absolutePath());
    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly)
        || out.write(avifBytes) != avifBytes.size() || !out.commit()) {
      if (error) {
        *error = i18n::tr("Failed to save file: %1 (%2)")
                     .arg(path, out.errorString());
      }
      out.cancelWriting();
      return false;
    }
    SS_INFO() << "[settings] Saved AVIF via ffmpeg:" << path;
    return true;
  }

  if (!QImageWriter::supportedImageFormats().contains(format)) {
    if (error) {
      *error = i18n::tr(
                   "Missing %1 encoder; please install the corresponding Qt 6 "
                   "image format plugin")
                   .arg(name);
    }
    return false;
  }
  QImage output = image;
  // Qt 6.11 can write a valid 34-byte lossless WebP that its own reader
  // rejects. Embed the standard sRGB profile on untagged desktop images,
  // preserving existing profiles.
  if (format == "webp" && !output.colorSpace().isValid()) {
    output.setColorSpace(QColorSpace::SRgb);
  }
  if ((format == "jpeg" || format == "bmp") && image.hasAlphaChannel()) {
    output = QImage(image.size(), QImage::Format_RGB32);
    if (output.isNull()) {
      if (error) {
        *error = i18n::tr("Out of memory; cannot generate %1 image").arg(name);
      }
      return false;
    }
    output.fill(Qt::white);
    QPainter painter(&output);
    painter.drawImage(output.rect(), image, image.rect());
  }
  QDir().mkpath(info.absolutePath());
  QSaveFile file(path);
  if (!file.open(QIODevice::WriteOnly)) {
    if (error) {
      *error = i18n::tr("Failed to open file: %1 (%2)")
                   .arg(path, file.errorString());
    }
    return false;
  }
  QImageWriter writer(&file, format);
  if (format == "jpeg") {
    writer.setQuality(q >= 0 ? q : 95);
  } else if (format == "webp") {
    writer.setQuality(q >= 0 ? q : 100);
  } else if (q >= 0 && (format == "avif" || format == "png")) {
    writer.setQuality(q);
  }
  if (!writer.write(output)) {
    if (error) {
      *error = i18n::tr("Failed to write %1 image: %2 (%3)")
                   .arg(name, path, writer.errorString());
    }
    file.cancelWriting();
    return false;
  }
  if (!file.commit()) {
    if (error) {
      *error = i18n::tr("Failed to save file: %1 (%2)")
                   .arg(path, file.errorString());
    }
    return false;
  }
  SS_INFO() << "[settings] Saved" << path;
  return true;
}

}  // namespace pinpix
