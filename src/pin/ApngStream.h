#pragma once

// Internal to AnimatedPin: APNG animation control, blending, and disposal (PNG
// 3 sec. 11.3.6). Indexes compressed chunks only without caching decoded
// frames; Qt handles PNG filtering and decompression.
#include <QByteArrayView>
#include <QImage>
#include <QPainter>
#include <QVector>
#include <QtEndian>

#include <array>

namespace pinpix::detail {

class ApngStream {
  struct Part {
    qsizetype offset;
    qsizetype length;
  };

  struct Frame {
    QRect         rect;
    int           delay    = 0;
    quint8        dispose  = 0;
    quint8        blend    = 0;
    bool          usesIdat = false;
    QVector<Part> parts;
    qsizetype     total = 0;

    void add(qsizetype offset, qsizetype length) {
      if (length) {
        parts.append(Part{offset, length});
        total += length;
      }
    }
  };

  static quint32 crc(QByteArrayView bytes) {
    static constexpr auto table = [] {
      std::array<quint32, 256> result{};
      for (unsigned i = 0; i < result.size(); ++i) {
        quint32 v = i;
        for (int j = 0; j < 8; ++j) {
          v = (v >> 1) ^ ((v & 1) ? 0xedb88320u : 0u);
        }
        result[i] = v;
      }
      return result;
    }();
    quint32 sum = 0xffffffffu;
    for (const char c : bytes) {
      sum = (sum >> 8) ^ table[(sum ^ quint8(c)) & 255];
    }
    return ~sum;
  }

  static quint32 u32(const char* p) { return qFromBigEndian<quint32>(p); }
  static quint16 u16(const char* p) { return qFromBigEndian<quint16>(p); }

  static bool validHeader(const char* p) {
    const int depth = quint8(p[8]);
    const int color = quint8(p[9]);
    if (p[10] || p[11] || quint8(p[12]) > 1) { return false; }
    // Keep working canvas within 32-bit pixels; palette and grayscale allow
    // 1/2/4-bit samples.
    if (color == 0 || color == 3) {
      return depth == 1 || depth == 2 || depth == 4 || depth == 8;
    }
    return depth == 8 && (color == 2 || color == 4 || color == 6);
  }

  bool addControl(const char* p, bool usesIdat) {
    const quint32 w = u32(p + 4), h = u32(p + 8), x = u32(p + 12),
                  y = u32(p + 16);
    if (!w || !h || quint64(w) + x > quint64(m_size.width())
        || quint64(h) + y > quint64(m_size.height()) || quint8(p[24]) > 2
        || quint8(p[25]) > 1) {
      return false;
    }
    Frame frame;
    frame.rect = QRect(int(x), int(y), int(w), int(h));
    if (usesIdat && frame.rect.size() != m_size) { return false; }
    frame.usesIdat        = usesIdat;
    const int denominator = u16(p + 22) ? u16(p + 22) : 100;
    frame.delay   = qBound(10,
                           (1000 * u16(p + 20) + denominator / 2) / denominator,
                           600'000);
    frame.dispose = quint8(p[24]);
    frame.blend   = quint8(p[25]);
    m_frames.append(frame);
    return true;
  }

  static void append32(QByteArray& out, quint32 value) {
    char data[4];
    qToBigEndian(value, data);
    out.append(data, 4);
  }

  QImage decode(QByteArrayView source, const Frame& frame) const {
    QByteArray png;
    png.reserve(57 + frame.total + m_palette.size());
    png.append(source.first(16));  // PNG signature, IHDR length, and chunk type
    append32(png, frame.rect.width());
    append32(png, frame.rect.height());
    png.append(source.sliced(24, 5));
    append32(png, crc(QByteArrayView(png).sliced(12)));
    png.append(m_palette);
    append32(png, quint32(frame.total));
    const qsizetype start = png.size();
    png.append("IDAT", 4);
    for (const Part& part : frame.parts) {
      png.append(source.sliced(part.offset, part.length));
    }
    append32(png, crc(QByteArrayView(png).sliced(start)));
    png.append("\0\0\0\0IEND\xae\x42\x60\x82", 12);
    QImage patch = QImage::fromData(png, "PNG");
    return patch.size() == frame.rect.size()
                   && patch.sizeInBytes() <= 32 * 1024 * 1024
               ? patch
               : QImage();
  }

public:
  // Caller validates PNG signature, total byte size, and canvas area; offsets
  // are relative to the same buffer.
  bool scan(QByteArrayView bytes,
            const QSize&   size,
            int            maxFrames,
            int            maxChunks) {
    m_size = size;
    if (bytes.size() < 33 || bytes.sliced(12, 4) != "IHDR"
        || u32(bytes.data() + 8) != 13 || !validHeader(bytes.data() + 16)
        || crc(bytes.sliced(12, 17)) != u32(bytes.data() + 29)) {
      return false;
    }
    const int color        = bytes[25];
    int       paletteSize  = 0;
    bool      transparency = false;
    bool      idat = false, endIdat = false;
    quint32   expected = 0, sequence = 0;
    Frame     poster;
    poster.rect   = QRect(QPoint(), size);
    qsizetype pos = 33;
    while (bytes.size() - pos >= 12 && --maxChunks >= 0) {
      const quint32 n = u32(bytes.data() + pos);
      if (n > quint32(bytes.size() - pos - 12)) { return false; }
      const auto  tag  = bytes.sliced(pos + 4, 4);
      const auto  data = pos + 8;
      const char* p    = bytes.data() + data;
      if (crc(bytes.sliced(pos + 4, n + 4)) != u32(p + n)) { return false; }
      for (const char c : tag) {
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'))) {
          return false;
        }
      }
      if (tag[2] >= 'a') { return false; }
      if (idat && tag != "IDAT") { endIdat = true; }
      if (tag == "acTL") {
        if (idat || expected || n != 8 || u32(p) < 2
            || u32(p) > quint32(maxFrames)) {
          return false;
        }
        expected = u32(p);
      } else if (tag == "PLTE") {
        if (idat || paletteSize || transparency || color == 0 || color == 4
            || !n || n > 768 || n % 3
            || (color == 3 && n / 3 > (1u << bytes[24]))) {
          return false;
        }
        paletteSize = int(n / 3);
        m_palette.append(bytes.sliced(pos, n + 12));
      } else if (tag == "tRNS") {
        if (idat || transparency || !n || color == 4 || color == 6
            || (color == 0 && (n != 2 || u16(p) >= (1u << bytes[24])))
            || (color == 2 && (n != 6 || p[0] || p[2] || p[4]))
            || (color == 3 && n > quint32(paletteSize))) {
          return false;
        }
        transparency = true;
        m_palette.append(bytes.sliced(pos, n + 12));
      } else if (tag == "fcTL") {
        if (n != 26 || u32(p) != sequence++
            || quint32(m_frames.size()) >= expected
            || (!m_frames.isEmpty() && !m_frames.last().total)
            || !addControl(p, !idat)) {
          return false;
        }
      } else if (tag == "IDAT") {
        if (!expected || endIdat || (color == 3 && !paletteSize)) {
          return false;
        }
        idat = true;
        // Without a preceding fcTL, IDAT is a static default image and must not
        // seed the animation canvas.
        auto& frame = m_frames.isEmpty() ? poster : m_frames.first();
        frame.add(data, n);
      } else if (tag == "fdAT") {
        if (!idat || m_frames.isEmpty() || m_frames.last().usesIdat || n < 4
            || u32(p) != sequence++) {
          return false;
        }
        m_frames.last().add(data + 4, n - 4);
      } else if (tag == "IEND") {
        if (n || pos + 12 != bytes.size() || !idat || !expected
            || quint32(m_frames.size()) != expected || !m_frames.last().total) {
          return false;
        }
        return m_frames.first().usesIdat
               || (poster.total && !decode(bytes, poster).isNull());
      } else if (tag[0] < 'a') {
        return false;  // Unrecognized critical chunk or duplicate IHDR.
      }
      // Omit non-pixel ancillary chunks (text, EXIF, compressed ICC) from
      // per-frame decodes.
      pos += n + 12;
    }
    return false;
  }

  int count() const { return int(m_frames.size()); }

  QImage read(QByteArrayView bytes, int index, int& delay) {
    if (index == 0) { m_canvas = {}; }
    const Frame& frame = m_frames.at(index);
    const auto   patch = decode(bytes, frame);
    if (patch.isNull()) { return {}; }
    delay         = frame.delay;
    QImage result = m_canvas;
    if (result.isNull()) {
      result = QImage(m_size, QImage::Format_ARGB32_Premultiplied);
      if (result.isNull()) { return {}; }
      result.fill(Qt::transparent);
    }
    {
      QPainter painter(&result);
      if (!painter.isActive()) { return {}; }
      painter.setCompositionMode(frame.blend
                                     ? QPainter::CompositionMode_SourceOver
                                     : QPainter::CompositionMode_Source);
      painter.drawImage(frame.rect.topLeft(), patch);
    }
    // m_canvas always holds the state prior to the next frame. PREVIOUS keeps
    // the prior canvas unchanged, so PREVIOUS on frame 0 naturally restores a
    // transparent background.
    if (frame.dispose == 0) {
      m_canvas = result;
    } else if (frame.dispose == 1 && !m_canvas.isNull()) {
      QPainter clear(&m_canvas);
      if (!clear.isActive()) { return {}; }
      clear.setCompositionMode(QPainter::CompositionMode_Source);
      clear.fillRect(frame.rect, Qt::transparent);
    }
    return result;
  }

private:
  QSize          m_size;
  QByteArray     m_palette;
  QVector<Frame> m_frames;
  QImage         m_canvas;
};

}  // namespace pinpix::detail
