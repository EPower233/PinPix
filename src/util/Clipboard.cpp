#include "util/Clipboard.h"

#include "i18n/I18n.h"
#include "util/Log.h"

#include <QBuffer>
#include <QClipboard>
#include <QFile>
#include <QGuiApplication>
#include <QProcess>
#include <QStandardPaths>

namespace pinpix {

namespace {
QByteArray encodePng(const QImage& image) {
  QByteArray bytes;
  QBuffer    buffer(&bytes);
  if (!buffer.open(QIODevice::WriteOnly)) { return {}; }
  if (!image.save(&buffer, "PNG")) { return {}; }
  return bytes;
}

/// Launch xclip/xsel with stdout/stderr redirected to /dev/null:
/// after reading stdin, xclip/xsel forks a background selection holder and
/// exits immediately; redirecting stdout/stderr to nullDevice prevents
/// QProcess::waitForFinished from blocking on inherited pipes, ensuring X11
/// CLIPBOARD is immediately readable on return and persists after PinPix exits.
bool runX11ClipboardTool(const QString&     program,
                         const QStringList& args,
                         const QByteArray&  stdinBytes,
                         const QString&     stdinFile,
                         QString*           error) {
  QProcess process;
  process.setProgram(program);
  process.setArguments(args);
  process.setStandardOutputFile(QProcess::nullDevice());
  process.setStandardErrorFile(QProcess::nullDevice());
  if (!stdinFile.isEmpty()) { process.setStandardInputFile(stdinFile); }
  process.start();
  if (!process.waitForStarted(2000)) {
    if (error) { *error = i18n::tr("Failed to start %1").arg(program); }
    return false;
  }
  if (stdinFile.isEmpty()) {
    if (!stdinBytes.isEmpty()) { process.write(stdinBytes); }
    process.closeWriteChannel();
  }
  if (process.waitForFinished(5000)
      && process.exitStatus() == QProcess::NormalExit
      && process.exitCode() == 0) {
    return true;
  }
  if (error) {
    *error
        = i18n::tr("%1 failed (exit=%2)").arg(program).arg(process.exitCode());
  }
  return false;
}
}  // namespace

bool Clipboard::isWaylandSession() {
  if (QGuiApplication::instance()) {
    const QString platform = QGuiApplication::platformName();
    if (platform.startsWith(QLatin1String("wayland"))) { return true; }
    if (platform.startsWith(QLatin1String("xcb"))) { return false; }
  }
  const QString session
      = qEnvironmentVariable("XDG_SESSION_TYPE").trimmed().toLower();
  if (session == QLatin1String("x11")) { return false; }
  if (session == QLatin1String("wayland")) { return true; }
  return !qEnvironmentVariable("WAYLAND_DISPLAY").isEmpty();
}

bool Clipboard::wlCopyAvailable() {
  return !QStandardPaths::findExecutable(QStringLiteral("wl-copy")).isEmpty();
}

bool Clipboard::xclipAvailable() {
  return !QStandardPaths::findExecutable(QStringLiteral("xclip")).isEmpty();
}

bool Clipboard::xselAvailable() {
  return !QStandardPaths::findExecutable(QStringLiteral("xsel")).isEmpty();
}

bool Clipboard::clipboardToolAvailable() {
  return isWaylandSession() ? wlCopyAvailable()
                            : (xclipAvailable() || xselAvailable());
}

bool Clipboard::imageClipboardToolAvailable() {
  return isWaylandSession() ? wlCopyAvailable() : xclipAvailable();
}

QString Clipboard::preferredToolName() {
  if (isWaylandSession()) { return QStringLiteral("wl-copy"); }
  if (xclipAvailable()) { return QStringLiteral("xclip"); }
  if (xselAvailable()) { return QStringLiteral("xsel"); }
  return QStringLiteral("xclip");
}

bool Clipboard::copyFile(const QString& path,
                         const QString& mimeType,
                         QString*       error) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    if (error) { *error = i18n::tr("Failed to read %1").arg(path); }
    return false;
  }
  const qint64 fileSize = file.size();
  file.close();
  if (fileSize <= 0) {
    if (error) { *error = i18n::tr("File is empty: %1").arg(path); }
    return false;
  }

  if (!isWaylandSession()) {
    const QString xclip
        = QStandardPaths::findExecutable(QStringLiteral("xclip"));
    if (xclip.isEmpty()) {
      if (error) {
        *error = i18n::tr(
            "Copying animated images or files to the clipboard on X11 requires "
            "xclip");
      }
      return false;
    }
    if (!runX11ClipboardTool(xclip,
                             {QStringLiteral("-selection"),
                              QStringLiteral("clipboard"),
                              QStringLiteral("-t"),
                              mimeType,
                              QStringLiteral("-i")},
                             {},
                             path,
                             error)) {
      return false;
    }
    SS_INFO() << "[clipboard] wrote file to X11 clipboard via xclip" << mimeType
              << fileSize << "bytes";
    return true;
  }

  const QString wlCopy
      = QStandardPaths::findExecutable(QStringLiteral("wl-copy"));
  if (wlCopy.isEmpty()) {
    if (error) { *error = i18n::tr("wl-copy not found"); }
    return false;
  }
  // WARNING: Must use startDetached with shell redirection rather than QProcess
  // pipes:
  //    wl-copy holds the selection in a forked child, and after "Copy GIF" the
  //    overlay closes and exits; when QProcess is destroyed and its pipes
  //    close, that forked child dies with it, resulting in a succeeded command
  //    but an empty clipboard ("Nothing is copied", no wl-copy process).
  //    Running detached decouples wl-copy so clipboard contents remain
  //    pasteable after exit.
  QString escaped = path;
  escaped.replace(QLatin1Char('\''), QLatin1String("'\\''"));
  const QString command
      = QStringLiteral("%1 --type %2 < '%3'")
            .arg(QStringLiteral("wl-copy"), mimeType, escaped);
  qint64 pid = 0;
  if (!QProcess::startDetached(QStringLiteral("/bin/sh"),
                               {QStringLiteral("-c"), command},
                               QString(),
                               &pid)) {
    if (error) { *error = i18n::tr("Failed to start wl-copy"); }
    return false;
  }
  SS_INFO() << "[clipboard] wrote file to clipboard (detached pid=" << pid
            << ")" << mimeType << fileSize << "bytes";
  return true;
}

bool Clipboard::copyText(const QString& text, QString* error) {
  if (text.isEmpty()) {
    if (error) { *error = i18n::tr("Empty text; not copied to clipboard"); }
    return false;
  }

  if (isWaylandSession()) {
    const QString wlCopy
        = QStandardPaths::findExecutable(QStringLiteral("wl-copy"));
    if (!wlCopy.isEmpty()) {
      QProcess process;
      process.setProgram(wlCopy);
      process.setArguments({QStringLiteral("--type"),
                            QStringLiteral("text/plain;charset=utf-8")});
      process.start();
      if (process.waitForStarted(2000)) {
        process.write(text.toUtf8());
        process.closeWriteChannel();
        if (process.waitForFinished(5000)
            && process.exitStatus() == QProcess::NormalExit
            && process.exitCode() == 0) {
          SS_INFO() << "[clipboard] wrote text via wl-copy" << text.size()
                    << "chars";
          return true;
        }
        if (error) {
          *error = i18n::tr("wl-copy failed (exit=%1)").arg(process.exitCode());
        }
      } else if (error) {
        *error = i18n::tr("Failed to start wl-copy");
      }
    } else if (error) {
      *error = i18n::tr("wl-copy not found (wl-clipboard is not installed)");
    }
  } else {
    const QString xclip
        = QStandardPaths::findExecutable(QStringLiteral("xclip"));
    if (!xclip.isEmpty()) {
      if (runX11ClipboardTool(xclip,
                              {QStringLiteral("-selection"),
                               QStringLiteral("clipboard"),
                               QStringLiteral("-i")},
                              text.toUtf8(),
                              {},
                              error)) {
        SS_INFO() << "[clipboard] wrote text via xclip" << text.size()
                  << "chars";
        return true;
      }
    }
    const QString xsel = QStandardPaths::findExecutable(QStringLiteral("xsel"));
    if (!xsel.isEmpty()) {
      if (runX11ClipboardTool(
              xsel,
              {QStringLiteral("--clipboard"), QStringLiteral("--input")},
              text.toUtf8(),
              {},
              error)) {
        SS_INFO() << "[clipboard] wrote text via xsel" << text.size()
                  << "chars";
        return true;
      }
    }
    if (xclip.isEmpty() && xsel.isEmpty() && error) {
      *error = i18n::tr(
          "xclip or xsel not found (X11 persistent clipboard helper not "
          "installed)");
    }
  }

  if (QGuiApplication::clipboard()) {
    QGuiApplication::clipboard()->setText(text);
    return true;
  }
  return false;
}

bool Clipboard::copyData(const QByteArray& bytes,
                         const QString&    mimeType,
                         QString*          error) {
  if (bytes.isEmpty() || mimeType.isEmpty()) {
    if (error) { *error = i18n::tr("Empty data; not copied to clipboard"); }
    return false;
  }

  if (isWaylandSession()) {
    const QString wlCopy
        = QStandardPaths::findExecutable(QStringLiteral("wl-copy"));
    if (wlCopy.isEmpty()) {
      if (error) {
        *error = i18n::tr("wl-copy not found (wl-clipboard is not installed)");
      }
      return false;
    }
    QProcess process;
    process.setProgram(wlCopy);
    process.setArguments({QStringLiteral("--type"), mimeType});
    process.setStandardOutputFile(QProcess::nullDevice());
    process.setStandardErrorFile(QProcess::nullDevice());
    process.start();
    if (!process.waitForStarted(2000)) {
      if (error) { *error = i18n::tr("Failed to start wl-copy"); }
      return false;
    }
    process.write(bytes);
    process.closeWriteChannel();
    if (process.waitForFinished(10000)
        && process.exitStatus() == QProcess::NormalExit
        && process.exitCode() == 0) {
      if (error) { error->clear(); }
      SS_INFO() << "[clipboard] wrote" << bytes.size() << "bytes (" << mimeType
                << ") via wl-copy";
      return true;
    }
    if (error) {
      *error = i18n::tr("wl-copy failed (exit=%1)").arg(process.exitCode());
    }
    return false;
  }

  const QString xclip = QStandardPaths::findExecutable(QStringLiteral("xclip"));
  if (xclip.isEmpty()) {
    if (error) {
      *error = xselAvailable()
                   ? i18n::tr(
                         "xclip not found (xsel only supports plain text and "
                         "cannot persist %1 on X11)")
                         .arg(mimeType)
                   : i18n::tr(
                         "xclip not found (X11 persistent %1 clipboard tool is "
                         "not installed)")
                         .arg(mimeType);
    }
    return false;
  }
  if (runX11ClipboardTool(xclip,
                          {QStringLiteral("-selection"),
                           QStringLiteral("clipboard"),
                           QStringLiteral("-t"),
                           mimeType,
                           QStringLiteral("-i")},
                          bytes,
                          {},
                          error)) {
    if (error) { error->clear(); }
    SS_INFO() << "[clipboard] wrote" << bytes.size() << "bytes (" << mimeType
              << ") via xclip";
    return true;
  }
  return false;
}

bool Clipboard::copyPngBytes(const QByteArray& png, QString* error) {
  if (png.isEmpty()) {
    if (error) { *error = i18n::tr("Empty image; not copied to clipboard"); }
    return false;
  }
  return copyData(png, QStringLiteral("image/png"), error);
}

bool Clipboard::copyFileUrls(const QList<QUrl>& urls, QString* error) {
  if (urls.isEmpty()) {
    if (error) { *error = i18n::tr("No files to copy"); }
    return false;
  }
  QByteArray uriList;
  for (const QUrl& url : urls) {
    if (!url.isValid()) { continue; }
    uriList.append(url.toEncoded());
    uriList.append("\r\n");
  }
  if (uriList.isEmpty()) {
    if (error) { *error = i18n::tr("No valid file URLs to copy"); }
    return false;
  }
  return copyData(uriList, QStringLiteral("text/uri-list"), error);
}

bool Clipboard::copyImage(const QImage& image,
                          QString*      error,
                          bool          requirePersistent) {
  if (image.isNull()) {
    if (error) { *error = i18n::tr("Empty image; not copied to clipboard"); }
    return false;
  }

  const QByteArray png = encodePng(image);
  if (png.isEmpty()) {
    if (error) { *error = i18n::tr("PNG encoding failed"); }
    return false;
  }

  QString persistErr;
  if (copyPngBytes(png, &persistErr)) {
    if (error) { error->clear(); }
    return true;
  }
  if (requirePersistent) {
    if (error) { *error = persistErr; }
    SS_WARN() << "[clipboard] persistent image clipboard unavailable (refusing "
                 "ephemeral fallback in one-shot mode):"
              << persistErr;
    return false;
  }
  SS_WARN() << "[clipboard] persistent clipboard path failed, falling back to "
               "QClipboard:"
            << persistErr;

  // Resident fallback: QClipboard serves requests while PinPix stays running.
  if (QGuiApplication::clipboard()) {
    QGuiApplication::clipboard()->setImage(image);
    if (error) { error->clear(); }
    return true;
  }
  if (error) { *error = persistErr; }
  return false;
}

}  // namespace pinpix
