#pragma once

class QImage;
class QPaintDevice;
class QWidget;

namespace pinpix {

/// Scales and centers image inside the printable area of page, flattening
/// transparency onto white.
bool printImagePage(QPaintDevice& page, const QImage& image);

/// Opens a print preview dialog for image.
bool showPrintPreviewDialog(const QImage& image, QWidget* parent = nullptr);

}  // namespace pinpix
