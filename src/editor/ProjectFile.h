#pragma once

#include <QIODevice>
#include "editor/LayeredImage.h"

namespace pinpix {

// Per-layer text limit measured in QString UTF-16 code units.
inline constexpr int kMaxAnnotationTextLength = 32768;

// Validates only project format limits without inspecting base pixels; PNG
// encoding or I/O may still fail.
bool canSaveProject(const LayeredImage& image, QString* error = nullptr);

// Editable projects preserve the cropped base image (including redacted pixels)
// and current layers, without undo history. Caller specifies the path; existing
// files or the output document remain unchanged on failure.
bool saveProject(const QString&      path,
                 const LayeredImage& image,
                 QString*            error = nullptr);
bool loadProject(const QString& path,
                 LayeredImage*  image,
                 QString*       error = nullptr);

// Streams one project per call for chaining multiple projects in a pin session.
// Caller opens the device and aborts the transaction on write failure; reading
// requires a seekable device and checks remainingPixels before decoding.
bool writeProject(QIODevice&          device,
                  const LayeredImage& image,
                  QString*            error = nullptr);
bool readProject(QIODevice&    device,
                 LayeredImage* image,
                 QString*      error           = nullptr,
                 quint64       remainingPixels = 64ull * 1024 * 1024);

}  // namespace pinpix
