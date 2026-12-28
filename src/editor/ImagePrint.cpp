#include "editor/ImagePrint.h"

#include <QImage>
#include <QPageLayout>
#include <QPainter>
#include <QPrintPreviewDialog>
#include <QPrinter>
#include "i18n/I18n.h"

namespace pinpix {

bool printImagePage(QPaintDevice& page, const QImage& image) {
  // Validate input and prepare the flattened image before beginning the paint
  // device (which may create files or start jobs).
  if (image.isNull()) { return false; }
  QImage paperImage = image;
  if (image.hasAlphaChannel()) {
    paperImage = QImage(image.size(), QImage::Format_RGB32);
    if (paperImage.isNull()) { return false; }
    paperImage.fill(Qt::white);
    QPainter flatten(&paperImage);
    flatten.drawImage(paperImage.rect(), image, image.rect());
  }

  QPainter painter;
  if (!painter.begin(&page)) { return false; }
  // QPrinter's default origin is already at the printable area's top-left; do
  // not subtract margins twice.
  const QRectF bounds = painter.viewport();
  if (bounds.isEmpty()) { return false; }
  QRectF target(
      QPointF(),
      QSizeF(image.size()).scaled(bounds.size(), Qt::KeepAspectRatio));
  target.moveCenter(bounds.center());
  painter.setRenderHint(QPainter::SmoothPixmapTransform);
  painter.setRenderHint(QPainter::LosslessImageRendering);
  painter.drawImage(target, paperImage, QRectF(paperImage.rect()));
  return painter.end();
}

bool showPrintPreviewDialog(const QImage& image, QWidget* parent) {
  if (image.isNull()) { return false; }
  QPrinter printer(QPrinter::HighResolution);
  printer.setDocName(QStringLiteral("PinPix"));
  printer.setPageOrientation(image.width() > image.height()
                                 ? QPageLayout::Landscape
                                 : QPageLayout::Portrait);
  QPrintPreviewDialog preview(&printer, parent);
  preview.setWindowTitle(i18n::tr("PinPix · Print Preview"));
  bool printed = false;
  QObject::connect(&preview,
                   &QPrintPreviewDialog::paintRequested,
                   &preview,
                   [&](QPrinter* targetPrinter) {
                     if (targetPrinter) {
                       printed = printImagePage(*targetPrinter, image);
                     }
                   });
  preview.exec();
  return printed;
}

}  // namespace pinpix
