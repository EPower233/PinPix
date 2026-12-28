// Host for the embedded KWin helper script:
// - Extracts pinpix-kwin.js into the cache dir and loads/unloads it via
// org.kde.kwin.Scripting.
// - Exposes a per-process session D-Bus object (/KWinBridge) to receive
// snapshots and dispatch commands.
// - Instructs the script to mark PinPix capture overlays as excluded from
// capture.
#pragma once

#include "core/Types.h"

#include <QElapsedTimer>
#include <QJsonObject>
#include <QObject>
#include <QPoint>

#include <optional>

namespace pinpix {

class KWinBridge : public QObject {
  Q_OBJECT
  // Must match IFACE in resources/pinpix-kwin.js for callDBus().
  Q_CLASSINFO("D-Bus Interface", "org.pinpix.KWinBridge")

public:
  explicit KWinBridge(QObject* parent = nullptr);
  ~KWinBridge() override;

  /// Register D-Bus service, extract and load script, run it, and await the
  /// first snapshot.
  bool start(QString* error);
  void stop();
  bool isRunning() const { return m_running; }
  bool hasFreshSnapshot() const {
    return m_running && m_snapshotAge.isValid()
           && m_snapshotAge.elapsed() <= 2500;
  }

  /// Poll a fresh window/cursor snapshot; retains the last valid snapshot on
  /// timeout.
  void                refreshSnapshot();
  QVector<WindowInfo> windows() const { return m_windows; }
  /// Cursor position in global logical coordinates from the latest snapshot, if
  /// provided by KWin.
  std::optional<QPoint> cursorPosition() const { return m_cursorPosition; }
  QString               activeWindowId() const;

  /// Exclude only PinPix capture overlays; normal settings, editor, and menu
  /// windows stay capturable.
  bool requestExcludeOwnWindows(bool value, QString* error);

  /// Returns true if capture overlay windows exist and are all marked excluded
  /// from capture.
  bool ownWindowsExcluded() const;

  QString diagnostics() const;

public slots:
  /// Receives a JSON window snapshot pushed from the KWin script.
  void Publish(const QString& json);
  /// Polled by the KWin script to fetch the next pending command (empty string
  /// if none).
  QString TakeCommand();

signals:
  void windowsChanged(const QString& requestId);

private:
  bool writeScriptToCache(QString* path, QString* error) const;
  /// Unload stale helper scripts left behind by crashed or killed instances.
  void sweepStaleScripts();

  /// Per-PID D-Bus service name so multiple PinPix instances do not collide.
  static QString serviceName();

  QJsonObject           m_pendingCommand;
  quint64               m_snapshotSerial = 0;
  QVector<WindowInfo>   m_windows;
  std::optional<QPoint> m_cursorPosition;
  bool                  m_running           = false;
  bool                  m_scriptLoaded      = false;
  bool                  m_serviceRegistered = false;
  QString               m_pluginName;
  qint64                m_lastSnapshotMs = 0;
  QElapsedTimer         m_snapshotAge;
  int                   m_publishedCount = 0;
};

}  // namespace pinpix
