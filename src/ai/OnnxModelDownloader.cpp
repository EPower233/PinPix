#include "ai/OnnxModelDownloader.h"

#include "ai/OnnxRuntimeLoader.h"
#include "i18n/I18n.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSaveFile>
#include <QSet>
#include <QUrl>
#include <QUuid>

#include <cstdio>
#include <memory>

namespace pinpix {

namespace {
constexpr const char* kDownloadMarkerName = ".pinpix-downloads.json";

struct ShaCacheEntry {
  qint64  size    = -1;
  qint64  mtimeMs = -1;
  QString sha256;
};

QMutex                        g_downloaderShaMutex;
QHash<QString, ShaCacheEntry> g_downloaderShaCache;

QSet<QString> readTrackedParts(const QDir& dir) {
  QSet<QString>   tracked;
  const QString   markerPath = dir.filePath(QLatin1String(kDownloadMarkerName));
  const QFileInfo markerFi(markerPath);
  if (!markerFi.exists() || markerFi.isSymLink() || !markerFi.isFile()) {
    return tracked;
  }
  QFile f(markerPath);
  if (!f.open(QIODevice::ReadOnly)) { return tracked; }
  const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
  if (!doc.isObject()) { return tracked; }
  const QJsonArray arr = doc.object().value(QStringLiteral("parts")).toArray();
  for (const QJsonValue& v : arr) {
    const QString name = v.toString();
    if (!name.isEmpty() && name == QFileInfo(name).fileName()
        && !name.contains(QLatin1Char('/')) && !name.contains(QLatin1Char('\\'))
        && name.endsWith(QLatin1String(".part"))) {
      tracked.insert(name);
    }
  }
  return tracked;
}

void writeTrackedParts(const QDir& dir, const QSet<QString>& parts) {
  const QString   markerPath = dir.filePath(QLatin1String(kDownloadMarkerName));
  const QFileInfo markerFi(markerPath);
  if (markerFi.exists() && (markerFi.isSymLink() || !markerFi.isFile())) {
    return;
  }
  if (parts.isEmpty()) {
    if (markerFi.exists()) { QFile::remove(markerPath); }
    return;
  }
  QJsonArray arr;
  for (const QString& p : parts) { arr.append(p); }
  QJsonObject obj;
  obj.insert(QStringLiteral("parts"), arr);
  QSaveFile sf(markerPath);
  if (sf.open(QIODevice::WriteOnly)) {
    sf.write(QJsonDocument(obj).toJson(QJsonDocument::Compact));
    sf.commit();
  }
}

void trackPartFile(const QString& dirPath, const QString& partFileName) {
  QDir          dir(dirPath);
  QSet<QString> parts = readTrackedParts(dir);
  parts.insert(partFileName);
  writeTrackedParts(dir, parts);
}

void untrackPartFile(const QString& dirPath, const QString& partFileName) {
  QDir          dir(dirPath);
  QSet<QString> parts = readTrackedParts(dir);
  if (parts.remove(partFileName)) { writeTrackedParts(dir, parts); }
}
}  // namespace

QString OnnxModelDownloader::cachedSha256(const QString& filePath) {
  const QFileInfo fi(filePath);
  if (!fi.exists() || fi.isSymLink() || !fi.isFile()) { return {}; }
  const qint64 sz    = fi.size();
  const qint64 mtime = fi.lastModified().toMSecsSinceEpoch();
  {
    QMutexLocker lock(&g_downloaderShaMutex);
    const auto   it = g_downloaderShaCache.constFind(filePath);
    if (it != g_downloaderShaCache.constEnd() && it->size == sz
        && it->mtimeMs == mtime) {
      return it->sha256;
    }
  }
  const QString sha = ort::Runtime::sha256OfFile(filePath);
  {
    QMutexLocker lock(&g_downloaderShaMutex);
    g_downloaderShaCache.insert(filePath, {sz, mtime, sha});
  }
  return sha;
}

OnnxModelDownloader::OnnxModelDownloader(QObject* parent)
    : QObject(parent), m_nam(new QNetworkAccessManager(this)) {}

OnnxModelDownloader::~OnnxModelDownloader() {
  m_cancelled = true;
  cleanupReply();
  cleanupActivePart();
  m_running = false;
}

bool OnnxModelDownloader::verifyManifest(
    const QString&                    dirPath,
    const QVector<OnnxModelFileSpec>& files,
    bool                              verifyHash,
    QStringList*                      missingOrBad) {
  QStringList bad;
  QDir        dir(dirPath);
  if (!dir.exists()) {
    for (const auto& f : files) { bad << f.filename; }
    if (missingOrBad) { *missingOrBad = bad; }
    return false;
  }
  for (const auto& spec : files) {
    const QString   p = dir.filePath(spec.filename);
    const QFileInfo fi(p);
    if (!fi.exists() || fi.isSymLink() || !fi.isFile() || fi.size() <= 0) {
      bad << spec.filename;
      continue;
    }
    if (spec.expectedBytes > 0 && fi.size() != spec.expectedBytes) {
      bad << (spec.filename + i18n::tr(" (file size mismatch)"));
      continue;
    }
    if (verifyHash && !spec.sha256Hex.isEmpty()
        && cachedSha256(p) != spec.sha256Hex) {
      bad << (spec.filename + i18n::tr(" (SHA-256 verification failed)"));
    }
  }
  if (missingOrBad) { *missingOrBad = bad; }
  return bad.isEmpty();
}

int OnnxModelDownloader::removeManagedFiles(
    const QString&                    dirPath,
    const QVector<OnnxModelFileSpec>& files) {
  if (dirPath.isEmpty()) { return 0; }
  QDir dir(dirPath);
  if (!dir.exists()) { return 0; }

  QSet<QString> trackedParts = readTrackedParts(dir);
  bool          markerDirty  = false;
  int           removed      = 0;
  for (const auto& spec : files) {
    const QString name = QFileInfo(spec.filename).fileName();
    if (name.isEmpty() || name != spec.filename) { continue; }
    const QString   path = dir.filePath(name);
    const QFileInfo fi(path);
    if (fi.exists() && !fi.isSymLink() && fi.isFile()) {
      const bool sizeOk
          = (spec.expectedBytes <= 0 || fi.size() == spec.expectedBytes);
      const bool hashOk
          = spec.sha256Hex.isEmpty() || cachedSha256(path) == spec.sha256Hex;
      if (sizeOk && hashOk && QFile::remove(path)) { ++removed; }
    }
  }
  const QStringList trackedList = trackedParts.values();
  for (const QString& partName : trackedList) {
    const QString   partPath = dir.filePath(partName);
    const QFileInfo partFi(partPath);
    if (partFi.exists() && !partFi.isSymLink() && partFi.isFile()) {
      if (QFile::remove(partPath)) {
        ++removed;
        trackedParts.remove(partName);
        markerDirty = true;
      }
    } else if (!partFi.exists() && !partFi.isSymLink()) {
      trackedParts.remove(partName);
      markerDirty = true;
    }
  }
  if (markerDirty) { writeTrackedParts(dir, trackedParts); }
  return removed;
}

void OnnxModelDownloader::startDownload(const QString& targetDir,
                                        const QVector<OnnxModelFileSpec>& files,
                                        const QString& displayName) {
  if (m_running) { return; }
  m_targetDir   = targetDir;
  m_files       = files;
  m_displayName = displayName;
  QDir().mkpath(m_targetDir);
  m_fileIndex      = 0;
  m_mirrorIndex    = 0;
  m_completedBytes = 0;
  m_totalBytes     = 0;
  for (const auto& f : m_files) {
    m_totalBytes += qMax<qint64>(1, f.expectedBytes);
  }
  m_running   = true;
  m_cancelled = false;
  downloadNextFile();
}

void OnnxModelDownloader::cancel() {
  const bool wasRunning = m_running;
  m_cancelled           = true;
  cleanupReply();
  cleanupActivePart();
  m_running = false;
  if (wasRunning) { emit finished(false, i18n::tr("Download cancelled")); }
}

void OnnxModelDownloader::cleanupActivePart() {
  if (!m_activePartPath.isEmpty()) {
    QFile::remove(m_activePartPath);
    if (!m_targetDir.isEmpty() && !m_activePartName.isEmpty()) {
      untrackPartFile(m_targetDir, m_activePartName);
    }
    m_activePartName.clear();
    m_activePartPath.clear();
  }
}

void OnnxModelDownloader::cleanupReply() {
  if (!m_reply) { return; }
  m_reply->disconnect(this);
  if (m_reply->isRunning()) { m_reply->abort(); }
  m_reply->deleteLater();
  m_reply = nullptr;
}

void OnnxModelDownloader::downloadNextFile() {
  if (m_cancelled) {
    m_running = false;
    emit finished(false, i18n::tr("Download cancelled"));
    return;
  }
  while (m_fileIndex < m_files.size()) {
    const auto&     spec      = m_files.at(m_fileIndex);
    const QString   finalPath = QDir(m_targetDir).filePath(spec.filename);
    const QFileInfo fi(finalPath);
    const bool      sizeOk
        = fi.exists() && !fi.isSymLink() && fi.isFile() && fi.size() > 0
          && (spec.expectedBytes <= 0 || fi.size() == spec.expectedBytes);
    const bool hashOk
        = sizeOk
          && (spec.sha256Hex.isEmpty()
              || ort::Runtime::sha256OfFile(finalPath) == spec.sha256Hex);
    if (sizeOk && hashOk) {
      m_completedBytes += qMax<qint64>(1, spec.expectedBytes);
      emit progressChanged(m_completedBytes, m_totalBytes, spec.filename);
      ++m_fileIndex;
      continue;
    }
    m_mirrorIndex = 0;
    tryMirror(0);
    return;
  }

  m_running = false;
  emit progressChanged(m_totalBytes,
                       m_totalBytes,
                       i18n::tr("Verification complete"));
  emit finished(true,
                i18n::tr("%1 ready (%2)").arg(m_displayName, m_targetDir));
}

void OnnxModelDownloader::tryMirror(int mirrorIndex) {
  const auto& spec = m_files.at(m_fileIndex);
  if (mirrorIndex >= spec.urls.size()) {
    m_running = false;
    emit finished(false,
                  i18n::tr("Failed to download %1: all mirrors unreachable or "
                           "verification failed")
                      .arg(spec.filename));
    return;
  }
  m_mirrorIndex           = mirrorIndex;
  const QString finalPath = QDir(m_targetDir).filePath(spec.filename);
  if (QFileInfo(finalPath).isSymLink()) {
    cleanupReply();
    m_running = false;
    emit finished(false,
                  i18n::tr("Refused to overwrite symbolic link model file: %1")
                      .arg(finalPath));
    return;
  }
  // Allocate a unique per-attempt temp file exclusively (O_CREAT | O_EXCL via
  // QIODevice::NewOnly) so pre-existing unmanaged .part files in custom model
  // directories are never overwritten or deleted.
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
    cleanupReply();
    m_running = false;
    emit finished(false,
                  i18n::tr("Failed to write temporary file: %1").arg(partPath));
    return;
  }
  trackPartFile(m_targetDir, partName);
  m_activePartName = partName;
  m_activePartPath = partPath;

  QNetworkRequest req(QUrl(spec.urls.at(mirrorIndex)));
  req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                   QNetworkRequest::NoLessSafeRedirectPolicy);
  req.setHeader(QNetworkRequest::UserAgentHeader,
                QStringLiteral("PinPix/1.0.0"));
  req.setTransferTimeout(120000);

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
  connect(
      m_reply,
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
          untrackPartFile(m_targetDir, partName);
          m_running = false;
          emit finished(false, i18n::tr("Download cancelled"));
          return;
        }
        const QString   finalPath = QDir(m_targetDir).filePath(spec.filename);
        const QFileInfo fi(partPath);
        const bool      sizeOk
            = fi.exists() && fi.size() > 0
              && (spec.expectedBytes <= 0 || fi.size() == spec.expectedBytes);
        const bool hashOk
            = spec.sha256Hex.isEmpty()
              || ort::Runtime::sha256OfFile(partPath) == spec.sha256Hex;
        if (netOk && sizeOk && hashOk && !QFileInfo(finalPath).isSymLink()) {
          const QByteArray src = QFile::encodeName(partPath);
          const QByteArray dst = QFile::encodeName(finalPath);
          if (std::rename(src.constData(), dst.constData()) == 0) {
            untrackPartFile(m_targetDir, partName);
            m_completedBytes += qMax<qint64>(1, spec.expectedBytes);
            ++m_fileIndex;
            downloadNextFile();
            return;
          }
        }
        QFile::remove(partPath);
        untrackPartFile(m_targetDir, partName);
        tryMirror(m_mirrorIndex + 1);
      });
}

}  // namespace pinpix
