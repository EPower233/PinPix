// Coordinates screen recording (PipeWire/Portal & polling fallback, audio,
// input HUD, webcam PiP, countdown, async export, crash recovery) and scrolling
// capture independently of Application.
#pragma once

#include "app/ActionRouter.h"
#include "core/Types.h"
#include "record/GifEncoder.h"

#include <QImage>
#include <QObject>
#include <QRect>
#include <QRectF>
#include <QString>
#include <QTimer>
#include <QVector>

#include <functional>
#include <memory>

namespace pinpix {

class AudioCapturer;
class CaptureBackend;
class GifRecorder;
class InputHudOverlay;
class Overlay;
class PipeWireFrameSource;
class PortalScreencast;
class RecordingIndicator;
class SaveExportDialog;
class ScrollCapturer;
class Settings;
class WebcamOverlay;
struct Options;

struct RecordingHost {
  const Options*                                         options      = nullptr;
  Settings*                                              settings     = nullptr;
  CaptureBackend*                                        backend      = nullptr;
  const QString*                                         backendError = nullptr;
  Overlay*                                               overlay      = nullptr;
  RecordingIndicator*                                    indicator    = nullptr;
  std::function<SaveExportDialog*()>                     saveExportDialog;
  std::function<bool()>                                  isCaptureBusy;
  std::function<bool()>                                  isOverlayVisible;
  std::function<bool()>                                  isOneShot;
  std::function<QRect()>                                 virtualGeometry;
  std::function<QRect()>                                 interactiveGeometry;
  std::function<void(const QRect&, QVector<WindowInfo>)> positionOverlay;
  std::function<void(const QVector<WindowInfo>&)>        startRecordOverlay;
  std::function<void()>                                  cancelRecordOverlay;
  std::function<void(bool)>                              setSelfExclusion;
  std::function<void()>                                  startCapture;
};

class RecordingController : public QObject {
  Q_OBJECT

public:
  enum class Format { Gif, Mp4, Webp };
  enum class TransitionResult { Started, Cancelled, Failed };

  explicit RecordingController(RecordingHost host, QObject* parent = nullptr);
  ~RecordingController() override;

  // Screen recording lifecycle
  void    startRecordFlow();
  bool    canAcceptRecordingRequest(QString* error              = nullptr,
                                    bool     allowActiveOverlay = false) const;
  bool    reserveRecordingRequest(QString* error = nullptr);
  bool    startRecordingRequest(const RecordingRequest& request);
  quint64 beginRecordTransition();
  quint64 beginRecordTransition(const RecordingRequest& request);
  void    cancelRecordTransition();
  TransitionResult beginTransitionedRecording(quint64                generation,
                                              const SelectionResult& selection);
  bool             beginRecording(const SelectionResult& selection);
  bool             beginRecordingNow(const QRectF& region);
  void             cancelRecordingCountdown(bool allowQuitOneShot = true);
  void             togglePause();
  void             rerecordLastRegion();
  void             recoverInterruptedRecording();
  void             stopRecording();
  void             handleIndicatorStop();
  bool             discardPendingRecording();
  void             exportRecording(Format format,
                                   bool   copyToClipboard = false,
                                   bool   quitOnComplete  = false);

  // Scrolling capture lifecycle
  void startScrollCapture(const SelectionResult& selection);
  int  runScrollCaptureCli();

  // Integration helpers
  /// Returns true if an active recording/export/scroll blocked immediate quit.
  bool handleQuitGuard();
  void syncSaveExportDialog(SaveExportDialog* dialog) const;

  // State queries (used by Application & tests)
  bool isRecording() const;
  bool isFinishing() const;
  bool hasPendingExport() const;
  bool isScrolling() const;
  bool isRecordIntent() const { return m_recordIntent; }
  void clearRecordIntent() { m_recordIntent = false; }
  bool isRecordTransitionPending() const { return m_recordTransitionPending; }
  bool isRecordStarting() const { return m_recordStarting; }
  bool isCountdownActive() const { return m_recordCountdownTimer.isActive(); }
  bool quitWhenFinished() const { return m_recordingRequest.quitWhenFinished; }
  const QString&          lastRecordError() const { return m_lastRecordError; }
  const RecordingRequest& currentRequest() const { return m_recordingRequest; }
  GifRecorder*            recorder() const { return m_recorder.get(); }
  ScrollCapturer* scrollCapturer() const { return m_scrollCapturer.get(); }

signals:
  void recordingStateChanged(bool active);
  void openSaveExportRequested(bool recordingPage);
  void hideSaveExportRequested();
  void scrollCaptured(const QImage& image, const QString& savedPath);
  void notificationRequested(const QString& message);
  void errorOccurred(const QString& message);

private:
  enum class StreamStart { Unavailable, Started, Stopped };

  StreamStart startPipeWireRecording(const QRectF& region,
                                     int           fps,
                                     QString*      error);
  void        stopPipeWireRecording();
  void        releaseAuxiliaryCapture(bool abortAudio = false);
  void        onRecordingFinished(const QString& gifPath,
                                  int            captured,
                                  int            dropped,
                                  int            failed,
                                  qint64         elapsedMs,
                                  const QString& error);
  QString     defaultGifPath() const;
  void        onScrollFinished(const QImage& image, const QString& report);
  void        onScrollFailed(const QString& error);

  RecordingHost                        m_host;
  std::unique_ptr<GifRecorder>         m_recorder;
  std::unique_ptr<AudioCapturer>       m_audioCapturer;
  std::unique_ptr<InputHudOverlay>     m_inputHud;
  std::unique_ptr<WebcamOverlay>       m_webcamOverlay;
  std::unique_ptr<ScrollCapturer>      m_scrollCapturer;
  std::shared_ptr<PipeWireFrameSource> m_pipeWireSource;
  std::unique_ptr<PortalScreencast>    m_recordingPortal;
  int                                  m_recordingPipeWireFd = -1;

  bool                          m_recordIntent               = false;
  bool                          m_recordTransitionPending    = false;
  quint64                       m_recordTransitionGen        = 0;
  bool                          m_recordIpcReserved          = false;
  bool                          m_recordStarting             = false;
  bool                          m_stopRequestedWhileStarting = false;
  bool                          m_keepAliveForRecording      = false;
  RecordingRequest              m_recordingRequest;
  RecordingRequest              m_pendingRecordRequest;
  RecordingRequest              m_countdownRequest;
  QTimer                        m_recordStopTimer;
  QTimer                        m_recordCountdownTimer;
  int                           m_recordCountdownRemaining = 0;
  QRectF                        m_recordCountdownRegion;
  QRectF                        m_lastRecordRegion;
  QVector<RecoverableRecording> m_recoverableRecordings;
  QString                       m_lastRecordError;
};

}  // namespace pinpix
