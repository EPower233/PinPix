#include "pin/PinContent.h"
#include "i18n/I18n.h"
#include "pin/PinCard.h"
#include "util/LatexRenderer.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <QBuffer>
#include <QClipboard>
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QImageReader>
#include <QMimeData>
#include <QMimeDatabase>
#include <QPainter>
#include <QPalette>
#include <QPixmap>
#include <QProcess>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTextLayout>
#include <QUrl>
#include <QtEndian>
#include <QtMath>
#include <cmath>
#include <utility>

namespace pinpix {
namespace {

constexpr int     maxBytes         = 64 * 1024 * 1024;
constexpr int     maxText          = 16384;
constexpr int     maxMetadata      = 64 * 1024;
constexpr int     maxFiles         = 64;
const QStringList imageTypes       = {QStringLiteral("image/apng"),
                                      QStringLiteral("image/gif"),
                                      QStringLiteral("image/webp"),
                                      QStringLiteral("image/png"),
                                      QStringLiteral("image/jpeg"),
                                      QStringLiteral("image/bmp"),
                                      QStringLiteral("image/tiff"),
                                      QStringLiteral("image/avif")};
const QStringList legacyImageTypes = {QStringLiteral("image/png"),
                                      QStringLiteral("image/jpeg"),
                                      QStringLiteral("image/webp"),
                                      QStringLiteral("image/gif"),
                                      QStringLiteral("image/bmp"),
                                      QStringLiteral("image/tiff"),
                                      QStringLiteral("image/avif")};
const QString     uriList          = QStringLiteral("text/uri-list");
const QString     plainText        = QStringLiteral("text/plain");
const QString     utf8Text         = QStringLiteral("text/plain;charset=utf-8");
const QString     htmlText         = QStringLiteral("text/html");
const QString     utf8Html         = QStringLiteral("text/html;charset=utf-8");

PinPayload fail(QString* error, const QString& message) {
  if (error) { *error = message; }
  return {};
}

bool fits(const QSize& size) {
  return !size.isEmpty() && size.width() <= 32768 && size.height() <= 32768
         && qint64(size.width()) * size.height() <= 40'000'000;
}

bool hasAnimationControl(QByteArrayView png) {
  // acTL must precede IDAT. Never match arbitrary "acTL" bytes in pixels or
  // text.
  if (png.size() < 33) { return false; }
  png = png.sliced(33);
  for (int i = 0; i < 4096 && png.size() >= 12; ++i) {
    const quint32 length = qFromBigEndian<quint32>(png.data());
    if (length > png.size() - 12) { return false; }
    const auto kind = png.sliced(4, 4);
    if (kind == "IDAT" || kind == "IEND") { return false; }
    if (kind == "acTL") {
      return length == 8 && qFromBigEndian<quint32>(png.data() + 8) > 0;
    }
    png = png.sliced(length + 12);
  }
  return false;
}

PinPayload decode(QByteArray bytes, QString* error) {
  if (bytes.size() > maxBytes) {
    return fail(error,
                i18n::tr("Image exceeds 64 MiB; please downscale it first"));
  }
  QBuffer buffer(&bytes);
  buffer.open(QIODevice::ReadOnly);
  // Sniff by content and restrict strictly to raster formats to avoid SVG
  // external resources or other documents.
  const QByteArray format = QImageReader::imageFormat(&buffer).toLower();
  if (!imageTypes.contains(QStringLiteral("image/")
                           + QString::fromLatin1(format))) {
    return fail(error,
                i18n::tr("Unrecognized image format. Please try copying a PNG "
                         "or JPEG image."));
  }
  QImageReader reader(&buffer, format);
  reader.setAutoDetectImageFormat(false);
  reader.setAutoTransform(true);
  if (!fits(reader.size())) {
    return fail(error,
                i18n::tr("Image dimensions are invalid or exceed pin limit"));
  }
  PinPayload result;
  result.preview = reader.read();
  if (!fits(result.preview.size())) {
    return fail(error, i18n::tr("Failed to decode image"));
  }
  if (format == "gif") {
    result.animationMime = QStringLiteral("image/gif");
  } else if (format == "webp" && bytes.size() >= 30
             && bytes.sliced(12, 4) == "VP8X" && (bytes.at(20) & 0x02)) {
    result.animationMime = QStringLiteral("image/webp");
  } else if ((format == "png" || format == "apng")
             && hasAnimationControl(bytes)) {
    result.animationMime = QStringLiteral("image/apng");
  }
  if (!result.animationMime.isEmpty()) { result.animation = std::move(bytes); }
  return result;
}

bool safeUrl(const QUrl& url) {
  const QString path = url.toLocalFile();
  return url.isValid() && url.isLocalFile() && url.authority().isEmpty()
         && !url.hasFragment() && !url.hasQuery() && path.startsWith(u'/')
         && !path.startsWith(QLatin1String("//")) && !path.endsWith(u'/')
         && !path.contains(QChar::Null)
         && !path.contains(QChar::ReplacementCharacter) && path.size() <= 4096
         && path.isValidUtf16();
}

// Pin directories by descriptor. Check the final entry without following links,
// then verify the opened descriptor before reading. File lists need no data
// reads.
bool regularFile(const QString& path, QFile* file, QDeadlineTimer deadline) {
  const auto parts = path.split(u'/', Qt::SkipEmptyParts);
  if (parts.isEmpty() || parts.size() > 256
      || parts.contains(QStringLiteral(".."))) {
    return false;
  }
  constexpr int flags = O_PATH | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW;
  int           dir   = ::open("/", flags);
  if (dir < 0) { return false; }
  const auto close = qScopeGuard([&] { ::close(dir); });
  for (qsizetype i = 0; i < parts.size() - 1; ++i) {
    if (deadline.hasExpired()) { return false; }
    const int next
        = ::openat(dir, QFile::encodeName(parts.at(i)).constData(), flags);
    if (next < 0) { return false; }
    ::close(dir);
    dir = next;
  }
  const auto  name = QFile::encodeName(parts.last());
  struct stat entry{};
  if (::fstatat(dir, name.constData(), &entry, AT_SYMLINK_NOFOLLOW)
      || !S_ISREG(entry.st_mode)) {
    return false;
  }
  if (!file) { return true; }
  const int fd = ::openat(dir,
                          name.constData(),
                          O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK | O_RDONLY);
  if (fd < 0) { return false; }
  struct stat opened{};
  if (::fstat(fd, &opened) == 0 && S_ISREG(opened.st_mode)
      && entry.st_dev == opened.st_dev && entry.st_ino == opened.st_ino
      && file->open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle)) {
    return true;
  }
  ::close(fd);
  return false;
}

QColor hexColor(QString value) {
  if (!value.startsWith(QLatin1Char('#'))) { return {}; }
  value.remove(0, 1);
  if (value.size() == 3 || value.size() == 4) {
    QString expanded;
    for (QChar c : std::as_const(value)) { expanded += QString(2, c); }
    value = expanded;
  }
  if (value.size() != 6 && value.size() != 8) { return {}; }
  // CSS puts alpha last (#RRGGBBAA), whereas 8-digit QColor expects #AARRGGBB.
  if (value.size() == 8) { value = value.right(2) + value.left(6); }
  return QColor::fromString(QLatin1Char('#') + value);
}

bool cssNumber(const QString& text, double& number) {
  static const QRegularExpression numeric(QStringLiteral(
      R"(^[+-]?(?:[0-9]+(?:\.[0-9]+)?|\.[0-9]+)(?:e[+-]?[0-9]+)?$)"));
  if (!numeric.match(text).hasMatch()) { return false; }
  bool ok;
  number = text.toDouble(&ok);
  return ok && std::isfinite(number);
}

bool fraction(QString text, double maximum, double& result) {
  if (text.endsWith(u'%')) {
    text.chop(1);
    maximum = 100;
  }
  double value;
  if (!cssNumber(text, value) || value < 0 || value > maximum) { return false; }
  result = value / maximum;
  return true;
}

QColor cssColor(QString value) {
  if (value.size() > 128) { return {}; }
  if (value.startsWith(u'#')) { return hexColor(value); }
  value           = value.toLower();
  const auto open = value.indexOf(u'(');
  if (open < 0 || !value.endsWith(u')')) { return {}; }
  const auto fn  = value.left(open);
  const bool hsl = fn == QLatin1String("hsl") || fn == QLatin1String("hsla");
  if (!hsl && fn != QLatin1String("rgb") && fn != QLatin1String("rgba")) {
    return {};
  }

  const auto body
      = value.sliced(open + 1, value.size() - open - 2).simplified();
  QStringList parts;
  if (body.contains(u',')) {
    parts = body.split(u',');
    for (auto& part : parts) { part = part.trimmed(); }
    if (!hsl && parts.size() >= 3
        && (parts[0].endsWith(u'%') != parts[1].endsWith(u'%')
            || parts[1].endsWith(u'%') != parts[2].endsWith(u'%'))) {
      return {};
    }
  } else {
    const auto groups = body.split(u'/');
    parts             = groups.first().trimmed().split(u' ');
    if (parts.size() != 3 || groups.size() > 2) { return {}; }
    if (groups.size() == 2) { parts.append(groups.last().trimmed()); }
  }
  if (parts.size() != 3 && parts.size() != 4) { return {}; }
  double a = 1, x, y, z;
  if (parts.size() == 4 && !fraction(parts.at(3), 1, a)) { return {}; }
  if (!hsl) {
    if (!fraction(parts[0], 255, x) || !fraction(parts[1], 255, y)
        || !fraction(parts[2], 255, z)) {
      return {};
    }
    return QColor(qRound(x * 255),
                  qRound(y * 255),
                  qRound(z * 255),
                  qRound(a * 255));
  }
  auto   hue  = parts.first();
  double turn = 360;
  if (hue.endsWith(QLatin1String("turn"))) {
    hue.chop(4);
    turn = 1;
  } else if (hue.endsWith(QLatin1String("grad"))) {
    hue.chop(4);
    turn = 400;
  } else if (hue.endsWith(QLatin1String("rad"))) {
    hue.chop(3);
    turn = 2 * M_PI;
  } else if (hue.endsWith(QLatin1String("deg"))) {
    hue.chop(3);
  }
  if (!cssNumber(hue, x) || !parts[1].endsWith(u'%') || !parts[2].endsWith(u'%')
      || !fraction(parts[1], 100, y) || !fraction(parts[2], 100, z)) {
    return {};
  }
  x = std::fmod(x, turn) / turn;
  return QColor::fromRgba(QColor::fromHslF(x < 0 ? x + 1 : x, y, z, a).rgba());
}

QImage colorCard(const QColor& color) {
  const QPalette palette = QGuiApplication::palette();
  QImage         card(288, 168, QImage::Format_ARGB32_Premultiplied);
  card.fill(palette.base().color());
  QPainter    painter(&card);
  const QRect swatch(0, 0, card.width(), 96);
  if (color.alpha() != 255) {
    for (int y = 0; y < swatch.height(); y += 12) {
      for (int x = 0; x < swatch.width(); x += 12) {
        painter.fillRect(x,
                         y,
                         12,
                         12,
                         ((x + y) / 12) % 2 ? Qt::white : Qt::lightGray);
      }
    }
  }
  painter.fillRect(swatch, color);
  QString hex = color.name().toUpper();
  QString rgb = QStringLiteral("RGB   %1,  %2,  %3")
                    .arg(color.red())
                    .arg(color.green())
                    .arg(color.blue());
  if (color.alpha() != 255) {
    hex += color.name(QColor::HexArgb).mid(1, 2).toUpper();
    rgb += QStringLiteral("     α  %1%").arg(qRound(color.alphaF() * 100));
  }
  QFont font = QGuiApplication::font();
  font.setPixelSize(21);
  font.setWeight(QFont::DemiBold);
  painter.setFont(font);
  painter.setPen(palette.text().color());
  painter.drawText(QRect(16, 102, 256, 32),
                   Qt::AlignVCenter | Qt::AlignLeft,
                   hex);
  font.setPixelSize(14);
  font.setWeight(QFont::Normal);
  painter.setFont(font);
  painter.drawText(QRect(16, 132, 256, 26),
                   Qt::AlignVCenter | Qt::AlignLeft,
                   rgb);
  return card;
}

PinPayload textCard(QString text, QString* error, const QString& html = {}) {
  if (text.size() > maxText) {
    return fail(error,
                i18n::tr("Text is too long; please pin in smaller segments"));
  }
  if (!text.isValidUtf16() || text.contains(QChar::Null)) {
    return fail(error, i18n::tr("Invalid clipboard text encoding"));
  }
  if (text.trimmed().isEmpty()) {
    return fail(error, i18n::tr("No visible text in clipboard"));
  }
  PinPayload result;
  result.text  = text;
  result.html  = html;
  result.color = cssColor(text.trimmed());
  if (result.color.isValid()) {
    result.preview = colorCard(result.color);
    return result;
  }
  if (html.isEmpty() && LatexRenderer::isLatexExpression(text)) {
    const QPalette       palette = QGuiApplication::palette();
    LatexRenderer::Style style;
    style.foreground       = palette.text().color();
    style.background       = palette.base().color();
    const QString formula  = LatexRenderer::stripDelimiters(text);
    const QImage  rendered = LatexRenderer::renderImage(formula, style);
    if (!rendered.isNull()) {
      result.latex   = formula;
      result.preview = rendered;
      return result;
    }
  }

  // QTextLayout renders plain text only; preserves indentation and blank lines
  // without parsing HTML or loading links.
  text.replace(QLatin1String("\r\n"), QLatin1String("\n"));
  text.replace(QLatin1Char('\r'), QChar::LineSeparator);
  text.replace(QLatin1Char('\n'), QChar::LineSeparator);
  QFont font = QGuiApplication::font();
  font.setPixelSize(19);
  QTextOption option;
  option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
  option.setTabStopDistance(40);
  QTextLayout layout(text, font);
  layout.setTextOption(option);
  int width  = 48;
  int height = 0;
  layout.beginLayout();
  while (true) {
    QTextLine line = layout.createLine();
    if (!line.isValid()) { break; }
    line.setLineWidth(680);
    line.setPosition(QPointF(0, height));
    width = qMax(width, qCeil(line.naturalTextWidth()));
    height += qCeil(line.height()) + 4;
    if (height > 4064 || width > 1024) {
      layout.endLayout();
      return fail(error,
                  i18n::tr("Text layout exceeds pin bounds; please pin in "
                           "smaller segments"));
    }
  }
  layout.endLayout();
  const QPalette palette = QGuiApplication::palette();
  QImage card(width + 44, height + 32, QImage::Format_ARGB32_Premultiplied);
  card.fill(palette.base().color());
  QPainter painter(&card);
  painter.fillRect(0, 0, 4, card.height(), palette.highlight());
  painter.setPen(palette.text().color());
  layout.draw(&painter, QPointF(24, 14));
  result.preview = card;
  return result;
}

PinPayload localFiles(const QList<QUrl>& urls,
                      bool               rich,
                      QDeadlineTimer     deadline,
                      QString*           error) {
  if (!rich && urls.size() != 1) {
    return fail(error,
                i18n::tr("Only one local image can be pinned at a time"));
  }
  if (urls.isEmpty() || urls.size() > maxFiles) {
    return fail(error, i18n::tr("Pin 1 to 64 local files at a time"));
  }

  QFile       file;
  QStringList names;
  qsizetype   total = 0;
  QFont       font  = QGuiApplication::font();
  font.setPixelSize(19);
  const QFontMetrics metrics(font);
  for (const auto& url : urls) {
    if (!safeUrl(url)) {
      return fail(
          error,
          i18n::tr("Only local files are supported; cannot open this link"));
    }
    total += url.toEncoded().size();
    if (total > maxMetadata) {
      return fail(error, i18n::tr("File list is too long"));
    }
    const auto path = url.toLocalFile();
    if (!regularFile(path, urls.size() == 1 ? &file : nullptr, deadline)) {
      return fail(error,
                  i18n::tr("Please select a readable regular local file "
                           "(folders and symlinks are not supported)"));
    }
    if (deadline.hasExpired()) {
      return fail(error, i18n::tr("Timed out reading local file"));
    }
    QString name = QFileInfo(path).fileName();
    for (QChar& ch : name) {
      if (ch.category() == QChar::Other_Control
          || ch.category() == QChar::Other_Format || ch == QChar::LineSeparator
          || ch == QChar::ParagraphSeparator) {
        ch = QChar::ReplacementCharacter;
      }
    }
    names.append(metrics.elidedText(name, Qt::ElideMiddle, 620));
  }
  if (urls.size() == 1) {
    // A malformed or unsupported image must not silently turn into a file card.
    const auto path = urls.first().toLocalFile();
    const auto mime
        = QMimeDatabase().mimeTypeForFile(path, QMimeDatabase::MatchExtension);
    const auto size = file.size();
    const bool picture
        = !rich || mime.name().startsWith(QLatin1String("image/"))
          || path.endsWith(QLatin1String(".apng"), Qt::CaseInsensitive)
          || (size > 0
              && QMimeDatabase()
                     .mimeTypeForData(file.peek(512))
                     .name()
                     .startsWith(QLatin1String("image/")));
    if (picture) {
      if (size <= 0 || size > maxBytes) {
        return fail(
            error,
            i18n::tr("Please select a local image file no larger than 64 MiB"));
      }
      QByteArray bytes;
      bytes.reserve(size);
      while (bytes.size() < size) {
        if (deadline.hasExpired()) {
          return fail(error, i18n::tr("Timed out reading local image"));
        }
        const auto chunk
            = file.read(qMin<qint64>(qint64(256 * 1024), size - bytes.size()));
        if (chunk.isEmpty()) {
          return fail(error, i18n::tr("Failed to read local image file"));
        }
        bytes += chunk;
      }
      return decode(std::move(bytes), error);
    }
  }
  const auto title  = i18n::tr("Local file · %1\n").arg(urls.size());
  PinPayload result = textCard(title + names.join(u'\n'), error);
  if (!result.isNull()) {
    result.text.clear();
    result.files = urls;
  }
  return result;
}

PinPayload richText(QString plain, QString html, QString* error) {
  if (html.size() > maxMetadata || html.contains(QChar::Null)
      || !html.isValidUtf16() || html.toUtf8().size() > maxMetadata) {
    if (plain.isEmpty()) {
      return fail(error, i18n::tr("HTML is too long or has invalid encoding"));
    }
    html.clear();
  }
  if (plain.isEmpty() && !html.isEmpty()) { plain = pinHtmlText(html); }
  return textCard(plain, error, html);
}

QString offeredType(const QStringList& formats, const QString& type) {
  for (const auto& name : formats) {
    if (name.size() > 128) { continue; }
    QString normalized = name.trimmed();
    normalized.replace(QLatin1String("; "), QLatin1String(";"));
    if (normalized.compare(type, Qt::CaseInsensitive) == 0) { return name; }
  }
  return {};
}

PinPayload uriPayload(const QByteArray& bytes,
                      bool              rich,
                      QDeadlineTimer    deadline,
                      QString*          error) {
  if (bytes.size() > maxMetadata || bytes.contains('\0')
      || !bytes.isValidUtf8()) {
    return fail(error, i18n::tr("File list is too long or link is invalid"));
  }
  QList<QUrl> urls;
  for (const auto& line : bytes.split('\n')) {
    const auto item = line.trimmed();
    if (item.isEmpty() || item.startsWith('#')) { continue; }
    if (urls.size() >= maxFiles) {
      return fail(error,
                  i18n::tr("You can pin at most 64 local files at a time"));
    }
    urls.append(QUrl::fromEncoded(item, QUrl::StrictMode));
  }
  return localFiles(urls, rich, deadline, error);
}

PinPayload parse(const QMimeData* data, bool rich, QString* error) {
  if (error) { error->clear(); }
  if (!data) { return fail(error, i18n::tr("Clipboard is empty")); }
  const QStringList formats = data->formats();
  for (const QString& type : rich ? imageTypes : legacyImageTypes) {
    const auto actual = offeredType(formats, type);
    if (!actual.isEmpty()) { return decode(data->data(actual), error); }
  }
  if (data->hasImage()) {
    const QVariant value = data->imageData();
    PinPayload     result;
    result.preview = value.metaType() == QMetaType::fromType<QPixmap>()
                         ? value.value<QPixmap>().toImage()
                         : value.value<QImage>();
    if (!result.isNull()) {
      return fits(result.preview.size())
                 ? result
                 : fail(error, i18n::tr("Image dimensions exceed pin limit"));
    }
  }
  if (data->hasUrls()) {
    return localFiles(data->urls(), rich, QDeadlineTimer(2500), error);
  }
  const auto uris = offeredType(formats, uriList);
  if (!uris.isEmpty()) {
    return uriPayload(data->data(uris), rich, QDeadlineTimer(2500), error);
  }
  if (rich && data->hasColor()) {
    PinPayload result;
    result.color = data->colorData().value<QColor>();
    if (result.color.isValid()) {
      result.preview = colorCard(result.color);
      result.text    = result.color.name();
      if (result.color.alpha() != 255) {
        result.text += result.color.name(QColor::HexArgb).mid(1, 2);
      }
      if (data->hasText()) {
        const auto original = data->text();
        if (original.size() <= maxText && original.isValidUtf16()
            && !original.contains(QChar::Null)
            && !original.trimmed().isEmpty()) {
          result.text = original;
        }
      }
      return result;
    }
  }
  QString text, html;
  if (data->hasText()) {
    text = data->text();
  } else {
    for (const auto& type :
         {utf8Text, plainText, QStringLiteral("UTF8_STRING")}) {
      const auto actual = offeredType(formats, type);
      if (actual.isEmpty()) { continue; }
      const auto bytes = data->data(actual);
      if (bytes.size() > maxMetadata || !bytes.isValidUtf8()) {
        return fail(error,
                    i18n::tr("Text is too long or has invalid encoding"));
      }
      text = QString::fromUtf8(bytes);
      break;
    }
  }
  if (rich) {
    if (data->hasHtml()) {
      html = data->html();
    } else {
      auto format = offeredType(formats, utf8Html);
      if (format.isEmpty()) { format = offeredType(formats, htmlText); }
      if (!format.isEmpty()) {
        const auto bytes = data->data(format);
        if (bytes.size() <= maxMetadata && bytes.isValidUtf8()) {
          html = QString::fromUtf8(bytes);
        }
      }
    }
  }
  if (!text.isEmpty() || !html.isEmpty()) {
    return richText(text, html, error);
  }
  return fail(
      error,
      i18n::tr("Please copy an image, local file, text, or color first"));
}

// Read in chunks under a total timeout to prevent waitForFinished from
// buffering unbounded data.
QByteArray paste(const QString&     program,
                 const QStringList& args,
                 int                limit,
                 QDeadlineTimer     deadline,
                 QString*           error,
                 bool&              transportFailed) {
  if (deadline.hasExpired()) {
    *error = i18n::tr("Timed out reading clipboard");
    return {};
  }
  QProcess process;
  process.setStandardErrorFile(QProcess::nullDevice());
  process.start(program, args, QIODevice::ReadOnly);
  if (!process.waitForStarted(int(deadline.remainingTime()))) {
    transportFailed = !deadline.hasExpired();
    *error          = i18n::tr("Failed to start wl-paste");
    return {};
  }
  QByteArray result;
  do {
    if (process.state() != QProcess::NotRunning) {
      process.waitForReadyRead(int(deadline.remainingTime()));
    }
    if (deadline.hasExpired()
        || result.size() + process.bytesAvailable() > limit) {
      process.kill();
      process.waitForFinished(250);
      *error = deadline.hasExpired() ? i18n::tr("Timed out reading clipboard")
                                     : i18n::tr(
                                           "Clipboard content is too large; "
                                           "shrink the image or copy in parts");
      return {};
    }
    result += process.readAllStandardOutput();
  } while (process.state() != QProcess::NotRunning);
  if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
    transportFailed = true;
    *error = i18n::tr("Failed to read clipboard. Please copy again and retry.");
    return {};
  }
  return result;
}

}  // namespace

PinPayload pinPayload(const QMimeData* data, QString* error) {
  return parse(data, true, error);
}

PinPayload localPinPayload(const QString& path, QString* error) {
  if (error) { error->clear(); }
  if (path.isEmpty() || path.contains(QChar::Null)
      || path.contains(QLatin1String("://"))) {
    return fail(error, i18n::tr("Please select a local file"));
  }
  const auto absolute = QDir::isAbsolutePath(path)
                            ? path
                            : QDir::current().absoluteFilePath(path);
  return localFiles({QUrl::fromLocalFile(absolute)},
                    true,
                    QDeadlineTimer(2500),
                    error);
}

QImage pinContent(const QMimeData* data, QString* error) {
  return parse(data, false, error).preview;
}

// Overridable binary path; tests substitute a temporary script to mock Wayland
// clipboard sources.
namespace pin_detail {
static PinPayload wayland(const QString& program,
                          bool           rich,
                          QString*       error,
                          bool&          transportFailed) {
  error->clear();
  transportFailed = false;
  const QDeadlineTimer deadline(2500);
  const QByteArray     list = paste(program,
                                    {QStringLiteral("--list-types")},
                                    maxMetadata,
                                    deadline,
                                    error,
                                    transportFailed);
  if (!error->isEmpty()) { return {}; }
  const auto offered = QString::fromUtf8(list).split(u'\n', Qt::SkipEmptyParts);
  QStringList preferred = rich ? imageTypes : legacyImageTypes;
  preferred << uriList;
  if (rich) { preferred << utf8Html << htmlText; }
  preferred << utf8Text << plainText << QStringLiteral("UTF8_STRING");
  for (const QString& type : std::as_const(preferred)) {
    const auto actual = offeredType(offered, type);
    if (actual.isEmpty()) { continue; }
    const bool image = imageTypes.contains(type);
    // wl-paste does not promise a stable owner across invocations. Fetch
    // exactly one representation and derive any plain text from that reply.
    const auto bytes = paste(
        program,
        {QStringLiteral("--no-newline"), QStringLiteral("--type"), actual},
        image ? maxBytes : maxMetadata,
        deadline,
        error,
        transportFailed);
    if (!error->isEmpty()) { return {}; }
    if (image) { return decode(bytes, error); }
    if (type == uriList) { return uriPayload(bytes, rich, deadline, error); }
    if (!bytes.isValidUtf8() || bytes.contains('\0')) {
      return fail(error, i18n::tr("Invalid clipboard text encoding"));
    }
    if (type == htmlText || type == utf8Html) {
      return richText({}, QString::fromUtf8(bytes), error);
    }
    return textCard(QString::fromUtf8(bytes), error);
  }
  return fail(error, i18n::tr("No pinnable image, file, or text in clipboard"));
}

QImage readWayland(const QString& program, QString* error) {
  QString message;
  bool    failed;
  return wayland(program, false, error ? error : &message, failed).preview;
}

PinPayload readWaylandPayload(const QString& program, QString* error) {
  QString message;
  bool    failed;
  return wayland(program, true, error ? error : &message, failed);
}
}  // namespace pin_detail

static PinPayload readClipboard(bool rich, QString* error) {
  QClipboard* clipboard = QGuiApplication::clipboard();
  // Blocking on wl-paste when this process owns the clipboard would deadlock
  // Qt's own selection offer.
  if (QGuiApplication::platformName().startsWith(QLatin1String("wayland"))
      && clipboard && !clipboard->ownsClipboard()) {
    const QString program
        = QStandardPaths::findExecutable(QStringLiteral("wl-paste"));
    if (!program.isEmpty()) {
      QString message;
      bool    failed;
      auto    result = pin_detail::wayland(program, rich, &message, failed);
      if (!failed || !QGuiApplication::focusWindow()) {
        if (error) { *error = message; }
        return result;
      }
      // Foreground only. Discard the failed transfer in its entirety.
    } else if (!QGuiApplication::focusWindow()) {
      return fail(error,
                  i18n::tr("Background pinning requires wl-paste; please "
                           "install wl-clipboard"));
    }
  }
  return parse(clipboard ? clipboard->mimeData() : nullptr, rich, error);
}

PinPayload readPinPayload(QString* error) {
  return readClipboard(true, error);
}

QImage readPinClipboard(QString* error) {
  return readClipboard(false, error).preview;
}

}  // namespace pinpix
