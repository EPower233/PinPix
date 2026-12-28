// --selftest: verify all Phase 1 acceptance prerequisites and print report
#pragma once

#include "backend/BackendFactory.h"

#include <QString>
#include <QVector>

namespace pinpix {

class Settings;
class CaptureBackend;

class SelfTest {
public:
  struct Check {
    QString name;
    bool    ok = false;
    bool    fatal
        = true;  ///< false indicates advisory only (e.g., X11 session untested)
    QString detail;
  };

  struct DistroInfo {
    QString
        id;  ///< fedora / arch / debian / ubuntu / opensuse / nixos / unknown
    QString prettyName;  ///< e.g. "Fedora Linux 45"
  };

  /// Run all checks and print results; returns exit code (0 = all passed)
  static int run(CaptureBackend*      backend,
                 const BackendChoice& choice,
                 Settings*            settings,
                 bool                 x11Requested);
  /// Parse /etc/os-release (or given text) to identify distro family
  static DistroInfo detectDistro(const QString& osReleaseText = {});
  /// Generate one-liner install hint for missing runtime dependencies by distro
  /// family
  static QString installHint(const QString&     distroFamily,
                             const QStringList& missingTools);
  /// Generate cross-desktop and multi-distro environment health report (no
  /// active display session required)
  static QString doctorReport(const BackendChoice& choice);
  static int     runDoctor(const BackendChoice& choice);
};

}  // namespace pinpix
