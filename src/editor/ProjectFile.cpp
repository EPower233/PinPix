#include "editor/ProjectFile.h"

#include <QBuffer>
#include <QCryptographicHash>
#include <QDataStream>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QSaveFile>
#include <QtEndian>
#include "i18n/I18n.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace pinpix {
namespace {

// v1: magic, u32 version=1, u32 layer block bytes, u32 PNG bytes, layer block,
// RGBA8 PNG, SHA-256(layer block || PNG).
// v2: same outer container with version=2, layer block starts with a 0xA2
// marker after layer count and appends compact per-layer extension fields so v1
// files remain byte-for-byte compatible and flipping a v1 version byte to 2
// still fails.
constexpr QByteArrayView kMagic("PINPIX\r\n", 8);
constexpr QByteArrayView kLegacyMagic("PINKDE\r\n", 8);
constexpr quint32        kVersionV1     = 1;
constexpr quint32        kVersionV2     = 2;
constexpr quint8         kV2Marker      = 0xA2;
constexpr int            kHeaderBytes   = 20;
constexpr int            kDigestBytes   = 32;
constexpr quint32        kMaxLayers     = 4096;
constexpr quint32        kMaxPoints     = 1'000'000;
constexpr quint32        kMaxTotalText  = 262'144;
constexpr quint32        kMaxLayerBytes = 18 * 1024 * 1024;
constexpr quint32        kMaxPngBytes   = 272 * 1024 * 1024;
constexpr quint32        kMaxSide       = 65'535;
constexpr quint64        kMaxPixels     = 64 * 1024 * 1024;

// Stable IDs independent of future changes in ToolKind declaration order.
// First 9 entries are v1; entries 9..14 are v2 tools.
constexpr std::array kTools{ToolKind::Arrow,
                            ToolKind::Rectangle,
                            ToolKind::Ellipse,
                            ToolKind::Pen,
                            ToolKind::Text,
                            ToolKind::Highlight,
                            ToolKind::Blur,
                            ToolKind::Mosaic,
                            ToolKind::Number,
                            ToolKind::Polyline,
                            ToolKind::Spotlight,
                            ToolKind::Magnifier,
                            ToolKind::Watermark,
                            ToolKind::Eraser,
                            ToolKind::Inpaint};
constexpr size_t     kV1ToolCount = 9;

bool fail(QString* error, const QString& message) {
  if (error) { *error = message; }
  return false;
}

bool validSize(quint32 width, quint32 height) {
  return width && width <= kMaxSide && height && height <= kMaxSide
         && quint64(width) * height <= kMaxPixels;
}

bool validRatio(double value) {
  return std::isfinite(value) && value >= 1.0 / 16 && value <= 16;
}

bool validView(const LayeredImage& image) {
  const auto& t    = image.orientation;
  const auto  axis = [](double x, double y) {
    return (x == 0 && std::abs(y) == 1) || (y == 0 && std::abs(x) == 1);
  };
  return validRatio(image.scale) && t.m13() == 0 && t.m23() == 0 && t.m33() == 1
         && t.dx() == 0 && t.dy() == 0 && axis(t.m11(), t.m12())
         && axis(t.m21(), t.m22()) && axis(t.m11(), t.m21());
}

bool validLayer(const Annotation& a, bool allowV2) {
  if (a.width < 1 || a.width > 128 || !a.color.isValid()
      || !std::isfinite(a.opacity) || a.opacity < 0 || a.opacity > 1
      || !a.text.isValidUtf16() || !a.fontFamily.isValidUtf16()
      || a.fontFamily.size() > 256) {
    return false;
  }
  if (!std::isfinite(a.rotationDeg) || !std::isfinite(a.magnifierZoom)
      || !std::isfinite(a.watermarkAngle)
      || (a.hasCallout
          && (!std::isfinite(a.calloutTarget.x())
              || !std::isfinite(a.calloutTarget.y())))) {
    return false;
  }
  for (const auto& p : a.points) {
    if (!std::isfinite(p.x()) || !std::isfinite(p.y())
        || std::abs(p.x()) > 1'000'000 || std::abs(p.y()) > 1'000'000) {
      return false;
    }
  }
  if (!a.isValid()) { return false; }
  switch (a.kind) {
    case ToolKind::Text:
    case ToolKind::Number:
      return a.points.size() == 1;
    case ToolKind::Watermark:
      return allowV2 && a.points.size() == 1;
    case ToolKind::Pen:
    case ToolKind::Highlight:
      return a.points.size() >= 2;
    case ToolKind::Polyline:
    case ToolKind::Eraser:
    case ToolKind::Inpaint:
      return allowV2 && a.points.size() >= 2;
    case ToolKind::Arrow:
      return a.points.size() == 2 || a.points.size() == 3;
    case ToolKind::Magnifier:
      return allowV2 && (a.points.size() == 2 || a.points.size() == 3);
    case ToolKind::Spotlight:
      return allowV2 && a.points.size() == 2;
    case ToolKind::Rectangle:
    case ToolKind::Ellipse:
      return a.points.size() == 2;
    case ToolKind::Blur:
    case ToolKind::Mosaic:
      return (a.points.size() == 2)
             || (allowV2 && a.brushMode && a.points.size() >= 2);
    default:
      return false;
  }
}

struct Budget {
  qsizetype pointsLeft = kMaxPoints;
  qsizetype textLeft   = kMaxTotalText;

  bool take(qsizetype points, qsizetype chars) {
    if (points > pointsLeft || chars > kMaxAnnotationTextLength
        || chars > textLeft) {
      return false;
    }
    pointsLeft -= points;
    textLeft -= chars;
    return true;
  }
};

bool needsV2Format(const LayeredImage& image) {
  for (const auto& a : image.layers.items()) {
    if (a.hasExtendedProperties()) { return true; }
  }
  return false;
}

bool checkProject(const LayeredImage& image,
                  QDataStream*        out,
                  quint32*            versionOut,
                  QString*            error) {
  if (error) { error->clear(); }
  if (image.isNull() || !validSize(image.base.width(), image.base.height())) {
    return fail(error,
                i18n::tr("Project base image is empty or exceeds limits (max "
                         "65535 per side, 67108864 pixels total)."));
  }
  if (!validView(image) || !validRatio(image.base.devicePixelRatio())) {
    return fail(error, i18n::tr("Invalid project scale, DPR, or orientation."));
  }
  const auto& items = image.layers.items();
  if (items.size() > kMaxLayers) {
    return fail(error, i18n::tr("Projects support up to 4096 layers."));
  }

  const bool useV2 = needsV2Format(image);
  if (versionOut) { *versionOut = useV2 ? kVersionV2 : kVersionV1; }

  if (out) {
    const auto& t = image.orientation;
    *out << image.scale << double(image.base.devicePixelRatio())
         << qint8(t.m11()) << qint8(t.m12()) << qint8(t.m21()) << qint8(t.m22())
         << quint32(items.size());
    if (useV2) { *out << kV2Marker; }
  }
  Budget budget;
  for (const auto& a : items) {
    const auto tool = std::find(kTools.begin(), kTools.end(), a.kind);
    if (!budget.take(a.points.size(), a.text.size())) {
      return fail(error,
                  i18n::tr("Annotation point count or text length in project "
                           "exceeds limit."));
    }
    if (tool == kTools.end()
        || (!useV2 && size_t(tool - kTools.begin()) >= kV1ToolCount)
        || !validLayer(a, useV2)) {
      return fail(error, i18n::tr("Project contains invalid annotations."));
    }
    if (!out) { continue; }
    const quint8 flags = a.visible | (a.locked << 1) | (a.filled << 2);
    const auto   rgba  = a.color.rgba64();
    *out << quint8(tool - kTools.begin()) << flags << quint16(a.width)
         << double(a.opacity) << rgba.red() << rgba.green() << rgba.blue()
         << rgba.alpha() << quint32(a.points.size()) << quint32(a.text.size());
    for (const auto& point : a.points) {
      *out << double(point.x()) << double(point.y());
    }
    for (QChar ch : a.text) { *out << quint16(ch.unicode()); }

    if (useV2) {
      const quint8 extFlags
          = (a.dashed ? 1 : 0) | (a.smoothStroke ? 2 : 0)
            | (a.hasCallout ? 4 : 0) | (a.highlightMultiply ? 8 : 0)
            | (a.brushMode ? 16 : 0) | (a.watermarkTiled ? 32 : 0);
      *out << extFlags << quint8(a.shapeVariant) << quint8(a.arrowStyle)
           << quint8(a.numberStyle) << quint8(a.highlightMode)
           << qint16(a.cornerRadius) << qint16(a.startAngleDeg)
           << qint16(a.spanAngleDeg) << double(a.rotationDeg)
           << double(a.magnifierZoom) << double(a.watermarkAngle)
           << quint32(a.textBackground.rgba()) << quint32(a.textOutline.rgba())
           << double(a.calloutTarget.x()) << double(a.calloutTarget.y())
           << quint16(a.fontFamily.size());
      for (QChar ch : a.fontFamily) { *out << quint16(ch.unicode()); }
    }
  }
  return true;
}

bool decodeLayers(const QByteArray& data,
                  quint32           version,
                  LayeredImage*     image,
                  double*           pixelRatio) {
  const bool  isV2 = (version == kVersionV2);
  QDataStream in(data);
  qint8       m11, m12, m21, m22;
  quint32     count;
  in >> image->scale >> *pixelRatio >> m11 >> m12 >> m21 >> m22 >> count;
  if (in.status() != QDataStream::Ok || count > kMaxLayers
      || !validRatio(*pixelRatio)) {
    return false;
  }
  if (isV2) {
    quint8 marker = 0;
    in >> marker;
    if (in.status() != QDataStream::Ok || marker != kV2Marker) { return false; }
  }
  image->orientation = QTransform(m11, m12, m21, m22, 0, 0);
  if (!validView(*image)) { return false; }
  QVector<Annotation> items;
  items.reserve(count);
  Budget       budget;
  const size_t maxTool = isV2 ? kTools.size() : kV1ToolCount;
  for (quint32 i = 0; i < count; ++i) {
    Annotation a;
    quint8     tool, flags;
    quint16    width, r, g, b, alpha;
    quint32    points, chars;
    in >> tool >> flags >> width >> a.opacity >> r >> g >> b >> alpha >> points
        >> chars;
    if (in.status() != QDataStream::Ok || tool >= maxTool || flags > 7
        || !budget.take(points, chars)
        || in.device()->bytesAvailable()
               < 16 * qint64(points) + 2 * qint64(chars)) {
      return false;
    }
    a.kind    = kTools[tool];
    a.visible = flags & 1;
    a.locked  = flags & 2;
    a.filled  = flags & 4;
    a.width   = width;
    a.color   = QColor::fromRgba64(r, g, b, alpha);
    a.points.resize(points);
    for (auto& point : a.points) { in >> point.rx() >> point.ry(); }
    a.text.resize(chars);
    for (auto& ch : a.text) {
      quint16 value;
      in >> value;
      ch = QChar(value);
    }
    if (isV2) {
      quint8  extFlags = 0, shapeVar = 0, arrowSty = 0, numSty = 0, hlMode = 0;
      qint16  corner = 0, startDeg = 0, spanDeg = 270;
      quint32 bgRgba = 0, outRgba = 0;
      quint16 fontLen = 0;
      in >> extFlags >> shapeVar >> arrowSty >> numSty >> hlMode >> corner
          >> startDeg >> spanDeg >> a.rotationDeg >> a.magnifierZoom
          >> a.watermarkAngle >> bgRgba >> outRgba >> a.calloutTarget.rx()
          >> a.calloutTarget.ry() >> fontLen;
      if (in.status() != QDataStream::Ok || extFlags > 63 || shapeVar > 2
          || arrowSty > 2 || numSty > 3 || hlMode > 2 || fontLen > 256
          || in.device()->bytesAvailable() < 2 * qint64(fontLen)) {
        return false;
      }
      a.dashed            = extFlags & 1;
      a.smoothStroke      = extFlags & 2;
      a.hasCallout        = extFlags & 4;
      a.highlightMultiply = extFlags & 8;
      a.brushMode         = extFlags & 16;
      a.watermarkTiled    = extFlags & 32;
      a.shapeVariant      = static_cast<ShapeVariant>(shapeVar);
      a.arrowStyle        = static_cast<ArrowStyle>(arrowSty);
      a.numberStyle       = static_cast<NumberStyle>(numSty);
      a.highlightMode     = static_cast<HighlightMode>(hlMode);
      a.cornerRadius      = corner;
      a.startAngleDeg     = startDeg;
      a.spanAngleDeg      = spanDeg;
      a.textBackground    = QColor::fromRgba(bgRgba);
      a.textOutline       = QColor::fromRgba(outRgba);
      a.fontFamily.resize(fontLen);
      for (auto& ch : a.fontFamily) {
        quint16 value;
        in >> value;
        ch = QChar(value);
      }
    }
    if (in.status() != QDataStream::Ok || !validLayer(a, isV2)) {
      return false;
    }
    items.append(std::move(a));
  }
  if (!in.atEnd()) { return false; }
  image->layers.reset(items);
  return true;
}

QSize pngSize(QByteArrayView bytes) {
  if (bytes.size() < 33
      || !bytes.startsWith(QByteArrayView("\x89PNG\r\n\x1a\n\0\0\0\rIHDR", 16))
      || bytes.sliced(24, 5) != QByteArrayView("\x08\x06\0\0\0", 5)) {
    return {};
  }
  const quint32 w = qFromBigEndian<quint32>(bytes.data() + 16);
  const quint32 h = qFromBigEndian<quint32>(bytes.data() + 20);
  return validSize(w, h) ? QSize(int(w), int(h)) : QSize();
}

bool validPngChunks(QByteArrayView bytes) {
  if (!pngSize(bytes).isValid()) { return false; }
  bytes         = bytes.sliced(33);
  bool physical = false, data = false;
  for (int i = 0; i < 100'000 && bytes.size() >= 12; ++i) {
    const quint32 n = qFromBigEndian<quint32>(bytes.data());
    if (n > bytes.size() - 12) { return false; }
    const auto type = bytes.sliced(4, 4);
    if (type == "pHYs" && !physical && !data && n == 9) {
      physical = true;
      if (bytes[16] != 1
          || qFromBigEndian<quint32>(bytes.data() + 8) > 1'000'000
          || qFromBigEndian<quint32>(bytes.data() + 12) > 1'000'000) {
        return false;
      }
    } else if (type == "IDAT") {
      data = true;
    } else {
      return data
             && bytes == QByteArrayView("\0\0\0\0IEND\xae\x42\x60\x82", 12);
    }
    bytes = bytes.sliced(n + 12);
  }
  return false;
}

bool validPngLength(const QSize& size, qsizetype length) {
  const qint64 raw = (qint64(size.width()) * 4 + 1) * size.height();
  return size.isValid() && length <= kMaxPngBytes
         && length <= raw + raw / 50 + 65536;
}

QByteArray digest(const QByteArray& layers, const QByteArray& png) {
  QCryptographicHash hash(QCryptographicHash::Sha256);
  hash.addData(layers);
  hash.addData(png);
  return hash.result();
}

}  // namespace

bool canSaveProject(const LayeredImage& image, QString* error) {
  return checkProject(image, nullptr, nullptr, error);
}

bool writeProject(QIODevice& file, const LayeredImage& image, QString* error) {
  if (!file.isWritable() || file.isTextModeEnabled()) {
    return fail(error,
                i18n::tr("Project file was not opened in binary write mode."));
  }
  QByteArray  layers;
  QDataStream layerStream(&layers, QIODevice::WriteOnly);
  quint32     version = kVersionV1;
  if (!checkProject(image, &layerStream, &version, error)) { return false; }
  if (layerStream.status() != QDataStream::Ok
      || layers.size() > kMaxLayerBytes) {
    return fail(error, i18n::tr("Failed to encode project annotation data."));
  }

  QByteArray png;
  {
    const QImage rgba = image.base.convertToFormat(QImage::Format_RGBA8888);
    const QImage pixels(rgba.constBits(),
                        rgba.width(),
                        rgba.height(),
                        rgba.bytesPerLine(),
                        QImage::Format_RGBA8888);
    QBuffer      buffer(&png);
    if (pixels.isNull() || !buffer.open(QIODevice::WriteOnly)
        || !pixels.save(&buffer, "PNG")
        || !validPngLength(pixels.size(), png.size()) || !validPngChunks(png)) {
      return fail(error,
                  i18n::tr("Failed to encode project base image as PNG."));
    }
  }

  QDataStream out(&file);
  out.writeRawData(kMagic.data(), kMagic.size());
  out << version << quint32(layers.size()) << quint32(png.size());
  if (out.status() != QDataStream::Ok || file.write(layers) != layers.size()
      || file.write(png) != png.size()
      || file.write(digest(layers, png)) != kDigestBytes) {
    return fail(error,
                i18n::tr("Failed to save project: %1").arg(file.errorString()));
  }
  return true;
}

bool readProject(QIODevice&    file,
                 LayeredImage* image,
                 QString*      error,
                 quint64       remainingPixels) {
  if (error) { error->clear(); }
  if (!image || !file.isReadable() || file.isTextModeEnabled()
      || file.isSequential()) {
    return fail(error, i18n::tr("Failed to read project file."));
  }
  const qint64     available = file.bytesAvailable();
  const QByteArray magic     = file.read(kMagic.size());
  if (magic != kMagic && magic != kLegacyMagic) {
    return fail(error, i18n::tr("File is not a PinPix project."));
  }
  QDataStream in(&file);
  quint32     version, layerBytes, pngBytes;
  in >> version >> layerBytes >> pngBytes;
  if (in.status() != QDataStream::Ok
      || (version != kVersionV1 && version != kVersionV2)) {
    return fail(error,
                i18n::tr("Corrupted project header or unsupported version."));
  }
  if (layerBytes > kMaxLayerBytes || pngBytes > kMaxPngBytes || pngBytes < 45
      || available
             < kHeaderBytes + qint64(layerBytes) + pngBytes + kDigestBytes) {
    return fail(error,
                i18n::tr("Project file size is invalid or exceeds limit."));
  }

  LayeredImage candidate;
  double       pixelRatio;
  const auto   layers = file.read(layerBytes);
  if (layers.size() != layerBytes
      || !decodeLayers(layers, version, &candidate, &pixelRatio)) {
    return fail(
        error,
        i18n::tr("Project annotation data is corrupted or exceeds limit."));
  }
  const QSize size = pngSize(file.peek(33));
  if (!validPngLength(size, pngBytes)
      || quint64(size.width()) * size.height() > remainingPixels) {
    return fail(
        error,
        i18n::tr("Invalid project base image format or size exceeds limit."));
  }
  QByteArray png = file.read(pngBytes);
  if (png.size() != pngBytes || file.read(kDigestBytes) != digest(layers, png)
      || pngSize(png) != size || !validPngChunks(png)) {
    return fail(
        error,
        i18n::tr("Project checksum failed; the file may be corrupted."));
  }
  QBuffer buffer(&png);
  buffer.open(QIODevice::ReadOnly);
  QImageReader reader(&buffer, "png");
  reader.setAutoDetectImageFormat(false);
  candidate.base = reader.read();
  if (candidate.isNull() || candidate.base.size() != size) {
    return fail(error,
                i18n::tr("Failed to read project base image: %1")
                    .arg(reader.errorString()));
  }
  candidate.base.setDevicePixelRatio(pixelRatio);
  *image = std::move(candidate);
  return true;
}

bool saveProject(const QString&      path,
                 const LayeredImage& image,
                 QString*            error) {
  QSaveFile file(path);
  file.setDirectWriteFallback(false);
  if (!file.open(QIODevice::WriteOnly)) {
    return fail(error, file.errorString());
  }
  if (!writeProject(file, image, error)) { return false; }
  return file.commit()
         || fail(
             error,
             i18n::tr("Failed to save project: %1").arg(file.errorString()));
}

bool loadProject(const QString& path, LayeredImage* image, QString* error) {
  if (!image || !QFileInfo(path).isFile()) {
    return fail(error, i18n::tr("Please select a local PinPix project file."));
  }
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    return fail(error, file.errorString());
  }
  LayeredImage candidate;
  if (!readProject(file, &candidate, error)) { return false; }
  if (!file.atEnd()) {
    return fail(error, i18n::tr("Project file contains trailing data."));
  }
  *image = std::move(candidate);
  return true;
}

}  // namespace pinpix
