#include "util/DesktopServices.h"

#include <QProcess>
#include <QProcessEnvironment>
#include <QStandardPaths>
#include "i18n/I18n.h"

namespace pinpix {

bool openKdeShortcutSettings(QString* error) {
  const QString program
      = QStandardPaths::findExecutable(QStringLiteral("systemsettings"));
  if (program.isEmpty()) {
    if (error) {
      *error = i18n::tr(
          "systemsettings not found. Please open manually: System Settings → "
          "Shortcuts");
    }
    return false;
  }
  // Older launches may carry a process-wide layer-shell override. A child
  // application must get a normal desktop shell, otherwise its window can
  // become a fullscreen layer. Keep the parent environment unchanged.
  QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
  environment.remove(QStringLiteral("QT_WAYLAND_SHELL_INTEGRATION"));
  QProcess process;
  process.setProgram(program);
  process.setArguments({QStringLiteral("kcm_keys")});
  process.setProcessEnvironment(environment);
  if (!process.startDetached()) {
    if (error) { *error = i18n::tr("Failed to launch systemsettings"); }
    return false;
  }
  if (error) { error->clear(); }
  return true;
}

}  // namespace pinpix
