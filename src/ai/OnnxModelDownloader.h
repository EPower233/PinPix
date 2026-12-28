// Generic asynchronous ONNX model downloader with mirror failover, atomic
// writes, and SHA-256 verification.
#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

class QNetworkAccessManager;
class QNetworkReply;

namespace pinpix {

struct OnnxModelFileSpec {
  QString filename;  ///< Target filename within the download directory.
  qint64  expectedBytes = 0;
  QString sha256Hex;  ///< Expected lowercase hex SHA-256 digest; empty skips
                      ///< hash verification.
  QStringList urls;   ///< Candidate mirror URLs tried in priority order.
};

class OnnxModelDownloader : public QObject {
  Q_OBJECT

public:
  explicit OnnxModelDownloader(QObject* parent = nullptr);
  ~OnnxModelDownloader() override;

  void startDownload(const QString&                    targetDir,
                     const QVector<OnnxModelFileSpec>& files,
                     const QString&                    displayName
                     = QStringLiteral("Offline model"));
  void cancel();
  bool isRunning() const { return m_running; }

  /// Verifies that all manifest files exist and match size (and SHA-256 when
  /// verifyHash is true).
  static bool verifyManifest(const QString&                    dirPath,
                             const QVector<OnnxModelFileSpec>& files,
                             bool         verifyHash   = false,
                             QStringList* missingOrBad = nullptr);

  /// Computes SHA-256 with a (path, size, mtime) cache for fast status probes.
  static QString cachedSha256(const QString& filePath);

  /// Removes only verified manifest files and .part files tracked in
  /// .pinpix-downloads.json. Never deletes symlinks, unverified same-name
  /// files, or untracked .part files.
  static int removeManagedFiles(const QString&                    dirPath,
                                const QVector<OnnxModelFileSpec>& files);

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

  QNetworkAccessManager*     m_nam   = nullptr;
  QNetworkReply*             m_reply = nullptr;
  QVector<OnnxModelFileSpec> m_files;
  QString                    m_targetDir;
  QString                    m_displayName;
  QString                    m_activePartName;
  QString                    m_activePartPath;
  int                        m_fileIndex      = 0;
  int                        m_mirrorIndex    = 0;
  qint64                     m_completedBytes = 0;
  qint64                     m_totalBytes     = 0;
  bool                       m_running        = false;
  bool                       m_cancelled      = false;
};

}  // namespace pinpix
