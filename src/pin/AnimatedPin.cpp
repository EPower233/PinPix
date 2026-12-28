#include "pin/AnimatedPin.h"
#include "i18n/I18n.h"
#include "pin/ApngStream.h"

#include <QBuffer>
#include <QByteArrayView>
#include <QCache>
#include <QImageReader>
#include <QtEndian>

#include <atomic>
#include <memory>
#include <utility>

namespace pinpix {
namespace {

constexpr int kMiB        = 1024 * 1024;
constexpr int kMaxEncoded = 64 * kMiB;
constexpr int kMaxFrames  = 4096;
constexpr int kCacheBytes = 48 * kMiB;
constexpr int kMaxCached  = 12;
// Cap chunk count so zero-length chunks cannot make plugins allocate huge
// indices.
constexpr int kMaxChunks = 65536;

struct Info {
  QByteArray         format;
  QSize              size;
  int                count = 0;
  detail::ApngStream png;

  bool setSize(quint32 w, quint32 h) {
    if (!w || !h || w > 4096 || h > 4096 || w * h > 8 * kMiB) { return false; }
    size = QSize(int(w), int(h));
    return true;
  }

  bool addFrame(quint32 x, quint32 y, quint32 w, quint32 h) {
    return w && h && quint64(x) + w <= quint64(size.width())
           && quint64(y) + h <= quint64(size.height()) && ++count <= kMaxFrames;
  }
};

// Validate container bounds before plugins scan frame tables or allocate
// canvases; does not decode pixels.
bool scanGif(QByteArrayView bytes, Info& info) {
  const auto u16 = [&](qsizetype i) {
    return qFromLittleEndian<quint16>(bytes.data() + i);
  };
  const auto table
      = [](quint8 flags) { return (flags & 128) ? 6 << (flags & 7) : 0; };
  if (bytes.size() < 13 || !info.setSize(u16(6), u16(8))) { return false; }
  info.format      = "gif";
  qsizetype pos    = 13 + table(bytes[10]);
  int       blocks = 0;
  int       chunks = 0;
  while (pos < bytes.size()) {
    if (++chunks > kMaxChunks) { return false; }
    const quint8 tag = bytes[pos++];
    if (tag == 0x3b) { return info.count >= 2; }
    if (tag == 0x2c) {
      if (bytes.size() - pos < 9
          || !info.addFrame(u16(pos),
                            u16(pos + 2),
                            u16(pos + 4),
                            u16(pos + 6))) {
        return false;
      }
      pos += 9 + table(bytes[pos + 8]);
      if (pos >= bytes.size() || quint8(bytes[pos]) < 2
          || quint8(bytes[pos]) > 8) {
        return false;
      }
      ++pos;  // LZW minimum code size
      if (pos >= bytes.size() || !bytes[pos]) { return false; }
    } else if (tag == 0x21) {
      ++pos;  // Extension label
    } else {
      return false;
    }
    for (;;) {
      // A valid 64 MiB GIF contains roughly 260k 255-byte sub-blocks.
      if (pos >= bytes.size() || ++blocks > 1024 * 1024) { return false; }
      const quint8 length = bytes[pos++];
      if (!length) { break; }
      pos += length;
    }
  }
  return false;
}

quint32 little24(const char* p) {
  return qFromLittleEndian<quint16>(p) | (quint32(quint8(p[2])) << 16);
}

bool scanWebP(QByteArrayView bytes, Info& info) {
  if (bytes.size() < 30 || bytes.sliced(8, 8) != "WEBPVP8X"
      || qFromLittleEndian<quint32>(bytes.data() + 4)
             != quint32(bytes.size() - 8)
      || qFromLittleEndian<quint32>(bytes.data() + 16) != 10 || !(bytes[20] & 2)
      || !info.setSize(little24(bytes.data() + 24) + 1,
                       little24(bytes.data() + 27) + 1)) {
    return false;
  }
  info.format = "webp";
  bytes       = bytes.sliced(30);
  int chunks  = 0;
  while (bytes.size() >= 8) {
    const auto   length = qFromLittleEndian<quint32>(bytes.data() + 4);
    const qint64 total  = 8LL + length + (length & 1);
    if (total > bytes.size() || ++chunks > kMaxChunks) { return false; }
    if (bytes.startsWith("ANMF")) {
      const char* p = bytes.data() + 8;
      if (length < 24
          || !info.addFrame(2 * little24(p),
                            2 * little24(p + 3),
                            little24(p + 6) + 1,
                            little24(p + 9) + 1)) {
        return false;
      }
    }
    bytes = bytes.sliced(total);
  }
  return bytes.isEmpty() && info.count >= 2;
}

bool scanPng(QByteArrayView bytes, Info& info) {
  if (bytes.size() < 33
      || !info.setSize(qFromBigEndian<quint32>(bytes.data() + 16),
                       qFromBigEndian<quint32>(bytes.data() + 20))
      || !info.png.scan(bytes, info.size, kMaxFrames, kMaxChunks)) {
    return false;
  }
  info.count  = info.png.count();
  info.format = "apng";
  return true;
}

bool inspect(QByteArrayView bytes, Info& info) {
  if (bytes.startsWith("GIF89a") || bytes.startsWith("GIF87a")) {
    return scanGif(bytes, info);
  }
  if (bytes.startsWith("RIFF")) { return scanWebP(bytes, info); }
  if (bytes.startsWith("\x89PNG\r\n\x1a\n")) { return scanPng(bytes, info); }
  return false;
}

struct Frame {
  QImage pixels;
  int    delay = 0;
};

}  // namespace

// Qt's GIF/WebP decoders hold incremental compositing state. Move them with a
// read-only device to a worker thread so sequential playback never rewinds;
// out-of-cache backward seeks replay from the start and check for newer
// requests after each frame.
class PinDecoder final : public QObject {
  Q_OBJECT

public:
  PinDecoder(const QByteArray& data, const Info& info) : m_info(info) {
    // Caller may pass fromRawData(); detach so we do not depend on external
    // buffer lifetime.
    m_buffer.setData(QByteArray(data.constData(), data.size()));
    m_buffer.open(QIODevice::ReadOnly);
    rewind();
  }

  Frame first() {
    if (m_reader
        && (!m_reader->canRead() || !m_reader->supportsAnimation()
            || m_reader->imageCount() != m_info.count)) {
      return {};
    }
    return readNext();
  }

  std::atomic<quint64> ticket{0};

  void seek(int target, quint64 request) {
    if (ticket.load() != request) { return; }
    if (const Frame* hit = m_cache.object(target)) {
      emit decoded(request, hit->pixels, hit->delay);
      return;
    }
    if (target <= m_position) { rewind(); }
    Frame frame;
    while (m_position < target) {
      if (ticket.load() != request) { return; }
      frame = readNext();
      if (frame.pixels.isNull()) { break; }
    }
    if (ticket.load() == request) {
      emit decoded(request, frame.pixels, frame.delay);
    }
  }

signals:
  void decoded(quint64 ticket, const QImage& pixels, int delay);

private:
  void rewind() {
    m_position = -1;
    if (m_info.png.count()) {
      return;  // APNG read(0) clears the compositing canvas.
    }
    m_reader.reset();
    m_buffer.seek(0);
    m_reader = std::make_unique<QImageReader>(&m_buffer, m_info.format);
    m_reader->setAutoDetectImageFormat(false);
  }

  Frame readNext() {
    Frame frame;
    if (m_reader) {
      frame.pixels = m_reader->read();
      if (frame.pixels.isNull()) { return {}; }
      const int delay = m_reader->nextImageDelay();
      frame.delay     = delay <= 0 ? 100 : qBound(10, delay, 600'000);
    } else {
      frame.pixels
          = m_info.png.read(m_buffer.data(), m_position + 1, frame.delay);
    }
    if (frame.pixels.size() != m_info.size
        || frame.pixels.sizeInBytes() > 32 * kMiB) {
      return {};
    }
    const int cost
        = qMax(kCacheBytes / kMaxCached, int(frame.pixels.sizeInBytes()));
    m_cache.insert(++m_position, new Frame(frame), cost);
    return frame;
  }

  Info                          m_info;
  QBuffer                       m_buffer{this};
  std::unique_ptr<QImageReader> m_reader;
  int                           m_position = -1;
  QCache<int, Frame>            m_cache{kCacheBytes};
};

AnimatedPin::AnimatedPin(QObject* parent) : QObject(parent) {
  m_timer.setSingleShot(true);
  m_timer.setTimerType(Qt::PreciseTimer);
  connect(&m_timer, &QTimer::timeout, this, [this] {
    m_remaining = 0;
    if (!m_ready.isNull()) { present(); }
    // Wait for the decode signal when the next frame is not ready yet; do not
    // poll.
  });
}

AnimatedPin::~AnimatedPin() {
  stop();
}

bool AnimatedPin::open(const QByteArray& bytes, QString* error) {
  stop();
  if (error) { error->clear(); }
  const auto reject = [this, error](const QString& message) {
    if (error) { *error = message; }
    emit failed(message);
    return false;
  };
  Info info;
  if (bytes.size() > kMaxEncoded) {
    return reject(i18n::tr("Animated image file exceeds 64 MiB"));
  }
  if (!inspect(bytes, info)) {
    return reject(
        i18n::tr("Requires a valid multi-frame GIF, WebP, or APNG (up to 4096 "
                 "frames, max 4096 px per side, max 8388608 px per frame)"));
  }
  auto       decoder = std::make_unique<PinDecoder>(bytes, info);
  const auto first   = decoder->first();
  if (first.pixels.isNull()) {
    return reject(
        i18n::tr("Failed to read first animation frame; check the file and Qt "
                 "image format plugins"));
  }

  m_decoder = decoder.release();
  m_decoder->moveToThread(&m_thread);
  connect(&m_thread, &QThread::finished, m_decoder, &QObject::deleteLater);
  connect(
      m_decoder,
      &PinDecoder::decoded,
      this,
      [this](quint64 request, const QImage& pixels, int delay) {
        if (request != m_ticket || !m_decoder) { return; }
        if (pixels.isNull()) {
          const int number = m_target + 1;
          stop();
          emit failed(
              i18n::tr("Failed to decode animation frame %1").arg(number));
          return;
        }
        m_ready      = pixels;
        m_readyDelay = delay;
        if (m_stepping || (m_visible && !m_paused && !m_timer.isActive())) {
          present();
        }
      },
      Qt::QueuedConnection);
  m_thread.start();
  m_count      = info.count;
  m_paused     = false;
  m_target     = 0;
  m_ready      = first.pixels;
  m_readyDelay = first.delay;
  present();
  return true;
}

void AnimatedPin::request(int index) {
  m_target              = index;
  m_ready               = {};
  auto*         decoder = m_decoder;
  const quint64 request = ++m_ticket;
  decoder->ticket.store(request);
  QMetaObject::invokeMethod(
      decoder,
      [decoder, index, request] { decoder->seek(index, request); },
      Qt::QueuedConnection);
}

void AnimatedPin::present() {
  m_stepping  = false;
  m_frame     = std::move(m_ready);
  m_ready     = {};
  m_index     = std::exchange(m_target, -1);
  m_remaining = m_readyDelay * 100LL;
  resumeClock();
  const QImage snapshot = m_frame;
  emit         frameChanged(snapshot);
}

void AnimatedPin::suspendClock() {
  if (!m_timer.isActive()) { return; }
  m_timer.stop();
  m_remaining = qMax<qint64>(0, m_remaining - m_elapsed.elapsed() * m_speed);
}

void AnimatedPin::resumeClock() {
  if (!m_decoder || !m_visible || m_paused || m_stepping) { return; }
  if (m_target < 0) { request((m_index + 1) % m_count); }
  m_elapsed.start();
  m_timer.start(qMax(8, int((m_remaining + m_speed - 1) / m_speed)));
}

void AnimatedPin::setVisible(bool visible) {
  if (m_visible == visible) { return; }
  suspendClock();
  m_visible = visible;
  resumeClock();
}

void AnimatedPin::setPaused(bool paused) {
  if (!m_decoder || m_paused == paused) { return; }
  suspendClock();
  m_paused = paused;
  resumeClock();
}

void AnimatedPin::step(int direction) {
  if (!m_decoder || !direction) { return; }
  setPaused(true);
  const int base  = m_stepping ? m_target : m_index;
  const int index = (base + m_count + (direction > 0 ? 1 : -1)) % m_count;
  m_stepping      = true;
  if (index != m_target) {
    request(index);
  } else if (!m_ready.isNull()) {
    present();
  }
}

void AnimatedPin::setSpeed(int percent) {
  percent = qBound(10, percent, 800);
  if (m_speed == percent) { return; }
  suspendClock();
  m_speed = percent;
  resumeClock();
}

void AnimatedPin::stop() {
  m_timer.stop();
  if (m_decoder) {
    m_decoder->ticket.store(++m_ticket);
    m_thread.quit();
    m_thread.wait();
    m_decoder = nullptr;
  }
  m_frame = {};
  m_ready = {};
  m_index = m_target = -1;
  m_count            = 0;
  m_speed            = 100;
  m_paused           = true;
  m_stepping         = false;
}

}  // namespace pinpix

#include "AnimatedPin.moc"
