#include "record/GifEncoder.h"

#include "i18n/I18n.h"
#include "util/Log.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QSysInfo>
#include <QTemporaryFile>
#include <QThread>

#ifdef Q_OS_WIN
#include <QtCore/qt_windows.h>
#else
#include <grp.h>
#include <pwd.h>
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>
#include <cerrno>
#include <cstdio>
#include <cstring>
#endif

namespace pinpix {

namespace {
constexpr int kWriteTimeoutMs  = 5000;
constexpr int kFinishTimeoutMs = 60000;
// GIF palette quantization is significantly slower than H.264 on high-res or
// long clips.
constexpr int kTranscodeTimeoutMs = 600000;

#ifdef Q_OS_WIN
// Use per-user LocalAppData. Never follow junctions under that directory.
bool privateRecordingDirectory(bool create, QString* detail = nullptr) {
  QString path = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
  if (path.isEmpty() || !QDir::isAbsolutePath(path)) { return false; }
  for (const auto& part : {QStringLiteral("PinPix"), QStringLiteral("recording")}) {
    path = QDir(path).filePath(part);
    if (create && !QFileInfo::exists(path)) { QDir().mkdir(path); }
    const auto native = QDir::toNativeSeparators(path).toStdWString();
    const DWORD flags = GetFileAttributesW(native.c_str());
    if (flags == INVALID_FILE_ATTRIBUTES || !(flags & FILE_ATTRIBUTE_DIRECTORY)
        || (flags & FILE_ATTRIBUTE_REPARSE_POINT)) {
      if (detail) {
        *detail = i18n::tr("Cannot safely use recording cache directory: %1")
                      .arg(path);
      }
      return false;
    }
  }
  return true;
}

bool recordingProcessExited(const QString& id) {
  bool ok = false;
  const DWORD pid = id.toUInt(&ok);
  if (!ok || !pid) { return false; }
  HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, pid);
  if (!process) { return GetLastError() == ERROR_INVALID_PARAMETER; }
  const DWORD state = WaitForSingleObject(process, 0);
  CloseHandle(process);
  return state == WAIT_OBJECT_0;
}

QString windowsMediaTool(const QString& fileName) {
  const QString local = QDir(QCoreApplication::applicationDirPath()).filePath(fileName);
  if (QFileInfo(local).isFile()) { return local; }
  return QStandardPaths::findExecutable(fileName);
}
#else
// Returns true if dirGid is the user's private primary group (UPG, common under
// umask 0002).
bool isUserPrivateGroup(gid_t dirGid, uid_t uid) {
  struct passwd* pw = ::getpwuid(uid);
  if (!pw || dirGid != pw->pw_gid || !pw->pw_name || !*pw->pw_name) {
    return false;
  }
  struct group* gr = ::getgrgid(dirGid);
  if (!gr || !gr->gr_name || std::strcmp(gr->gr_name, pw->pw_name) != 0) {
    return false;
  }
  if (gr->gr_mem) {
    for (char** member = gr->gr_mem; *member; ++member) {
      if (std::strcmp(*member, pw->pw_name) != 0) { return false; }
    }
  }
  return true;
}

// Validate each path component to prevent symlink traversal when writing or
// cleaning files. Never alter parent directory permissions; only tighten the
// leaf recording directory to 0700.
bool privateRecordingDirectory(bool create, QString* detail = nullptr) {
  const uid_t   euid = ::geteuid();
  const QString home = QDir::homePath();
  struct stat   homeInfo{};
  const bool    homePrivate
      = ::stat(QFile::encodeName(home).constData(), &homeInfo) == 0
        && S_ISDIR(homeInfo.st_mode) && homeInfo.st_uid == euid
        && (homeInfo.st_mode & 0077) == 0;

  QString path = home;
  for (const auto& component : {QStringLiteral(".cache"),
                                QStringLiteral("pinpix"),
                                QStringLiteral("recording")}) {
    path += QLatin1Char('/') + component;
    const auto native = QFile::encodeName(path);
    const bool isLeaf = (component == QLatin1String("recording"));
    if (create && ::mkdir(native.constData(), 0700) != 0 && errno != EEXIST) {
      if (detail) {
        *detail = i18n::tr("Failed to create recording cache directory %1 (%2)")
                      .arg(path, QString::fromLocal8Bit(std::strerror(errno)));
      }
      return false;
    }
    struct stat info{};
    if (::lstat(native.constData(), &info) != 0) {
      if (detail) {
        *detail = i18n::tr("Cannot access recording cache directory %1 (%2)")
                      .arg(path, QString::fromLocal8Bit(std::strerror(errno)));
      }
      return false;
    }
    if (S_ISLNK(info.st_mode) || !S_ISDIR(info.st_mode)) {
      if (detail) {
        *detail = i18n::tr(
                      "Recording cache path %1 is not a regular directory "
                      "(symlinks and files are rejected)")
                      .arg(path);
      }
      return false;
    }
    if (info.st_uid != euid) {
      if (detail) {
        *detail = i18n::tr(
                      "Recording cache directory %1 is not owned by the "
                      "current user")
                      .arg(path);
      }
      return false;
    }
    if (info.st_mode & 0002) {
      if (detail) {
        *detail
            = i18n::tr(
                  "Recording cache directory %1 is world-writable (mode 0%2)")
                  .arg(path, QString::number(info.st_mode & 0777, 8));
      }
      return false;
    }
    if (!isLeaf) {
      // Under default umask 0002, ~/.cache and ~/.cache/pinpix are often 0775.
      // Allow group-writable parents if $HOME is 0700 or the group is the
      // user's UPG.
      if ((info.st_mode & 0020) && !homePrivate
          && !isUserPrivateGroup(info.st_gid, euid)) {
        if (detail) {
          *detail = i18n::tr(
                        "Recording cache directory %1 is writable by a shared "
                        "group (mode 0%2)")
                        .arg(path, QString::number(info.st_mode & 0777, 8));
        }
        return false;
      }
    } else if ((info.st_mode & 0077) != 0) {
      // Older versions may have created the leaf directory as 0755/0775;
      // tighten only the leaf.
      if (!create || ::chmod(native.constData(), 0700) != 0) {
        if (detail) {
          *detail = i18n::tr(
                        "Recording cache directory %1 has overly permissive "
                        "mode (0%2) and cannot be tightened to 0700")
                        .arg(path, QString::number(info.st_mode & 0777, 8));
        }
        return false;
      }
    }
  }
  return true;
}

#endif
bool fail(QString* error, const QString& message) {
  if (error) { *error = message; }
  return false;
}

int encoderThreads() {
  return qBound(2, QThread::idealThreadCount() / 2, 4);
}

QStringList videoEncoders() {
  const QString bin = GifEncoder::ffmpegPath();
  if (bin.isEmpty()) { return {}; }
  static QMutex      cacheMutex;
  static QString     cachedBin;
  static QStringList cachedEncoders;
  {
    QMutexLocker lock(&cacheMutex);
    if (cachedBin == bin && !cachedEncoders.isEmpty()) {
      return cachedEncoders;
    }
  }
  QProcess process;
  process.start(bin,
                {QStringLiteral("-hide_banner"), QStringLiteral("-encoders")});
  if (!process.waitForFinished(5000)
      || process.exitStatus() != QProcess::NormalExit
      || process.exitCode() != 0) {
    process.kill();
    process.waitForFinished(1000);
    return {};
  }
  QStringList encoders;
  for (const QByteArray& line : process.readAllStandardOutput().split('\n')) {
    const auto fields = line.simplified().split(' ');
    if (fields.size() >= 2 && fields.first().startsWith('V')) {
      encoders.append(QString::fromLatin1(fields.at(1)));
    }
  }
  if (!encoders.isEmpty()) {
    QMutexLocker lock(&cacheMutex);
    cachedBin      = bin;
    cachedEncoders = encoders;
  }
  return encoders;
}

QString missingMp4Encoder() {
  return i18n::tr(
      "System ffmpeg has no usable MP4 encoder (libx264 or libaom-av1). Use "
      "lossless recording and export as GIF or animated WebP.");
}

QStringList mp4Options(int quality = 2) {
  const QString encoder = GifEncoder::mp4Encoder();
  if (encoder.isEmpty()) { return {}; }
  const QString threads = QString::number(encoderThreads());
  QStringList   args{QStringLiteral("-vf"),
                     QStringLiteral("pad=ceil(iw/2)*2:ceil(ih/2)*2"),
                     QStringLiteral("-c:v"),
                     encoder};
  if (encoder == QLatin1String("libx264")) {
    const int crf = quality <= 0   ? 28
                    : quality == 1 ? 23
                    : quality >= 3 ? 14
                                   : 18;
    args << QStringLiteral("-preset") << QStringLiteral("veryfast")
         << QStringLiteral("-crf") << QString::number(crf)
         << QStringLiteral("-threads") << threads;
  } else {
    const int crf = quality <= 0   ? 38
                    : quality == 1 ? 32
                    : quality >= 3 ? 20
                                   : 28;
    args << QStringLiteral("-usage") << QStringLiteral("realtime")
         << QStringLiteral("-cpu-used") << QStringLiteral("8")
         << QStringLiteral("-row-mt") << QStringLiteral("1")
         << QStringLiteral("-threads") << threads << QStringLiteral("-crf")
         << QString::number(crf) << QStringLiteral("-b:v")
         << QStringLiteral("0");
  }
  args << QStringLiteral("-pix_fmt") << QStringLiteral("yuv420p")
       << QStringLiteral("-movflags") << QStringLiteral("+faststart")
       << QStringLiteral("-f") << QStringLiteral("mp4");
  return args;
}

QString ffprobePath() {
#ifdef Q_OS_WIN
  return windowsMediaTool(QStringLiteral("ffprobe.exe"));
#else
  return QStandardPaths::findExecutable(QStringLiteral("ffprobe"));
#endif
}
}  // namespace

GifEncoder::GifEncoder() = default;

GifEncoder::~GifEncoder() {
  abort();
}

QString GifEncoder::ffmpegPath() {
#ifdef Q_OS_WIN
  return windowsMediaTool(QStringLiteral("ffmpeg.exe"));
#else
  return QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
#endif
}

bool GifEncoder::ffmpegAvailable() {
  return !ffmpegPath().isEmpty();
}

QString GifEncoder::mp4Encoder() {
  const auto encoders = videoEncoders();
  if (encoders.contains(QStringLiteral("libx264"))) {
    return QStringLiteral("libx264");
  }
  if (encoders.contains(QStringLiteral("libaom-av1"))) {
    return QStringLiteral("libaom-av1");
  }
  return {};
}

QStringList GifEncoder::rawInputArgs(const QSize&   size,
                                     int            fps,
                                     const QString& intermediatePath) {
  return rawInputArgs(size, fps, intermediatePath, true);
}

QStringList GifEncoder::rawInputArgs(const QSize&   size,
                                     int            fps,
                                     const QString& intermediatePath,
                                     bool           lossless) {
  // Read raw BGRA frames from stdin into lossless FFV1 or direct MP4.
  QStringList args{QStringLiteral("-hide_banner"),
                   QStringLiteral("-loglevel"),
                   QStringLiteral("error"),
                   QStringLiteral("-f"),
                   QStringLiteral("rawvideo"),
                   QStringLiteral("-pixel_format"),
                   QStringLiteral("bgra"),
                   QStringLiteral("-video_size"),
                   QStringLiteral("%1x%2").arg(size.width()).arg(size.height()),
                   QStringLiteral("-framerate"),
                   QString::number(qMax(1, fps)),
                   QStringLiteral("-i"),
                   QStringLiteral("-")};
  if (lossless) {
    // Slice-based threading (2..4 threads), bgr0 (opaque desktop), and coder 0
    // cut 1080p encoding time and temp size by ~45% and peak RSS by ~24%.
    args << QStringLiteral("-threads") << QString::number(encoderThreads())
         << QStringLiteral("-thread_type") << QStringLiteral("slice")
         << QStringLiteral("-c:v") << QStringLiteral("ffv1")
         << QStringLiteral("-level") << QStringLiteral("3")
         << QStringLiteral("-slices") << QStringLiteral("4")
         << QStringLiteral("-coder") << QStringLiteral("0")
         << QStringLiteral("-pix_fmt") << QStringLiteral("bgr0");
  } else {
    const auto options = mp4Options();
    if (options.isEmpty()) { return {}; }
    args << options;
  }
  args << QStringLiteral("-y") << intermediatePath;
  return args;
}

QStringList GifEncoder::gifEncodeArgs(const QString& intermediatePath,
                                      const QString& gifPath,
                                      int            fps) {
  // dither=none avoids per-pixel noise that defeats GIF inter-frame delta
  // compression
  // (~22% smaller on typical desktop captures); ffmpeg enables
  // offsetting/transdiff by default.
  const QString filter
      = QStringLiteral(
            "fps=%1,split[s0][s1];[s0]palettegen=stats_mode=diff[p];"
            "[s1][p]paletteuse=dither=none")
            .arg(qMax(1, fps));
  return {QStringLiteral("-hide_banner"),
          QStringLiteral("-loglevel"),
          QStringLiteral("error"),
          QStringLiteral("-i"),
          intermediatePath,
          QStringLiteral("-vf"),
          filter,
          QStringLiteral("-loop"),
          QStringLiteral("0"),
          QStringLiteral("-y"),
          gifPath};
}

QStringList GifEncoder::webpEncodeArgs(const QString& intermediatePath,
                                       const QString& path,
                                       int            fps) {
  return {QStringLiteral("-hide_banner"),
          QStringLiteral("-loglevel"),
          QStringLiteral("error"),
          QStringLiteral("-i"),
          intermediatePath,
          QStringLiteral("-vf"),
          QStringLiteral("fps=%1").arg(qMax(1, fps)),
          QStringLiteral("-c:v"),
          QStringLiteral("libwebp_anim"),
          QStringLiteral("-pix_fmt"),
          QStringLiteral("bgra"),
          QStringLiteral("-lossless"),
          QStringLiteral("1"),
          QStringLiteral("-compression_level"),
          QStringLiteral("3"),
          QStringLiteral("-loop"),
          QStringLiteral("0"),
          QStringLiteral("-y"),
          path};
}

QStringList GifEncoder::mp4EncodeArgs(const QString& intermediatePath,
                                      const QString& mp4Path,
                                      int            fps) {
  QStringList args{QStringLiteral("-hide_banner"),
                   QStringLiteral("-loglevel"),
                   QStringLiteral("error"),
                   QStringLiteral("-threads"),
                   QString::number(encoderThreads()),
                   QStringLiteral("-i"),
                   intermediatePath};
  const auto  options = mp4Options();
  if (options.isEmpty()) { return {}; }
  args << options << QStringLiteral("-r") << QString::number(qMax(1, fps))
       << QStringLiteral("-y") << mp4Path;
  return args;
}

QString GifEncoder::intermediateDirectory() {
#ifdef Q_OS_WIN
  const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
  return base.isEmpty() ? QString() : QDir(base).filePath(QStringLiteral("PinPix/recording"));
#else
  // NOTE: Do not use QStandardPaths::CacheLocation, which varies with app/org
  // names. Keep a fixed path matching the portal restore token location so
  // cleanup is predictable.
  return QDir::homePath() + QStringLiteral("/.cache/pinpix/recording");
#endif
}

int GifEncoder::cleanStaleIntermediates() {
#ifdef Q_OS_WIN
  // Preserve orphaned files for explicit recovery or removal by the user.
  return 0;
#else
  if (!privateRecordingDirectory(false)) { return 0; }
  const QDir dir(intermediateDirectory());
  // Also matches legacy files without a random suffix; Linux PIDs are strictly
  // below 2^22.
  static const QRegularExpression pattern(QStringLiteral(
      R"(\Apinpix-record-([1-9][0-9]{0,6})(?:-[A-Za-z0-9]{6})?\.(?:mkv|mp4)\z)"));
  int                             removed = 0;
  const auto files = dir.entryList(QDir::Files | QDir::NoSymLinks);
  for (const QString& name : files) {
    const auto match = pattern.match(name);
    if (!match.hasMatch()) { continue; }
    const int pid = match.captured(1).toInt();
    if (pid <= 0 || pid >= (1 << 22) || ::kill(pid, 0) == 0 || errno != ESRCH) {
      continue;
    }
    const QString path = dir.filePath(name);
    struct stat   info{};
    if (::lstat(QFile::encodeName(path).constData(), &info) != 0
        || !S_ISREG(info.st_mode) || info.st_uid != ::geteuid()
        || info.st_nlink != 1) {
      continue;
    }
    if (QFile::remove(path)) {
      removeRecoverySidecar(path);
      ++removed;
      SS_INFO() << "[record] Removed stale intermediate file" << path;
    }
  }
  return removed;
#endif
}

QString GifEncoder::recoverySidecarPath(const QString& intermediatePath) {
  return intermediatePath.isEmpty()
             ? QString()
             : (intermediatePath + QStringLiteral(".recovery.json"));
}

bool GifEncoder::writeRecoverySidecar(const QString& intermediatePath,
                                      int            fps,
                                      const QSize&   size,
                                      const QString& audioPath) {
  if (intermediatePath.isEmpty()) { return false; }
  QJsonObject obj;
  obj.insert(QStringLiteral("fps"), qMax(1, fps));
  obj.insert(QStringLiteral("width"), size.width());
  obj.insert(QStringLiteral("height"), size.height());
  obj.insert(QStringLiteral("audioPath"), audioPath);
  obj.insert(QStringLiteral("createdMs"), QDateTime::currentMSecsSinceEpoch());
  QFile file(recoverySidecarPath(intermediatePath));
  if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) { return false; }
  file.write(QJsonDocument(obj).toJson(QJsonDocument::Compact));
  return true;
}

void GifEncoder::removeRecoverySidecar(const QString& intermediatePath) {
  const QString sidecar = recoverySidecarPath(intermediatePath);
  if (!sidecar.isEmpty()) { QFile::remove(sidecar); }
}

bool GifEncoder::probeRecoverableMedia(const QString& path,
                                       QSize*         sizeOut,
                                       QString*       reasonOut) {
  const QFileInfo fi(path);
  if (!fi.exists() || !fi.isFile() || fi.size() <= 0) {
    if (reasonOut) {
      *reasonOut = i18n::tr("Recording cache file is empty (0 bytes)");
    }
    return false;
  }

  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    if (reasonOut) {
      *reasonOut = i18n::tr("Cannot open recording cache file: %1")
                       .arg(file.errorString());
    }
    return false;
  }
  const QByteArray header = file.read(16);
  file.close();
  const bool isMkv = path.endsWith(QLatin1String(".mkv"), Qt::CaseInsensitive);
  const bool isMp4 = wantsMp4(path);
  if (isMkv) {
    // Matroska / WebM EBML header magic bytes: 1A 45 DF A3
    if (header.size() < 4 || uchar(header[0]) != 0x1Au
        || uchar(header[1]) != 0x45u || uchar(header[2]) != 0xDFu
        || uchar(header[3]) != 0xA3u) {
      if (reasonOut) {
        *reasonOut
            = i18n::tr("Corrupted Matroska container header (invalid EBML)");
      }
      return false;
    }
  } else if (isMp4) {
    if (header.size() < 12 || header.mid(4, 4) != QByteArrayLiteral("ftyp")) {
      if (reasonOut) {
        *reasonOut = i18n::tr("Corrupted MP4 container header (missing ftyp)");
      }
      return false;
    }
  }

  const QSize probed = probeVideoSize(path);
  if (probed.isValid() && sizeOut) { *sizeOut = probed; }

  // Do not reject solely on duration == 0: interrupted Matroska files often
  // omit container duration yet still contain decodable frames. Instead verify
  // that at least one video frame decodes cleanly.
  if (ffmpegAvailable()) {
    const QImage frame = extractPreviewFrame(path, 0, QSize(64, 64));
    if (frame.isNull()) {
      if (reasonOut) {
        *reasonOut
            = i18n::tr("Recording cache contains no decodable video frames");
      }
      return false;
    }
    if (sizeOut && !sizeOut->isValid()) { *sizeOut = frame.size(); }
  } else if (!probed.isValid()) {
    if (reasonOut) {
      *reasonOut = i18n::tr("Unable to verify video stream dimensions");
    }
    return false;
  }

  if (reasonOut) { reasonOut->clear(); }
  return true;
}

bool GifEncoder::isManagedAudioFile(const QString& path) {
#ifdef Q_OS_WIN
  // Windows capture never creates audio files. Ignore paths in old sidecars.
  Q_UNUSED(path)
  return false;
#else
  if (path.isEmpty() || !privateRecordingDirectory(false)) { return false; }
  const QFileInfo fi(path);
  if (fi.isSymLink() || !fi.exists()) { return false; }
  static const QRegularExpression audioPattern(
      QStringLiteral(R"(\Apinpix-audio-[1-9][0-9]{0,6}\.wav\z)"));
  if (!audioPattern.match(fi.fileName()).hasMatch()) { return false; }
  const QString expectedDir = QDir(intermediateDirectory()).canonicalPath();
  const QString actualDir   = fi.dir().canonicalPath();
  if (expectedDir.isEmpty() || actualDir != expectedDir) { return false; }
  struct stat      st{};
  const QByteArray native = QFile::encodeName(path);
  if (::lstat(native.constData(), &st) != 0) { return false; }
  return S_ISREG(st.st_mode) && !S_ISLNK(st.st_mode) && st.st_uid == ::geteuid()
         && st.st_nlink == 1;
#endif
}

QVector<RecoverableRecording> GifEncoder::findRecoverableRecordings() {
  QVector<RecoverableRecording> out;
#ifdef Q_OS_WIN
  if (!ffmpegAvailable()) { return out; }
#endif
  if (!privateRecordingDirectory(false)) { return out; }
  const QDir                      dir(intermediateDirectory());
  static const QRegularExpression pattern(QStringLiteral(
      R"(\Apinpix-record-([1-9][0-9]{0,9})(?:-[A-Za-z0-9]{6})?\.(?:mkv|mp4)\z)"));
  const auto files = dir.entryList(QDir::Files | QDir::NoSymLinks, QDir::Time);
  for (const QString& name : files) {
    const auto match = pattern.match(name);
    if (!match.hasMatch()) { continue; }
#ifdef Q_OS_WIN
    if (!recordingProcessExited(match.captured(1))) { continue; }
#else
    const int pid = match.captured(1).toInt();
    if (pid <= 0 || pid >= (1 << 22) || ::kill(pid, 0) == 0 || errno != ESRCH) {
      continue;
    }
#endif
    const QString   path = dir.filePath(name);
    const QFileInfo fi(path);
    const QString   sidecar    = recoverySidecarPath(path);
    const bool      hasSidecar = QFileInfo::exists(sidecar);
    if (!hasSidecar && fi.size() <= 1024) { continue; }
    RecoverableRecording rec;
    rec.path       = path;
    rec.bytes      = fi.size();
    rec.modifiedMs = fi.lastModified().toMSecsSinceEpoch();
    if (hasSidecar) {
      QFile sf(sidecar);
      if (sf.open(QIODevice::ReadOnly)) {
        const QJsonObject obj = QJsonDocument::fromJson(sf.readAll()).object();
        rec.fps  = qBound(1, obj.value(QStringLiteral("fps")).toInt(15), 60);
        rec.size = QSize(obj.value(QStringLiteral("width")).toInt(0),
                         obj.value(QStringLiteral("height")).toInt(0));
        const QString ap = obj.value(QStringLiteral("audioPath")).toString();
        if (isManagedAudioFile(ap)) { rec.audioPath = ap; }
      }
    }
    QSize   probedSize;
    QString damageReason;
    rec.readable     = probeRecoverableMedia(path, &probedSize, &damageReason);
    rec.damageReason = damageReason;
    if (probedSize.isValid()) {
      rec.size = probedSize;
    } else if (rec.size.isEmpty() && rec.readable) {
      rec.size = probeVideoSize(path);
    }
    out.append(rec);
  }
  return out;
}

bool GifEncoder::wantsMp4(const QString& path) {
  return path.endsWith(QLatin1String(".mp4"), Qt::CaseInsensitive)
         || path.endsWith(QLatin1String(".m4v"), Qt::CaseInsensitive);
}

bool GifEncoder::start(const QSize& size, int fps, QString* error) {
  if (m_encoder || !m_intermediatePath.isEmpty()) {
    return fail(
        error,
        i18n::tr(
            "The previous recording has not finished or been exported yet"));
  }
  if (size.isEmpty()) {
    if (error) { *error = i18n::tr("Recording region size is empty"); }
    return false;
  }
  if (!ffmpegAvailable()) {
    if (error) {
      *error = i18n::tr(
          "Screen recording requires system ffmpeg, executable not found");
    }
    return false;
  }
  if (m_lossless && !videoEncoders().contains(QStringLiteral("ffv1"))) {
    return fail(error,
                i18n::tr("System ffmpeg lacks the lossless FFV1 encoder; try "
                         "selecting MP4 in recording settings."));
  }

  m_size   = size;
  m_fps    = qMax(1, fps);
  m_frames = 0;

  const QString dir = intermediateDirectory();
  QString       dirError;
  if (!privateRecordingDirectory(true, &dirError)) {
    return fail(
        error,
        dirError.isEmpty()
            ? i18n::tr("Cannot safely use recording cache directory: %1")
                  .arg(dir)
            : dirError);
  }
  const QString name
      = QStringLiteral("pinpix-record-%1-XXXXXX.%2")
            .arg(QCoreApplication::applicationPid())
            .arg(m_lossless ? QStringLiteral("mkv") : QStringLiteral("mp4"));
  QTemporaryFile intermediate(QDir(dir).filePath(name));
  if (!intermediate.open() || intermediate.fileName().isEmpty()) {
    return fail(error,
                i18n::tr("Failed to create recording intermediate file: %1")
                    .arg(intermediate.errorString()));
  }
  intermediate.close();
  const auto args
      = rawInputArgs(m_size, m_fps, intermediate.fileName(), m_lossless);
  if (args.isEmpty()) { return fail(error, missingMp4Encoder()); }
  m_encoder = std::make_unique<QProcess>();
  m_encoder->setProgram(ffmpegPath());
  m_encoder->setArguments(args);
  m_encoder->start();
  if (!m_encoder->waitForStarted(5000)) {
    if (error) {
      *error = i18n::tr("Failed to start ffmpeg (pass 1 intermediate file)");
    }
    m_encoder.reset();
    return false;
  }
  m_intermediatePath = intermediate.fileName();
  intermediate.setAutoRemove(false);
  SS_INFO() << "[record] Encoder started" << m_size << m_fps << "fps ->"
            << m_intermediatePath;
  return true;
}

bool GifEncoder::writeFrame(const QImage& image, QString* error) {
  if (!isActive()) {
    if (error) { *error = i18n::tr("Encoder is not running"); }
    return false;
  }
  if (image.size() != m_size) {
    if (error) {
      *error = i18n::tr("Frame size changed (%1x%2 ≠ %3x%4)")
                   .arg(image.width())
                   .arg(image.height())
                   .arg(m_size.width())
                   .arg(m_size.height());
    }
    return false;
  }

  // On little-endian systems, RGB32 / ARGB32 / ARGB32_Premultiplied all store
  // B,G,R,X in memory. Both FFV1 (bgr0) and MP4 (yuv420p) ignore the 4th byte,
  // so we can stream zero-copy.
  const bool nativeBgrx
      = (QSysInfo::ByteOrder == QSysInfo::LittleEndian)
        && (image.format() == QImage::Format_RGB32
            || image.format() == QImage::Format_ARGB32
            || image.format() == QImage::Format_ARGB32_Premultiplied);
  const QImage bgra
      = nativeBgrx ? image : image.convertToFormat(QImage::Format_RGB32);
  const qint64 rowBytes = qint64(bgra.width()) * 4;
  const bool   packed   = (bgra.bytesPerLine() == rowBytes);

  auto writeAll = [&](const char* ptr, qint64 total) -> bool {
    // Feed the pipe in 128 KiB chunks and drain to bytesToWrite() == 0 on each
    // frame. waitForBytesWritten() returns true after flushing a single OS pipe
    // chunk; without a loop on a worker thread lacking a QEventLoop, unwritten
    // bytes accumulate in QProcess's ring buffer and cause unbounded RSS growth
    // during long recordings.
    constexpr qint64 kChunkBytes = 128 * 1024;
    auto             drainUntil  = [&](qint64 maxPending) -> bool {
      while (m_encoder->bytesToWrite() > maxPending) {
        const qint64 before = m_encoder->bytesToWrite();
        if (!m_encoder->waitForBytesWritten(kWriteTimeoutMs)
            || m_encoder->bytesToWrite() >= before) {
          if (error) {
            const QString stderrText
                = QString::fromLocal8Bit(m_encoder->readAllStandardError())
                      .trimmed();
            *error = stderrText.isEmpty()
                         ? i18n::tr("Frame write timed out (encoder stalled)")
                         : i18n::tr(
                               "Failed to write frame (ffmpeg may have "
                               "exited): %1")
                               .arg(stderrText);
          }
          return false;
        }
      }
      return true;
    };

    qint64 written = 0;
    while (written < total) {
      const qint64 slice = qMin(kChunkBytes, total - written);
      const qint64 chunk = m_encoder->write(ptr + written, slice);
      if (chunk <= 0) {
        if (error) {
          *error
              = i18n::tr("Failed to write frame (ffmpeg may have exited): %1")
                    .arg(QString::fromLocal8Bit(
                             m_encoder->readAllStandardError())
                             .trimmed());
        }
        return false;
      }
      written += chunk;
      if (!drainUntil(kChunkBytes - 1)) { return false; }
    }
    return drainUntil(0);
  };

  if (packed) {
    if (!writeAll(reinterpret_cast<const char*>(bgra.constBits()),
                  rowBytes * bgra.height())) {
      return false;
    }
  } else {
    for (int y = 0; y < bgra.height(); ++y) {
      if (!writeAll(reinterpret_cast<const char*>(bgra.constScanLine(y)),
                    rowBytes)) {
        return false;
      }
    }
  }
  ++m_frames;
  return true;
}

bool GifEncoder::closeIntermediate(QString* error) {
  if (!m_encoder) {
    if (error) { *error = i18n::tr("No encoding in progress"); }
    return false;
  }
  m_encoder->closeWriteChannel();
  if (m_encoder->state() != QProcess::NotRunning
      && !m_encoder->waitForFinished(kFinishTimeoutMs)) {
    if (error) {
      *error = i18n::tr("First-pass encoding finalization timed out");
    }
    abort();
    return false;
  }
  if (m_encoder->exitStatus() != QProcess::NormalExit
      || m_encoder->exitCode() != 0 || !m_frames) {
    if (error) {
      *error
          = i18n::tr("First-pass encoding failed: %1")
                .arg(QString::fromLocal8Bit(m_encoder->readAllStandardError())
                         .trimmed());
    }
    abort();
    return false;
  }
  m_encoder.reset();
  return true;  // Leave the intermediate file in place for deferred export.
}

bool GifEncoder::transcode(const QString& intermediatePath,
                           const QString& outputPath,
                           int            fps,
                           QString*       error) {
  return transcode(intermediatePath,
                   outputPath,
                   fps,
                   RecordingExportOptions{},
                   error);
}

QStringList GifEncoder::buildAudioTempoFilter(double speed) {
  const double s = qBound(0.25, speed, 4.0);
  if (qFuzzyCompare(s, 1.0)) { return {}; }
  // Single ffmpeg atempo filter supports [0.5, 2.0]; chain stages for wider
  // speed factors.
  QStringList chain;
  double      rem = s;
  while (rem > 2.0 + 1e-4) {
    chain << QStringLiteral("atempo=2.0");
    rem *= 0.5;
  }
  while (rem < 0.5 - 1e-4) {
    chain << QStringLiteral("atempo=0.5");
    rem *= 2.0;
  }
  chain << QStringLiteral("atempo=%1").arg(rem, 0, 'f', 4);
  return chain;
}

QImage GifEncoder::extractPreviewFrame(const QString& intermediatePath,
                                       int            atMs,
                                       const QSize&   maxSize) {
  if (intermediatePath.isEmpty() || !QFileInfo::exists(intermediatePath)
      || !ffmpegAvailable()) {
    return {};
  }
  QStringList args{QStringLiteral("-hide_banner"),
                   QStringLiteral("-loglevel"),
                   QStringLiteral("error")};
  if (atMs > 0) {
    args << QStringLiteral("-ss") << QString::number(atMs / 1000.0, 'f', 3);
  }
  args << QStringLiteral("-i") << intermediatePath
       << QStringLiteral("-frames:v") << QStringLiteral("1")
       << QStringLiteral("-f") << QStringLiteral("image2pipe")
       << QStringLiteral("-vcodec") << QStringLiteral("png")
       << QStringLiteral("-");
  QProcess p;
  p.start(ffmpegPath(), args);
  if (!p.waitForFinished(5000) || p.exitStatus() != QProcess::NormalExit
      || p.exitCode() != 0) {
    return {};
  }
  QImage img;
  if (!img.loadFromData(p.readAllStandardOutput(), "PNG")) { return {}; }
  if (maxSize.isValid()
      && (img.width() > maxSize.width() || img.height() > maxSize.height())) {
    img = img.scaled(maxSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
  }
  return img;
}

qint64 GifEncoder::probeDurationMs(const QString& videoPath) {
  const QString bin = ffprobePath();
  if (bin.isEmpty() || videoPath.isEmpty() || !QFileInfo::exists(videoPath)) {
    return 0;
  }
  QProcess p;
  p.start(bin,
          {QStringLiteral("-v"),
           QStringLiteral("error"),
           QStringLiteral("-show_entries"),
           QStringLiteral("format=duration"),
           QStringLiteral("-of"),
           QStringLiteral("default=noprint_wrappers=1:nokey=1"),
           videoPath});
  if (!p.waitForFinished(4000) || p.exitStatus() != QProcess::NormalExit
      || p.exitCode() != 0) {
    return 0;
  }
  bool         ok = false;
  const double secs
      = QString::fromUtf8(p.readAllStandardOutput()).trimmed().toDouble(&ok);
  return ok && secs > 0.0 ? qRound64(secs * 1000.0) : 0;
}

QSize GifEncoder::probeVideoSize(const QString& videoPath) {
  const QString bin = ffprobePath();
  if (bin.isEmpty() || videoPath.isEmpty() || !QFileInfo::exists(videoPath)) {
    return {};
  }
  QProcess p;
  p.start(bin,
          {QStringLiteral("-v"),
           QStringLiteral("error"),
           QStringLiteral("-select_streams"),
           QStringLiteral("v:0"),
           QStringLiteral("-show_entries"),
           QStringLiteral("stream=width,height"),
           QStringLiteral("-of"),
           QStringLiteral("csv=p=0:s=x"),
           videoPath});
  if (!p.waitForFinished(4000) || p.exitStatus() != QProcess::NormalExit
      || p.exitCode() != 0) {
    return {};
  }
  const QStringList parts = QString::fromUtf8(p.readAllStandardOutput())
                                .trimmed()
                                .split(QLatin1Char('x'));
  if (parts.size() != 2) { return {}; }
  return QSize(parts.at(0).toInt(), parts.at(1).toInt());
}

bool GifEncoder::transcode(const QString&                intermediatePath,
                           const QString&                outputPath,
                           int                           fps,
                           const RecordingExportOptions& options,
                           QString*                      error) {
  const QFileInfo input(intermediatePath);
  const QFileInfo output(outputPath);
  if (intermediatePath.isEmpty() || !input.isFile()) {
    return fail(error,
                i18n::tr("Recording intermediate file not found: %1")
                    .arg(intermediatePath));
  }
  if (outputPath.isEmpty() || input == output) {
    return fail(error,
                i18n::tr("Please specify an output path different from the "
                         "intermediate file"));
  }
  const bool mp4 = wantsMp4(outputPath);
  const bool webp
      = output.suffix().compare(QLatin1String("webp"), Qt::CaseInsensitive)
        == 0;
  if (!mp4 && !webp
      && output.suffix().compare(QLatin1String("gif"), Qt::CaseInsensitive)
             != 0) {
    return fail(error,
                i18n::tr("Please select a .gif, .webp, .mp4, or .m4v file"));
  }
  if (!ffmpegAvailable()) {
    return fail(error,
                i18n::tr("System ffmpeg not found; cannot export recording"));
  }
  if (!QDir().mkpath(output.absolutePath())) {
    return fail(error,
                i18n::tr("Failed to create output directory: %1")
                    .arg(output.absolutePath()));
  }

  // Encode to a temp file on the destination filesystem so failure leaves any
  // existing file intact.
  const QString  suffix = mp4    ? QStringLiteral("mp4")
                          : webp ? QStringLiteral("webp")
                                 : QStringLiteral("gif");
  QTemporaryFile pending(
      output.dir().filePath(QStringLiteral(".pinpix-XXXXXX.") + suffix));
  if (!pending.open()) {
    return fail(error,
                i18n::tr("Failed to write to export directory: %1")
                    .arg(pending.errorString()));
  }
  const QString destination = pending.fileName();
  pending.close();

  const int outFps
      = options.targetFps > 0 ? qBound(1, options.targetFps, 60) : qMax(1, fps);
  const double speed    = qBound(0.25, options.speed, 4.0);
  const bool   hasCrop  = options.cropRect.isValid()
                          && options.cropRect.width() >= 2
                          && options.cropRect.height() >= 2;
  const bool   hasSpeed = !qFuzzyCompare(speed, 1.0);
  const bool   hasAudio = mp4 && !options.audioPath.isEmpty()
                          && QFileInfo::exists(options.audioPath);

  QStringList preFilters;
  if (hasCrop) {
    preFilters << QStringLiteral("crop=%1:%2:%3:%4")
                      .arg(options.cropRect.width())
                      .arg(options.cropRect.height())
                      .arg(qMax(0, options.cropRect.x()))
                      .arg(qMax(0, options.cropRect.y()));
  }
  if (hasSpeed) {
    preFilters << QStringLiteral("setpts=PTS/%1").arg(speed, 0, 'f', 4);
  }

  QStringList trimArgs;
  if (options.startMs > 0) {
    trimArgs << QStringLiteral("-ss")
             << QString::number(options.startMs / 1000.0, 'f', 3);
  }
  if (options.endMs > 0 && options.endMs > options.startMs) {
    trimArgs << QStringLiteral("-to")
             << QString::number(options.endMs / 1000.0, 'f', 3);
  }

  QStringList args;
  if (options.isDefault() && mp4 && wantsMp4(intermediatePath)) {
    // Direct-MP4 intermediates can be stream-copied to avoid re-encoding.
    args = {QStringLiteral("-hide_banner"),
            QStringLiteral("-loglevel"),
            QStringLiteral("error"),
            QStringLiteral("-i"),
            input.absoluteFilePath(),
            QStringLiteral("-c:v"),
            QStringLiteral("copy"),
            QStringLiteral("-movflags"),
            QStringLiteral("+faststart"),
            QStringLiteral("-y"),
            destination};
  } else if (options.isDefault() && mp4) {
    args = mp4EncodeArgs(input.absoluteFilePath(), destination, outFps);
    if (args.isEmpty()) { return fail(error, missingMp4Encoder()); }
  } else if (options.isDefault() && webp) {
    if (!videoEncoders().contains(QStringLiteral("libwebp_anim"))) {
      return fail(error,
                  i18n::tr("System ffmpeg lacks the animated WebP encoder "
                           "(libwebp_anim); use GIF or MP4 instead."));
    }
    args = webpEncodeArgs(input.absoluteFilePath(), destination, outFps);
  } else if (options.isDefault()) {
    if (!videoEncoders().contains(QStringLiteral("gif"))) {
      return fail(error,
                  i18n::tr("System ffmpeg lacks a GIF encoder; use animated "
                           "WebP or MP4 instead."));
    }
    args = gifEncodeArgs(input.absoluteFilePath(), destination, outFps);
  } else if (mp4) {
    const auto mp4Opts = mp4Options(options.quality);
    if (mp4Opts.isEmpty()) { return fail(error, missingMp4Encoder()); }
    args << QStringLiteral("-hide_banner") << QStringLiteral("-loglevel")
         << QStringLiteral("error") << QStringLiteral("-threads")
         << QString::number(encoderThreads());
    args << trimArgs << QStringLiteral("-i") << input.absoluteFilePath();
    if (hasAudio) {
      args << trimArgs << QStringLiteral("-i") << options.audioPath;
    }

    QStringList vf = preFilters;
    vf << QStringLiteral("pad=ceil(iw/2)*2:ceil(ih/2)*2");
    args << QStringLiteral("-vf") << vf.join(QLatin1Char(','));
    // Reuse all mp4Options except its default -vf filter.
    for (int i = 0; i < mp4Opts.size(); ++i) {
      if (mp4Opts.at(i) == QLatin1String("-vf")) {
        ++i;
        continue;
      }
      args << mp4Opts.at(i);
    }
    if (hasAudio) {
      const QStringList atempo = buildAudioTempoFilter(speed);
      if (!atempo.isEmpty()) {
        args << QStringLiteral("-af") << atempo.join(QLatin1Char(','));
      }
      args << QStringLiteral("-c:a") << QStringLiteral("aac")
           << QStringLiteral("-b:a") << QStringLiteral("160k")
           << QStringLiteral("-shortest");
    }
    args << QStringLiteral("-r") << QString::number(outFps)
         << QStringLiteral("-y") << destination;
  } else if (webp) {
    if (!videoEncoders().contains(QStringLiteral("libwebp_anim"))) {
      return fail(error,
                  i18n::tr("System ffmpeg lacks the animated WebP encoder "
                           "(libwebp_anim); use GIF or MP4 instead."));
    }
    QStringList vf = preFilters;
    vf << QStringLiteral("fps=%1").arg(outFps);
    args << QStringLiteral("-hide_banner") << QStringLiteral("-loglevel")
         << QStringLiteral("error") << trimArgs << QStringLiteral("-i")
         << input.absoluteFilePath() << QStringLiteral("-vf")
         << vf.join(QLatin1Char(',')) << QStringLiteral("-c:v")
         << QStringLiteral("libwebp_anim") << QStringLiteral("-pix_fmt")
         << QStringLiteral("bgra");
    if (options.quality >= 2) {
      args << QStringLiteral("-lossless") << QStringLiteral("1")
           << QStringLiteral("-compression_level") << QStringLiteral("3");
    } else {
      args << QStringLiteral("-lossless") << QStringLiteral("0")
           << QStringLiteral("-quality")
           << QString::number(options.quality <= 0 ? 60 : 80);
    }
    args << QStringLiteral("-loop") << QStringLiteral("0")
         << QStringLiteral("-y") << destination;
  } else {
    if (!videoEncoders().contains(QStringLiteral("gif"))) {
      return fail(error,
                  i18n::tr("System ffmpeg lacks a GIF encoder; use animated "
                           "WebP or MP4 instead."));
    }
    const int     maxColors = options.quality <= 0   ? 96
                              : options.quality == 1 ? 160
                                                     : 256;
    const QString dither = options.quality >= 3 ? QStringLiteral("sierra2_4a")
                                                : QStringLiteral("none");
    QStringList   prefix = preFilters;
    prefix << QStringLiteral("fps=%1").arg(outFps);
    const QString filter = QStringLiteral(
                               "%1,split[s0][s1];[s0]palettegen=max_colors=%2:"
                               "stats_mode=diff[p];"
                               "[s1][p]paletteuse=dither=%3")
                               .arg(prefix.join(QLatin1Char(',')))
                               .arg(maxColors)
                               .arg(dither);
    args << QStringLiteral("-hide_banner") << QStringLiteral("-loglevel")
         << QStringLiteral("error") << trimArgs << QStringLiteral("-i")
         << input.absoluteFilePath() << QStringLiteral("-vf") << filter
         << QStringLiteral("-loop") << QStringLiteral("0")
         << QStringLiteral("-y") << destination;
  }

  QProcess process;
  process.start(ffmpegPath(), args);
  if (!process.waitForStarted(5000)) {
    return fail(error,
                i18n::tr("Failed to start ffmpeg transcoding: %1")
                    .arg(process.errorString()));
  }
  process.closeWriteChannel();
  if (!process.waitForFinished(kTranscodeTimeoutMs)) {
    process.kill();
    process.waitForFinished(3000);
    return fail(error, i18n::tr("Transcoding timed out; ffmpeg terminated"));
  }
  if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0
      || QFileInfo(destination).size() <= 0) {
    return fail(error,
                i18n::tr("%1 export failed: %2")
                    .arg(suffix.toUpper(),
                         QString::fromLocal8Bit(process.readAllStandardError())
                             .trimmed()));
  }
#ifdef Q_OS_WIN
  if (!pending.renameOverwrite(output.absoluteFilePath())) {
#else
  // Use POSIX rename(2) for atomic overwrite; QFile::rename fails if the target
  // exists.
  if (std::rename(QFile::encodeName(destination).constData(),
                  QFile::encodeName(output.absoluteFilePath()).constData())
      != 0) {
#endif
    return fail(error,
                i18n::tr("Failed to save file. Please check the path and write "
                         "permissions: %1")
                    .arg(outputPath));
  }
  pending.setAutoRemove(false);
  return true;
}

bool GifEncoder::finish(const QString& outputPath, QString* error) {
  if (outputPath.isEmpty()) {
    abort();
    return fail(error, i18n::tr("Recording output path not specified"));
  }
  if (!closeIntermediate(error)) { return false; }
  const bool ok = transcode(m_intermediatePath, outputPath, m_fps, error);
  abort();  // Non-deferred export always discards the intermediate file.
  return ok;
}

void GifEncoder::abort() {
  if (m_encoder) {
    m_encoder->kill();
    m_encoder->waitForFinished(3000);
    m_encoder.reset();
  }
  if (!m_intermediatePath.isEmpty()) {
    removeRecoverySidecar(m_intermediatePath);
    QFile::remove(m_intermediatePath);
    m_intermediatePath.clear();
  }
}

}  // namespace pinpix
