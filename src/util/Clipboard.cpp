#include "util/Clipboard.h"
#include "i18n/I18n.h"

#include <QClipboard>
#include <QFile>
#include <QGuiApplication>
#include <QMimeData>
#include <QThread>
#include <qt_windows.h>
#include <ole2.h>
#include <memory>
#include <utility>

namespace pinpix {
namespace {
bool fail(QString* error, const QString& message) {
  if (error) { *error = message; }
  return false;
}

// The Windows QPA backend publishes an OLE data object with delayed rendering.
// Materialize the formats now, including in one-shot processes without exec().
bool publish(std::unique_ptr<QMimeData> data, QString* error) {
  if (error) { error->clear(); }
  if (!Clipboard::clipboardToolAvailable() || !QThread::isMainThread()) {
    return fail(error, i18n::tr("Windows clipboard unavailable."));
  }
  auto* clipboard = QGuiApplication::clipboard();
  if (!clipboard) {
    return fail(error, i18n::tr("Windows clipboard unavailable."));
  }
  clipboard->setMimeData(data.release());
  if (!clipboard->ownsClipboard()) {
    return fail(error, i18n::tr("Could not copy to the Windows clipboard."));
  }
  if (FAILED(OleFlushClipboard())) {
    return fail(error, i18n::tr("Could not persist the Windows clipboard."));
  }
  return true;
}
}  // namespace

bool Clipboard::isWaylandSession() { return false; }
bool Clipboard::wlCopyAvailable() { return false; }
bool Clipboard::xclipAvailable() { return false; }
bool Clipboard::xselAvailable() { return false; }
bool Clipboard::clipboardToolAvailable() {
  return qobject_cast<QGuiApplication*>(QCoreApplication::instance())
         && QGuiApplication::platformName() == QLatin1String("windows");
}
bool Clipboard::imageClipboardToolAvailable() { return clipboardToolAvailable(); }
QString Clipboard::preferredToolName() { return QStringLiteral("Windows"); }

bool Clipboard::copyImage(const QImage& image, QString* error, bool) {
  if (image.isNull()) {
    return fail(error, i18n::tr("Empty image; not copied to clipboard"));
  }
  auto data = std::make_unique<QMimeData>();
  data->setImageData(image);
  return publish(std::move(data), error);
}

bool Clipboard::copyText(const QString& text, QString* error) {
  if (text.isEmpty() || text.contains(QChar::Null)) {
    return fail(error, i18n::tr("Invalid clipboard text encoding"));
  }
  auto data = std::make_unique<QMimeData>();
  data->setText(text);
  return publish(std::move(data), error);
}

bool Clipboard::copyData(const QByteArray& bytes, const QString& mimeType,
                         QString* error) {
  if (bytes.isEmpty() || mimeType.isEmpty()) {
    return fail(error, i18n::tr("Empty data; not copied to clipboard"));
  }
  auto data = std::make_unique<QMimeData>();
  data->setData(mimeType, bytes);
  if (mimeType.startsWith(QLatin1String("image/"))) {
    // Offer native bitmap formats along with the original animated/encoded
    // payload. For very tall PNGs, preserve the registered Windows PNG format
    // even when Qt cannot allocate a decoded preview.
    const QImage image = QImage::fromData(bytes);
    if (!image.isNull()) {
      data->setImageData(image);
    } else if (mimeType == QLatin1String("image/png")) {
      data->setData(QStringLiteral("application/x-qt-windows-mime;value=\"PNG\""),
                    bytes);
    }
  }
  return publish(std::move(data), error);
}

bool Clipboard::copyPngBytes(const QByteArray& png, QString* error) {
  return copyData(png, QStringLiteral("image/png"), error);
}

bool Clipboard::copyFileUrls(const QList<QUrl>& urls, QString* error) {
  QList<QUrl> local;
  for (const auto& url : urls) {
    if (url.isValid() && url.isLocalFile() && url.authority().isEmpty()
        && !url.toLocalFile().contains(QChar::Null)) {
      local.append(url);
    }
  }
  if (local.isEmpty()) {
    return fail(error, i18n::tr("No valid file URLs to copy"));
  }
  auto data = std::make_unique<QMimeData>();
  data->setUrls(local);
  return publish(std::move(data), error);
}

bool Clipboard::copyFile(const QString& path, const QString& mimeType,
                         QString* error) {
  QFile file(path);
  constexpr qint64 maxSize = 256ll * 1024 * 1024;
  const qint64 size = file.open(QIODevice::ReadOnly) ? file.size() : -1;
  if (size <= 0 || size > maxSize) {
    return fail(error, i18n::tr("Failed to read %1").arg(path));
  }
  const auto bytes = file.read(size);
  if (file.error() != QFileDevice::NoError || bytes.size() != size
      || bytes.size() != file.size()) {
    return fail(error, i18n::tr("Failed to read %1").arg(path));
  }
  return copyData(bytes, mimeType, error);
}

}  // namespace pinpix
