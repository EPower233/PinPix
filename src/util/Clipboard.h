// Clipboard: routes by session between Wayland (wl-copy) and X11 (xclip/xsel),
// preserving images, GIFs, and text after PinPix exits, falling back to
// QClipboard if CLI tools are missing.
#pragma once

#include <QByteArray>
#include <QImage>
#include <QList>
#include <QString>
#include <QUrl>

namespace pinpix {

class Clipboard {
public:
  /// Whether the current session is Wayland (checks Qt platform plugin first,
  /// then XDG_SESSION_TYPE / WAYLAND_DISPLAY)
  static bool isWaylandSession();
  static bool wlCopyAvailable();
  static bool xclipAvailable();
  static bool xselAvailable();
  /// Whether persistent clipboard CLI tools are available for text in the
  /// current session
  static bool clipboardToolAvailable();
  /// Whether persistent clipboard CLI tools are available for binary/image MIME
  /// types (wl-copy on Wayland, xclip on X11; xsel supports text only).
  static bool    imageClipboardToolAvailable();
  static QString preferredToolName();

  /// Copy an image to the system clipboard. When requirePersistent is true
  /// (e.g. one-shot CLI mode), refuses to fall back to in-process QClipboard so
  /// pre-existing clipboard contents are preserved on failure.
  static bool copyImage(const QImage& image,
                        QString*      error             = nullptr,
                        bool          requirePersistent = false);
  /// Write raw bytes with an explicit MIME type to the persistent clipboard
  /// (wl-copy on Wayland, xclip on X11).
  static bool copyData(const QByteArray& bytes,
                       const QString&    mimeType,
                       QString*          error = nullptr);
  /// Write encoded PNG bytes directly to the persistent clipboard (supports
  /// tall PNGs exceeding Qt's 32767px limit). Does not fall back to
  /// QClipboard::setImage, which may clamp dimensions.
  static bool copyPngBytes(const QByteArray& png, QString* error = nullptr);
  /// Copy plain text (e.g., OCR results) via wl-copy or xclip/xsel, falling
  /// back to QClipboard.
  static bool copyText(const QString& text, QString* error = nullptr);
  /// Copy a list of local file URLs (text/uri-list) to the persistent
  /// clipboard.
  static bool copyFileUrls(const QList<QUrl>& urls, QString* error = nullptr);
  /// Copy an entire file to the clipboard (for GIFs, so animation is preserved
  /// rather than a single frame). Uses wl-copy --type <mime> on Wayland and
  /// xclip -selection clipboard -t <mime> -i on X11.
  static bool copyFile(const QString& path,
                       const QString& mimeType,
                       QString*       error = nullptr);
};

}  // namespace pinpix
