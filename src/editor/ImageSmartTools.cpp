#include "editor/ImageSmartTools.h"

#include "ai/BgRemovalOnnxEngine.h"
#include "ai/InpaintOnnxEngine.h"
#include "ocr/OcrEngine.h"

#include <QQueue>
#include <QRegularExpression>
#include <QSettings>

#include <algorithm>
#include <cmath>

namespace pinpix::ImageSmartTools {

namespace {

bool isSkinPixel(QRgb px) {
  const int r = qRed(px);
  const int g = qGreen(px);
  const int b = qBlue(px);
  return r > 95 && g > 40 && b > 20
         && (qMax(r, qMax(g, b)) - qMin(r, qMin(g, b)) > 15) && qAbs(r - g) > 15
         && r > g && r > b;
}

QVector<OcrWordBox> runOcrWordBoxes(const QImage& image) {
  QVector<OcrWordBox> boxes;
  if (image.isNull()) { return boxes; }
  const OcrResult ocr = OcrEngine::recognizeTsv(image, {}, 6, 10000);
  if (!ocr.ok) { return boxes; }
  boxes.reserve(ocr.boxes.size());
  for (const OcrTextBox& b : ocr.boxes) {
    if (b.box.width() > 2 && b.box.height() > 2 && b.confidence >= 20.0) {
      boxes.append({b.box, b.text, b.confidence});
    }
  }
  return boxes;
}

QVector<PrivacyRegion> detectAvatarRegions(const QImage& image) {
  QVector<PrivacyRegion> out;
  if (image.isNull() || image.width() < 24 || image.height() < 24) {
    return out;
  }

  // Downsample to a coarse grid to locate compact skin-tone blobs (avatar/face
  // heuristic).
  const int step = qMax(2, qMin(image.width(), image.height()) / 120);
  const int gw   = image.width() / step;
  const int gh   = image.height() / step;
  if (gw < 4 || gh < 4) { return out; }

  const QImage    rgb = image.convertToFormat(QImage::Format_RGB32);
  QVector<quint8> grid(gw * gh, 0);
  for (int gy = 0; gy < gh; ++gy) {
    const auto* line
        = reinterpret_cast<const QRgb*>(rgb.constScanLine(gy * step));
    for (int gx = 0; gx < gw; ++gx) {
      if (isSkinPixel(line[gx * step])) { grid[gy * gw + gx] = 1; }
    }
  }

  QVector<quint8> visited(gw * gh, 0);
  for (int gy = 0; gy < gh; ++gy) {
    for (int gx = 0; gx < gw; ++gx) {
      const int idx = gy * gw + gx;
      if (!grid[idx] || visited[idx]) { continue; }
      QQueue<QPoint> q;
      q.enqueue(QPoint(gx, gy));
      visited[idx] = 1;
      int minX = gx, maxX = gx, minY = gy, maxY = gy, count = 0;
      while (!q.isEmpty()) {
        const QPoint p = q.dequeue();
        ++count;
        minX                   = qMin(minX, p.x());
        maxX                   = qMax(maxX, p.x());
        minY                   = qMin(minY, p.y());
        maxY                   = qMax(maxY, p.y());
        static const int dx[4] = {1, -1, 0, 0};
        static const int dy[4] = {0, 0, 1, -1};
        for (int d = 0; d < 4; ++d) {
          const int nx = p.x() + dx[d];
          const int ny = p.y() + dy[d];
          if (nx >= 0 && nx < gw && ny >= 0 && ny < gh) {
            const int ni = ny * gw + nx;
            if (grid[ni] && !visited[ni]) {
              visited[ni] = 1;
              q.enqueue(QPoint(nx, ny));
            }
          }
        }
      }
      const int    bw     = (maxX - minX + 1) * step;
      const int    bh     = (maxY - minY + 1) * step;
      const double aspect = bh > 0 ? double(bw) / double(bh) : 0.0;
      const double fill
          = double(count) / double((maxX - minX + 1) * (maxY - minY + 1));
      if (bw >= 24 && bh >= 24 && bw <= image.width() * 0.45
          && bh <= image.height() * 0.45 && aspect >= 0.55 && aspect <= 1.75
          && fill >= 0.35) {
        out.append({QRect(minX * step, minY * step, bw, bh)
                        .adjusted(-4, -4, 4, 4)
                        .intersected(image.rect()),
                    QStringLiteral("avatar"),
                    QString()});
      }
    }
  }
  return out;
}

}  // namespace

QVector<PrivacyRegion> detectPrivacyInBoxes(const QVector<OcrWordBox>& boxes) {
  static const QPair<QString, QRegularExpression> patterns[] = {
      {QStringLiteral("email"),
       QRegularExpression(QStringLiteral(
           R"([A-Za-z0-9._%+\-]+@[A-Za-z0-9.\-]+\.[A-Za-z]{2,})"))},
      {QStringLiteral("phone"),
       QRegularExpression(QStringLiteral(
           R"((?:\+?86[\-\s]?)?1[3-9]\d[\-\s]?\d{4}[\-\s]?\d{4}|\+?\d{1,3}[\-\s]?\(?\d{3}\)?[\-\s]?\d{3}[\-\s]?\d{4})"))},
      {QStringLiteral("idcard"),
       QRegularExpression(QStringLiteral(
           R"(\b[1-9]\d{5}(?:19|20)\d{2}(?:0[1-9]|1[0-2])(?:0[1-9]|[12]\d|3[01])\d{3}[\dXx]\b)"))},
      {QStringLiteral("card"),
       QRegularExpression(QStringLiteral(R"(\b(?:\d[\-\s]?){16,19}\b)"))},
      {QStringLiteral("ip"),
       QRegularExpression(QStringLiteral(
           R"(\b(?:(?:25[0-5]|2[0-4]\d|[01]?\d\d?)\.){3}(?:25[0-5]|2[0-4]\d|[01]?\d\d?)\b)"))},
      {QStringLiteral("token"),
       QRegularExpression(QStringLiteral(
           R"(\b(?:sk-[A-Za-z0-9]{16,}|ghp_[A-Za-z0-9]{20,}|AKIA[0-9A-Z]{16})\b)"))},
  };

  QVector<PrivacyRegion> results;
  for (const OcrWordBox& box : boxes) {
    for (const auto& pat : patterns) {
      if (pat.second.match(box.text).hasMatch()) {
        results.append({box.rect.adjusted(-3, -2, 3, 2), pat.first, box.text});
        break;
      }
    }
  }
  return results;
}

QVector<PrivacyRegion> detectPrivacyRegions(const QImage& image, bool runOcr) {
  QVector<PrivacyRegion> regions;
  if (image.isNull()) { return regions; }
  if (runOcr) { regions += detectPrivacyInBoxes(runOcrWordBoxes(image)); }
  regions += detectAvatarRegions(image);
  return regions;
}

QVector<Annotation> privacyRegionsToMosaicLayers(
    const QVector<PrivacyRegion>& regions,
    double                        scale,
    int                           strength) {
  const double        s = (std::isfinite(scale) && scale > 0.0) ? scale : 1.0;
  QVector<Annotation> layers;
  layers.reserve(regions.size());
  for (const PrivacyRegion& r : regions) {
    if (r.rect.isEmpty()) { continue; }
    Annotation a;
    a.kind   = ToolKind::Mosaic;
    a.width  = qBound(4, strength, 32);
    a.points = {QPointF(r.rect.left() / s, r.rect.top() / s),
                QPointF(r.rect.right() / s, r.rect.bottom() / s)};
    layers.append(std::move(a));
  }
  return layers;
}

QImage inpaintMask(const QImage& source,
                   const QImage& mask,
                   int           iterations,
                   bool          allowNeural) {
  if (source.isNull() || mask.isNull() || source.size() != mask.size()) {
    return source;
  }

  if (allowNeural) {
    const QString mode
        = QSettings()
              .value(QStringLiteral("ai/inpaintEngine"), QStringLiteral("auto"))
              .toString()
              .trimmed()
              .toLower();
    if (mode != QLatin1String("classic") && InpaintOnnxEngine::isQuickReady()) {
      const InpaintOnnxResult ai = InpaintOnnxEngine::inpaint(source, mask);
      if (ai.ok && !ai.image.isNull()) { return ai.image; }
    }
  }

  const int    w   = source.width();
  const int    h   = source.height();
  QImage       out = source.convertToFormat(QImage::Format_ARGB32);
  const QImage m   = mask.convertToFormat(QImage::Format_Grayscale8);

  // 1) Identify masked pixels and seed inward from the boundary via BFS
  // (Telea-style fast marching).
  QVector<quint8> unknown(w * h, 0);
  QVector<quint8> filled(w * h, 1);
  QQueue<QPoint>  frontier;
  int             maskedCount = 0;

  for (int y = 0; y < h; ++y) {
    const uchar* ml = m.constScanLine(y);
    for (int x = 0; x < w; ++x) {
      if (ml[x] > 16) {
        unknown[y * w + x] = 1;
        filled[y * w + x]  = 0;
        ++maskedCount;
      }
    }
  }
  if (maskedCount == 0) { return source; }

  auto hasFilledNeighbor = [&](int x, int y) {
    static const int dx[4] = {1, -1, 0, 0};
    static const int dy[4] = {0, 0, 1, -1};
    for (int d = 0; d < 4; ++d) {
      const int nx = x + dx[d];
      const int ny = y + dy[d];
      if (nx >= 0 && nx < w && ny >= 0 && ny < h && filled[ny * w + nx]) {
        return true;
      }
    }
    return false;
  };

  QVector<quint8> queued(w * h, 0);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const int i = y * w + x;
      if (unknown[i] && hasFilledNeighbor(x, y)) {
        frontier.enqueue(QPoint(x, y));
        queued[i] = 1;
      }
    }
  }

  static const int    n8x[8] = {-1, 0, 1, -1, 1, -1, 0, 1};
  static const int    n8y[8] = {-1, -1, -1, 0, 0, 1, 1, 1};
  static const double n8w[8] = {0.7, 1.0, 0.7, 1.0, 1.0, 0.7, 1.0, 0.7};

  while (!frontier.isEmpty()) {
    const QPoint p  = frontier.dequeue();
    double       sr = 0, sg = 0, sb = 0, sa = 0, sw = 0;
    for (int d = 0; d < 8; ++d) {
      const int nx = p.x() + n8x[d];
      const int ny = p.y() + n8y[d];
      if (nx >= 0 && nx < w && ny >= 0 && ny < h && filled[ny * w + nx]) {
        const QRgb px
            = reinterpret_cast<const QRgb*>(out.constScanLine(ny))[nx];
        const double wt = n8w[d];
        sr += qRed(px) * wt;
        sg += qGreen(px) * wt;
        sb += qBlue(px) * wt;
        sa += qAlpha(px) * wt;
        sw += wt;
      }
    }
    if (sw > 0.0) {
      reinterpret_cast<QRgb*>(out.scanLine(p.y()))[p.x()]
          = qRgba(qRound(sr / sw),
                  qRound(sg / sw),
                  qRound(sb / sw),
                  qRound(sa / sw));
    }
    filled[p.y() * w + p.x()] = 1;
    for (int d = 0; d < 4; ++d) {
      const int nx = p.x() + (d == 0 ? 1 : d == 1 ? -1 : 0);
      const int ny = p.y() + (d == 2 ? 1 : d == 3 ? -1 : 0);
      if (nx >= 0 && nx < w && ny >= 0 && ny < h) {
        const int ni = ny * w + nx;
        if (unknown[ni] && !filled[ni] && !queued[ni]) {
          queued[ni] = 1;
          frontier.enqueue(QPoint(nx, ny));
        }
      }
    }
  }

  // 2) Harmonic Laplacian smoothing over masked pixels to remove seams and
  // blend gradients.
  const int       iters = qBound(4, iterations, 128);
  QVector<QPoint> maskedCoords;
  maskedCoords.reserve(maskedCount);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      if (unknown[y * w + x]) { maskedCoords.append(QPoint(x, y)); }
    }
  }

  QImage    scratch = out.copy();
  const int stride  = out.bytesPerLine() / int(sizeof(QRgb));
  for (int it = 0; it < iters; ++it) {
    const QImage& readImg  = (it % 2 == 0) ? out : scratch;
    QImage&       writeImg = (it % 2 == 0) ? scratch : out;
    const auto*   readPtr  = reinterpret_cast<const QRgb*>(readImg.constBits());
    auto*         writePtr = reinterpret_cast<QRgb*>(writeImg.bits());
    for (const QPoint& p : std::as_const(maskedCoords)) {
      const int  px0 = p.x();
      const int  py0 = p.y();
      int        sr = 0, sg = 0, sb = 0, sa = 0, cnt = 0;
      const auto addPx = [&](QRgb px) {
        sr += qRed(px);
        sg += qGreen(px);
        sb += qBlue(px);
        sa += qAlpha(px);
        ++cnt;
      };
      if (px0 + 1 < w) { addPx(readPtr[py0 * stride + (px0 + 1)]); }
      if (px0 > 0) { addPx(readPtr[py0 * stride + (px0 - 1)]); }
      if (py0 + 1 < h) { addPx(readPtr[(py0 + 1) * stride + px0]); }
      if (py0 > 0) { addPx(readPtr[(py0 - 1) * stride + px0]); }
      if (cnt > 0) {
        writePtr[py0 * stride + px0]
            = qRgba(sr / cnt, sg / cnt, sb / cnt, sa / cnt);
      }
    }
  }
  return (iters % 2 == 1) ? scratch : out;
}

QImage removeBackground(const QImage& source,
                        int           tolerance,
                        const QImage& refineMask,
                        bool          allowNeural) {
  if (source.isNull()) { return source; }

  if (allowNeural) {
    const QString mode = QSettings()
                             .value(QStringLiteral("ai/bgRemovalEngine"),
                                    QStringLiteral("auto"))
                             .toString()
                             .trimmed()
                             .toLower();
    if (mode != QLatin1String("classic")) {
      const BgRemovalOnnxStatus st = BgRemovalOnnxEngine::probeStatus();
      if (st.runtimeAvailable && st.modelReady) {
        const BgRemovalOnnxResult ai
            = BgRemovalOnnxEngine::removeBackground(source, refineMask);
        if (ai.ok && !ai.cutout.isNull()) { return ai.cutout; }
      }
    }
  }

  const int w         = source.width();
  const int h         = source.height();
  QImage    out       = source.convertToFormat(QImage::Format_ARGB32);
  const int tol       = qBound(4, tolerance, 160);
  const int tolSq     = tol * tol * 3;
  const int softTolSq = (tol + 18) * (tol + 18) * 3;

  // Sample border pixels to estimate the background color.
  QVector<QRgb> borderSamples;
  const int     sampleStep = qMax(1, qMin(w, h) / 32);
  for (int x = 0; x < w; x += sampleStep) {
    borderSamples.append(
        reinterpret_cast<const QRgb*>(out.constScanLine(0))[x]);
    borderSamples.append(
        reinterpret_cast<const QRgb*>(out.constScanLine(h - 1))[x]);
  }
  for (int y = 0; y < h; y += sampleStep) {
    borderSamples.append(
        reinterpret_cast<const QRgb*>(out.constScanLine(y))[0]);
    borderSamples.append(
        reinterpret_cast<const QRgb*>(out.constScanLine(y))[w - 1]);
  }
  qint64 sr = 0, sg = 0, sb = 0;
  for (QRgb px : borderSamples) {
    sr += qRed(px);
    sg += qGreen(px);
    sb += qBlue(px);
  }
  const int bgR = int(sr / qMax<qsizetype>(1, borderSamples.size()));
  const int bgG = int(sg / qMax<qsizetype>(1, borderSamples.size()));
  const int bgB = int(sb / qMax<qsizetype>(1, borderSamples.size()));

  auto distSq = [](QRgb a, int br, int bg, int bb) {
    const int dr = qRed(a) - br;
    const int dg = qGreen(a) - bg;
    const int db = qBlue(a) - bb;
    return dr * dr + dg * dg + db * db;
  };

  // Flood-fill background pixels starting from all four borders.
  QVector<quint8> isBg(w * h, 0);
  QQueue<QPoint>  q;
  auto            trySeed = [&](int x, int y) {
    const int idx = y * w + x;
    if (isBg[idx]) { return; }
    const QRgb px = reinterpret_cast<const QRgb*>(out.constScanLine(y))[x];
    if (distSq(px, bgR, bgG, bgB) <= tolSq) {
      isBg[idx] = 1;
      q.enqueue(QPoint(x, y));
    }
  };
  for (int x = 0; x < w; ++x) {
    trySeed(x, 0);
    trySeed(x, h - 1);
  }
  for (int y = 0; y < h; ++y) {
    trySeed(0, y);
    trySeed(w - 1, y);
  }

  while (!q.isEmpty()) {
    const QPoint p = q.dequeue();
    const QRgb   curPx
        = reinterpret_cast<const QRgb*>(out.constScanLine(p.y()))[p.x()];
    static const int dx[4] = {1, -1, 0, 0};
    static const int dy[4] = {0, 0, 1, -1};
    for (int d = 0; d < 4; ++d) {
      const int nx = p.x() + dx[d];
      const int ny = p.y() + dy[d];
      if (nx < 0 || nx >= w || ny < 0 || ny >= h) { continue; }
      const int ni = ny * w + nx;
      if (isBg[ni]) { continue; }
      const QRgb nextPx
          = reinterpret_cast<const QRgb*>(out.constScanLine(ny))[nx];
      const int dBg = distSq(nextPx, bgR, bgG, bgB);
      const int dLocal
          = distSq(nextPx, qRed(curPx), qGreen(curPx), qBlue(curPx));
      if (dBg <= tolSq || (dBg <= softTolSq && dLocal <= tolSq / 2)) {
        isBg[ni] = 1;
        q.enqueue(QPoint(nx, ny));
      }
    }
  }

  // Feather foreground edges and apply optional manual refineMask.
  const bool hasRefine
      = !refineMask.isNull() && refineMask.size() == source.size();
  const QImage refine = hasRefine
                            ? refineMask.convertToFormat(QImage::Format_ARGB32)
                            : QImage();
  for (int y = 0; y < h; ++y) {
    auto*       dst = reinterpret_cast<QRgb*>(out.scanLine(y));
    const QRgb* ref
        = hasRefine ? reinterpret_cast<const QRgb*>(refine.constScanLine(y))
                    : nullptr;
    for (int x = 0; x < w; ++x) {
      if (ref) {
        const int rg = qGreen(ref[x]);
        const int rr = qRed(ref[x]);
        if (rg > 128 && rr < 100) {
          continue;  // force keep foreground
        }
        if (rr > 128 && rg < 100) {
          dst[x] = qRgba(qRed(dst[x]), qGreen(dst[x]), qBlue(dst[x]), 0);
          continue;  // force erase to transparent
        }
      }
      if (isBg[y * w + x]) {
        dst[x] = qRgba(qRed(dst[x]), qGreen(dst[x]), qBlue(dst[x]), 0);
      } else {
        // Soft-feather foreground pixels adjacent to background.
        int bgNeighbors = 0;
        for (int dy = -1; dy <= 1; ++dy) {
          const int ny = y + dy;
          if (ny < 0 || ny >= h) { continue; }
          for (int dx = -1; dx <= 1; ++dx) {
            const int nx = x + dx;
            if (nx >= 0 && nx < w && isBg[ny * w + nx]) { ++bgNeighbors; }
          }
        }
        if (bgNeighbors > 0) {
          const int d = distSq(dst[x], bgR, bgG, bgB);
          if (d < softTolSq) {
            const double ratio
                = qBound(0.0, double(d) / double(qMax(1, softTolSq)), 1.0);
            const int a = qRound(qAlpha(dst[x]) * ratio);
            dst[x]      = qRgba(qRed(dst[x]), qGreen(dst[x]), qBlue(dst[x]), a);
          }
        }
      }
    }
  }
  return out;
}

}  // namespace pinpix::ImageSmartTools
