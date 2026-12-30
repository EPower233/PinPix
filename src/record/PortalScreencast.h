// xdg-desktop-portal ScreenCast session (Phase 1: session setup + permission
// persistence probe)
//
// Purpose and current state (trade-offs up front):
//  - On Wayland, clients cannot capture the screen without prior user approval
//  (no client can bypass this);
//  - However, **not every run requires a prompt**: with persist_mode=2
//  (PersistUntilRevoked),
//    KDE's dialog offers a "remember/restore" option and the portal returns a
//    restore_token; reusing this token **skips future prompts**, and the
//    permission is persisted (~/.local/share/flatpak/db/screencast) (verified
//    locally that OBS stores entries there);
//  - This means **one initial approval click is required**, whereas the current
//  ScreenShot2 polling path never prompts.
//
// Currently handles session setup + token retrieval + optional
// OpenPipeWireRemote for --probe-portal-screencast to verify permission
// persistence; the PipeWire frame pipeline is step 2 once silent restore is
// confirmed.
#pragma once

#ifndef _WIN32
#include <QDBusArgument>
#include <QDBusObjectPath>
#endif
#include <QObject>
#include <QString>
#include <QVariantMap>
#include <QVector>

#include <functional>

namespace pinpix {

class PortalScreencast : public QObject {
  Q_OBJECT

public:
  struct StreamInfo {
    uint        nodeId = 0;
    QVariantMap properties;
  };

  struct Result {
    bool    ok = false;
    QString sessionPath;
    QString restoreToken;  ///< Pass in subsequent sessions to skip the
                           ///< authorization prompt
    QVector<StreamInfo> streams;
    bool streamsPresent = false;  ///< Whether Start results contain streams
                                  ///< (without manual a(ua{sv}) iteration)
    qint64 startLatencyMs = -1;   ///< Elapsed time from Start() to Response
                                  ///< (indicates whether a dialog was shown)
    bool    usedRestoreToken = false;
    QString error;

    QString describe() const;
  };

  using Callback = std::function<void(const Result&)>;

  explicit PortalScreencast(QObject* parent = nullptr);

  /// Start a ScreenCast session. Empty restoreToken = first run (shows
  /// authorization dialog). persistMode: 0=do not persist, 1=for this
  /// application run, 2=persist until revoked
  void start(const QString& restoreToken,
             uint           persistMode,
             Callback       callback,
             bool           stopBeforeStart = false);

  /// Obtain the PipeWire remote connection fd (used by frame pipeline; returns
  /// -1 on failure)
  int openPipeWireRemote(QString* error = nullptr);

  /// Close the session and release streams
  void    closeSession();
  QString sessionPath() const { return m_sessionPath; }

  /// App ID reported by this process (= .desktop filename without extension).
  /// WARNING: Without registering, the portal sees an unnamed caller and KDE
  /// **refuses to persist**:
  ///    neither issuing a restore_token nor writing
  ///    ~/.local/share/flatpak/db/screencast (observed locally: OBS had an
  ///    entry while pinpix did not for this exact reason).
  static QString hostAppId();

  /// Register app ID with org.freedesktop.host.portal.Registry (must precede
  /// other portal calls).
  static bool registerHostAppId(const QString& appId, QString* error = nullptr);

  /// ScreenCast portal interface version (for probing/self-check)
  static int portalVersion();

public slots:
  /// Portal Request.Response signal handler (internal routing only)
  void onPortalResponse(uint response, const QVariantMap& results);

private:
#ifndef _WIN32
  void callWithResponse(
      const QString&                                       interface,
      const QString&                                       method,
      const QVariantList&                                  leadingArgs,
      const QVariantMap&                                   options,
      const std::function<void(uint, const QVariantMap&)>& callback);
  void           fail(const QString& message);
  static QString requestPathFor(const QString& token);
  static QString newToken(const QString& prefix);

#endif
  QString                                       m_sessionPath;
  std::function<void(uint, const QVariantMap&)> m_responseHandler;
  QString                                       m_sender;
  Callback                                      m_callback;
  bool                                          m_finished = false;
};

}  // namespace pinpix

Q_DECLARE_METATYPE(pinpix::PortalScreencast::StreamInfo);

#ifndef _WIN32
namespace pinpix {

// Qt D-Bus metatype for a(ua{sv}): only registered operators + qdbus_cast
// can safely extract the node ID.
// WARNING: Do not manually iterate with beginArray/beginStructure/>>; Qt aborts
// when reading nested QVariantMap
//    ("QDBusArgument: write from a read-only object").
QDBusArgument&       operator<<(QDBusArgument&                      argument,
                                const PortalScreencast::StreamInfo& stream);
const QDBusArgument& operator>>(const QDBusArgument&          argument,
                                PortalScreencast::StreamInfo& stream);
QDBusArgument& operator<<(QDBusArgument&                               argument,
                          const QVector<PortalScreencast::StreamInfo>& streams);
const QDBusArgument& operator>>(const QDBusArgument&                   argument,
                                QVector<PortalScreencast::StreamInfo>& streams);

}  // namespace pinpix
#endif
