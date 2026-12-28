#pragma once

#include <QImage>
#include <QRect>
#include <QString>
#include <QStringList>
#include <QVector>

namespace pinpix {

struct BarcodeItem {
  QString text;
  QString
      format;  ///< QRCode / EAN-13 / Code128 / DataMatrix / PDF417 / Aztec ...
  QRect boundingRect;
};

struct QrResult {
  QStringList          texts;
  QString              error;
  QVector<BarcodeItem> items;
};

// Local multi-format 1D & 2D barcode decoder (QR, DataMatrix, PDF417, Aztec,
// Code39/93/128, EAN/UPC, ITF, Codabar).
QrResult decodeQr(const QImage& image);

}  // namespace pinpix
