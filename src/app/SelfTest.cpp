#include "app/SelfTest.h"

#include "backend/CaptureBackend.h"
#include "config/Settings.h"
#include "i18n/I18n.h"
#ifdef PINPIX_WITH_X11
#include "backend/x11/X11Backend.h"
#endif
#include "ai/BgRemovalOnnxEngine.h"
#include "ai/InpaintOnnxEngine.h"
#include "ocr/FormulaOnnxEngine.h"
#include "ocr/OcrEngine.h"
#include "ocr/PaddleOcrOnnxEngine.h"
#include "record/AudioCapturer.h"
#include "record/GifEncoder.h"
#include "record/InputHud.h"
#include "record/WebcamOverlay.h"
#include "util/Clipboard.h"
#include "util/Log.h"

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QPointer>
#include <QProcess>
#include <QStandardPaths>
#include <QTextStream>
#include <QTimer>

namespace pinpix {

namespace {

constexpr const char* kDesktopFileName = "pinpix.desktop";
constexpr const char* kRequiredProperty
    = "X-KDE-DBUS-Restricted-Interfaces=org.kde.KWin.ScreenShot2";

QString desktopFilePath() {
  const QStringList dirs
      = QStandardPaths::standardLocations(QStandardPaths::ApplicationsLocation);
  for (const QString& dir : dirs) {
    const QString path
        = dir + QLatin1Char('/') + QLatin1String(kDesktopFileName);
    if (QFileInfo::exists(path)) { return path; }
  }
  return {};
}

void printCheck(const SelfTest::Check& check) {
  QTextStream   out(stdout);
  const QString status = check.ok ? QStringLiteral("OK  ")
                                  : (check.fatal ? QStringLiteral("FAIL")
                                                 : QStringLiteral("WARN"));
  out << QStringLiteral("[%1] %2\n").arg(status, check.name);
  if (!check.detail.isEmpty()) {
    const QStringList lines = check.detail.split(QLatin1Char('\n'));
    for (const QString& line : lines) {
      out << QStringLiteral("       ") << line << QLatin1Char('\n');
    }
  }
  out.flush();
}

}  // namespace

int SelfTest::run(CaptureBackend*      backend,
                  const BackendChoice& choice,
                  Settings*            settings,
                  bool                 x11Requested) {
  QVector<Check> checks;
  QTextStream    out(stdout);

  out << i18n::tr("PinPix Environment Self-Check\n")
      << QStringLiteral("========================\n");
  out.flush();

  // 1) Backend resolution
  {
    Check check;
    check.name   = i18n::tr("Backend Selection");
    check.ok     = backend != nullptr;
    check.detail = choice.reason;
    checks.append(check);
  }

  // 2) Desktop file and authorization properties (legacy KWin compatibility)
  {
    Check check;
    check.name         = i18n::tr("desktop file authorization property");
    const QString path = desktopFilePath();
    if (path.isEmpty()) {
      check.ok     = false;
      check.detail = i18n::tr(
                         "%1 not found. Please check your installation. KWin "
                         "versions prior to 6.8 may require matching "
                         "authorization declarations in the .desktop file.")
                         .arg(QLatin1String(kDesktopFileName));
      check.fatal  = false;
    } else {
      QFile         file(path);
      const QString content = file.open(QIODevice::ReadOnly)
                                  ? QString::fromUtf8(file.readAll())
                                  : QString();
      const bool    hasProperty
          = content.contains(QLatin1String(kRequiredProperty));
      const bool execMatches
          = content.contains(QCoreApplication::applicationFilePath());
      check.ok = hasProperty && execMatches;
      check.detail
          = i18n::tr("%1\nProperties: %2\nExec points to current binary: %3")
                .arg(path,
                     hasProperty ? i18n::tr("Present") : i18n::tr("Missing"),
                     execMatches ? i18n::tr("Yes") : i18n::tr("No"));
      check.fatal = false;
    }
    checks.append(check);
  }

  // 3) Backend init result / outputs and scaling
  if (backend) {
    Check check;
    check.name                        = i18n::tr("Output and Scaling");
    const QVector<OutputInfo> outputs = backend->outputs();
    check.ok                          = !outputs.isEmpty();
    QStringList lines;
    for (const OutputInfo& o : outputs) {
      lines << QStringLiteral("%1 %2x%3+%4+%5 scale=%6")
                   .arg(o.name)
                   .arg(o.logicalGeometry.width())
                   .arg(o.logicalGeometry.height())
                   .arg(o.logicalGeometry.x())
                   .arg(o.logicalGeometry.y())
                   .arg(o.scale);
    }
    check.detail = lines.join(QLatin1Char('\n'));
    checks.append(check);

    Check windowsCheck;
    windowsCheck.fatal = false;
    windowsCheck.name  = i18n::tr("Window Enumeration");
    backend->refresh();
    const QVector<WindowInfo> windows = backend->windows();
    windowsCheck.ok                   = !windows.isEmpty();
    QStringList windowLines;
    int         shown = 0;
    for (const WindowInfo& w : windows) {
      if (shown++ >= 6) { break; }
      windowLines << QStringLiteral("%1 appId=%2 frame=%3,%4 %5x%6 stack=%7")
                         .arg(w.id, w.appId)
                         .arg(w.frameGeometry.x())
                         .arg(w.frameGeometry.y())
                         .arg(w.frameGeometry.width())
                         .arg(w.frameGeometry.height())
                         .arg(w.stackIndex);
    }
    windowLines.prepend(i18n::tr("%1 windows").arg(windows.size()));
    windowsCheck.detail = windowLines.join(QLatin1Char('\n'));
    checks.append(windowsCheck);

    Check captureCheck;
    captureCheck.name = i18n::tr("Region capture (32x32 probe)");
    bool       ok     = false;
    QString    detail;
    QEventLoop loop;
    QTimer     timeout;
    timeout.setSingleShot(true);
    QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
    bool completed = false;
    backend->captureRect(
        QRectF(0, 0, 32, 32),
        [&, alive = QPointer<QEventLoop>(&loop)](const CaptureImage& result) {
          if (!alive) { return; }
          completed = true;
          ok        = result.ok();
          detail    = result.ok() ? i18n::tr("Got %1x%2, scale=%3")
                                        .arg(result.image.width())
                                        .arg(result.image.height())
                                        .arg(result.scale)
                                  : result.error;
          loop.quit();
        });
    timeout.start(15000);
    if (!completed) { loop.exec(); }
    if (!completed) { detail = i18n::tr("Capture Timed Out"); }
    captureCheck.ok     = ok;
    captureCheck.detail = detail;
    checks.append(captureCheck);
  }

  // 4) Clipboard: check wl-copy (Wayland) or xclip/xsel (X11) per session +
  // live roundtrip
  {
    const bool isX11 = (backend && backend->name() == QLatin1String("x11"))
                       || !Clipboard::isWaylandSession();
    Check      check;
    if (isX11) {
      check.name = i18n::tr("Clipboard (X11: xclip/xsel)");
      check.ok   = Clipboard::xclipAvailable() || Clipboard::xselAvailable();
      check.detail
          = Clipboard::xclipAvailable()
                ? i18n::tr(
                      "xclip found (supports persistent image/animation/text "
                      "clipboard)")
            : Clipboard::xselAvailable()
                ? i18n::tr(
                      "Only xsel found (install xclip for persistent images "
                      "and GIFs)")
                : i18n::tr(
                      "xclip/xsel not found (falling back to QClipboard; "
                      "clipboard contents will be lost on exit)");
      check.fatal = false;
    } else {
      check.name   = i18n::tr("Clipboard (wl-copy)");
      check.ok     = Clipboard::wlCopyAvailable();
      check.detail = check.ok ? i18n::tr("wl-copy found")
                              : i18n::tr("wl-copy not found");
    }
    checks.append(check);

    if (check.ok
        && qEnvironmentVariableIntValue("PINPIX_TEST_CLIPBOARD") == 1) {
      Check roundTrip;
      roundTrip.name = i18n::tr("Clipboard round-trip");
      QImage probe(4, 4, QImage::Format_ARGB32);
      probe.fill(QColor(12, 34, 56));
      QString    copyError;
      const bool copied = Clipboard::copyImage(probe, &copyError);
      bool       hasPng = false;
      if (copied) {
        QProcess paste;
        if (isX11 && Clipboard::xclipAvailable()) {
          paste.start(QStringLiteral("xclip"),
                      {QStringLiteral("-selection"),
                       QStringLiteral("clipboard"),
                       QStringLiteral("-o"),
                       QStringLiteral("-t"),
                       QStringLiteral("TARGETS")});
        } else if (!isX11) {
          paste.start(QStringLiteral("wl-paste"),
                      {QStringLiteral("--list-types")});
        }
        if (paste.state() != QProcess::NotRunning
            && paste.waitForFinished(3000)) {
          hasPng = QString::fromLocal8Bit(paste.readAllStandardOutput())
                       .contains(QLatin1String("image/png"));
        }
      }
      roundTrip.ok = copied && hasPng;
      roundTrip.detail
          = roundTrip.ok
                ? (isX11 ? i18n::tr("xclip -o -t TARGETS shows image/png")
                         : i18n::tr("wl-paste --list-types shows image/png"))
                : i18n::tr("copy=%1 read image/png=%2 error=%3")
                      .arg(copied ? i18n::tr("Succeeded") : i18n::tr("Failed"),
                           hasPng ? i18n::tr("Yes") : i18n::tr("No"),
                           copyError);
      checks.append(roundTrip);

      if (isX11 && Clipboard::xclipAvailable()) {
        QProcess clr;
        clr.setStandardOutputFile(QProcess::nullDevice());
        clr.setStandardErrorFile(QProcess::nullDevice());
        clr.start(QStringLiteral("xclip"),
                  {QStringLiteral("-selection"),
                   QStringLiteral("clipboard"),
                   QStringLiteral("-i")});
        if (clr.waitForStarted(1000)) {
          clr.closeWriteChannel();
          clr.waitForFinished(2000);
        }
      } else if (!isX11) {
        QProcess::startDetached(QStringLiteral("wl-copy"),
                                {QStringLiteral("--clear")});
      }
    }
  }

  // 5) Backend limitation notes (non-fatal)
  if (backend) {
    Check check;
    check.name   = i18n::tr("Backend Limitations (Please Read)");
    check.ok     = true;
    check.fatal  = false;
    check.detail = backend->limitations();
    if (x11Requested) {
      check.detail += i18n::tr(
          "\nTip: Currently using the X11 fallback backend. The default native "
          "backend is recommended on Wayland desktops.");
    }
    checks.append(check);
  }

  if (settings) {
    Check check;
    check.name   = i18n::tr("Config");
    check.ok     = true;
    check.fatal  = false;
    check.detail = i18n::tr(
                       "%1\nSave directory: %2\nCopy after capture: %3\nKeep "
                       "shadow margin: %4\nShortcut: %5")
                       .arg(settings->configFilePath(),
                            settings->saveDir(),
                            settings->copyAfterCapture() ? i18n::tr("Yes")
                                                         : i18n::tr("No"),
                            settings->keepShadowMargin() ? i18n::tr("Yes")
                                                         : i18n::tr("No"),
                            settings->hotkey().isEmpty() ? i18n::tr("(Unbound)")
                                                         : settings->hotkey());
    checks.append(check);
  }

  out << QLatin1Char('\n');
  for (const Check& check : checks) { printCheck(check); }

  int failures = 0;
  for (const Check& check : checks) {
    if (!check.ok && check.fatal) { ++failures; }
  }
  out << i18n::tr("\nResult: %1 checks, %2 fatal failures\n")
             .arg(checks.size())
             .arg(failures);
  out.flush();
  return failures == 0 ? 0 : 1;
}

SelfTest::DistroInfo SelfTest::detectDistro(const QString& osReleaseText) {
  QString raw = osReleaseText;
  if (raw.isEmpty()) {
    QFile f(QStringLiteral("/etc/os-release"));
    if (f.open(QIODevice::ReadOnly | QIODevice::Text)) {
      raw = QString::fromUtf8(f.readAll());
    }
  }
  QString id;
  QString idLike;
  QString pretty;
  for (const QString& line : raw.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
    const int eq = line.indexOf(QLatin1Char('='));
    if (eq <= 0) { continue; }
    const QString key = line.left(eq).trimmed();
    QString       val = line.mid(eq + 1).trimmed();
    if (val.size() >= 2
        && ((val.startsWith(u'"') && val.endsWith(u'"'))
            || (val.startsWith(u'\'') && val.endsWith(u'\'')))) {
      val = val.mid(1, val.size() - 2);
    }
    if (key == QLatin1String("ID")) {
      id = val.toLower();
    } else if (key == QLatin1String("ID_LIKE")) {
      idLike = val.toLower();
    } else if (key == QLatin1String("PRETTY_NAME")) {
      pretty = val;
    }
  }

  const QString combined = id + QLatin1Char(' ') + idLike;
  DistroInfo    info;
  info.prettyName = pretty.isEmpty()
                        ? (id.isEmpty() ? QStringLiteral("Unknown Linux") : id)
                        : pretty;
  if (combined.contains(QLatin1String("fedora"))
      || combined.contains(QLatin1String("rhel"))
      || combined.contains(QLatin1String("centos"))) {
    info.id = QStringLiteral("fedora");
  } else if (combined.contains(QLatin1String("arch"))
             || combined.contains(QLatin1String("manjaro"))
             || combined.contains(QLatin1String("endeavour"))
             || combined.contains(QLatin1String("cachy"))) {
    info.id = QStringLiteral("arch");
  } else if (combined.contains(QLatin1String("ubuntu"))
             || combined.contains(QLatin1String("debian"))
             || combined.contains(QLatin1String("pop"))
             || combined.contains(QLatin1String("mint"))) {
    info.id = QStringLiteral("debian");
  } else if (combined.contains(QLatin1String("suse"))) {
    info.id = QStringLiteral("opensuse");
  } else if (combined.contains(QLatin1String("nixos"))) {
    info.id = QStringLiteral("nixos");
  } else {
    info.id = id.isEmpty() ? QStringLiteral("unknown") : id;
  }
  return info;
}

QString SelfTest::installHint(const QString&     distroFamily,
                              const QStringList& missingTools) {
  if (missingTools.isEmpty()) { return {}; }
  QStringList pkgs;
  const auto  addUnique = [&pkgs](const QString& pkg) {
    if (!pkg.isEmpty() && !pkgs.contains(pkg)) { pkgs.append(pkg); }
  };
  for (const QString& tool : missingTools) {
    if (tool == QLatin1String("wl-copy")) {
      addUnique(QStringLiteral("wl-clipboard"));
    } else if (tool == QLatin1String("xclip")) {
      addUnique(QStringLiteral("xclip"));
    } else if (tool == QLatin1String("xdotool")) {
      addUnique(QStringLiteral("xdotool"));
    } else if (tool == QLatin1String("grim")) {
      addUnique(QStringLiteral("grim"));
    } else if (tool == QLatin1String("ffmpeg")) {
      addUnique(distroFamily == QLatin1String("fedora")
                    ? QStringLiteral("ffmpeg-free")
                    : QStringLiteral("ffmpeg"));
    } else if (tool == QLatin1String("tesseract")) {
      if (distroFamily == QLatin1String("debian")) {
        addUnique(QStringLiteral("tesseract-ocr"));
        addUnique(QStringLiteral("tesseract-ocr-chi-sim"));
      } else if (distroFamily == QLatin1String("arch")) {
        addUnique(QStringLiteral("tesseract"));
        addUnique(QStringLiteral("tesseract-data-chi_sim"));
      } else {
        addUnique(QStringLiteral("tesseract"));
        addUnique(QStringLiteral("tesseract-langpack-chi_sim"));
      }
    } else if (tool == QLatin1String("pactl")) {
      addUnique(distroFamily == QLatin1String("arch")
                    ? QStringLiteral("libpulse")
                    : QStringLiteral("pulseaudio-utils"));
    } else if (tool == QLatin1String("ydotool")) {
      addUnique(QStringLiteral("ydotool"));
    } else if (tool == QLatin1String("tts")) {
      addUnique(distroFamily == QLatin1String("fedora")
                    ? QStringLiteral("speech-dispatcher-utils")
                    : QStringLiteral("espeak-ng"));
    } else if (tool == QLatin1String("onnxruntime")) {
      addUnique(distroFamily == QLatin1String("debian")
                    ? QStringLiteral("libonnxruntime1.23")
                    : QStringLiteral("onnxruntime"));
    }
  }
  if (pkgs.isEmpty()) { return {}; }
  if (distroFamily == QLatin1String("fedora")) {
    return QStringLiteral("sudo dnf install ") + pkgs.join(QLatin1Char(' '));
  }
  if (distroFamily == QLatin1String("arch")) {
    return QStringLiteral("sudo pacman -S --needed ")
           + pkgs.join(QLatin1Char(' '));
  }
  if (distroFamily == QLatin1String("debian")) {
    return QStringLiteral("sudo apt install ") + pkgs.join(QLatin1Char(' '));
  }
  if (distroFamily == QLatin1String("opensuse")) {
    return QStringLiteral("sudo zypper install ") + pkgs.join(QLatin1Char(' '));
  }
  if (distroFamily == QLatin1String("nixos")) {
    return QStringLiteral("nix-shell -p ") + pkgs.join(QLatin1Char(' '));
  }
  return i18n::tr("Please install via your distribution's package manager:")
         + pkgs.join(QStringLiteral(", "));
}

QString SelfTest::doctorReport(const BackendChoice& choice) {
  QString          out;
  QTextStream      s(&out);
  const DistroInfo distro = detectDistro();
  const QString    desktop
      = qEnvironmentVariable("XDG_CURRENT_DESKTOP", i18n::tr("(Not set)"));
  const QString session
      = qEnvironmentVariable("XDG_SESSION_TYPE", i18n::tr("(Not set)"));
  const QString wayland = qEnvironmentVariable("WAYLAND_DISPLAY");
  const QString display = qEnvironmentVariable("DISPLAY");
  const bool    isX11Session
      = (choice.kind == BackendKind::X11)
        || (session.compare(QLatin1String("x11"), Qt::CaseInsensitive) == 0
            && wayland.isEmpty());

  s << i18n::tr("PinPix %1 Multi-Distro & Desktop Diagnostics (--doctor)")
           .arg(QCoreApplication::applicationVersion())
    << "\n"
    << "============================================================\n"
    << i18n::tr("Distro: ") << distro.prettyName << " [family=" << distro.id
    << "]\n"
    << i18n::tr("Desktop: ") << desktop << i18n::tr(" · Session: ") << session
    << (wayland.isEmpty()
            ? QString()
            : QStringLiteral(" · WAYLAND_DISPLAY=%1").arg(wayland))
    << (display.isEmpty() ? QString()
                          : QStringLiteral(" · DISPLAY=%1").arg(display))
    << "\n"
    << i18n::tr("Auto backend: ") << choice.reason << "\n\n";

  s << i18n::tr("[Build Features]") << "\n";
#ifdef PINPIX_HAVE_KGLOBALACCEL
  s << "  - KF6GlobalAccel       : " << i18n::tr("Enabled") << "\n";
#else
  s << "  - KF6GlobalAccel       : "
    << i18n::tr("Disabled (using XDG GlobalShortcuts Portal)") << "\n";
#endif
#ifdef PINPIX_HAVE_KSNI
  s << "  - KF6StatusNotifier    : " << i18n::tr("Enabled") << "\n";
#else
  s << "  - KF6StatusNotifier    : "
    << i18n::tr("Disabled (using Qt QSystemTrayIcon)") << "\n";
#endif
#ifdef PINPIX_HAVE_LAYERSHELL
  s << "  - LayerShellQt         : "
    << i18n::tr("Enabled (wlr-layer-shell pins/overlay)") << "\n";
#else
  s << "  - LayerShellQt         : "
    << i18n::tr("Disabled (standard always-on-top windows)") << "\n";
#endif
#ifdef PINPIX_HAVE_PIPEWIRE
  s << i18n::tr("  - PipeWire Screencast  : Enabled") << "\n";
#else
  s << i18n::tr("  - PipeWire Screencast  : Disabled (polling fallback)")
    << "\n";
#endif
#ifdef PINPIX_HAVE_QML
  s << i18n::tr("  - Qt6::Qml JS Engine   : Enabled") << "\n";
#else
  s << i18n::tr("  - Qt6::Qml JS Engine   : Disabled") << "\n";
#endif
#ifdef PINPIX_WITH_X11
  s << i18n::tr("  - X11 Backend          : Enabled") << "\n";
#else
  s << i18n::tr("  - X11 Backend          : Disabled (pure Wayland build)")
    << "\n";
#endif

  QStringList missing;
  auto        checkTool = [&](const QString& label,
                              bool           ok,
                              const QString& detail,
                              const QString& key = {}) {
    s << (ok ? "  [OK  ] " : "  [MISS] ") << label << " : " << detail << "\n";
    if (!ok && !key.isEmpty()) { missing.append(key); }
  };

  s << "\n" << i18n::tr("[Runtime Dependencies]") << "\n";
  if (isX11Session) {
    const bool hasXclip = Clipboard::xclipAvailable();
    const bool hasXsel  = Clipboard::xselAvailable();
    checkTool(
        i18n::tr("X11 Persistent Image/GIF Clipboard (xclip)"),
        hasXclip,
        hasXclip
            ? i18n::tr("Available (xclip, persists image/GIF/file/text after "
                       "exit)")
        : hasXsel ? i18n::tr("Only xsel found (persists plain text only; "
                             "install xclip for persistent images, GIFs, and "
                             "file lists)")
                  : i18n::tr("xclip/xsel not found (clipboard contents will be "
                             "lost on exit)"),
        QStringLiteral("xclip"));
#ifdef PINPIX_WITH_X11
    const bool hasShape = X11Backend::xshapeAvailable();
    const bool hasFixes = X11Backend::xfixesAvailable();
    const bool hasRandr = X11Backend::randrAvailable();
    checkTool(i18n::tr("X11 Extensions (XShape/XFixes/RandR)"),
              hasShape && hasFixes && hasRandr,
              QStringLiteral("XShape=%1 · XFixes=%2 · RandR=%3")
                  .arg(hasShape ? i18n::tr("Available") : i18n::tr("Missing"),
                       hasFixes ? i18n::tr("Available") : i18n::tr("Missing"),
                       hasRandr ? i18n::tr("Available") : i18n::tr("Missing")));
#endif
  } else {
    checkTool(i18n::tr("Wayland Clipboard (wl-copy)"),
              Clipboard::wlCopyAvailable(),
              Clipboard::wlCopyAvailable() ? i18n::tr("Available")
                                           : i18n::tr("wl-copy not found"),
              QStringLiteral("wl-copy"));
    const bool hasGrim
        = !QStandardPaths::findExecutable(QStringLiteral("grim")).isEmpty();
    checkTool(
        i18n::tr("wlroots Capture (grim)"),
        hasGrim,
        hasGrim ? i18n::tr("Available (native Hyprland/Sway/Niri capture)")
                : i18n::tr("Not installed (KDE/GNOME unaffected; recommended "
                           "for wlroots desktops)"),
        choice.kind == BackendKind::WaylandWlroots ? QStringLiteral("grim")
                                                   : QString());
  }
  const bool    hasFfmpeg = GifEncoder::ffmpegAvailable();
  const QString mp4Enc    = hasFfmpeg ? GifEncoder::mp4Encoder() : QString();
  checkTool(i18n::tr("Recording Encoder (ffmpeg)"),
            hasFfmpeg,
            hasFfmpeg ? i18n::tr("Available (MP4 encoder: %1)")
                            .arg(mp4Enc.isEmpty() ? i18n::tr("None") : mp4Enc)
                      : i18n::tr("ffmpeg not found"),
            QStringLiteral("ffmpeg"));
  QStringList           tessLangs;
  const bool            hasTess    = OcrEngine::tesseractAvailable(&tessLangs);
  const PaddleOcrStatus ppocr      = PaddleOcrOnnxEngine::probeStatus();
  const bool            ppocrReady = ppocr.runtimeAvailable && ppocr.modelReady;
  const bool            hasAnyOcr  = ppocrReady || hasTess;
  QStringList           activeOcrEngines;
  if (ppocrReady) { activeOcrEngines << QStringLiteral("PP-OCRv4 ONNX"); }
  if (hasTess) { activeOcrEngines << QStringLiteral("Tesseract"); }
  checkTool(i18n::tr("Local OCR Capability"),
            hasAnyOcr,
            hasAnyOcr
                ? i18n::tr("Available (%1)")
                      .arg(activeOcrEngines.join(QStringLiteral(" + ")))
                : i18n::tr("Unavailable (install tesseract or enable ONNX "
                           "Runtime + PP-OCRv4 model)"));
  checkTool(
      i18n::tr("Tesseract OCR CLI (tesseract)"),
      hasTess,
      hasTess
          ? i18n::tr("Available (language packs: %1)")
                .arg(tessLangs.isEmpty() ? i18n::tr("None")
                                         : tessLangs.join(u','))
          : (ppocrReady
                 ? i18n::tr("Not installed (optional fallback; PP-OCRv4 ONNX "
                            "is active)")
                 : i18n::tr("tesseract not found")),
      hasAnyOcr ? QString() : QStringLiteral("tesseract"));
  const bool hasPactl = AudioCapturer::pactlAvailable();
  checkTool(i18n::tr("Dual-track Audio (pactl)"),
            hasPactl,
            hasPactl
                ? i18n::tr("Available (system audio + mic mixing supported)")
                : i18n::tr("pactl not found (optional)"),
            QStringLiteral("pactl"));
  if (isX11Session) {
    const bool hasXdotool
        = !QStandardPaths::findExecutable(QStringLiteral("xdotool")).isEmpty();
    checkTool(i18n::tr("Scrolling Capture Auto-Scroll (xdotool)"),
              hasXdotool,
              hasXdotool ? i18n::tr("Available (X11 native scroll injection "
                                    "without extra permissions)")
                         : i18n::tr("Not installed (optional; manual scrolling "
                                    "capture still supported)"),
              QString());
  } else {
    const bool hasAutoScroll
        = !QStandardPaths::findExecutable(QStringLiteral("ydotool")).isEmpty()
          || !QStandardPaths::findExecutable(QStringLiteral("dotool"))
                  .isEmpty();
    checkTool(
        i18n::tr("Scrolling Capture Auto-Scroll (ydotool/dotool)"),
        hasAutoScroll,
        hasAutoScroll
            ? i18n::tr("Available")
            : i18n::tr(
                  "Not installed (manual scrolling capture still supported)"),
        QString());
  }
  const bool hasTts
      = !QStandardPaths::findExecutable(QStringLiteral("spd-say")).isEmpty()
        || !QStandardPaths::findExecutable(QStringLiteral("espeak-ng"))
                .isEmpty()
        || !QStandardPaths::findExecutable(QStringLiteral("espeak")).isEmpty();
  checkTool(
      i18n::tr("Translation TTS (spd-say/espeak-ng)"),
      hasTts,
      hasTts ? i18n::tr("Available") : i18n::tr("Not installed (optional)"),
      QString());
  const auto cams = WebcamOverlay::listDevices();
  checkTool(i18n::tr("Camera Picture-in-Picture (V4L2)"),
            !cams.isEmpty(),
            cams.isEmpty()
                ? i18n::tr("No /dev/video* devices detected (optional)")
                : i18n::tr("Found %1 device(s) (first: %2)")
                      .arg(cams.size())
                      .arg(cams.first().path));
  const bool hasEvdev = InputHudOverlay::evdevAvailable();
  checkTool(i18n::tr("Desktop-wide Keystroke HUD (evdev)"),
            hasEvdev,
            hasEvdev
                ? i18n::tr("Available (/dev/input/event* readable, global "
                           "keystroke/mouse overlay supported)")
                : i18n::tr("Not authorized (currently limited to in-process "
                           "events; run 'sudo usermod -aG input $USER' and "
                           "re-login to enable desktop-wide HUD)"));
  const FormulaOnnxStatus mfr = FormulaOnnxEngine::probeStatus();
  checkTool(i18n::tr("Offline AI Inference Runtime (ONNX Runtime)"),
            mfr.runtimeAvailable,
            mfr.runtimeAvailable
                ? i18n::tr("Available (%1 %2)")
                      .arg(mfr.runtimeVersion, mfr.runtimeLibraryPath)
                : i18n::tr("libonnxruntime.so not found (optional; install to "
                           "enable offline formulas, PP-OCRv4, smart "
                           "background removal, and LaMa inpainting)"));
  checkTool(
      i18n::tr("Offline Formula Model (Pix2Text-MFR INT8+KV)"),
      mfr.modelReady,
      mfr.modelReady
          ? i18n::tr("Ready (%1%2)")
                .arg(mfr.modelDir,
                     mfr.hasKvCache ? i18n::tr(", with KV-Cache") : QString())
          : i18n::tr("Not downloaded (39 MB; one-click download in Settings → "
                     "AI & Recognition)"));
  checkTool(
      i18n::tr("Offline Chinese/English OCR Model (PP-OCRv4 Mobile)"),
      ppocrReady,
      ppocrReady ? i18n::tr("Ready (%1)").arg(ppocr.modelDir)
      : ppocr.modelReady
          ? i18n::tr("Model files present (%1), waiting for ONNX Runtime%2")
                .arg(ppocr.modelDir,
                     hasTess ? i18n::tr("; currently falling back to Tesseract")
                             : i18n::tr("; no Tesseract fallback installed"))
          : (hasTess
                 ? i18n::tr("Not downloaded (15 MB; one-click download in "
                            "Settings → AI & Recognition; currently falling "
                            "back to Tesseract)")
                 : i18n::tr("Not downloaded (15 MB; one-click download in "
                            "Settings → AI & Recognition; no Tesseract "
                            "fallback installed)")));
  const BgRemovalOnnxStatus bgm = BgRemovalOnnxEngine::probeStatus();
  checkTool(
      i18n::tr("Offline Smart Background Removal Model (ISNet-INT8 / U²-Netp)"),
      bgm.modelReady,
      bgm.modelReady
          ? i18n::tr("Ready (%1)").arg(bgm.activeModelFile)
          : i18n::tr(
                "Not downloaded (42 MB; one-click download in Settings → AI & "
                "Recognition; currently falling back to edge flood-fill)"));
  const InpaintOnnxStatus inpm = InpaintOnnxEngine::probeStatus();
  checkTool(
      i18n::tr("Offline Object Inpaint Model (Big-LaMa INT8)"),
      inpm.modelReady,
      inpm.modelReady
          ? i18n::tr("Ready (%1)").arg(inpm.activeModelFile)
          : i18n::tr(
                "Not downloaded (63 MB; one-click download in Settings → AI & "
                "Recognition; currently falling back to Telea inpainting)"));

  if (!missing.isEmpty()) {
    s << "\n"
      << i18n::tr("[Recommended Install Command (%1)]").arg(distro.id) << "\n  "
      << installHint(distro.id, missing) << "\n";
  } else {
    s << "\n"
      << i18n::tr("All core and recommended optional dependencies are ready!")
      << "\n";
  }
  return out;
}

int SelfTest::runDoctor(const BackendChoice& choice) {
  QTextStream out(stdout);
  out << doctorReport(choice);
  out.flush();
  return 0;
}

}  // namespace pinpix
