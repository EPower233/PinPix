#include "pin/PinSession.h"
#include "editor/ProjectFile.h"
#include "i18n/I18n.h"

#include <QDataStream>
#include <QFile>
#include <QScopeGuard>
#include <QStandardPaths>

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#include <cerrno>
#include <cstdio>
#include <utility>

namespace pinpix {
namespace {

constexpr char    kFile[]        = "pins.pks";
constexpr char    kPending[]     = ".pins.pks.pending";
constexpr char    kMagic[]       = "PinPix-S";
constexpr char    kLegacyMagic[] = "PinKDE-S";
constexpr int     kMagicSize     = sizeof(kMagic) - 1;
constexpr quint16 kVersion       = 2;
constexpr int     kMaxPins       = 16;
constexpr int     kMaxNameBytes  = 1024;
constexpr qint64  kMaxFileBytes  = 320ll * 1024 * 1024;

bool fail(QString* error, const QString& message) {
  if (error) { *error = message; }
  return false;
}

enum class Status { Missing, Ready, Unsafe };

// Locate and pin directory step-by-step; subsequent ops use only this dirfd and
// two constant filenames. Directory lock also protects temp files left by
// crashes against concurrent cleanup of an active write.
class SessionDirectory {
public:
  SessionDirectory() = default;
  Q_DISABLE_COPY(SessionDirectory)
  ~SessionDirectory() {
    if (fd >= 0) { ::close(fd); }
  }

  Status open(const QString& root, bool create) {
    if (!root.startsWith(u'/') || root.contains(QChar::Null)) {
      return Status::Unsafe;
    }
    const auto parts
        = (root + QStringLiteral("/session")).split(u'/', Qt::SkipEmptyParts);
    if (parts.size() < 2 || parts.contains(QStringLiteral(".."))
        || parts.contains(QStringLiteral("."))) {
      return Status::Unsafe;
    }
    constexpr int flags = O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC | O_RDONLY;
    fd                  = ::open("/", flags);
    if (fd < 0) { return Status::Unsafe; }
    for (qsizetype i = 0; i < parts.size(); ++i) {
      const auto name = QFile::encodeName(parts.at(i));
      int        next = ::openat(fd, name.constData(), flags);
      if (next < 0 && create && errno == ENOENT) {
        if (::mkdirat(fd, name.constData(), 0700) != 0 && errno != EEXIST) {
          return Status::Unsafe;
        }
        next = ::openat(fd, name.constData(), flags);
      }
      if (next < 0) {
        return !create && errno == ENOENT ? Status::Missing : Status::Unsafe;
      }
      ::close(fd);
      fd = next;
      // App data dir must not be group/world-writable; session dir must be
      // owner-only readable.
      if (i >= parts.size() - 2) {
        struct stat  info{};
        const mode_t forbidden = i == parts.size() - 1 ? 0077 : 0022;
        if (::fstat(fd, &info) != 0 || info.st_uid != ::geteuid()
            || (info.st_mode & forbidden)) {
          return Status::Unsafe;
        }
      }
    }
    return ::flock(fd, LOCK_EX | LOCK_NB) == 0 ? Status::Ready : Status::Unsafe;
  }

  int fd = -1;
};

bool attach(QFile& file, int fd, QIODevice::OpenMode mode) {
  if (fd < 0) { return false; }
  if (file.open(fd, mode, QFileDevice::AutoCloseHandle)) { return true; }
  ::close(fd);
  return false;
}

// Even on matching filename, refuse to overwrite or delete symlinks,
// non-regular files, or unrecognized content.
Status openManaged(int dir, const char* name, QFile& file) {
  struct stat info{};
  if (::fstatat(dir, name, &info, AT_SYMLINK_NOFOLLOW) != 0) {
    return errno == ENOENT ? Status::Missing : Status::Unsafe;
  }
  if (!S_ISREG(info.st_mode) || info.st_nlink != 1 || info.st_uid != ::geteuid()
      || (info.st_mode & 0077)) {
    return Status::Unsafe;
  }
  struct stat opened{};
  if (!attach(
          file,
          ::openat(dir, name, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK),
          QIODevice::ReadOnly)
      || ::fstat(file.handle(), &opened) != 0 || info.st_dev != opened.st_dev
      || info.st_ino != opened.st_ino) {
    return Status::Unsafe;
  }
  const QByteArray magic = file.read(kMagicSize);
  if (magic != QByteArrayView(kMagic, kMagicSize)
      && magic != QByteArrayView(kLegacyMagic, kMagicSize)) {
    return Status::Unsafe;
  }
  return Status::Ready;
}

bool removeManaged(int dir, const char* name) {
  QFile        file;
  const Status status = openManaged(dir, name, file);
  return status == Status::Missing
         || (status == Status::Ready && ::unlinkat(dir, name, 0) == 0);
}

bool validStringField(const QString& value) {
  if (value.size() > kMaxNameBytes || !value.isValidUtf16()
      || value.startsWith(QChar::ByteOrderMark)
      || value.toUtf8().size() > kMaxNameBytes) {
    return false;
  }
  for (QChar c : value) {
    if (c.category() == QChar::Other_Control) { return false; }
  }
  return true;
}

// Fit-to-window scale for ultra-tall captures may fall below manual zoom
// minimum.
bool validState(const PinState& pin) {
  if (!(pin.zoom >= 0.000001 && pin.zoom <= 5 && pin.opacity >= 0.1
        && pin.opacity <= 1)
      || !validStringField(pin.outputName) || !validStringField(pin.group)
      || pin.filter.brightness < -100 || pin.filter.brightness > 100
      || pin.filter.contrast < -100 || pin.filter.contrast > 100) {
    return false;
  }
  for (int coordinate : {pin.topLeft.x(), pin.topLeft.y()}) {
    if (coordinate < -1000000 || coordinate > 1000000) { return false; }
  }
  return true;
}

struct Budget {
  quint64 pixels = 64ull * 1024 * 1024;
  qint64  layers = 48ll * 1024 * 1024;

  bool consume(const PinState& pin) {
    const QSize size  = pin.content.displaySize();
    const QRect thumb = pin.thumbnail;
    if (size.isEmpty()
        || (thumb != QRect()
            && (thumb.left() < 0 || thumb.top() < 0
                || thumb.right() < thumb.left() || thumb.bottom() < thumb.top()
                || thumb.right() >= size.width()
                || thumb.bottom() >= size.height()))) {
      return false;
    }
    const quint64 count = quint64(size.width()) * size.height();
    if (count > pixels) { return false; }
    pixels -= count;
    // Count only current layers that will actually be saved.
    for (const auto& item : pin.content.layers.items()) {
      layers -= qint64(sizeof(Annotation))
                + item.points.size() * qint64(sizeof(QPointF))
                + item.text.size() * 2;
      if (layers < 0) { return false; }
    }
    return true;
  }
};

bool writeSession(QFile& file, const QVector<PinState>& pins) {
  QDataStream out(&file);
  out.setVersion(QDataStream::Qt_6_0);
  // Write magic header first so interrupted image encoding can still be
  // identified and cleaned up next time.
  if (out.writeRawData(kMagic, kMagicSize) != kMagicSize || !file.flush()) {
    return false;
  }
  out << kVersion << quint16(pins.size());
  for (const auto& pin : pins) {
    const QByteArray name  = pin.outputName.toUtf8();
    const QByteArray group = pin.group.toUtf8();
    const quint8 flags = quint8((pin.locked ? 1 : 0) | (pin.border ? 2 : 0)
                                | (pin.hidden ? 4 : 0) | (pin.topmost ? 8 : 0)
                                | (pin.filter.grayscale ? 16 : 0)
                                | (pin.filter.invert ? 32 : 0));
    out << qint32(pin.topLeft.x()) << qint32(pin.topLeft.y()) << pin.zoom
        << pin.opacity << flags << qint32(pin.thumbnail.left())
        << qint32(pin.thumbnail.top()) << qint32(pin.thumbnail.right())
        << qint32(pin.thumbnail.bottom()) << quint16(name.size());
    if (out.writeRawData(name.constData(), name.size()) != name.size()) {
      return false;
    }
    out << qint16(pin.filter.brightness) << qint16(pin.filter.contrast)
        << quint16(group.size());
    if ((group.size() > 0
         && out.writeRawData(group.constData(), group.size()) != group.size())
        || out.status() != QDataStream::Ok || !writeProject(file, pin.content)
        || file.pos() > kMaxFileBytes) {
      return false;
    }
  }
  return true;
}

bool readSession(QFile& file, QVector<PinState>& pins) {
  QDataStream in(&file);  // openManaged already read the file header.
  in.setVersion(QDataStream::Qt_6_0);
  quint16 version = 0, count = 0;
  in >> version >> count;
  if ((version != 1 && version != kVersion) || !count || count > kMaxPins
      || file.size() > kMaxFileBytes) {
    return false;
  }
  Budget budget;
  for (int i = 0; i < count; ++i) {
    PinState pin;
    qint32   x, y, left, top, right, bottom;
    quint8   flags;
    quint16  length;
    in >> x >> y >> pin.zoom >> pin.opacity >> flags >> left >> top >> right
        >> bottom >> length;
    const quint8 maxFlags = version == 1 ? 3 : 63;
    if (in.status() != QDataStream::Ok || flags > maxFlags
        || length > kMaxNameBytes) {
      return false;
    }
    const QByteArray name = file.read(length);
    pin.outputName        = QString::fromUtf8(name);
    pin.topLeft           = QPoint(x, y);
    pin.locked            = flags & 1;
    pin.border            = flags & 2;
    if (version >= 2) {
      pin.hidden           = flags & 4;
      pin.topmost          = flags & 8;
      pin.filter.grayscale = flags & 16;
      pin.filter.invert    = flags & 32;
      qint16  bright = 0, contrast = 0;
      quint16 groupLen = 0;
      in >> bright >> contrast >> groupLen;
      if (in.status() != QDataStream::Ok || groupLen > kMaxNameBytes) {
        return false;
      }
      const QByteArray groupBytes
          = groupLen > 0 ? file.read(groupLen) : QByteArray();
      pin.group = QString::fromUtf8(groupBytes);
      if (groupBytes.size() != groupLen || pin.group.toUtf8() != groupBytes) {
        return false;
      }
      pin.filter.brightness = bright;
      pin.filter.contrast   = contrast;
    }
    pin.thumbnail = QRect(QPoint(left, top), QPoint(right, bottom));
    if (name.size() != length || pin.outputName.toUtf8() != name
        || !validState(pin)
        || !readProject(file, &pin.content, nullptr, budget.pixels)
        || !budget.consume(pin)) {
      return false;
    }
    pins.append(std::move(pin));
  }
  return file.pos() == file.size() && file.error() == QFileDevice::NoError;
}

}  // namespace

PinSession::PinSession(const QString& storageRoot)
    : m_root(storageRoot.isEmpty() ? QStandardPaths::writableLocation(
                                         QStandardPaths::AppLocalDataLocation)
                                   : storageRoot) {}

bool PinSession::fits(const QVector<PinState>& pins, QString* error) {
  if (error) { error->clear(); }
  if (pins.size() > kMaxPins) {
    return fail(error, i18n::tr("Pin session can save at most 16 pins."));
  }
  Budget budget;
  for (const auto& pin : pins) {
    if (!validState(pin) || !budget.consume(pin)) {
      return fail(error,
                  i18n::tr("Invalid pin state, or session exceeds "
                           "67108864-pixel or layer size limit."));
    }
    if (!canSaveProject(pin.content, error)) { return false; }
  }
  return true;
}

bool PinSession::save(const QVector<PinState>& pins, QString* error) {
  if (!fits(pins, error)) { return false; }
  if (pins.isEmpty()) { return clear(error); }
  SessionDirectory dir;
  QFile            previous;
  if (dir.open(m_root, true) != Status::Ready
      || openManaged(dir.fd, kFile, previous) == Status::Unsafe
      || !removeManaged(dir.fd, kPending)) {
    return fail(error,
                i18n::tr("Cannot safely access pin session directory. Please "
                         "check permissions or try again later."));
  }
  const int fd = ::openat(dir.fd,
                          kPending,
                          O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC | O_NOFOLLOW,
                          0600);
  if (fd < 0) {
    return fail(error, i18n::tr("Failed to create pin session file."));
  }
  auto  cleanup = qScopeGuard([&] { ::unlinkat(dir.fd, kPending, 0); });
  QFile file;
  if (!attach(file, fd, QIODevice::WriteOnly) || !writeSession(file, pins)
      || !file.flush() || ::fsync(fd) != 0
      || ::renameat(dir.fd, kPending, dir.fd, kFile) != 0) {
    return fail(error,
                i18n::tr("Failed to save pin session; check pin contents, "
                         "size, and disk space."));
  }
  cleanup.dismiss();
  return true;
}

QVector<PinState> PinSession::load(QString* error) const {
  if (error) { error->clear(); }
  SessionDirectory dir;
  const auto       status = dir.open(m_root, false);
  if (status == Status::Missing) { return {}; }
  QFile      file;
  const auto current = status == Status::Ready
                           ? openManaged(dir.fd, kFile, file)
                           : Status::Unsafe;
  if (current == Status::Missing) { return {}; }
  QVector<PinState> pins;
  if (current != Status::Ready || !readSession(file, pins)) {
    fail(error,
         i18n::tr("Failed to restore pin session; file is inaccessible, "
                  "corrupted, or exceeds limits."));
    return {};
  }
  return pins;
}

bool PinSession::clear(QString* error) {
  if (error) { error->clear(); }
  SessionDirectory dir;
  const auto       status = dir.open(m_root, false);
  if (status == Status::Missing) { return true; }
  if (status == Status::Ready) {
    const bool current = removeManaged(dir.fd, kFile);
    const bool pending = removeManaged(dir.fd, kPending);
    if (current && pending) { return true; }
  }
  return fail(error,
              i18n::tr("Cannot safely clear pin session. Please check the "
                       "session directory and file permissions."));
}

}  // namespace pinpix
