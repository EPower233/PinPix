#include "record/PipeWireFrameSource.h"

#include "i18n/I18n.h"
#include "util/Log.h"

#include <QElapsedTimer>
#include <QScopeGuard>
#include <utility>

#ifdef PINPIX_HAVE_PIPEWIRE
#include <fcntl.h>
#include <pipewire/pipewire.h>
#include <spa/param/video/format-utils.h>
#include <spa/param/video/raw.h>
#include <spa/pod/builder.h>
#endif

namespace pinpix {

#ifdef PINPIX_HAVE_PIPEWIRE
namespace {

/// SPA pixel formats directly mappable to QImage (in memory byte order)
QImage::Format spaToQImageFormat(spa_video_format format) {
  switch (format) {
    case SPA_VIDEO_FORMAT_BGRx:
      return QImage::Format_RGB32;  // Memory B,G,R,X
    case SPA_VIDEO_FORMAT_BGRA:
      return QImage::Format_ARGB32;  // Memory B,G,R,A
    case SPA_VIDEO_FORMAT_RGBx:
      return QImage::Format_RGBA8888;  // Memory R,G,B,X
    case SPA_VIDEO_FORMAT_RGBA:
      return QImage::Format_RGBA8888;
    default:
      return QImage::Format_Invalid;
  }
}

const char* spaFormatName(spa_video_format format) {
  switch (format) {
    case SPA_VIDEO_FORMAT_BGRx:
      return "BGRx";
    case SPA_VIDEO_FORMAT_BGRA:
      return "BGRA";
    case SPA_VIDEO_FORMAT_RGBx:
      return "RGBx";
    case SPA_VIDEO_FORMAT_RGBA:
      return "RGBA";
    default:
      return "other";
  }
}

}  // namespace
#endif

#ifdef PINPIX_HAVE_PIPEWIRE
/// Bridge allowing C callbacks to reach the private implementation.
/// WARNING: Callbacks must be static members of this struct: friend grants
/// access only to its members,
///    whereas a free function in an anonymous namespace fails with
///    "handleProcess is private".
struct PipeWireFrameSourceAccess {
  static PipeWireFrameSource* self(void* data) {
    return static_cast<PipeWireFrameSource*>(data);
  }
  static void process(void* data) { self(data)->handleProcess(); }
  static void paramChanged(void* data, uint32_t id, const spa_pod* param);
  static void stateChanged(void* data, int state, const char* error) {
    self(data)->handleState(state, error);
  }
};
#endif

struct PipeWireFrameSource::Impl {
#ifdef PINPIX_HAVE_PIPEWIRE
  bool               initialized = false;
  pw_main_loop*      loop        = nullptr;
  pw_context*        context     = nullptr;
  pw_core*           core        = nullptr;
  pw_stream*         stream      = nullptr;
  spa_hook           streamHook{};
  spa_video_info_raw video{};
  bool               haveFormat = false;
  std::atomic<bool>  failed{false};
#else
  int placeholder = 0;
#endif
};

#ifdef PINPIX_HAVE_PIPEWIRE
namespace {

void onStreamProcess(void* data) {
  PipeWireFrameSourceAccess::process(data);
}

void onStreamParamChanged(void* data, uint32_t id, const spa_pod* param) {
  if (id != SPA_PARAM_Format) { return; }
  PipeWireFrameSourceAccess::paramChanged(data, id, param);
}

void onStreamStateChanged(void* data,
                          pw_stream_state,
                          pw_stream_state state,
                          const char*     error) {
  PipeWireFrameSourceAccess::stateChanged(data, int(state), error);
}

}  // namespace

// Defined outside the class scope but still a member, so it can access private
// members
void PipeWireFrameSourceAccess::paramChanged(void*          data,
                                             uint32_t       id,
                                             const spa_pod* param) {
  Q_UNUSED(id)
  self(data)->handleFormat(const_cast<spa_pod*>(param));
}
#endif

PipeWireFrameSource::PipeWireFrameSource(QObject* parent)
    : QObject(parent), m_impl(std::make_unique<Impl>()) {}

PipeWireFrameSource::~PipeWireFrameSource() {
  stop();
}

bool PipeWireFrameSource::isAvailable() {
#ifdef PINPIX_HAVE_PIPEWIRE
  return true;
#else
  return false;
#endif
}

bool PipeWireFrameSource::start(int           fd,
                                uint          nodeId,
                                const QRectF& monitorLogicalRect,
                                const QRectF& region,
                                QString*      error) {
  const auto fail = [&](const QString& message) {
    if (error) { *error = message; }
    stop();
    return false;
  };

#ifndef PINPIX_HAVE_PIPEWIRE
  Q_UNUSED(fd)
  Q_UNUSED(nodeId)
  Q_UNUSED(monitorLogicalRect)
  Q_UNUSED(region)
  return fail(i18n::tr(
      "Built without libpipewire-0.3 (install libpipewire and rebuild)"));
#else
  if (m_running) { return fail(i18n::tr("Already capturing frames")); }
  if (fd < 0) { return fail(i18n::tr("Invalid PipeWire fd")); }
  if (monitorLogicalRect.width() < 1 || monitorLogicalRect.height() < 1) {
    return fail(
        i18n::tr("Invalid output rectangle; cannot crop frame to selection"));
  }
  if (region.width() < 2 || region.height() < 2) {
    return fail(i18n::tr("Recording region is too small"));
  }

  m_monitor      = monitorLogicalRect;
  m_region       = region;
  m_lastStoredMs = -1;
  m_clock.start();
  {
    QMutexLocker locker(&m_mutex);
    m_latest = QImage();
  }
  m_error.clear();
  m_format.clear();
  m_received.store(0);

  pw_init(nullptr, nullptr);
  m_impl->initialized = true;
  m_impl->loop        = pw_main_loop_new(nullptr);
  if (!m_impl->loop) { return fail(i18n::tr("pw_main_loop_new failed")); }
  m_impl->context
      = pw_context_new(pw_main_loop_get_loop(m_impl->loop), nullptr, 0);
  if (!m_impl->context) { return fail(i18n::tr("pw_context_new failed")); }

  // Key: connect using the fd provided by portal; only this connection sees the
  // screencast node (pw-dump in the default graph cannot see it). PipeWire
  // automatically closes the passed fd on disconnect or connection failure.
  const int remoteFd = fcntl(fd, F_DUPFD_CLOEXEC, 0);
  if (remoteFd < 0) {
    return fail(i18n::tr("Failed to duplicate PipeWire fd"));
  }
  m_impl->core = pw_context_connect_fd(m_impl->context, remoteFd, nullptr, 0);
  if (!m_impl->core) {
    return fail(i18n::tr("pw_context_connect_fd failed (fd may be closed)"));
  }

  pw_properties* props = pw_properties_new(PW_KEY_MEDIA_TYPE,
                                           "Video",
                                           PW_KEY_MEDIA_CATEGORY,
                                           "Capture",
                                           PW_KEY_MEDIA_ROLE,
                                           "Screen",
                                           nullptr);
  m_impl->stream       = pw_stream_new(m_impl->core, "pinpix-recorder", props);
  if (!m_impl->stream) { return fail(i18n::tr("pw_stream_new failed")); }

  static const pw_stream_events events = [] {
    pw_stream_events e{};
    e.version       = PW_VERSION_STREAM_EVENTS;
    e.state_changed = onStreamStateChanged;
    e.param_changed = onStreamParamChanged;
    e.process       = onStreamProcess;
    return e;
  }();
  pw_stream_add_listener(m_impl->stream, &m_impl->streamHook, &events, this);

  // Do not constrain format: let the screencast node choose; accept only RGB
  // formats directly mappable to QImage
  uint8_t         buffer[512];
  spa_pod_builder builder = SPA_POD_BUILDER_INIT(buffer, sizeof(buffer));
  const spa_pod*  params[1];
  params[0] = static_cast<const spa_pod*>(
      spa_pod_builder_add_object(&builder,
                                 SPA_TYPE_OBJECT_Format,
                                 SPA_PARAM_EnumFormat,
                                 SPA_FORMAT_mediaType,
                                 SPA_POD_Id(SPA_MEDIA_TYPE_video),
                                 SPA_FORMAT_mediaSubtype,
                                 SPA_POD_Id(SPA_MEDIA_SUBTYPE_raw),
                                 nullptr));

  // WARNING: Target must be explicitly specified via nodeId; omitting it causes
  // server error "target not found"
  //    (this was the source of those two KDE/pipewire log lines, confirmed not
  //    to be teardown noise).
  if (pw_stream_connect(m_impl->stream,
                        PW_DIRECTION_INPUT,
                        nodeId,
                        pw_stream_flags(PW_STREAM_FLAG_AUTOCONNECT
                                        | PW_STREAM_FLAG_MAP_BUFFERS),
                        params,
                        1)
      < 0) {
    return fail(i18n::tr("pw_stream_connect failed"));
  }

  m_running = true;
  m_thread  = std::thread([this] { pw_main_loop_run(m_impl->loop); });
  return true;
#endif
}

void PipeWireFrameSource::stop() {
#ifdef PINPIX_HAVE_PIPEWIRE
  if (m_impl->loop) { pw_main_loop_quit(m_impl->loop); }
  if (m_thread.joinable()) { m_thread.join(); }
  if (m_impl->stream) {
    pw_stream_destroy(m_impl->stream);
    m_impl->stream = nullptr;
  }
  if (m_impl->core) {
    pw_core_disconnect(m_impl->core);
    m_impl->core = nullptr;
  }
  if (m_impl->context) {
    pw_context_destroy(m_impl->context);
    m_impl->context = nullptr;
  }
  if (m_impl->loop) {
    pw_main_loop_destroy(m_impl->loop);
    m_impl->loop = nullptr;
  }
  m_impl->haveFormat = false;
  if (m_impl->initialized) {
    pw_deinit();
    m_impl->initialized = false;
  }
#endif
  m_running = false;
}

QImage PipeWireFrameSource::latestFrame() const {
  QMutexLocker locker(&m_mutex);
  return m_latest;
}

QString PipeWireFrameSource::negotiatedFormat() const {
  QMutexLocker locker(&m_mutex);
  return m_format;
}

QString PipeWireFrameSource::error() const {
  QMutexLocker locker(&m_mutex);
  return m_error;
}

void PipeWireFrameSource::setError(const QString& message) {
  QMutexLocker locker(&m_mutex);
  if (m_error.isEmpty()) { m_error = message; }
}

void PipeWireFrameSource::storeFrame(const QImage& frame) {
  QMutexLocker locker(&m_mutex);
  m_latest = frame;
  m_received.fetch_add(1);
}

void PipeWireFrameSource::handleFormat(void* param) {
#ifdef PINPIX_HAVE_PIPEWIRE
  m_impl->haveFormat = false;
  if (!param) { return; }
  spa_video_info_raw info{};
  if (spa_format_video_raw_parse(static_cast<spa_pod*>(param), &info) < 0) {
    setError(i18n::tr("Failed to parse stream format"));
    return;
  }
  m_impl->video      = info;
  m_impl->haveFormat = true;
  {
    QMutexLocker locker(&m_mutex);
    m_format = QStringLiteral("%1 %2x%3")
                   .arg(QString::fromLatin1(spaFormatName(info.format)))
                   .arg(info.size.width)
                   .arg(info.size.height);
  }
  if (spaToQImageFormat(info.format) == QImage::Format_Invalid) {
    setError(
        i18n::tr(
            "Unsupported pixel format %1 (only BGRx/BGRA/RGBx/RGBA supported)")
            .arg(QString::fromLatin1(spaFormatName(info.format))));
  }
#else
  Q_UNUSED(param)
#endif
}

void PipeWireFrameSource::handleState(int state, const char* message) {
#ifdef PINPIX_HAVE_PIPEWIRE
  if (state == PW_STREAM_STATE_ERROR) {
    const QString text = message ? QString::fromUtf8(message)
                                 : i18n::tr("PipeWire stream error");
    setError(text);
    m_impl->failed.store(true);
    SS_WARN() << "[pipewire] Stream error:" << text;
  } else if (state == PW_STREAM_STATE_STREAMING) {
    SS_INFO() << "[pipewire] Stream started delivering frames";
  }
#else
  Q_UNUSED(state)
  Q_UNUSED(message)
#endif
}

void PipeWireFrameSource::handleProcess() {
#ifdef PINPIX_HAVE_PIPEWIRE
  pw_buffer* buffer = pw_stream_dequeue_buffer(m_impl->stream);
  if (!buffer) { return; }
  auto requeue
      = qScopeGuard([&] { pw_stream_queue_buffer(m_impl->stream, buffer); });

  spa_buffer* spaBuffer = buffer->buffer;
  if (!spaBuffer || !spaBuffer->datas || spaBuffer->n_datas < 1
      || !m_impl->haveFormat) {
    return;
  }
  const spa_data& data = spaBuffer->datas[0];
  if (!data.data || !data.chunk) { return; }
  const spa_chunk chunk = *data.chunk;
  if (chunk.flags & (SPA_CHUNK_FLAG_CORRUPTED | SPA_CHUNK_FLAG_EMPTY)) {
    return;
  }
  const spa_video_info_raw& video  = m_impl->video;
  const QImage::Format      format = spaToQImageFormat(video.format);
  if (format == QImage::Format_Invalid
      || !validPackedFrameLayout(video.size.width,
                                 video.size.height,
                                 chunk.stride,
                                 chunk.offset,
                                 chunk.size,
                                 data.maxsize)) {
    return;
  }

  // Throttle to target FPS: return excess frames untouched without
  // crop/conversion; 2ms tolerance prevents vblank jitter drops.
  const int    fps = m_targetFps.load();
  const qint64 now = m_clock.elapsed();
  if (fps > 0 && m_lastStoredMs >= 0
      && now - m_lastStoredMs < qMax<qint64>(1, (1000 / fps) - 2)) {
    return;
  }
  const int   width  = int(video.size.width);
  const int   height = int(video.size.height);
  const auto* base   = static_cast<const uint8_t*>(data.data) + chunk.offset;
  if (reinterpret_cast<quintptr>(base) % 4 != 0) { return; }
  const QImage view(base, width, height, chunk.stride, format);
  if (view.isNull()) { return; }

  // Stream provides full output -> scale logical coordinates and crop to
  // selection
  const double scale = double(width) / m_monitor.width();
  const QRectF target((m_region.x() - m_monitor.x()) * scale,
                      (m_region.y() - m_monitor.y()) * scale,
                      m_region.width() * scale,
                      m_region.height() * scale);
  const QRect  source = target.toAlignedRect().intersected(view.rect());
  if (source.isEmpty()) {
    setError(i18n::tr("Selection is outside this output's bounds"));
    return;
  }
  QImage cropped = view.copy(source);
  requeue.dismiss();
  pw_stream_queue_buffer(m_impl->stream, buffer);
  if (cropped.isNull()) { return; }
  const QSize expected(qMax(2, qRound(target.width())),
                       qMax(2, qRound(target.height())));
  if (cropped.size() != expected) {
    cropped = cropped.scaled(expected,
                             Qt::IgnoreAspectRatio,
                             Qt::FastTransformation);
  }
  // BGRx / BGRA already match little-endian 4-byte native layout for zero-copy
  // handoff to downstream encoders; convert RGBx/RGBA only.
  const QImage frame
      = (cropped.format() == QImage::Format_RGB32
         || cropped.format() == QImage::Format_ARGB32)
            ? std::move(cropped)
            : std::move(cropped).convertToFormat(QImage::Format_RGB32);
  if (!frame.isNull()) {
    storeFrame(frame);
    m_lastStoredMs = now;
  }
#endif
}

}  // namespace pinpix
