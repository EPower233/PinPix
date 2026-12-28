// Wrapper around org.kde.KWin.ScreenShot2.
//
// D-Bus replies and pixel-pipe reads are handled asynchronously in either
// order. Plasma 6.8 sends metadata first and dispatches pipe writes to a worker
// pool; reading stride*height bytes completes the capture without waiting for
// pipe EOF.
#pragma once

#include "core/Types.h"

#include <QObject>
#include <QVariantMap>

#include <functional>
#include <memory>

namespace pinpix {

class ScreenShot2 : public QObject {
  Q_OBJECT

public:
  using Callback = std::function<void(const CaptureImage&)>;

  explicit ScreenShot2(QObject* parent = nullptr);
  ~ScreenShot2() override;

  /// Returns whether KWin's screenshot service is registered on the session
  /// bus.
  bool serviceAvailable() const;

  /// Returns the org.kde.KWin.ScreenShot2 Version property, or -1 if
  /// unavailable.
  int version() const;

  /// Capture a window by handle (KWin internalId, e.g. "{uuid}").
  /// Without options only the client area is returned; set
  /// include-decoration=true for WYSIWYG.
  void captureWindow(const QString&     handle,
                     const QVariantMap& options,
                     Callback           callback,
                     qint64             maxBytes = 256ll * 1024 * 1024);

  /// Capture a region specified in global logical coordinates (returns physical
  /// pixels and scale).
  void captureRect(const QRect&       logicalRect,
                   const QVariantMap& options,
                   Callback           callback);

  /// Capture an entire output by connector name.
  void captureScreen(const QString&     outputName,
                     const QVariantMap& options,
                     Callback           callback);

  bool lastNoAuthorized() const { return m_lastNoAuthorized; }

private:
  struct Request;

  void start(const QString&      method,
             const QVariantList& args,
             const QVariantMap&  options,
             Callback            callback,
             qint64              maxBytes       = 256ll * 1024 * 1024,
             qint64              estimatedBytes = 0);
  void maybeFinish(const std::shared_ptr<Request>& request, bool force = false);
  void finish(const std::shared_ptr<Request>& request, const QString& error);

  bool   m_lastNoAuthorized = false;
  double m_lastScale        = 1.0;
};

}  // namespace pinpix
