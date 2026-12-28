// Pure EWMH/ICCCM property parsers (xcb-independent for unit testing).
#pragma once

#include <QByteArray>
#include <QRect>
#include <QRectF>
#include <QString>
#include <QVector>

namespace pinpix::ewmh {

struct FrameExtents {
  int left   = 0;
  int right  = 0;
  int top    = 0;
  int bottom = 0;
};

/// _NET_FRAME_EXTENTS: four 32-bit little-endian CARDINALs (left, right, top,
/// bottom).
FrameExtents parseFrameExtents(const QByteArray& data, bool* ok = nullptr);

/// _NET_CLIENT_LIST(_STACKING): 32-bit XIDs ordered bottom-to-top in stacking
/// order.
QVector<quint32> parseCardinalList(const QByteArray& data);

/// _NET_WM_NAME / WM_NAME: UTF-8 string bytes.
QString parseUtf8String(const QByteArray& data);

/// _NET_WM_STATE / _NET_WM_WINDOW_TYPE: list of 32-bit ATOMs.
QVector<quint32> parseAtomList(const QByteArray& data);
bool             atomListContains(const QByteArray& data, quint32 atom);

/// _NET_WM_PID: single CARDINAL.
int parsePid(const QByteArray& data);

/// _NET_WM_DESKTOP / _NET_CURRENT_DESKTOP: single CARDINAL (0xFFFFFFFF means
/// sticky on all desktops).
quint32           parseDesktop(const QByteArray& data, bool* ok = nullptr);
constexpr quint32 kAllDesktops = 0xffffffffu;
bool              isVisibleOnDesktop(quint32 windowDesktop,
                                     bool    windowDesktopOk,
                                     quint32 currentDesktop,
                                     bool    currentDesktopOk);

/// Expands client geometry by frame extents to produce the decorated outer
/// frame rect.
QRectF frameRectFor(const QRect& clientGeometry, const FrameExtents& extents);

}  // namespace pinpix::ewmh
