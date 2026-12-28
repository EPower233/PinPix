#include "backend/wayland/WlrootsBackend.h"

#include "backend/wayland/PortalWaylandBackend.h"
#include "i18n/I18n.h"
#include "util/Log.h"

#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QScreen>
#include <QStandardPaths>

#include <cmath>

namespace pinpix {

namespace {

bool runTool(const QString&     program,
             const QStringList& args,
             QByteArray*        stdoutData,
             int                timeoutMs = 2000) {
  const QString exe = QStandardPaths::findExecutable(program);
  if (exe.isEmpty()) { return false; }
  QProcess proc;
  proc.start(exe, args);
  if (!proc.waitForFinished(timeoutMs)
      || proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
    return false;
  }
  if (stdoutData) { *stdoutData = proc.readAllStandardOutput(); }
  return true;
}

void walkSwayNode(const QJsonObject&   node,
                  QVector<WindowInfo>& out,
                  int&                 stackCounter) {
  const QString type = node.value(QStringLiteral("type")).toString();
  const bool    isWindow
      = (type == QLatin1String("con") || type == QLatin1String("floating_con"))
        && node.contains(QStringLiteral("pid"))
        && node.value(QStringLiteral("pid")).toInt() > 0;
  if (isWindow) {
    const QJsonObject rect = node.value(QStringLiteral("rect")).toObject();
    const QRectF      frame(rect.value(QStringLiteral("x")).toDouble(),
                            rect.value(QStringLiteral("y")).toDouble(),
                            rect.value(QStringLiteral("width")).toDouble(),
                            rect.value(QStringLiteral("height")).toDouble());
    if (frame.width() > 0 && frame.height() > 0) {
      WindowInfo w;
      w.id    = QString::number(node.value(QStringLiteral("id")).toInteger());
      w.pid   = node.value(QStringLiteral("pid")).toInt();
      w.appId = node.value(QStringLiteral("app_id")).toString();
      if (w.appId.isEmpty()) {
        w.appId = node.value(QStringLiteral("window_properties"))
                      .toObject()
                      .value(QStringLiteral("class"))
                      .toString();
      }
      w.title          = node.value(QStringLiteral("name")).toString();
      w.frameGeometry  = frame;
      w.clientGeometry = frame;
      w.stackIndex     = stackCounter++;
      w.active         = node.value(QStringLiteral("focused")).toBool();
      w.visible        = node.value(QStringLiteral("visible")).toBool(true);
      w.minimized      = !w.visible;
      w.normal         = true;
      out.append(w);
    }
  }
  for (const char* childKey : {"nodes", "floating_nodes"}) {
    const QJsonArray children = node.value(QLatin1String(childKey)).toArray();
    for (const QJsonValue& child : children) {
      if (child.isObject()) {
        walkSwayNode(child.toObject(), out, stackCounter);
      }
    }
  }
}

}  // namespace

WlrootsBackend::WlrootsBackend(QObject* parent) : CaptureBackend(parent) {}

WlrootsBackend::~WlrootsBackend() = default;

WlrootsBackend::Compositor WlrootsBackend::detectCompositor(
    const QString& currentDesktop,
    const QString& hyprlandSig,
    const QString& swaySock,
    const QString& niriSock) {
  if (!hyprlandSig.isEmpty()
      || currentDesktop.contains(QLatin1String("Hyprland"),
                                 Qt::CaseInsensitive)) {
    return Compositor::Hyprland;
  }
  if (!swaySock.isEmpty()
      || currentDesktop.contains(QLatin1String("sway"), Qt::CaseInsensitive)) {
    return Compositor::Sway;
  }
  if (!niriSock.isEmpty()
      || currentDesktop.contains(QLatin1String("niri"), Qt::CaseInsensitive)) {
    return Compositor::Niri;
  }
  return Compositor::Generic;
}

CaptureBackend::Capabilities WlrootsBackend::capabilities() const {
  Capabilities caps = CapCurrentOutput | CapPerOutputOverlay;
  if (m_compositor != Compositor::Generic) { caps |= CapWindowList; }
  if (!m_grimPath.isEmpty()) { caps |= CapCursorOption; }
  return caps;
}

bool WlrootsBackend::initialize(QString* error) {
  m_compositor
      = detectCompositor(qEnvironmentVariable("XDG_CURRENT_DESKTOP"),
                         qEnvironmentVariable("HYPRLAND_INSTANCE_SIGNATURE"),
                         qEnvironmentVariable("SWAYSOCK"),
                         qEnvironmentVariable("NIRI_SOCKET"));
  m_grimPath = QStandardPaths::findExecutable(QStringLiteral("grim"));
  refresh();

  if (m_grimPath.isEmpty()) {
    m_portalFallback = std::make_unique<PortalWaylandBackend>(this);
    QString portalError;
    if (!m_portalFallback->initialize(&portalError)) {
      m_portalFallback.reset();
      if (error) {
        *error = i18n::tr(
                     "grim not found and XDG Screenshot portal is unavailable "
                     "(%1). Please install grim or configure "
                     "xdg-desktop-portal-wlr/hyprland")
                     .arg(portalError);
      }
      return false;
    }
    SS_INFO()
        << "[wlroots] grim not found; falling back to XDG Screenshot portal";
  } else {
    SS_INFO() << "[wlroots] Using grim:" << m_grimPath;
  }
  return true;
}

void WlrootsBackend::collectOutputsFallback() {
  m_outputs.clear();
  for (const QScreen* screen : QGuiApplication::screens()) {
    OutputInfo info;
    info.name            = screen->name();
    info.logicalGeometry = screen->geometry();
    info.scale           = screen->devicePixelRatio();
    m_outputs.append(info);
  }
}

void WlrootsBackend::refresh() {
  m_windows.clear();
  m_cursor.reset();
  switch (m_compositor) {
    case Compositor::Hyprland:
      refreshHyprland();
      break;
    case Compositor::Sway:
      refreshSway();
      break;
    case Compositor::Niri:
      refreshNiri();
      break;
    case Compositor::Generic:
      break;
  }
  if (m_outputs.isEmpty()) { collectOutputsFallback(); }
  if (m_portalFallback) { m_portalFallback->refresh(); }
}

void WlrootsBackend::refreshHyprland() {
  QByteArray data;
  if (runTool(QStringLiteral("hyprctl"),
              {QStringLiteral("-j"), QStringLiteral("monitors")},
              &data)) {
    m_outputs = parseHyprlandMonitors(data);
  }
  if (runTool(QStringLiteral("hyprctl"),
              {QStringLiteral("-j"), QStringLiteral("clients")},
              &data)) {
    m_windows = parseHyprlandClients(data);
  }
  if (runTool(QStringLiteral("hyprctl"),
              {QStringLiteral("-j"), QStringLiteral("cursorpos")},
              &data)) {
    m_cursor = parseHyprlandCursor(data);
  }
}

void WlrootsBackend::refreshSway() {
  QByteArray data;
  if (runTool(QStringLiteral("swaymsg"),
              {QStringLiteral("-t"), QStringLiteral("get_outputs")},
              &data)) {
    m_outputs = parseSwayOutputs(data);
  }
  if (runTool(QStringLiteral("swaymsg"),
              {QStringLiteral("-t"), QStringLiteral("get_tree")},
              &data)) {
    m_windows = parseSwayTree(data);
  }
}

void WlrootsBackend::refreshNiri() {
  QByteArray data;
  if (runTool(QStringLiteral("niri"),
              {QStringLiteral("msg"),
               QStringLiteral("-j"),
               QStringLiteral("outputs")},
              &data)) {
    m_outputs = parseNiriOutputs(data);
  }
  if (runTool(QStringLiteral("niri"),
              {QStringLiteral("msg"),
               QStringLiteral("-j"),
               QStringLiteral("windows")},
              &data)) {
    m_windows = parseNiriWindows(data);
  }
}

QVector<OutputInfo> WlrootsBackend::parseHyprlandMonitors(
    const QByteArray& json) {
  QVector<OutputInfo> result;
  const QJsonDocument doc = QJsonDocument::fromJson(json);
  for (const QJsonValue& val : doc.array()) {
    const QJsonObject obj = val.toObject();
    const double      scale
        = qMax(0.25, obj.value(QStringLiteral("scale")).toDouble(1.0));
    const int  transform = obj.value(QStringLiteral("transform")).toInt(0);
    const bool rotated   = (transform % 2) != 0;
    const int  rawW      = obj.value(QStringLiteral("width")).toInt();
    const int  rawH      = obj.value(QStringLiteral("height")).toInt();
    const int  logicalW  = qRound((rotated ? rawH : rawW) / scale);
    const int  logicalH  = qRound((rotated ? rawW : rawH) / scale);
    if (logicalW <= 0 || logicalH <= 0) { continue; }
    OutputInfo info;
    info.name            = obj.value(QStringLiteral("name")).toString();
    info.logicalGeometry = QRect(obj.value(QStringLiteral("x")).toInt(),
                                 obj.value(QStringLiteral("y")).toInt(),
                                 logicalW,
                                 logicalH);
    info.scale           = scale;
    result.append(info);
  }
  return result;
}

QVector<WindowInfo> WlrootsBackend::parseHyprlandClients(
    const QByteArray& json) {
  QVector<WindowInfo> result;
  const QJsonDocument doc   = QJsonDocument::fromJson(json);
  int                 stack = 0;
  for (const QJsonValue& val : doc.array()) {
    const QJsonObject obj = val.toObject();
    if (!obj.value(QStringLiteral("mapped")).toBool(true)
        || obj.value(QStringLiteral("hidden")).toBool(false)) {
      continue;
    }
    const QJsonArray at   = obj.value(QStringLiteral("at")).toArray();
    const QJsonArray size = obj.value(QStringLiteral("size")).toArray();
    if (at.size() != 2 || size.size() != 2) { continue; }
    const QRectF frame(at.at(0).toDouble(),
                       at.at(1).toDouble(),
                       size.at(0).toDouble(),
                       size.at(1).toDouble());
    if (frame.width() <= 0 || frame.height() <= 0) { continue; }
    WindowInfo w;
    w.id             = obj.value(QStringLiteral("address")).toString();
    w.pid            = obj.value(QStringLiteral("pid")).toInt();
    w.appId          = obj.value(QStringLiteral("class")).toString();
    w.title          = obj.value(QStringLiteral("title")).toString();
    w.frameGeometry  = frame;
    w.clientGeometry = frame;
    w.stackIndex     = stack++;
    w.active  = obj.value(QStringLiteral("focusHistoryID")).toInt(-1) == 0;
    w.visible = true;
    w.normal  = true;
    result.append(w);
  }
  return result;
}

std::optional<QPoint> WlrootsBackend::parseHyprlandCursor(
    const QByteArray& json) {
  const QJsonObject obj = QJsonDocument::fromJson(json).object();
  if (!obj.contains(QStringLiteral("x"))
      || !obj.contains(QStringLiteral("y"))) {
    return std::nullopt;
  }
  return QPoint(obj.value(QStringLiteral("x")).toInt(),
                obj.value(QStringLiteral("y")).toInt());
}

QVector<OutputInfo> WlrootsBackend::parseSwayOutputs(const QByteArray& json) {
  QVector<OutputInfo> result;
  const QJsonDocument doc = QJsonDocument::fromJson(json);
  for (const QJsonValue& val : doc.array()) {
    const QJsonObject obj = val.toObject();
    if (!obj.value(QStringLiteral("active")).toBool(true)) { continue; }
    const QJsonObject rect = obj.value(QStringLiteral("rect")).toObject();
    const QRect       logical(rect.value(QStringLiteral("x")).toInt(),
                              rect.value(QStringLiteral("y")).toInt(),
                              rect.value(QStringLiteral("width")).toInt(),
                              rect.value(QStringLiteral("height")).toInt());
    if (logical.isEmpty()) { continue; }
    OutputInfo info;
    info.name            = obj.value(QStringLiteral("name")).toString();
    info.logicalGeometry = logical;
    info.scale = qMax(0.25, obj.value(QStringLiteral("scale")).toDouble(1.0));
    result.append(info);
  }
  return result;
}

QVector<WindowInfo> WlrootsBackend::parseSwayTree(const QByteArray& json) {
  QVector<WindowInfo> result;
  const QJsonDocument doc   = QJsonDocument::fromJson(json);
  int                 stack = 0;
  if (doc.isObject()) { walkSwayNode(doc.object(), result, stack); }
  return result;
}

QVector<OutputInfo> WlrootsBackend::parseNiriOutputs(const QByteArray& json) {
  QVector<OutputInfo> result;
  const QJsonObject   root = QJsonDocument::fromJson(json).object();
  for (auto it = root.begin(); it != root.end(); ++it) {
    const QJsonObject obj     = it.value().toObject();
    const QJsonObject logical = obj.value(QStringLiteral("logical")).toObject();
    if (logical.isEmpty()) { continue; }
    const QRect rect(logical.value(QStringLiteral("x")).toInt(),
                     logical.value(QStringLiteral("y")).toInt(),
                     logical.value(QStringLiteral("width")).toInt(),
                     logical.value(QStringLiteral("height")).toInt());
    if (rect.isEmpty()) { continue; }
    OutputInfo info;
    info.name            = it.key();
    info.logicalGeometry = rect;
    info.scale
        = qMax(0.25, logical.value(QStringLiteral("scale")).toDouble(1.0));
    result.append(info);
  }
  return result;
}

QVector<WindowInfo> WlrootsBackend::parseNiriWindows(const QByteArray& json) {
  QVector<WindowInfo> result;
  const QJsonDocument doc   = QJsonDocument::fromJson(json);
  int                 stack = 0;
  for (const QJsonValue& val : doc.array()) {
    const QJsonObject obj    = val.toObject();
    const QJsonObject layout = obj.value(QStringLiteral("layout")).toObject();
    const QJsonArray  pos
        = layout.value(QStringLiteral("tile_pos_in_workspace_view")).toArray();
    const QJsonArray size
        = layout.value(QStringLiteral("window_size")).toArray();
    if (size.size() != 2) { continue; }
    const double x = pos.size() == 2 ? pos.at(0).toDouble() : 0.0;
    const double y = pos.size() == 2 ? pos.at(1).toDouble() : 0.0;
    const QRectF frame(x, y, size.at(0).toDouble(), size.at(1).toDouble());
    if (frame.width() <= 0 || frame.height() <= 0) { continue; }
    WindowInfo w;
    w.id    = QString::number(obj.value(QStringLiteral("id")).toInteger());
    w.pid   = obj.value(QStringLiteral("pid")).toInt();
    w.appId = obj.value(QStringLiteral("app_id")).toString();
    w.title = obj.value(QStringLiteral("title")).toString();
    w.frameGeometry  = frame;
    w.clientGeometry = frame;
    w.stackIndex     = stack++;
    w.active         = obj.value(QStringLiteral("is_focused")).toBool();
    w.visible        = true;
    w.normal         = true;
    result.append(w);
  }
  return result;
}

void WlrootsBackend::captureWindow(const WindowInfo& window,
                                   ImageCallback     callback) {
  captureRect(window.frameGeometry, std::move(callback));
}

bool WlrootsBackend::runGrimCapture(const QRect&  logicalRect,
                                    ImageCallback callback) {
  if (m_grimPath.isEmpty()) { return false; }
  auto*       proc = new QProcess(this);
  QStringList args;
  if (includeCursor()) { args << QStringLiteral("-c"); }
  args << QStringLiteral("-t") << QStringLiteral("ppm") << QStringLiteral("-g")
       << QStringLiteral("%1,%2 %3x%4")
              .arg(logicalRect.x())
              .arg(logicalRect.y())
              .arg(logicalRect.width())
              .arg(logicalRect.height())
       << QStringLiteral("-");
  connect(
      proc,
      QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
      this,
      [proc,
       logicalRect,
       callback = std::move(callback)](int code, QProcess::ExitStatus status) {
        proc->deleteLater();
        if (status != QProcess::NormalExit || code != 0) {
          const QString err
              = QString::fromUtf8(proc->readAllStandardError()).trimmed();
          if (callback) {
            callback({{},
                      1.0,
                      err.isEmpty() ? i18n::tr("grim capture failed") : err});
          }
          return;
        }
        const QByteArray bytes = proc->readAllStandardOutput();
        QImage           image = QImage::fromData(bytes, "PPM");
        if (image.isNull()) {
          if (callback) {
            callback({{}, 1.0, i18n::tr("grim returned an invalid image")});
          }
          return;
        }
        const double scale
            = logicalRect.width() > 0
                  ? double(image.width()) / double(logicalRect.width())
                  : 1.0;
        if (callback) { callback({image, scale, {}}); }
      });
  proc->start(m_grimPath, args);
  return true;
}

void WlrootsBackend::captureRect(const QRectF& logicalRect,
                                 ImageCallback callback) {
  const QRect rect = logicalRect.toAlignedRect();
  if (rect.width() <= 0 || rect.height() <= 0) {
    if (callback) {
      callback({{}, 1.0, i18n::tr("Invalid capture rectangle")});
    }
    return;
  }
  if (!m_grimPath.isEmpty() && runGrimCapture(rect, callback)) { return; }
  if (m_portalFallback) {
    m_portalFallback->captureRect(logicalRect, std::move(callback));
    return;
  }
  if (callback) {
    callback(
        {{},
         1.0,
         i18n::tr("No available screen capture path for the wlroots backend")});
  }
}

QRect WlrootsBackend::currentOutputGeometry() const {
  if (m_cursor) {
    for (const auto& out : m_outputs) {
      if (out.logicalGeometry.contains(*m_cursor)) {
        return out.logicalGeometry;
      }
    }
  }
  for (const auto& w : m_windows) {
    if (!w.active) { continue; }
    for (const auto& out : m_outputs) {
      if (out.logicalGeometry.contains(w.frameGeometry.center().toPoint())) {
        return out.logicalGeometry;
      }
    }
  }
  return m_outputs.isEmpty() ? QRect() : m_outputs.front().logicalGeometry;
}

QString WlrootsBackend::limitations() const {
  return i18n::tr(
      "wlroots / Smithay Wayland backend: supports wlr-layer-shell overlays "
      "and pins, prefers grim (screencopy) for pixel capture, and retrieves "
      "the window tree via compositor IPC; isolated live pins for occluded "
      "windows are not yet supported.");
}

QString WlrootsBackend::diagnostics() const {
  const QString comp
      = m_compositor == Compositor::Hyprland ? QStringLiteral("Hyprland")
        : m_compositor == Compositor::Sway   ? QStringLiteral("Sway")
        : m_compositor == Compositor::Niri ? QStringLiteral("Niri")
                                           : QStringLiteral("Generic wlroots");
  return i18n::
      tr("Backend: wayland-wlroots (%1)\ngrim: %2\nOutputs: %3\nWindows: %4")
          .arg(comp,
               m_grimPath.isEmpty()
                   ? i18n::tr("Not found (falling back to portal)")
                   : m_grimPath)
          .arg(m_outputs.size())
          .arg(m_windows.size());
}

}  // namespace pinpix
