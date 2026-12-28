// Local privacy redaction, object inpainting, and background removal helpers.
#pragma once

#include "editor/Annotation.h"

#include <QImage>
#include <QRect>
#include <QString>
#include <QVector>

namespace pinpix {

struct PrivacyRegion {
  QRect   rect;
  QString category;  ///< email | phone | idcard | card | ip | token | avatar
  QString matchedText;
};

struct OcrWordBox {
  QRect   rect;
  QString text;
  double  confidence = 0.0;
};

namespace ImageSmartTools {

/// Matches PII patterns (email, phone, ID card, bank card, IP, API tokens)
/// against recognized text boxes.
QVector<PrivacyRegion> detectPrivacyInBoxes(const QVector<OcrWordBox>& boxes);

/// Detects privacy regions locally via optional Tesseract TSV text boxes plus
/// skin-tone avatar heuristics.
QVector<PrivacyRegion> detectPrivacyRegions(const QImage& image,
                                            bool          runOcr = true);

/// Converts detected privacy regions into individually editable mosaic
/// annotation layers.
QVector<Annotation> privacyRegionsToMosaicLayers(
    const QVector<PrivacyRegion>& regions,
    double                        scale    = 1.0,
    int                           strength = 10);

/// Local object erasure and background reconstruction:
/// uses offline LaMa ONNX when ready and allowNeural is true, falling back to
/// Telea + harmonic diffusion.
QImage inpaintMask(const QImage& source,
                   const QImage& mask,
                   int           iterations  = 48,
                   bool          allowNeural = true);

/// Local background removal with optional edge refinement:
/// - uses offline ISNet-INT8 / U2-Netp ONNX models when ready and allowNeural
/// is true, falling back to border flood fill;
/// - tolerance: background color tolerance for the flood-fill fallback (1..128,
/// default 36);
/// - refineMask: optional manual refine mask (green > 128 keeps foreground, red
/// > 128 forces transparent).
QImage removeBackground(const QImage& source,
                        int           tolerance   = 36,
                        const QImage& refineMask  = {},
                        bool          allowNeural = true);

}  // namespace ImageSmartTools

}  // namespace pinpix
