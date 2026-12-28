#pragma once

#include <QByteArray>
#include <QColor>
#include <QImage>
#include <QList>
#include <QString>
#include <QUrl>

class QMimeData;

namespace pinpix {

/// preview is always displayable standalone. Images may carry GIF, animated
/// WebP, or APNG source bytes. File cards hold only local file URLs and a
/// filename preview; a single local image file is treated as an image. Text
/// preserves raw content; color cards also set color. HTML-only payloads
/// populate text with a plain-text summary. html is unsanitized raw content;
/// never execute it or fetch its referenced resources.
struct PinPayload {
  QImage  preview;
  QString text;
  QString html;
  QString latex;  ///< P05: detected LaTeX math source (empty if not a formula)
  QColor  color;
  QList<QUrl> files;
  QByteArray  animation;
  QString     animationMime;

  bool isNull() const { return preview.isNull(); }
};

PinPayload pinPayload(const QMimeData* data, QString* error = nullptr);
PinPayload readPinPayload(QString* error = nullptr);
PinPayload localPinPayload(const QString& path, QString* error = nullptr);

/// Image, single local image file, plain text, or CSS hex color. Returns empty
/// preview with error on failure.
QImage pinContent(const QMimeData* data, QString* error = nullptr);

/// Call on the GUI thread. On Wayland, reads the regular clipboard via wl-paste
/// (not primary selection).
QImage readPinClipboard(QString* error = nullptr);

}  // namespace pinpix
