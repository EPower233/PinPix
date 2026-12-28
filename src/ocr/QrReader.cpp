#include "ocr/QrReader.h"
#include <ZXing/ReadBarcode.h>
#include <ZXing/ReaderOptions.h>
#include <QPainter>
#include <exception>
#include "i18n/I18n.h"

namespace pinpix {

QrResult decodeQr(const QImage& image) {
  if (image.isNull()) { return {{}, i18n::tr("Failed to read image"), {}}; }

  // Keep the intermediate gray image and ZXing's working set bounded.
  constexpr int maxEdge = 4096;
  const QSize   size = qMax(image.width(), image.height()) > maxEdge
                           ? image.size()
                                 .scaled(maxEdge, maxEdge, Qt::KeepAspectRatio)
                                 .expandedTo(QSize(1, 1))
                           : image.size();
  if (size.width() < 15 || size.height() < 15) {
    return {
        {},
        i18n::tr(
            "Selection too small; include the full QR/barcode and quiet zone"),
        {}};
  }

  QImage gray;
  if (size == image.size() && !image.hasAlphaChannel()) {
    gray = image.convertToFormat(QImage::Format_Grayscale8);
  } else {
    gray = QImage(size, QImage::Format_Grayscale8);
    if (!gray.isNull()) {
      gray.fill(255);
      QPainter painter(&gray);
      painter.setRenderHint(QPainter::SmoothPixmapTransform,
                            size != image.size());
      painter.drawImage(gray.rect(), image, image.rect());
    }
  }
  if (gray.isNull()) {
    return {{},
            i18n::tr("Out of memory; reduce selection size and try again"),
            {}};
  }

  try {
    const ZXing::ImageView view(gray.constBits(),
                                gray.width(),
                                gray.height(),
                                ZXing::ImageFormat::Lum,
                                int(gray.bytesPerLine()));
    ZXing::ReaderOptions   options;
    // M22: Supports all major 2D codes and 1D barcodes
    const auto formats
        = ZXing::BarcodeFormat::QRCode | ZXing::BarcodeFormat::MicroQRCode
          | ZXing::BarcodeFormat::DataMatrix | ZXing::BarcodeFormat::PDF417
          | ZXing::BarcodeFormat::Aztec | ZXing::BarcodeFormat::Code128
          | ZXing::BarcodeFormat::Code39 | ZXing::BarcodeFormat::Code93
          | ZXing::BarcodeFormat::EAN13 | ZXing::BarcodeFormat::EAN8
          | ZXing::BarcodeFormat::UPCA | ZXing::BarcodeFormat::UPCE
          | ZXing::BarcodeFormat::ITF | ZXing::BarcodeFormat::Codabar;
    options.setFormats(formats)
        .setTryRotate(true)
        .setTryInvert(true)
        .setTryHarder(true)
        .setMaxNumberOfSymbols(16)
        .setTextMode(ZXing::TextMode::Plain);
    QStringList          texts;
    QVector<BarcodeItem> items;
    const double         sx = double(image.width()) / double(gray.width());
    const double         sy = double(image.height()) / double(gray.height());
    for (const auto& item : ZXing::ReadBarcodes(view, options)) {
      if (!item.isValid()) { continue; }
      const QString text = QString::fromStdString(item.text());
      if (text.isEmpty()) { continue; }
      if (!texts.contains(text)) { texts.append(text); }
      const auto  pos  = item.position();
      const int   minX = qMin(qMin(pos.topLeft().x, pos.bottomLeft().x),
                              qMin(pos.topRight().x, pos.bottomRight().x));
      const int   maxX = qMax(qMax(pos.topLeft().x, pos.bottomLeft().x),
                              qMax(pos.topRight().x, pos.bottomRight().x));
      const int   minY = qMin(qMin(pos.topLeft().y, pos.topRight().y),
                              qMin(pos.bottomLeft().y, pos.bottomRight().y));
      const int   maxY = qMax(qMax(pos.topLeft().y, pos.topRight().y),
                              qMax(pos.bottomLeft().y, pos.bottomRight().y));
      BarcodeItem b;
      b.text         = text;
      b.format       = QString::fromStdString(ZXing::ToString(item.format()));
      b.boundingRect = QRect(qRound(minX * sx),
                             qRound(minY * sy),
                             qMax(1, qRound((maxX - minX) * sx)),
                             qMax(1, qRound((maxY - minY) * sy)));
      items.append(std::move(b));
    }
    if (!texts.isEmpty()) { return {texts, {}, items}; }
  } catch (const std::exception&) {
    return {{},
            i18n::tr("Failed to decode QR/barcode; try a clearer image"),
            {}};
  }
  return {{},
          i18n::tr("No QR code or barcode recognized. Please enclose the full "
                   "code and surrounding quiet zone."),
          {}};
}

}  // namespace pinpix
