#include "pin/PinSession.h"
#include "editor/ProjectFile.h"
#include "i18n/I18n.h"

#include <QDataStream>
#include <QFile>
#include <QScopeGuard>
#include <QStandardPaths>

#include <QDir>
#include <QTemporaryFile>
#include <qt_windows.h>
#include <fcntl.h>
#include <io.h>
#include <utility>

namespace pinpix {
namespace {

constexpr char    kFile[]        = "pins.pks";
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

// Keep each directory open without delete sharing while accessing the cache.
// Refuse redirected parents, mapped network drives and relative paths.
struct SessionDirectory {
  SessionDirectory() = default;
  Q_DISABLE_COPY(SessionDirectory)
  QList<HANDLE> handles;
  QString path;
  ~SessionDirectory() {
    for (auto h : handles) { CloseHandle(h); }
  }

  Status open(const QString& root, bool create) {
    const QString absolute = QDir::fromNativeSeparators(root);
    if (absolute.size() < 4 || absolute.mid(1, 2) != QLatin1String(":/")
        || absolute.contains(QChar::Null) || absolute.indexOf(u':', 2) >= 0
        || GetDriveTypeW(QDir::toNativeSeparators(absolute.left(3))
                             .toStdWString().c_str()) != DRIVE_FIXED) {
      return Status::Unsafe;
    }
    path = absolute.left(2);
    const auto parts = (absolute.mid(3) + QStringLiteral("/session"))
                           .split(u'/', Qt::SkipEmptyParts);
    for (const auto& part : parts) {
      if (part.endsWith(u'.') || part.endsWith(u' ')) { return Status::Unsafe; }
      path += u'/';
      path += part;
      const auto native = QDir::toNativeSeparators(path).toStdWString();
      if (create && GetFileAttributesW(native.c_str()) == INVALID_FILE_ATTRIBUTES
          && !CreateDirectoryW(native.c_str(), nullptr)
          && GetLastError() != ERROR_ALREADY_EXISTS) {
        return Status::Unsafe;
      }
      const auto h = CreateFileW(native.c_str(), FILE_READ_ATTRIBUTES,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                 OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS
                                 | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
      if (h == INVALID_HANDLE_VALUE) {
        const auto e = GetLastError();
        return !create && (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND)
                   ? Status::Missing : Status::Unsafe;
      }
      handles.append(h);
      BY_HANDLE_FILE_INFORMATION info{};
      if (!GetFileInformationByHandle(h, &info)
          || !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
          || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
        return Status::Unsafe;
      }
    }
    return Status::Ready;
  }

  QString target() const { return QDir(path).filePath(QString::fromLatin1(kFile)); }
};

Status openManaged(const QString& path, QFile& file, bool deleting = false) {
  const auto native = QDir::toNativeSeparators(path).toStdWString();
  const auto h = CreateFileW(native.c_str(), GENERIC_READ | (deleting ? DELETE : 0),
                             0, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT,
                             nullptr);
  if (h == INVALID_HANDLE_VALUE) {
    return GetLastError() == ERROR_FILE_NOT_FOUND ? Status::Missing : Status::Unsafe;
  }
  auto close = qScopeGuard([h] { CloseHandle(h); });
  BY_HANDLE_FILE_INFORMATION info{};
  if (GetFileType(h) != FILE_TYPE_DISK || !GetFileInformationByHandle(h, &info)
      || (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY))
      || info.nNumberOfLinks != 1) {
    return Status::Unsafe;
  }
  const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(h), _O_RDONLY | _O_BINARY);
  if (fd < 0) { return Status::Unsafe; }
  close.dismiss();
  if (!file.open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle)) {
    _close(fd);
    return Status::Unsafe;
  }
  const auto magic = file.read(kMagicSize);
  return magic == QByteArrayView(kMagic, kMagicSize)
             || magic == QByteArrayView(kLegacyMagic, kMagicSize)
         ? Status::Ready : Status::Unsafe;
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
  if (dir.open(m_root, true) != Status::Ready) {
    return fail(error, i18n::tr("Cannot safely access pin session directory."));
  }
  // A successful restore consumes the cache. Never replace a file left by a
  // concurrent instance or a failed restore.
  QTemporaryFile file(QDir(dir.path).filePath(QStringLiteral(".pins-XXXXXX")));
  if (!file.open() || !writeSession(file, pins) || !file.flush()
      || file.handle() < 0 || _commit(file.handle()) != 0) {
    return fail(error, i18n::tr("Failed to save pin session."));
  }
  if (!file.rename(dir.target())) {
    return fail(error, i18n::tr("Failed to save pin session. Existing cache preserved."));
  }
  file.setAutoRemove(false);
  return true;
}

QVector<PinState> PinSession::load(QString* error) const {
  if (error) { error->clear(); }
  SessionDirectory dir;
  const auto       status = dir.open(m_root, false);
  if (status == Status::Missing) { return {}; }
  QFile      file;
  const auto current = status == Status::Ready
                           ? openManaged(dir.target(), file)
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
    QFile file;
    const auto state = openManaged(dir.target(), file, true);
    if (state == Status::Missing) { return true; }
    if (state == Status::Ready) {
      const auto h = reinterpret_cast<HANDLE>(_get_osfhandle(file.handle()));
      FILE_DISPOSITION_INFO disposition{TRUE};
      if (SetFileInformationByHandle(h, FileDispositionInfo, &disposition,
                                     sizeof(disposition))) {
        return true;
      }
    }
  }
  return fail(error,
              i18n::tr("Cannot safely clear pin session. Please check the "
                       "session directory and file permissions."));
}

}  // namespace pinpix
