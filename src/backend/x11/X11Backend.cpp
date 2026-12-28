#include "backend/x11/X11Backend.h"

#include "backend/x11/Ewmh.h"
#include "i18n/I18n.h"
#include "util/Log.h"

#include <QAbstractEventDispatcher>
#include <QCursor>
#include <QGuiApplication>
#include <QLibrary>
#include <QPainter>
#include <QScreen>
#include <QSocketNotifier>

#include <sys/shm.h>
#include <unistd.h>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace pinpix {

namespace {

// Runtime-loaded libxcb-randr.so.0 / libxcb-xfixes.so.0 wrappers (no extra
// link-time deps).

struct RandrScreenResourcesCurrentCookie {
  unsigned int sequence;
};
struct RandrScreenResourcesCurrentReply {
  uint8_t  response_type;
  uint8_t  pad0;
  uint16_t sequence;
  uint32_t length;
  uint32_t timestamp;
  uint32_t config_timestamp;
  uint16_t num_crtcs;
  uint16_t num_outputs;
  uint16_t num_modes;
  uint16_t names_len;
  uint8_t  pad1[8];
};
struct RandrOutputInfoCookie {
  unsigned int sequence;
};
struct RandrOutputInfoReply {
  uint8_t  response_type;
  uint8_t  status;
  uint16_t sequence;
  uint32_t length;
  uint32_t timestamp;
  uint32_t crtc;
  uint32_t mm_width;
  uint32_t mm_height;
  uint8_t  connection;
  uint8_t  subpixel_order;
  uint16_t num_crtcs;
  uint16_t num_modes;
  uint16_t num_preferred;
  uint16_t num_clones;
  uint16_t name_len;
};
struct RandrCrtcInfoCookie {
  unsigned int sequence;
};
struct RandrCrtcInfoReply {
  uint8_t  response_type;
  uint8_t  status;
  uint16_t sequence;
  uint32_t length;
  uint32_t timestamp;
  int16_t  x;
  int16_t  y;
  uint16_t width;
  uint16_t height;
  uint32_t mode;
  uint16_t rotation;
  uint16_t rotations;
  uint16_t num_outputs;
  uint16_t num_possible_outputs;
};

struct RandrApi {
  using GetResFn
      = RandrScreenResourcesCurrentCookie (*)(xcb_connection_t*, xcb_window_t);
  using GetResReplyFn
      = RandrScreenResourcesCurrentReply* (*)(xcb_connection_t*,
                                              RandrScreenResourcesCurrentCookie,
                                              xcb_generic_error_t**);
  using GetResOutputsFn
      = uint32_t* (*)(const RandrScreenResourcesCurrentReply*);
  using GetResOutputsLenFn = int (*)(const RandrScreenResourcesCurrentReply*);
  using GetOutInfoFn
      = RandrOutputInfoCookie (*)(xcb_connection_t*, uint32_t, uint32_t);
  using GetOutInfoReplyFn = RandrOutputInfoReply* (*)(xcb_connection_t*,
                                                      RandrOutputInfoCookie,
                                                      xcb_generic_error_t**);
  using GetOutNameFn      = uint8_t* (*)(const RandrOutputInfoReply*);
  using GetOutNameLenFn   = int (*)(const RandrOutputInfoReply*);
  using GetCrtcInfoFn
      = RandrCrtcInfoCookie (*)(xcb_connection_t*, uint32_t, uint32_t);
  using GetCrtcInfoReplyFn = RandrCrtcInfoReply* (*)(xcb_connection_t*,
                                                     RandrCrtcInfoCookie,
                                                     xcb_generic_error_t**);

  QLibrary           lib;
  bool               loaded                 = false;
  GetResFn           getResources           = nullptr;
  GetResReplyFn      getResourcesReply      = nullptr;
  GetResOutputsFn    getResourcesOutputs    = nullptr;
  GetResOutputsLenFn getResourcesOutputsLen = nullptr;
  GetOutInfoFn       getOutputInfo          = nullptr;
  GetOutInfoReplyFn  getOutputInfoReply     = nullptr;
  GetOutNameFn       getOutputName          = nullptr;
  GetOutNameLenFn    getOutputNameLen       = nullptr;
  GetCrtcInfoFn      getCrtcInfo            = nullptr;
  GetCrtcInfoReplyFn getCrtcInfoReply       = nullptr;

  RandrApi() {
    lib.setFileNameAndVersion(QStringLiteral("xcb-randr"), 0);
    if (!lib.load()) {
      lib.setFileName(QStringLiteral("libxcb-randr.so.0"));
      if (!lib.load()) { return; }
    }
    getResources = reinterpret_cast<GetResFn>(
        lib.resolve("xcb_randr_get_screen_resources_current"));
    getResourcesReply = reinterpret_cast<GetResReplyFn>(
        lib.resolve("xcb_randr_get_screen_resources_current_reply"));
    getResourcesOutputs = reinterpret_cast<GetResOutputsFn>(
        lib.resolve("xcb_randr_get_screen_resources_current_outputs"));
    getResourcesOutputsLen = reinterpret_cast<GetResOutputsLenFn>(
        lib.resolve("xcb_randr_get_screen_resources_current_outputs_length"));
    getOutputInfo = reinterpret_cast<GetOutInfoFn>(
        lib.resolve("xcb_randr_get_output_info"));
    getOutputInfoReply = reinterpret_cast<GetOutInfoReplyFn>(
        lib.resolve("xcb_randr_get_output_info_reply"));
    getOutputName = reinterpret_cast<GetOutNameFn>(
        lib.resolve("xcb_randr_get_output_info_name"));
    getOutputNameLen = reinterpret_cast<GetOutNameLenFn>(
        lib.resolve("xcb_randr_get_output_info_name_length"));
    getCrtcInfo = reinterpret_cast<GetCrtcInfoFn>(
        lib.resolve("xcb_randr_get_crtc_info"));
    getCrtcInfoReply = reinterpret_cast<GetCrtcInfoReplyFn>(
        lib.resolve("xcb_randr_get_crtc_info_reply"));
    loaded = getResources && getResourcesReply && getResourcesOutputs
             && getResourcesOutputsLen && getOutputInfo && getOutputInfoReply
             && getOutputName && getOutputNameLen && getCrtcInfo
             && getCrtcInfoReply;
  }
};

const RandrApi& randrApi() {
  static const RandrApi api;
  return api;
}

struct XFixesQueryVersionCookie {
  unsigned int sequence;
};
struct XFixesQueryVersionReply {
  uint8_t  response_type;
  uint8_t  pad0;
  uint16_t sequence;
  uint32_t length;
  uint32_t major_version;
  uint32_t minor_version;
  uint8_t  pad1[16];
};
struct XFixesCursorImageCookie {
  unsigned int sequence;
};
struct XFixesCursorImageReply {
  uint8_t  response_type;
  uint8_t  pad0;
  uint16_t sequence;
  uint32_t length;
  int16_t  x;
  int16_t  y;
  uint16_t width;
  uint16_t height;
  uint16_t xhot;
  uint16_t yhot;
  uint32_t cursor_serial;
  uint8_t  pad1[8];
};

struct XFixesApi {
  using QueryVersionFn
      = XFixesQueryVersionCookie (*)(xcb_connection_t*, uint32_t, uint32_t);
  using QueryVersionReplyFn
      = XFixesQueryVersionReply* (*)(xcb_connection_t*,
                                     XFixesQueryVersionCookie,
                                     xcb_generic_error_t**);
  using GetCursorFn       = XFixesCursorImageCookie (*)(xcb_connection_t*);
  using GetCursorReplyFn  = XFixesCursorImageReply* (*)(xcb_connection_t*,
                                                        XFixesCursorImageCookie,
                                                        xcb_generic_error_t**);
  using GetCursorPixelsFn = uint32_t* (*)(const XFixesCursorImageReply*);
  using GetCursorPixelsLenFn = int (*)(const XFixesCursorImageReply*);

  QLibrary             lib;
  bool                 loaded              = false;
  QueryVersionFn       queryVersion        = nullptr;
  QueryVersionReplyFn  queryVersionReply   = nullptr;
  GetCursorFn          getCursorImage      = nullptr;
  GetCursorReplyFn     getCursorImageReply = nullptr;
  GetCursorPixelsFn    getCursorPixels     = nullptr;
  GetCursorPixelsLenFn getCursorPixelsLen  = nullptr;

  XFixesApi() {
    lib.setFileNameAndVersion(QStringLiteral("xcb-xfixes"), 0);
    if (!lib.load()) {
      lib.setFileName(QStringLiteral("libxcb-xfixes.so.0"));
      if (!lib.load()) { return; }
    }
    queryVersion = reinterpret_cast<QueryVersionFn>(
        lib.resolve("xcb_xfixes_query_version"));
    queryVersionReply = reinterpret_cast<QueryVersionReplyFn>(
        lib.resolve("xcb_xfixes_query_version_reply"));
    getCursorImage = reinterpret_cast<GetCursorFn>(
        lib.resolve("xcb_xfixes_get_cursor_image"));
    getCursorImageReply = reinterpret_cast<GetCursorReplyFn>(
        lib.resolve("xcb_xfixes_get_cursor_image_reply"));
    getCursorPixels = reinterpret_cast<GetCursorPixelsFn>(
        lib.resolve("xcb_xfixes_get_cursor_image_cursor_image"));
    getCursorPixelsLen = reinterpret_cast<GetCursorPixelsLenFn>(
        lib.resolve("xcb_xfixes_get_cursor_image_cursor_image_length"));
    loaded = queryVersion && queryVersionReply && getCursorImage
             && getCursorImageReply && getCursorPixels && getCursorPixelsLen;
  }
};

const XFixesApi& xfixesApi() {
  static const XFixesApi api;
  return api;
}

struct ChannelSpec {
  unsigned shift  = 0;
  quint32  maxVal = 0;

  static ChannelSpec fromMask(quint32 mask) {
    if (mask == 0) { return {}; }
    const unsigned s = unsigned(std::countr_zero(mask));
    return {s, mask >> s};
  }

  quint8 extract(quint32 pixel, quint32 mask) const {
    if (maxVal == 0) { return 0; }
    const quint32 raw = (pixel & mask) >> shift;
    if (maxVal == 255u) { return quint8(raw); }
    return quint8((raw * 255u + maxVal / 2u) / maxVal);
  }
};

quint32 readPixelBytes(const uchar* p, quint8 bpp, quint8 byteOrder) {
  if (bpp == 16) {
    return byteOrder == XCB_IMAGE_ORDER_MSB_FIRST
               ? (quint32(p[0]) << 8) | quint32(p[1])
               : quint32(p[0]) | (quint32(p[1]) << 8);
  }
  if (bpp == 24) {
    return byteOrder == XCB_IMAGE_ORDER_MSB_FIRST
               ? (quint32(p[0]) << 16) | (quint32(p[1]) << 8) | quint32(p[2])
               : quint32(p[0]) | (quint32(p[1]) << 8) | (quint32(p[2]) << 16);
  }
  if (bpp == 32) {
    return byteOrder == XCB_IMAGE_ORDER_MSB_FIRST
               ? (quint32(p[0]) << 24) | (quint32(p[1]) << 16)
                     | (quint32(p[2]) << 8) | quint32(p[3])
               : quint32(p[0]) | (quint32(p[1]) << 8) | (quint32(p[2]) << 16)
                     | (quint32(p[3]) << 24);
  }
  return p[0];
}

quint32 resolveKeycodeFromMapping(std::span<const quint32> keysyms,
                                  int                      perKeycode,
                                  quint8                   firstKeycode,
                                  int                      qtKey) {
  const quint32 primary = X11Backend::keysymForQtKey(qtKey);
  if (primary == 0) { return 0; }
  quint32 code
      = X11Backend::findKeycode(keysyms, perKeycode, firstKeycode, primary);
  if (code != 0) { return code; }
  // Handle minimal keymaps that only populate uppercase or lowercase keysyms.
  if (primary >= 0x0061u && primary <= 0x007au) {
    code = X11Backend::findKeycode(keysyms,
                                   perKeycode,
                                   firstKeycode,
                                   primary - 0x20u);
  } else if (primary == 0xff8du) {  // KP_Enter -> Return
    code = X11Backend::findKeycode(keysyms, perKeycode, firstKeycode, 0xff0du);
  }
  return code;
}

}  // namespace

quint32 X11Backend::keysymForQtKey(int key) {
  if (key >= Qt::Key_A && key <= Qt::Key_Z) {
    return 0x0061u
           + quint32(key - Qt::Key_A);  // XK_a..XK_z (column 0 in keymap)
  }
  if (key >= Qt::Key_0 && key <= Qt::Key_9) { return quint32(key); }
  if (key >= Qt::Key_F1 && key <= Qt::Key_F35) {
    return 0xffbeu + quint32(key - Qt::Key_F1);
  }
  if (key >= Qt::Key_Space && key <= Qt::Key_AsciiTilde) {
    return quint32(
        key);  // Printable ISO Latin-1 punctuation matches X11 keysyms.
  }
  switch (key) {
    case Qt::Key_Backspace:
      return 0xff08u;
    case Qt::Key_Tab:
    case Qt::Key_Backtab:
      return 0xff09u;
    case Qt::Key_Return:
      return 0xff0du;
    case Qt::Key_Enter:
      return 0xff8du;
    case Qt::Key_Pause:
      return 0xff13u;
    case Qt::Key_ScrollLock:
      return 0xff14u;
    case Qt::Key_Escape:
      return 0xff1bu;
    case Qt::Key_Home:
      return 0xff50u;
    case Qt::Key_Left:
      return 0xff51u;
    case Qt::Key_Up:
      return 0xff52u;
    case Qt::Key_Right:
      return 0xff53u;
    case Qt::Key_Down:
      return 0xff54u;
    case Qt::Key_PageUp:
      return 0xff55u;
    case Qt::Key_PageDown:
      return 0xff56u;
    case Qt::Key_End:
      return 0xff57u;
    case Qt::Key_Print:
      return 0xff61u;
    case Qt::Key_Insert:
      return 0xff63u;
    case Qt::Key_Menu:
      return 0xff67u;
    case Qt::Key_Delete:
      return 0xffffu;
    default:
      return 0;
  }
}

bool X11Backend::xshapeAvailable() {
  static const bool ok = []() {
    QLibrary lib;
    lib.setFileNameAndVersion(QStringLiteral("xcb-shape"), 0);
    if (!lib.load()) {
      lib.setFileName(QStringLiteral("libxcb-shape.so.0"));
      if (!lib.load()) { return false; }
    }
    return lib.resolve("xcb_shape_rectangles") != nullptr;
  }();
  return ok;
}

bool X11Backend::xfixesAvailable() {
  return xfixesApi().loaded;
}

bool X11Backend::randrAvailable() {
  return randrApi().loaded;
}

int X11Backend::pixmapBytesPerLine(int    width,
                                   quint8 bitsPerPixel,
                                   quint8 scanlinePad) {
  if (width <= 0 || bitsPerPixel == 0) { return 0; }
  const qint64 rowBits    = qint64(width) * qint64(bitsPerPixel);
  const qint64 padBits    = qMax<qint64>(8, scanlinePad ? scanlinePad : 32);
  const qint64 paddedBits = ((rowBits + padBits - 1) / padBits) * padBits;
  return int(paddedBits / 8);
}

QImage X11Backend::convertPixmapToRgb32(const uchar*        src,
                                        int                 srcBytes,
                                        int                 width,
                                        int                 height,
                                        const PixmapFormat& format) {
  if (!src || width <= 0 || height <= 0) { return {}; }
  const int stride
      = pixmapBytesPerLine(width, format.bitsPerPixel, format.scanlinePad);
  if (stride <= 0 || qint64(srcBytes) < qint64(stride) * height) { return {}; }

  QImage out(width, height, QImage::Format_RGB32);
  if (out.isNull()) { return out; }

  // Fast path for standard 32bpp little-endian XRGB8888: force opaque alpha
  // because X11 24-bit Z_PIXMAP often leaves the high byte 0x00.
  if (format.bitsPerPixel == 32
      && format.imageByteOrder == XCB_IMAGE_ORDER_LSB_FIRST
      && format.redMask == 0x00ff0000u && format.greenMask == 0x0000ff00u
      && format.blueMask == 0x000000ffu) {
    for (int y = 0; y < height; ++y) {
      const auto* s
          = reinterpret_cast<const quint32*>(src + qsizetype(y) * stride);
      auto* d = reinterpret_cast<quint32*>(out.scanLine(y));
      for (int x = 0; x < width; ++x) { d[x] = s[x] | 0xff000000u; }
    }
    return out;
  }

  const int bytesPerPixel = format.bitsPerPixel / 8;
  if (bytesPerPixel < 2 || bytesPerPixel > 4) { return {}; }

  const ChannelSpec rSpec = ChannelSpec::fromMask(format.redMask);
  const ChannelSpec gSpec = ChannelSpec::fromMask(format.greenMask);
  const ChannelSpec bSpec = ChannelSpec::fromMask(format.blueMask);

  for (int y = 0; y < height; ++y) {
    const uchar* row = src + qsizetype(y) * stride;
    auto*        dst = reinterpret_cast<quint32*>(out.scanLine(y));
    for (int x = 0; x < width; ++x) {
      const quint32 pixel = readPixelBytes(row + qsizetype(x) * bytesPerPixel,
                                           format.bitsPerPixel,
                                           format.imageByteOrder);
      const quint32 r     = rSpec.extract(pixel, format.redMask);
      const quint32 g     = gSpec.extract(pixel, format.greenMask);
      const quint32 b     = bSpec.extract(pixel, format.blueMask);
      dst[x]              = 0xff000000u | (r << 16) | (g << 8) | b;
    }
  }
  return out;
}

QRect X11Backend::logicalToPhysicalRect(const QRectF& logicalRect,
                                        double        scale,
                                        const QRect&  bounds) {
  if (!logicalRect.isValid() || logicalRect.width() <= 0.0
      || logicalRect.height() <= 0.0) {
    return {};
  }
  const double s  = scale > 0.0 ? scale : 1.0;
  const int    x1 = qRound(logicalRect.left() * s);
  const int    y1 = qRound(logicalRect.top() * s);
  const int    x2 = qMax(x1 + 1, qRound(logicalRect.right() * s));
  const int    y2 = qMax(y1 + 1, qRound(logicalRect.bottom() * s));
  QRect        phys(x1, y1, x2 - x1, y2 - y1);
  if (!bounds.isNull()) { phys = phys.intersected(bounds); }
  return phys;
}

QRectF X11Backend::physicalToLogicalRect(const QRectF& physicalRect,
                                         double        scale) {
  if (!physicalRect.isValid() || physicalRect.width() <= 0.0
      || physicalRect.height() <= 0.0) {
    return {};
  }
  const double s = scale > 0.0 ? scale : 1.0;
  if (qFuzzyCompare(s, 1.0)) { return physicalRect; }
  return QRectF(physicalRect.x() / s,
                physicalRect.y() / s,
                physicalRect.width() / s,
                physicalRect.height() / s);
}

void X11Backend::detectPixmapFormat() {
  m_pixmapFormat = {};
  if (!m_connection || !m_screen) { return; }

  const xcb_setup_t* setup      = xcb_get_setup(m_connection);
  m_pixmapFormat.depth          = m_screen->root_depth;
  m_pixmapFormat.imageByteOrder = setup->image_byte_order;
  m_pixmapFormat.bitsPerPixel   = m_screen->root_depth <= 8    ? 8
                                  : m_screen->root_depth <= 16 ? 16
                                                               : 32;
  m_pixmapFormat.scanlinePad    = 32;

  for (xcb_format_iterator_t it = xcb_setup_pixmap_formats_iterator(setup);
       it.rem;
       xcb_format_next(&it)) {
    if (it.data && it.data->depth == m_screen->root_depth) {
      m_pixmapFormat.bitsPerPixel = it.data->bits_per_pixel;
      m_pixmapFormat.scanlinePad  = it.data->scanline_pad;
      break;
    }
  }

  bool foundVisual = false;
  for (xcb_depth_iterator_t dit = xcb_screen_allowed_depths_iterator(m_screen);
       dit.rem && !foundVisual;
       xcb_depth_next(&dit)) {
    for (xcb_visualtype_iterator_t vit = xcb_depth_visuals_iterator(dit.data);
         vit.rem;
         xcb_visualtype_next(&vit)) {
      if (vit.data && vit.data->visual_id == m_screen->root_visual) {
        m_pixmapFormat.redMask   = vit.data->red_mask;
        m_pixmapFormat.greenMask = vit.data->green_mask;
        m_pixmapFormat.blueMask  = vit.data->blue_mask;
        foundVisual              = true;
        break;
      }
    }
  }

  if (!foundVisual
      || (m_pixmapFormat.redMask == 0 && m_pixmapFormat.greenMask == 0
          && m_pixmapFormat.blueMask == 0)) {
    if (m_screen->root_depth == 16) {
      m_pixmapFormat.redMask   = 0xf800u;
      m_pixmapFormat.greenMask = 0x07e0u;
      m_pixmapFormat.blueMask  = 0x001fu;
    } else if (m_screen->root_depth == 15) {
      m_pixmapFormat.redMask   = 0x7c00u;
      m_pixmapFormat.greenMask = 0x03e0u;
      m_pixmapFormat.blueMask  = 0x001fu;
    } else {
      m_pixmapFormat.redMask   = 0x00ff0000u;
      m_pixmapFormat.greenMask = 0x0000ff00u;
      m_pixmapFormat.blueMask  = 0x000000ffu;
    }
  }
}

X11Backend::X11Backend() = default;

X11Backend::~X11Backend() {
  shutdown();
}

bool X11Backend::initialize(QString* error) {
  m_connection = xcb_connect(nullptr, nullptr);
  if (!m_connection || xcb_connection_has_error(m_connection)) {
    if (error) {
      *error = i18n::tr("Failed to connect to X11 (DISPLAY=%1)")
                   .arg(QString::fromLocal8Bit(qgetenv("DISPLAY")));
    }
    shutdown();
    return false;
  }

  xcb_intern_atom_cookie_t* cookies
      = xcb_ewmh_init_atoms(m_connection, &m_ewmh);
  if (!xcb_ewmh_init_atoms_replies(&m_ewmh, cookies, nullptr)) {
    if (error) { *error = i18n::tr("xcb_ewmh_init_atoms failed"); }
    shutdown();
    return false;
  }
  m_ewmhInitialized = true;

  const xcb_setup_t*    setup    = xcb_get_setup(m_connection);
  xcb_screen_iterator_t iterator = xcb_setup_roots_iterator(setup);
  m_screen                       = iterator.data;
  if (!m_screen) {
    if (error) { *error = i18n::tr("X11 returned no screen information"); }
    shutdown();
    return false;
  }

  // XGrabKey binds on m_connection, so X11 delivers XCB_KEY_PRESS to this
  // connection rather than Qt's internal connection; watch its fd to dispatch
  // global hotkeys.
  const int xcbFd = xcb_get_file_descriptor(m_connection);
  if (xcbFd >= 0) {
    m_eventNotifier = new QSocketNotifier(xcbFd, QSocketNotifier::Read, this);
    connect(m_eventNotifier, &QSocketNotifier::activated, this, [this]() {
      drainXcbEvents();
    });
  }
  // Synchronous xcb_*_reply() calls can buffer pending events inside libxcb's
  // user-space queue, leaving the fd unreadable; drain queued events before the
  // Qt event loop blocks.
  if (auto* dispatcher = QAbstractEventDispatcher::instance()) {
    connect(dispatcher,
            &QAbstractEventDispatcher::aboutToBlock,
            this,
            [this]() { drainXcbEvents(); });
  }

  // Prefer MIT-SHM because plain GetImage fails with BadMatch on XWayland.
  if (xcb_shm_query_version_reply_t* version
      = xcb_shm_query_version_reply(m_connection,
                                    xcb_shm_query_version(m_connection),
                                    nullptr)) {
    m_shmAvailable = true;
    SS_INFO() << "[x11] MIT-SHM available:" << version->major_version
              << version->minor_version;
    std::free(version);
  } else {
    m_shmAvailable = false;
    SS_WARN() << "[x11] MIT-SHM unavailable; falling back to GetImage";
  }

  detectPixmapFormat();
  refreshOutputs();
  SS_INFO() << "[x11] Connected with" << m_outputs.size()
            << "output(s) (depth=" << m_pixmapFormat.depth
            << "bpp=" << m_pixmapFormat.bitsPerPixel
            << "pad=" << m_pixmapFormat.scanlinePad
            << "scale=" << displayScale() << "RandR=" << randrAvailable()
            << "XFixes=" << xfixesAvailable() << "XShape=" << xshapeAvailable()
            << ")";
  return true;
}

void X11Backend::shutdown() {
  if (m_eventNotifier) {
    m_eventNotifier->setEnabled(false);
    delete m_eventNotifier;
    m_eventNotifier = nullptr;
  }
  ungrabAllHotkeys();
  releaseShm();
  if (m_ewmhInitialized) {
    xcb_ewmh_connection_wipe(&m_ewmh);
    m_ewmhInitialized = false;
  }
  if (m_connection) {
    xcb_disconnect(m_connection);
    m_connection = nullptr;
  }
  m_screen        = nullptr;
  m_xfixesQueried = false;
  m_xfixesReady   = false;
}

double X11Backend::displayScale() const {
  if (!m_outputRecords.isEmpty() && m_outputRecords.first().scale > 0.0) {
    return m_outputRecords.first().scale;
  }
  if (QGuiApplication::platformName().startsWith(QLatin1String("xcb"))) {
    if (const QScreen* primary = QGuiApplication::primaryScreen();
        primary && primary->devicePixelRatio() > 0.0) {
      return primary->devicePixelRatio();
    }
  }
  return 1.0;
}

QRect X11Backend::mapLogicalToPhysical(const QRectF& logicalRect,
                                       double*       scaleOut) const {
  const QRect rootBounds
      = m_screen
            ? QRect(0, 0, m_screen->width_in_pixels, m_screen->height_in_pixels)
            : QRect();
  double              scale    = displayScale();
  const OutputRecord* matched  = nullptr;
  double              bestArea = 0.0;
  for (const OutputRecord& rec : m_outputRecords) {
    const QRectF inter = logicalRect.intersected(QRectF(rec.logicalGeometry));
    const double area  = inter.width() * inter.height();
    if (area > bestArea) {
      bestArea = area;
      matched  = &rec;
    }
  }
  if (matched) {
    scale = matched->scale > 0.0 ? matched->scale : 1.0;
    if (scaleOut) { *scaleOut = scale; }
    // When the selection lies within a single output, anchor relative to that
    // output's exact RandR physical origin so mixed per-screen scales align
    // accurately.
    if (QRectF(matched->logicalGeometry).contains(logicalRect)) {
      const QRectF rel = logicalRect.translated(-matched->logicalGeometry.x(),
                                                -matched->logicalGeometry.y());
      const QRect  relPhys = logicalToPhysicalRect(rel, scale);
      QRect phys = relPhys.translated(matched->physicalGeometry.topLeft());
      if (!rootBounds.isNull()) { phys = phys.intersected(rootBounds); }
      return phys;
    }
  } else if (scaleOut) {
    *scaleOut = scale;
  }
  return logicalToPhysicalRect(logicalRect, scale, rootBounds);
}

QRectF X11Backend::mapPhysicalToLogical(const QRectF& physicalRect) const {
  const OutputRecord* matched  = nullptr;
  double              bestArea = 0.0;
  for (const OutputRecord& rec : m_outputRecords) {
    const QRectF inter = physicalRect.intersected(QRectF(rec.physicalGeometry));
    const double area  = inter.width() * inter.height();
    if (area > bestArea) {
      bestArea = area;
      matched  = &rec;
    }
  }
  if (matched) {
    const double s   = matched->scale > 0.0 ? matched->scale : 1.0;
    const QRectF rel = physicalRect.translated(-matched->physicalGeometry.x(),
                                               -matched->physicalGeometry.y());
    return physicalToLogicalRect(rel, s).translated(
        matched->logicalGeometry.topLeft());
  }
  return physicalToLogicalRect(physicalRect, displayScale());
}

void X11Backend::refreshOutputs() {
  QVector<OutputRecord> records;
  const bool            isXcb
      = QGuiApplication::platformName().startsWith(QLatin1String("xcb"));
  const QList<QScreen*> qtScreens
      = isXcb ? QGuiApplication::screens() : QList<QScreen*>();
  double defaultScale = 1.0;
  if (isXcb) {
    if (const QScreen* primary = QGuiApplication::primaryScreen();
        primary && primary->devicePixelRatio() > 0.0) {
      defaultScale = primary->devicePixelRatio();
    }
  }

  auto findMatchingScreen
      = [&](const QString& name, int totalOutputs) -> const QScreen* {
    for (const QScreen* screen : qtScreens) {
      if (screen && screen->name() == name) { return screen; }
    }
    if (totalOutputs == 1 && qtScreens.size() == 1) {
      return qtScreens.first();
    }
    return nullptr;
  };

  const auto& randr = randrApi();
  if (m_connection && m_screen && randr.loaded) {
    struct RawCrtc {
      QString name;
      QRect   phys;
    };
    QVector<RawCrtc> raw;
    const auto resCookie = randr.getResources(m_connection, m_screen->root);
    if (auto* res = randr.getResourcesReply(m_connection, resCookie, nullptr)) {
      const uint32_t* outs  = randr.getResourcesOutputs(res);
      const int       count = randr.getResourcesOutputsLen(res);
      for (int i = 0; i < count; ++i) {
        const auto outCookie
            = randr.getOutputInfo(m_connection, outs[i], res->config_timestamp);
        auto* outInfo
            = randr.getOutputInfoReply(m_connection, outCookie, nullptr);
        if (!outInfo) { continue; }
        if (outInfo->crtc != 0
            && outInfo->connection == 0) {  // Connected + active CRTC
          const auto crtcCookie = randr.getCrtcInfo(m_connection,
                                                    outInfo->crtc,
                                                    res->config_timestamp);
          if (auto* crtc
              = randr.getCrtcInfoReply(m_connection, crtcCookie, nullptr)) {
            if (crtc->width > 0 && crtc->height > 0) {
              const uint8_t* nameBytes = randr.getOutputName(outInfo);
              const int      nameLen   = randr.getOutputNameLen(outInfo);
              const QString  name
                  = (nameBytes && nameLen > 0)
                        ? QString::fromUtf8(
                              reinterpret_cast<const char*>(nameBytes),
                              nameLen)
                        : QStringLiteral("X11-%1").arg(i);
              raw.append(
                  {name, QRect(crtc->x, crtc->y, crtc->width, crtc->height)});
            }
            std::free(crtc);
          }
        }
        std::free(outInfo);
      }
      std::free(res);
    }

    for (const RawCrtc& item : raw) {
      OutputRecord rec;
      rec.name             = item.name;
      rec.physicalGeometry = item.phys;
      rec.scale            = defaultScale;
      if (const QScreen* screen = findMatchingScreen(item.name, raw.size())) {
        const double dpr       = screen->devicePixelRatio() > 0.0
                                     ? screen->devicePixelRatio()
                                     : 1.0;
        const int    expectedW = qRound(screen->geometry().width() * dpr);
        const int    expectedH = qRound(screen->geometry().height() * dpr);
        if (qAbs(expectedW - item.phys.width()) <= 2
            && qAbs(expectedH - item.phys.height()) <= 2) {
          rec.scale           = dpr;
          rec.logicalGeometry = screen->geometry();
        } else {
          rec.scale = dpr;
          rec.logicalGeometry
              = physicalToLogicalRect(QRectF(item.phys), dpr).toRect();
        }
      } else {
        rec.logicalGeometry
            = physicalToLogicalRect(QRectF(item.phys), rec.scale).toRect();
      }
      records.append(rec);
    }
  }

  if (records.isEmpty()) {
    const QRect rootBounds = m_screen ? QRect(0,
                                              0,
                                              m_screen->width_in_pixels,
                                              m_screen->height_in_pixels)
                                      : QRect();
    for (const QScreen* screen : qtScreens) {
      if (!screen) { continue; }
      OutputRecord rec;
      rec.name            = screen->name();
      rec.logicalGeometry = screen->geometry();
      rec.scale
          = screen->devicePixelRatio() > 0.0 ? screen->devicePixelRatio() : 1.0;
      rec.physicalGeometry = logicalToPhysicalRect(QRectF(rec.logicalGeometry),
                                                   rec.scale,
                                                   rootBounds);
      records.append(rec);
    }
  }
  if (records.isEmpty() && m_screen) {
    OutputRecord rec;
    rec.name = QStringLiteral("root");
    rec.physicalGeometry
        = QRect(0, 0, m_screen->width_in_pixels, m_screen->height_in_pixels);
    rec.scale = defaultScale;
    rec.logicalGeometry
        = physicalToLogicalRect(QRectF(rec.physicalGeometry), rec.scale)
              .toRect();
    records.append(rec);
  }

  QVector<OutputInfo> next;
  next.reserve(records.size());
  for (const OutputRecord& rec : records) {
    next.append({rec.name, rec.logicalGeometry, rec.scale});
  }
  m_outputRecords = std::move(records);
  m_outputs       = std::move(next);
}

void X11Backend::refresh() {
  refreshOutputs();
  drainXcbEvents();
}

QRect X11Backend::currentOutputGeometry() const {
  if (m_outputs.isEmpty()) { return {}; }
  if (m_outputs.size() == 1) { return m_outputs.first().logicalGeometry; }

  if (m_connection && m_screen) {
    if (xcb_query_pointer_reply_t* reply = xcb_query_pointer_reply(
            m_connection,
            xcb_query_pointer(m_connection, m_screen->root),
            nullptr)) {
      const QPoint physPointer(reply->root_x, reply->root_y);
      std::free(reply);
      for (const OutputRecord& rec : m_outputRecords) {
        if (rec.physicalGeometry.contains(physPointer)) {
          return rec.logicalGeometry;
        }
      }
    }
  }
  const QPoint pointer = QCursor::pos();
  for (const OutputInfo& out : m_outputs) {
    if (out.logicalGeometry.contains(pointer)) { return out.logicalGeometry; }
  }
  return m_outputs.first().logicalGeometry;
}

void X11Backend::releaseShm() {
  if (!m_connection && m_shmId < 0) { return; }
  if (m_connection && m_shmSeg) {
    xcb_shm_detach(m_connection, m_shmSeg);
    m_shmSeg = 0;
  }
  if (m_shmAddr) {
    ::shmdt(m_shmAddr);
    m_shmAddr = nullptr;
  }
  if (m_shmId >= 0) {
    ::shmctl(m_shmId, IPC_RMID, nullptr);
    m_shmId = -1;
  }
  m_shmSize = 0;
}

bool X11Backend::ensureShm(int bytes) {
  if (!m_shmAvailable || !m_connection || bytes <= 0) { return false; }
  if (m_shmAddr && m_shmSize >= bytes) { return true; }

  releaseShm();
  m_shmId = ::shmget(IPC_PRIVATE, bytes, IPC_CREAT | 0600);
  if (m_shmId < 0) {
    SS_WARN() << "[x11] shmget failed";
    return false;
  }
  m_shmAddr = ::shmat(m_shmId, nullptr, 0);
  if (m_shmAddr == reinterpret_cast<void*>(-1)) {
    m_shmAddr = nullptr;
    ::shmctl(m_shmId, IPC_RMID, nullptr);
    m_shmId = -1;
    SS_WARN() << "[x11] shmat failed";
    return false;
  }
  ::memset(m_shmAddr, 0, size_t(bytes));
  m_shmSeg = xcb_generate_id(m_connection);
  xcb_shm_attach(m_connection, m_shmSeg, m_shmId, 0);
  m_shmSize = bytes;
  return true;
}

bool X11Backend::captureViaShm(const QRect& rect, CaptureImage* result) {
  const int stride = pixmapBytesPerLine(rect.width(),
                                        m_pixmapFormat.bitsPerPixel,
                                        m_pixmapFormat.scanlinePad);
  const int bytes  = stride * rect.height();
  if (bytes <= 0 || !ensureShm(bytes)) { return false; }

  xcb_generic_error_t*       xerror = nullptr;
  xcb_shm_get_image_reply_t* reply
      = xcb_shm_get_image_reply(m_connection,
                                xcb_shm_get_image(m_connection,
                                                  m_screen->root,
                                                  rect.x(),
                                                  rect.y(),
                                                  quint16(rect.width()),
                                                  quint16(rect.height()),
                                                  ~0u,
                                                  XCB_IMAGE_FORMAT_Z_PIXMAP,
                                                  m_shmSeg,
                                                  0),
                                &xerror);
  if (!reply) {
    if (xerror) {
      SS_WARN() << "[x11] ShmGetImage failed, error code="
                << xerror->error_code;
      std::free(xerror);
    }
    return false;
  }
  const int size = int(reply->size);
  std::free(reply);
  if (size < bytes) {
    SS_WARN() << "[x11] ShmGetImage returned insufficient data:" << size << "<"
              << bytes;
    return false;
  }
  result->image
      = convertPixmapToRgb32(reinterpret_cast<const uchar*>(m_shmAddr),
                             size,
                             rect.width(),
                             rect.height(),
                             m_pixmapFormat);
  return !result->image.isNull();
}

void X11Backend::compositeXFixesCursor(const QRect& rect, QImage* image) {
  if (!m_connection || !image || image->isNull()) { return; }
  const auto& api = xfixesApi();
  if (!api.loaded) { return; }
  if (!m_xfixesQueried) {
    m_xfixesQueried      = true;
    const auto verCookie = api.queryVersion(m_connection, 4, 0);
    if (auto* ver = api.queryVersionReply(m_connection, verCookie, nullptr)) {
      m_xfixesReady = true;
      std::free(ver);
    }
  }
  if (!m_xfixesReady) { return; }

  const auto cookie = api.getCursorImage(m_connection);
  auto*      reply  = api.getCursorImageReply(m_connection, cookie, nullptr);
  if (!reply) { return; }
  const int       cw         = reply->width;
  const int       ch         = reply->height;
  const uint32_t* pixels     = api.getCursorPixels(reply);
  const int       pixelCount = api.getCursorPixelsLen(reply);
  if (cw > 0 && ch > 0 && pixels && pixelCount >= cw * ch) {
    const int   drawX = int(reply->x) - int(reply->xhot) - rect.x();
    const int   drawY = int(reply->y) - int(reply->yhot) - rect.y();
    const QRect cursorRect(drawX, drawY, cw, ch);
    if (cursorRect.intersects(QRect(0, 0, image->width(), image->height()))) {
      const QImage cursorImg(reinterpret_cast<const uchar*>(pixels),
                             cw,
                             ch,
                             cw * 4,
                             QImage::Format_ARGB32_Premultiplied);
      QPainter     painter(image);
      painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
      painter.drawImage(drawX, drawY, cursorImg);
    }
  }
  std::free(reply);
}

QByteArray X11Backend::getProperty(quint32    window,
                                   xcb_atom_t property,
                                   xcb_atom_t type,
                                   bool*      ok) const {
  QByteArray result;
  if (!m_connection) {
    if (ok) { *ok = false; }
    return result;
  }
  xcb_get_property_cookie_t cookie
      = xcb_get_property(m_connection, false, window, property, type, 0, 1024);
  xcb_get_property_reply_t* reply
      = xcb_get_property_reply(m_connection, cookie, nullptr);
  bool success = false;
  if (reply) {
    const int length = xcb_get_property_value_length(reply);
    if (length > 0) {
      result
          = QByteArray(static_cast<const char*>(xcb_get_property_value(reply)),
                       length);
      success = true;
    }
    std::free(reply);
  }
  if (ok) { *ok = success; }
  return result;
}

QRect X11Backend::clientGeometryOf(quint32 window) const {
  if (!m_connection) { return {}; }
  xcb_get_geometry_reply_t* geometry
      = xcb_get_geometry_reply(m_connection,
                               xcb_get_geometry(m_connection, window),
                               nullptr);
  if (!geometry) { return {}; }
  const QRect local(geometry->x,
                    geometry->y,
                    geometry->width,
                    geometry->height);
  std::free(geometry);

  xcb_translate_coordinates_reply_t* translated
      = xcb_translate_coordinates_reply(
          m_connection,
          xcb_translate_coordinates(m_connection, window, m_screen->root, 0, 0),
          nullptr);
  if (!translated) { return local; }
  const int rootX = translated->dst_x;
  const int rootY = translated->dst_y;
  std::free(translated);
  return QRect(rootX, rootY, local.width(), local.height());
}

QVector<WindowInfo> X11Backend::collectWindows() const {
  QVector<WindowInfo> windows;
  if (!m_connection || !m_screen) { return windows; }

  const QByteArray listData = getProperty(m_screen->root,
                                          m_ewmh._NET_CLIENT_LIST_STACKING,
                                          XCB_ATOM_WINDOW);
  QVector<quint32> ids      = ewmh::parseCardinalList(listData);
  if (ids.isEmpty()) {
    ids = ewmh::parseCardinalList(
        getProperty(m_screen->root, m_ewmh._NET_CLIENT_LIST, XCB_ATOM_WINDOW));
  }

  const QByteArray activeData
      = getProperty(m_screen->root, m_ewmh._NET_ACTIVE_WINDOW, XCB_ATOM_WINDOW);
  const quint32 activeId = ewmh::parseCardinalList(activeData).value(0, 0);

  bool          curDesktopOk = false;
  const quint32 curDesktop
      = ewmh::parseDesktop(getProperty(m_screen->root,
                                       m_ewmh._NET_CURRENT_DESKTOP,
                                       XCB_ATOM_CARDINAL),
                           &curDesktopOk);
  const int ownPid = int(::getpid());

  int stackIndex = 0;
  for (quint32 id : ids) {
    if (id == 0) { continue; }
    WindowInfo info;
    info.id         = QString::number(id, 16);
    info.stackIndex = stackIndex++;

    const QRect clientGeometry = clientGeometryOf(id);
    if (clientGeometry.isEmpty()) { continue; }
    bool       extentsOk = false;
    const auto extents   = ewmh::parseFrameExtents(
        getProperty(id, m_ewmh._NET_FRAME_EXTENTS, XCB_ATOM_CARDINAL),
        &extentsOk);
    const QRectF physClient(clientGeometry);
    const QRectF physFrame
        = extentsOk ? ewmh::frameRectFor(clientGeometry, extents) : physClient;
    info.clientGeometry = mapPhysicalToLogical(physClient);
    info.frameGeometry  = mapPhysicalToLogical(physFrame);

    info.title = ewmh::parseUtf8String(
        getProperty(id, m_ewmh._NET_WM_NAME, m_ewmh.UTF8_STRING));
    if (info.title.isEmpty()) {
      info.title = ewmh::parseUtf8String(
          getProperty(id, XCB_ATOM_WM_NAME, XCB_ATOM_STRING));
    }
    info.pid = ewmh::parsePid(
        getProperty(id, m_ewmh._NET_WM_PID, XCB_ATOM_CARDINAL));
    // WM_CLASS stores two NUL-terminated strings (instance\0class\0); use the
    // class name.
    const QByteArray wmClass
        = getProperty(id, XCB_ATOM_WM_CLASS, XCB_ATOM_STRING);
    if (!wmClass.isEmpty()) {
      const QList<QByteArray> parts = wmClass.split('\0');
      info.appId = QString::fromLatin1(parts.value(parts.size() > 1 ? 1 : 0))
                       .trimmed();
    }

    const QByteArray state
        = getProperty(id, m_ewmh._NET_WM_STATE, XCB_ATOM_ATOM);
    info.minimized = ewmh::atomListContains(state, m_ewmh._NET_WM_STATE_HIDDEN);
    const bool skipTaskbar
        = ewmh::atomListContains(state, m_ewmh._NET_WM_STATE_SKIP_TASKBAR);
    const bool skipPager
        = ewmh::atomListContains(state, m_ewmh._NET_WM_STATE_SKIP_PAGER);

    const QByteArray wmType
        = getProperty(id, m_ewmh._NET_WM_WINDOW_TYPE, XCB_ATOM_ATOM);
    const bool specialType
        = ewmh::atomListContains(wmType, m_ewmh._NET_WM_WINDOW_TYPE_DESKTOP)
          || ewmh::atomListContains(wmType, m_ewmh._NET_WM_WINDOW_TYPE_DOCK)
          || ewmh::atomListContains(wmType, m_ewmh._NET_WM_WINDOW_TYPE_SPLASH)
          || ewmh::atomListContains(wmType,
                                    m_ewmh._NET_WM_WINDOW_TYPE_NOTIFICATION)
          || ewmh::atomListContains(wmType, m_ewmh._NET_WM_WINDOW_TYPE_TOOLTIP);

    bool          winDesktopOk = false;
    const quint32 winDesktop   = ewmh::parseDesktop(
        getProperty(id, m_ewmh._NET_WM_DESKTOP, XCB_ATOM_CARDINAL),
        &winDesktopOk);
    const bool onCurrentDesktop = ewmh::isVisibleOnDesktop(winDesktop,
                                                           winDesktopOk,
                                                           curDesktop,
                                                           curDesktopOk);

    info.normal  = !skipTaskbar && !skipPager && !specialType;
    info.visible = !info.minimized && onCurrentDesktop;
    info.active  = (id == activeId);
    if (ownPid > 0 && info.pid == ownPid
        && (info.title.startsWith(QLatin1String("pinpix-")) || skipTaskbar
            || skipPager)) {
      info.captureOverlay      = true;
      info.excludedFromCapture = true;
    }
    windows.append(info);
  }

  // _NET_CLIENT_LIST_STACKING is ordered bottom-to-top (higher index = higher
  // z-order).
  for (int i = 0; i < windows.size(); ++i) { windows[i].stackIndex = i; }
  return windows;
}

QVector<WindowInfo> X11Backend::windows() const {
  return collectWindows();
}

void X11Backend::captureRect(const QRectF& logicalRect,
                             ImageCallback callback) {
  CaptureImage result;
  if (!m_connection || !m_screen) {
    result.error = i18n::tr("X11 not connected");
    if (callback) { callback(result); }
    return;
  }
  double      scale = 1.0;
  const QRect rect  = mapLogicalToPhysical(logicalRect, &scale);
  if (rect.width() <= 0 || rect.height() <= 0) {
    result.error
        = i18n::tr("Requested rectangle is empty or completely off-screen");
    if (callback) { callback(result); }
    return;
  }

  xcb_generic_error_t* xerror = nullptr;
  // Prefer MIT-SHM because plain GetImage fails with BadMatch on XWayland.
  if (!captureViaShm(rect, &result)) {
    xcb_get_image_reply_t* reply
        = xcb_get_image_reply(m_connection,
                              xcb_get_image(m_connection,
                                            XCB_IMAGE_FORMAT_Z_PIXMAP,
                                            m_screen->root,
                                            rect.x(),
                                            rect.y(),
                                            quint16(rect.width()),
                                            quint16(rect.height()),
                                            ~0u),
                              &xerror);
    if (!reply) {
      result.error
          = xerror ? i18n::tr(
                         "XGetImage failed: X error code=%1 major=%2 "
                         "rect=%3,%4 %5x%6 depth=%7 (MIT-SHM %8)")
                         .arg(xerror->error_code)
                         .arg(xerror->major_code)
                         .arg(rect.x())
                         .arg(rect.y())
                         .arg(rect.width())
                         .arg(rect.height())
                         .arg(m_screen->root_depth)
                         .arg(m_shmAvailable ? i18n::tr("Available but failed")
                                             : i18n::tr("Unavailable"))
                   : i18n::tr(
                         "XGetImage failed (no X error received; connection "
                         "may be lost)");
      std::free(xerror);
      if (callback) { callback(result); }
      return;
    }
    const quint8* data   = xcb_get_image_data(reply);
    const int     length = xcb_get_image_data_length(reply);
    const int     stride = pixmapBytesPerLine(rect.width(),
                                              m_pixmapFormat.bitsPerPixel,
                                              m_pixmapFormat.scanlinePad);
    if (stride > 0 && length >= stride * rect.height()) {
      result.image = convertPixmapToRgb32(data,
                                          length,
                                          rect.width(),
                                          rect.height(),
                                          m_pixmapFormat);
      if (result.image.isNull()) {
        result.error
            = i18n::tr("Unsupported X11 pixel format (depth=%1 bpp=%2)")
                  .arg(m_pixmapFormat.depth)
                  .arg(m_pixmapFormat.bitsPerPixel);
      }
    } else {
      result.error
          = i18n::tr("Incomplete XGetImage data: %1 bytes").arg(length);
    }
    std::free(reply);
  }

  if (result.ok() && m_includeCursor) {
    compositeXFixesCursor(rect, &result.image);
  }
  result.scale = scale;

  if (callback) { callback(result); }
}

void X11Backend::captureWindow(const WindowInfo& window,
                               ImageCallback     callback) {
  // Use clientGeometry when shadow/frame margins are disabled.
  const QRectF target
      = (!m_keepShadowMargin && !window.clientGeometry.isEmpty())
            ? window.clientGeometry
            : window.frameGeometry;
  captureRect(target, std::move(callback));
}

void X11Backend::ungrabAllHotkeys() {
  if (m_connection && m_screen && !m_grabbedHotkeys.isEmpty()) {
    const quint32 variants[] = {0,
                                XCB_MOD_MASK_LOCK,
                                XCB_MOD_MASK_2,
                                XCB_MOD_MASK_LOCK | XCB_MOD_MASK_2};
    for (const GrabbedHotkey& hk : std::as_const(m_grabbedHotkeys)) {
      for (quint32 extra : variants) {
        xcb_ungrab_key(m_connection,
                       xcb_keycode_t(hk.keycode),
                       m_screen->root,
                       quint16(hk.modifiers | extra));
      }
    }
    xcb_flush(m_connection);
  }
  m_grabbedHotkeys.clear();
}

bool X11Backend::grabActionHotkeys(const QMap<QString, QKeySequence>& actions,
                                   QString*                           error) {
  if (!m_connection || !m_screen) {
    if (error) { *error = i18n::tr("X11 not connected"); }
    return false;
  }

  ungrabAllHotkeys();
  m_registeredActions = actions;

  // Check whether all actions are empty (clear all bindings).
  bool hasAny = false;
  for (auto it = actions.constBegin(); it != actions.constEnd(); ++it) {
    if (!it.value().isEmpty()) {
      hasAny = true;
      break;
    }
  }
  if (!hasAny) { return true; }

  const quint8 firstKeycode = xcb_get_setup(m_connection)->min_keycode;
  const quint8 keycodeCount
      = quint8(xcb_get_setup(m_connection)->max_keycode - firstKeycode + 1);
  xcb_get_keyboard_mapping_reply_t* mapping = xcb_get_keyboard_mapping_reply(
      m_connection,
      xcb_get_keyboard_mapping(m_connection, firstKeycode, keycodeCount),
      nullptr);
  if (!mapping) {
    if (error) { *error = i18n::tr("Unable to retrieve X11 keymap"); }
    return false;
  }
  const xcb_keysym_t* syms = xcb_get_keyboard_mapping_keysyms(mapping);
  const int keysymCount    = xcb_get_keyboard_mapping_keysyms_length(mapping);
  const std::span<const quint32> symSpan(syms, size_t(keysymCount));
  const int                      perKeycode = mapping->keysyms_per_keycode;

  QStringList   warnings;
  const quint32 variants[] = {0,
                              XCB_MOD_MASK_LOCK,
                              XCB_MOD_MASK_2,
                              XCB_MOD_MASK_LOCK | XCB_MOD_MASK_2};

  for (auto it = actions.constBegin(); it != actions.constEnd(); ++it) {
    const QString&      actionId = it.key();
    const QKeySequence& sequence = it.value();
    if (sequence.isEmpty()) { continue; }

    const int     key = sequence[0].toCombined() & ~Qt::KeyboardModifierMask;
    const quint32 keycode
        = resolveKeycodeFromMapping(symSpan, perKeycode, firstKeycode, key);
    if (keycode == 0) {
      warnings << i18n::tr("%1(%2): key not found in keymap")
                      .arg(actionId, sequence.toString());
      continue;
    }

    quint32                     modifiers = 0;
    const Qt::KeyboardModifiers mods      = sequence[0].keyboardModifiers();
    if (mods & Qt::ShiftModifier) { modifiers |= XCB_MOD_MASK_SHIFT; }
    if (mods & Qt::ControlModifier) { modifiers |= XCB_MOD_MASK_CONTROL; }
    if (mods & Qt::AltModifier) { modifiers |= XCB_MOD_MASK_1; }
    if (mods & Qt::MetaModifier) { modifiers |= XCB_MOD_MASK_4; }

    bool duplicate = false;
    for (const GrabbedHotkey& existing : std::as_const(m_grabbedHotkeys)) {
      if (existing.keycode == keycode && existing.modifiers == modifiers) {
        warnings << i18n::tr("%1(%2) conflicts with %3")
                        .arg(actionId, sequence.toString(), existing.actionId);
        duplicate = true;
        break;
      }
    }
    if (duplicate) { continue; }

    // Grab the primary modifier variant with error checking to detect BadAccess
    // conflicts immediately.
    xcb_void_cookie_t primaryCookie
        = xcb_grab_key_checked(m_connection,
                               true,
                               m_screen->root,
                               quint16(modifiers),
                               xcb_keycode_t(keycode),
                               XCB_GRAB_MODE_ASYNC,
                               XCB_GRAB_MODE_ASYNC);
    if (xcb_generic_error_t* grabErr
        = xcb_request_check(m_connection, primaryCookie)) {
      warnings << i18n::tr(
                      "%1(%2) is already in use by another application or "
                      "window manager (X11 err=%3)")
                      .arg(actionId, sequence.toString())
                      .arg(grabErr->error_code);
      std::free(grabErr);
      continue;
    }
    for (size_t v = 1; v < std::size(variants); ++v) {
      xcb_grab_key(m_connection,
                   true,
                   m_screen->root,
                   quint16(modifiers | variants[v]),
                   xcb_keycode_t(keycode),
                   XCB_GRAB_MODE_ASYNC,
                   XCB_GRAB_MODE_ASYNC);
    }

    m_grabbedHotkeys.append(
        {actionId, keycode, modifiers, sequence.toString()});
  }

  std::free(mapping);
  xcb_flush(m_connection);

  if (!warnings.isEmpty() && error) {
    *error = warnings.join(QStringLiteral("; "));
  }
  return !m_grabbedHotkeys.isEmpty() || warnings.isEmpty();
}

quint32 X11Backend::findKeycode(std::span<const quint32> keysyms,
                                int                      perKeycode,
                                quint8                   firstKeycode,
                                quint32                  keysym) {
  if (perKeycode <= 0 || keysym == 0) { return 0; }
  for (size_t i = 0; i < keysyms.size(); ++i) {
    if (keysyms[i] == keysym) {
      return quint32(firstKeycode) + quint32(i / size_t(perKeycode));
    }
  }
  return 0;
}

bool X11Backend::setHotkey(const QKeySequence& sequence, QString* error) {
  QMap<QString, QKeySequence> updated = m_registeredActions;
  if (sequence.isEmpty()) {
    updated.remove(QStringLiteral("capture"));
  } else {
    updated.insert(QStringLiteral("capture"), sequence);
  }
  return grabActionHotkeys(updated, error);
}

bool X11Backend::setActionHotkeys(const QMap<QString, QKeySequence>& actions,
                                  QString*                           error) {
  return grabActionHotkeys(actions, error);
}

QString X11Backend::hotkeyStatus() const {
  if (m_grabbedHotkeys.isEmpty()) { return i18n::tr("(Unbound)"); }
  if (m_grabbedHotkeys.size() == 1) {
    const GrabbedHotkey& hk = m_grabbedHotkeys.first();
    return QStringLiteral("%1=%2 (keycode=%3 modifiers=0x%4)")
        .arg(hk.actionId, hk.sequenceText)
        .arg(hk.keycode)
        .arg(hk.modifiers, 0, 16);
  }
  QStringList items;
  items.reserve(m_grabbedHotkeys.size());
  for (const GrabbedHotkey& hk : m_grabbedHotkeys) {
    items << QStringLiteral("%1=%2(kc=%3,mod=0x%4)")
                 .arg(hk.actionId, hk.sequenceText)
                 .arg(hk.keycode)
                 .arg(hk.modifiers, 0, 16);
  }
  return items.join(QStringLiteral("; "));
}

void X11Backend::drainXcbEvents() {
  if (!m_connection) { return; }
  while (xcb_generic_event_t* event = xcb_poll_for_event(m_connection)) {
    handleXcbEvent(event);
    std::free(event);
  }
}

bool X11Backend::handleXcbEvent(const xcb_generic_event_t* event) {
  if (!event || m_grabbedHotkeys.isEmpty()) { return false; }
  if ((event->response_type & ~0x80) != XCB_KEY_PRESS) { return false; }
  const auto* keyEvent = reinterpret_cast<const xcb_key_press_event_t*>(event);
  const quint32 mods   = keyEvent->state
                         & (XCB_MOD_MASK_SHIFT | XCB_MOD_MASK_CONTROL
                            | XCB_MOD_MASK_1 | XCB_MOD_MASK_4);
  for (const GrabbedHotkey& hk : std::as_const(m_grabbedHotkeys)) {
    if (hk.keycode == keyEvent->detail && hk.modifiers == mods) {
      SS_INFO() << "[x11] Global hotkey triggered:" << hk.actionId
                << hk.sequenceText;
      if (m_actionHotkeyCallback) {
        m_actionHotkeyCallback(hk.actionId);
      } else if (hk.actionId == QLatin1String("capture") && m_hotkeyCallback) {
        m_hotkeyCallback();
      }
      return true;
    }
  }
  return false;
}

bool X11Backend::nativeEventFilter(const QByteArray& eventType,
                                   void*             message,
                                   qintptr*          result) {
  Q_UNUSED(result)
  if (m_grabbedHotkeys.isEmpty()
      || eventType != QByteArrayLiteral("xcb_generic_event_t")) {
    return false;
  }
  return handleXcbEvent(static_cast<const xcb_generic_event_t*>(message));
}

QString X11Backend::limitations() const {
  return i18n::tr(
      "Native X11 backend (for XFCE / Cinnamon / MATE / KDE X11 / i3 / Openbox "
      "/ LXQt): uses EWMH for window enumeration (with virtual desktop and "
      "desktop/panel filtering), RandR for multi-monitor topology, "
      "MIT-SHM/XGetImage with XFixes cursor compositing for capture, XShape "
      "SK_INPUT for click-through pins, and XGrabKey + QSocketNotifier "
      "real-time event pump for global hotkeys. Protocol note: X11 captures "
      "windows by screen region so occluded areas show overlapping windows; "
      "under XWayland only X11 windows are visible.");
}

QString X11Backend::diagnostics() const {
  return i18n::
      tr("Backend: x11\nDISPLAY: %1\nConnection: %2\nRoot Depth: %3 (%4 bpp)\n"
         "MIT-SHM: %5\nExtensions: "
         "RandR=%6 XFixes=%7 XShape=%8\nOutputs: %9\nBound hotkeys: %10\n%11")
          .arg(QString::fromLocal8Bit(qgetenv("DISPLAY")))
          .arg(m_connection ? i18n::tr("Connected") : i18n::tr("Not connected"))
          .arg(m_pixmapFormat.depth)
          .arg(m_pixmapFormat.bitsPerPixel)
          .arg(m_shmAvailable
                   ? i18n::tr("Available")
                   : i18n::tr("Unavailable (falling back to GetImage)"))
          .arg(randrAvailable() ? i18n::tr("Available") : i18n::tr("Missing"))
          .arg(xfixesAvailable() ? i18n::tr("Available") : i18n::tr("Missing"))
          .arg(xshapeAvailable() ? i18n::tr("Available") : i18n::tr("Missing"))
          .arg(m_outputs.size())
          .arg(hotkeyStatus())
          .arg(limitations());
}

}  // namespace pinpix
