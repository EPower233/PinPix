// Owns active floating desktop pins, live window feeds, close/restore stack,
// pin groups, duplicate detection, and cross-session persistence.
#pragma once

#include "core/Types.h"
#include "editor/LayeredImage.h"
#include "pin/PinState.h"
#include "pin/PinWindow.h"

#include <QImage>
#include <QObject>
#include <QPoint>
#include <QPointer>
#include <QRect>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>
#include <memory>

namespace pinpix {

class CaptureBackend;
class Settings;

struct PinHost {
  Settings*                                   settings = nullptr;
  CaptureBackend*                             backend  = nullptr;
  std::function<QRect()>                      virtualGeometry;
  std::function<QRect()>                      interactiveGeometry;
  std::function<bool()>                       isOneShot;
  std::function<LayeredImage(const QString&)> loadEditableFile;
};

class PinManager : public QObject {
  Q_OBJECT

public:
  explicit PinManager(PinHost host, QObject* parent = nullptr);
  ~PinManager() override;

  // Pin creation
  QPoint     pinAnchor() const;
  void       pinClipboard();
  void       pinImage(const QImage& image, const QPoint& anchorGlobal);
  PinWindow* pinLayered(const LayeredImage&               content,
                        const QPoint&                     anchorGlobal,
                        const PinState*                   state   = nullptr,
                        std::shared_ptr<const PinPayload> payload = {});
  void       startLivePin(const WindowInfo& target, const QRectF& region);
  int        runPinFile(const QString& path);

  // Batch visibility, history, and grouping
  PinPreferences pinPreferences() const;
  void           rememberPin(PinState state);
  void           restorePinState(PinState state);
  void           restorePin();
  void           clearPinHistory();
  void           togglePins();
  void           recoverPins();
  void           closeAllPins();
  QStringList    pinGroups() const { return m_pinGroups; }
  QString        activePinGroup() const { return m_activePinGroup; }
  void           createPinGroup(const QString& name);
  void           switchPinGroup(const QString& name);
  void           cycleOrSwitchPinGroup(const QString& group);
  void           movePinToGroup(PinWindow* pin, const QString& group);
  void           hideOtherPins(PinWindow* keep);
  void           hideSelectedPins();
  void           toggleMousePenetration();
  int            saveAllPinImagesTo(const QString& dirPath) const;

  // Settings & session lifecycle
  void applySettings();
  void setResident(bool resident) { m_resident = resident; }
  bool isResident() const { return m_resident; }
  void restoreSession();
  void saveSession();
  void markSessionSavedOnQuit(bool saved) { m_sessionSavedOnQuit = saved; }
  void setQuitWhenPinsClosed(bool quit) { m_quitWhenPinsClosed = quit; }
  void onPinExternalEditFinished(PinWindow* origin);
  void prepareForQuit();
  void destroyAllWindows();

  // State queries (used by Application & tests)
  const QVector<QPointer<PinWindow>>& pins() const { return m_pins; }
  const QVector<PinState>& closedPins() const { return m_closedPins; }
  bool                     pinsHidden() const { return m_pinsHidden; }
  bool                     sessionEnabled() const { return m_sessionEnabled; }
  bool sessionReadFailed() const { return m_sessionReadFailed; }
  bool quitWhenPinsClosed() const { return m_quitWhenPinsClosed; }

signals:
  void editPinRequested(const LayeredImage& content, PinWindow* source);
  void qrRequested(const QImage& image);
  void ocrRequested(const QImage& image);
  void translateRequested(const QString& text);
  void groupsChanged(const QStringList& groups, const QString& activeGroup);
  void notificationRequested(const QString& message);
  void errorOccurred(const QString& message);
  void pinsEmptied();
  void livePinFailedInOneShot();

private:
  PinHost                      m_host;
  QVector<QPointer<PinWindow>> m_pins;
  QVector<PinState>            m_closedPins;
  QStringList                  m_pinGroups{QStringLiteral("Default")};
  QString                      m_activePinGroup;
  QPoint                       m_lastPinPos;
  bool                         m_hasLastPinPos      = false;
  bool                         m_pinsHidden         = false;
  bool                         m_resident           = false;
  bool                         m_sessionEnabled     = false;
  bool                         m_sessionReadFailed  = false;
  bool                         m_sessionSavedOnQuit = false;
  bool                         m_quitWhenPinsClosed = false;
};

}  // namespace pinpix
