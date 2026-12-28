// Isolated runner for CLI diagnostics, self-tests, and automated acceptance
// demos (--doctor, --selftest, --list-windows, --print-config, --inplace-demo,
// --pin-demo, --bench-capture, --probe-portal).
#pragma once

#include "app/Application.h"

#include <QImage>
#include <QObject>
#include <QPoint>
#include <QPointer>
#include <QRect>
#include <QString>
#include <QVector>

#include <functional>

class QEventLoop;

namespace pinpix {

class CaptureBackend;
class Overlay;
class PinWindow;
class ScrollCapturer;
class Settings;

struct DiagnosticsHost {
  const Options&                                       options;
  const BackendChoice&                                 choice;
  Settings*                                            settings = nullptr;
  CaptureBackend*                                      backend  = nullptr;
  const QString&                                       backendError;
  const QString&                                       backendReason;
  bool                                                 selfExclusion  = false;
  Overlay*                                             overlay        = nullptr;
  ScrollCapturer*                                      scrollCapturer = nullptr;
  std::function<const QVector<QPointer<PinWindow>>&()> pins;
  std::function<const SelectionResult&()>              pendingSelection;
  std::function<QRect()>                               virtualGeometry;
  std::function<void()>                                startCapture;
  std::function<void(const QImage&, const QPoint&)>    pinImage;
  std::function<void(QEventLoop*)>                     setNestedEventLoop;
};

class DiagnosticsRunner : public QObject {
  Q_OBJECT

public:
  explicit DiagnosticsRunner(DiagnosticsHost host, QObject* parent = nullptr);

  int runSelfTest();
  int runDoctor();
  int runListWindows();
  int runPrintConfig();
  int showOverlayAndHold();
  int runAnnotateDemo();
  int runPinDemo(const QString& outPrefix);
  int runInplaceDemo(const QString& outPrefix);
  int runBenchCapture(const QString& path);
  int runPortalScreencastProbe(const QString& tokenFile);

private:
  int runPipeWireFrameProbe(int            fd,
                            int            frameCount,
                            const QString& outDir,
                            uint           nodeId);
  int runPipeWireLibProbe(int            fd,
                          uint           nodeId,
                          int            frameCount,
                          const QString& outDir);

  DiagnosticsHost m_host;
};

}  // namespace pinpix
