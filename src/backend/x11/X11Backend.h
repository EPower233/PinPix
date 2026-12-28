// X11 backend (xcb + xcb-ewmh, dynamically loading libxcb-randr / libxcb-xfixes
// / libxcb-shape).
//
// Targets non-Wayland sessions (XFCE, Cinnamon, MATE, KDE X11, i3, Openbox,
// LXQt):
// - Multi-action global hotkeys via a dedicated xcb connection pumped by
// QSocketNotifier.
// - Dynamic multi-monitor topology via libxcb-randr.so.0, falling back to
// QGuiApplication::screens().
// - EWMH window enumeration with stacking order, frame extents, virtual desktop
// and window-type filtering.
// - MIT-SHM capture with XGetImage fallback, optional XFixes cursor
// compositing, and shadow margin control.
//
// Protocol limitations:
// - Window capture reads screen coordinates, so overlapping windows appear in
// occluded areas.
// - X11 has no compositor-level excludeFromCapture; callers hide overlays
// before capturing.
#pragma once

#include "backend/CaptureBackend.h"

#include <QAbstractNativeEventFilter>
#include <QMap>

#include <xcb/shm.h>
#include <xcb/xcb.h>
#include <xcb/xcb_ewmh.h>
#include <span>

class QSocketNotifier;

namespace pinpix {

class X11Backend : public CaptureBackend, public QAbstractNativeEventFilter {
public:
  X11Backend();
  ~X11Backend() override;

  QString      name() const override { return QStringLiteral("x11"); }
  Capabilities capabilities() const override {
    return CapWindowList | CapCursorOption | CapNativeHotkey | CapCurrentOutput;
  }
  bool                initialize(QString* error) override;
  void                shutdown() override;
  QVector<OutputInfo> outputs() const override { return m_outputs; }
  QRect               currentOutputGeometry() const override;
  QVector<WindowInfo> windows() const override;
  void                refresh() override;
  void captureWindow(const WindowInfo& window, ImageCallback callback) override;
  void captureRect(const QRectF& logicalRect, ImageCallback callback) override;
  bool setHotkey(const QKeySequence& sequence, QString* error) override;
  bool setActionHotkeys(const QMap<QString, QKeySequence>& actions,
                        QString*                           error) override;
  QString hotkeyStatus() const override;
  QString limitations() const override;
  QString diagnostics() const override;

  bool nativeEventFilter(const QByteArray& eventType,
                         void*             message,
                         qintptr*          result) override;

  /// Each keycode occupies perKeycode consecutive keysyms; returns 0 if not
  /// found.
  static quint32 findKeycode(std::span<const quint32> keysyms,
                             int                      perKeycode,
                             quint8                   firstKeycode,
                             quint32                  keysym);
  /// Maps Qt::Key values (letters, digits, punctuation, function and navigation
  /// keys) to X11 keysyms.
  static quint32 keysymForQtKey(int key);

  static bool xshapeAvailable();
  static bool xfixesAvailable();
  static bool randrAvailable();

  struct PixmapFormat {
    quint8  depth          = 24;
    quint8  bitsPerPixel   = 32;
    quint8  scanlinePad    = 32;
    quint8  imageByteOrder = XCB_IMAGE_ORDER_LSB_FIRST;
    quint32 redMask        = 0x00ff0000u;
    quint32 greenMask      = 0x0000ff00u;
    quint32 blueMask       = 0x000000ffu;
  };

  static int    pixmapBytesPerLine(int    width,
                                   quint8 bitsPerPixel,
                                   quint8 scanlinePad);
  static QImage convertPixmapToRgb32(const uchar*        src,
                                     int                 srcBytes,
                                     int                 width,
                                     int                 height,
                                     const PixmapFormat& format);
  static QRect  logicalToPhysicalRect(const QRectF& logicalRect,
                                      double        scale,
                                      const QRect&  bounds = {});
  static QRectF physicalToLogicalRect(const QRectF& physicalRect, double scale);

private:
  struct OutputRecord {
    QString name;
    QRect   physicalGeometry;
    QRect   logicalGeometry;
    double  scale = 1.0;
  };

  struct GrabbedHotkey {
    QString actionId;
    quint32 keycode   = 0;
    quint32 modifiers = 0;
    QString sequenceText;
  };

  QByteArray          getProperty(quint32    window,
                                  xcb_atom_t property,
                                  xcb_atom_t type,
                                  bool*      ok = nullptr) const;
  QRect               clientGeometryOf(quint32 window) const;
  QVector<WindowInfo> collectWindows() const;
  void                refreshOutputs();
  double              displayScale() const;
  QRect mapLogicalToPhysical(const QRectF& logicalRect, double* scaleOut) const;
  QRectF mapPhysicalToLogical(const QRectF& physicalRect) const;
  void   detectPixmapFormat();
  void   drainXcbEvents();
  bool   handleXcbEvent(const xcb_generic_event_t* event);
  void   ungrabAllHotkeys();
  bool   grabActionHotkeys(const QMap<QString, QKeySequence>& actions,
                           QString*                           error);
  void   releaseShm();
  bool   ensureShm(int bytes);
  bool   captureViaShm(const QRect& rect, CaptureImage* result);
  void   compositeXFixesCursor(const QRect& rect, QImage* image);

  xcb_connection_t*     m_connection = nullptr;
  xcb_ewmh_connection_t m_ewmh{};
  bool                  m_ewmhInitialized = false;
  xcb_screen_t*         m_screen          = nullptr;
  PixmapFormat          m_pixmapFormat;
  QVector<OutputRecord> m_outputRecords;
  QVector<OutputInfo>   m_outputs;

  QSocketNotifier*            m_eventNotifier = nullptr;
  QMap<QString, QKeySequence> m_registeredActions;
  QVector<GrabbedHotkey>      m_grabbedHotkeys;

  // MIT-SHM: under XWayland plain GetImage returns BadMatch, whereas
  // ShmGetImage succeeds.
  bool          m_shmAvailable = false;
  xcb_shm_seg_t m_shmSeg       = 0;
  int           m_shmId        = -1;
  void*         m_shmAddr      = nullptr;
  int           m_shmSize      = 0;

  // XFixes is queried lazily on first cursor capture to avoid stalling
  // initialization.
  bool m_xfixesQueried = false;
  bool m_xfixesReady   = false;
};

}  // namespace pinpix
