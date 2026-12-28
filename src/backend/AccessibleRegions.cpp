#include "backend/AccessibleRegions.h"

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDeadlineTimer>
#include <QSet>

#include <cmath>
#include <limits>

namespace pinpix {
namespace {
using namespace Qt::StringLiterals;

const auto     root         = u"/org/a11y/atspi/accessible/root"_s;
const auto     accessible   = u"org.a11y.atspi.Accessible"_s;
const auto     component    = u"org.a11y.atspi.Component"_s;
const auto     properties   = u"org.freedesktop.DBus.Properties"_s;
constexpr uint screenCoords = 0;
constexpr uint windowCoords = 1;

struct Object {
  QString service;
  QString path;
};

Object readObject(const QDBusArgument& arg) {
  QString         service;
  QDBusObjectPath path;
  arg.beginStructure();
  arg >> service >> path;
  arg.endStructure();
  return {service, path.path()};
}

// Issue only the requested call without implicit introspection, service
// activation, or property enumeration. All round-trips share a single deadline.
QVariant request(const QDBusConnection& bus,
                 QDeadlineTimer         deadline,
                 const Object&          object,
                 const QString&         iface,
                 const QString&         method,
                 const QString&         signature,
                 const QVariantList&    args = {}) {
  auto message = QDBusMessage::createMethodCall(object.service,
                                                object.path,
                                                iface,
                                                method);
  message.setAutoStartService(false);
  message.setArguments(args);
  const auto remaining = deadline.remainingTime();
  if (remaining <= 0) { return {}; }
  const auto reply = bus.call(message, QDBus::Block, int(remaining));
  if (deadline.hasExpired() || reply.type() != QDBusMessage::ReplyMessage
      || reply.signature() != signature || reply.arguments().size() != 1) {
    return {};
  }
  return reply.arguments().first();
}

QVector<Object> children(const QDBusConnection& bus,
                         QDeadlineTimer         deadline,
                         const Object&          parent,
                         int                    limit) {
  const auto result = request(bus,
                              deadline,
                              parent,
                              accessible,
                              u"GetChildren"_s,
                              u"a(so)"_s);
  if (!result.isValid()) { return {}; }
  const auto      arg = result.value<QDBusArgument>();
  QVector<Object> objects;
  arg.beginArray();
  while (!arg.atEnd()) {
    if (objects.size() >= limit || deadline.hasExpired()) {
      objects.clear();  // Do not truncate and guess a unique match.
      break;
    }
    objects.append(readObject(arg));
  }
  arg.endArray();
  return objects;
}

bool sameApplication(const Object& obj, const QString& service) {
  return obj.service == service && obj.path != root
         && obj.path.startsWith(u"/org/a11y/atspi/accessible/"_s);
}

Object findWindow(const QDBusConnection& bus,
                  QDeadlineTimer         deadline,
                  int                    pid) {
  const Object registry{u"org.a11y.atspi.Registry"_s, root};
  const Object daemon{u"org.freedesktop.DBus"_s, u"/org/freedesktop/DBus"_s};
  Object       match;
  // Match unique bus names to PID via the D-Bus daemon instead of querying
  // other apps.
  for (const auto& app : children(bus, deadline, registry, 128)) {
    if (!app.service.startsWith(u':') || app.service == bus.baseService()
        || app.path != root) {
      continue;
    }
    const auto owner = request(bus,
                               deadline,
                               daemon,
                               daemon.service,
                               u"GetConnectionUnixProcessID"_s,
                               u"u"_s,
                               {app.service});
    if (deadline.hasExpired()) { return {}; }
    if (owner.toUInt() != uint(pid)) { continue; }
    if (!match.service.isEmpty()) { return {}; }
    match = app;
  }
  if (match.service.isEmpty()) { return {}; }
  const auto top = children(bus, deadline, match, 1);
  if (top.size() != 1 || !sameApplication(top.first(), match.service)) {
    return {};
  }
  return top.first();
}

QRectF extents(const QDBusConnection& bus,
               QDeadlineTimer         deadline,
               const Object&          obj,
               uint                   coords) {
  const auto reply = request(bus,
                             deadline,
                             obj,
                             component,
                             u"GetExtents"_s,
                             u"(iiii)"_s,
                             {coords});
  if (!reply.isValid()) { return {}; }
  const auto arg = reply.value<QDBusArgument>();
  int        x = 0, y = 0, w = 0, h = 0;
  arg.beginStructure();
  arg >> x >> y >> w >> h;
  arg.endStructure();
  if (x == std::numeric_limits<int>::min()
      || y == std::numeric_limits<int>::min() || w <= 0 || h <= 0) {
    return {};
  }
  return QRectF(x, y, w, h);
}

bool contains(const QRectF& r, QPointF pt) {
  return pt.x() >= r.left() && pt.x() < r.right() && pt.y() >= r.top()
         && pt.y() < r.bottom();
}

bool matches(const QRectF& reported, const QRectF& actual, uint coords) {
  // AT-SPI reports integers while KWin logical coordinates may be fractional.
  // Avoid guessing physical pixel scale factors.
  const auto origin = coords == windowCoords ? QPointF() : actual.topLeft();
  return reported.isValid() && actual.isValid()
         && qAbs(reported.width() - actual.width()) < 1
         && qAbs(reported.height() - actual.height()) < 1
         && qAbs(reported.x() - origin.x()) < 1
         && qAbs(reported.y() - origin.y()) < 1;
}

}  // namespace

QVector<QRectF> accessibleRegionsAt(const WindowInfo& target,
                                    QPointF           globalPoint,
                                    int               timeoutMs) {
  if (timeoutMs <= 0 || target.pid <= 0 || !target.isValid() || !target.normal
      || !target.visible || target.minimized || target.excludedFromCapture
      || target.captureOverlay || !contains(target.frameGeometry, globalPoint)
      || !contains(target.clientGeometry, globalPoint)) {
    return {};
  }

  const QDeadlineTimer deadline(timeoutMs, Qt::PreciseTimer);
  // Reuse only the existing Qt Linux accessibility bridge connection ("a11y" is
  // a Qt 6 implementation detail). Bail out if disconnected to avoid activating
  // a11y services or blocking indefinitely in connectToBus().
  const QDBusConnection bus(u"a11y"_s);
  if (!bus.isConnected()) { return {}; }
  const auto status = request(QDBusConnection::sessionBus(),
                              deadline,
                              {u"org.a11y.Bus"_s, u"/org/a11y/bus"_s},
                              properties,
                              u"Get"_s,
                              u"v"_s,
                              {u"org.a11y.Status"_s, u"IsEnabled"_s})
                          .value<QDBusVariant>()
                          .variant();
  if (status.typeId() != QMetaType::Bool || !status.toBool()) { return {}; }
  const Object top = findWindow(bus, deadline, target.pid);
  if (top.service.isEmpty()) { return {}; }

  // Wayland clients often lack global coordinates; prefer top-level window
  // coordinates.
  uint   coords   = windowCoords;
  QRectF reported = extents(bus, deadline, top, coords);
  QRectF actual   = target.clientGeometry;
  if (!matches(reported, actual, coords)
      && !matches(reported, target.frameGeometry, coords)) {
    coords   = screenCoords;
    reported = extents(bus, deadline, top, coords);
  }
  if (!matches(reported, actual, coords)) {
    actual = target.frameGeometry;
    if (!matches(reported, actual, coords)) { return {}; }
  }
  const QPointF offset = actual.topLeft() - reported.topLeft();
  const QPointF pt     = globalPoint - offset;
  if (!contains(reported, pt) || pt.x() > std::numeric_limits<int>::max()
      || pt.y() > std::numeric_limits<int>::max()) {
    return {};
  }
  const auto hit
      = request(bus,
                deadline,
                top,
                component,
                u"GetAccessibleAtPoint"_s,
                u"(so)"_s,
                {int(std::floor(pt.x())), int(std::floor(pt.y())), coords});
  if (!hit.isValid()) { return {}; }

  // Qt and GTK return the deepest widget directly; walk Parent links to collect
  // enclosing panels.
  Object          current = readObject(hit.value<QDBusArgument>());
  QSet<QString>   visited;
  QVector<QRectF> result;
  while (current.path != top.path) {
    if (!sameApplication(current, top.service) || visited.contains(current.path)
        || visited.size() >= 16 || deadline.hasExpired()) {
      return {};
    }
    visited.insert(current.path);
    const auto rect = extents(bus, deadline, current, coords);
    if (rect.isValid()) {
      if (!contains(rect, pt)) { return {}; }
      result.append(rect.translated(offset));
    } else if (visited.size() == 1) {
      return {};  // The hit widget must have valid geometry; ancestors may lack
                  // Component.
    }
    const auto parent = request(bus,
                                deadline,
                                current,
                                properties,
                                u"Get"_s,
                                u"v"_s,
                                {accessible, u"Parent"_s})
                            .value<QDBusVariant>()
                            .variant();
    if (parent.typeId() != qMetaTypeId<QDBusArgument>()) { return {}; }
    const auto arg = parent.value<QDBusArgument>();
    if (arg.currentSignature() != u"(so)"_s) { return {}; }
    current = readObject(arg);
  }
  if (current.service != top.service || deadline.hasExpired()) { return {}; }
  // Clip widgets inside scroll views from outside in, drop
  // full-window/duplicate rects, and return them sorted from smallest to
  // largest.
  auto visible = target.clientGeometry.intersected(target.frameGeometry);
  QVector<QRectF> regions;
  for (auto it = result.crbegin(); it != result.crend(); ++it) {
    const auto clipped = visible.intersected(*it);
    if (!matches(clipped, visible, screenCoords)) { regions.prepend(clipped); }
    visible = clipped;
  }
  return regions;
}

QVector<WindowInfo> accessibleTopLevelWindows(int timeoutMs) {
  QVector<WindowInfo> out;
  if (timeoutMs <= 0) { return out; }
  const QDeadlineTimer  deadline(timeoutMs, Qt::PreciseTimer);
  const QDBusConnection bus(u"a11y"_s);
  if (!bus.isConnected()) { return out; }
  const auto status = request(QDBusConnection::sessionBus(),
                              deadline,
                              {u"org.a11y.Bus"_s, u"/org/a11y/bus"_s},
                              properties,
                              u"Get"_s,
                              u"v"_s,
                              {u"org.a11y.Status"_s, u"IsEnabled"_s})
                          .value<QDBusVariant>()
                          .variant();
  if (status.typeId() != QMetaType::Bool || !status.toBool()) { return out; }

  const Object registry{u"org.a11y.atspi.Registry"_s, root};
  const Object daemon{u"org.freedesktop.DBus"_s, u"/org/freedesktop/DBus"_s};
  int          stackIdx = 0;
  for (const auto& app : children(bus, deadline, registry, 64)) {
    if (deadline.hasExpired()) { break; }
    if (!app.service.startsWith(u':') || app.service == bus.baseService()
        || app.path != root) {
      continue;
    }
    const auto    pidVal  = request(bus,
                                    deadline,
                                    daemon,
                                    daemon.service,
                                    u"GetConnectionUnixProcessID"_s,
                                    u"u"_s,
                                    {app.service});
    const int     pid     = int(pidVal.toUInt());
    const QString appName = request(bus,
                                    deadline,
                                    app,
                                    properties,
                                    u"Get"_s,
                                    u"v"_s,
                                    {accessible, u"Name"_s})
                                .value<QDBusVariant>()
                                .variant()
                                .toString();
    for (const auto& winObj : children(bus, deadline, app, 8)) {
      if (deadline.hasExpired()) { break; }
      if (!sameApplication(winObj, app.service)) { continue; }
      const QRectF rect = extents(bus, deadline, winObj, screenCoords);
      if (!rect.isValid() || rect.width() < 24 || rect.height() < 24) {
        continue;
      }
      const QString title = request(bus,
                                    deadline,
                                    winObj,
                                    properties,
                                    u"Get"_s,
                                    u"v"_s,
                                    {accessible, u"Name"_s})
                                .value<QDBusVariant>()
                                .variant()
                                .toString();
      WindowInfo    info;
      info.id             = winObj.service + winObj.path;
      info.appId          = appName;
      info.title          = title.isEmpty() ? appName : title;
      info.pid            = pid;
      info.frameGeometry  = rect;
      info.clientGeometry = rect;
      info.visible        = true;
      info.normal         = true;
      info.stackIndex     = stackIdx++;
      out.append(std::move(info));
    }
  }
  return out;
}

}  // namespace pinpix
