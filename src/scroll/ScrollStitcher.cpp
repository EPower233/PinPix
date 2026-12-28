#include "scroll/ScrollStitcher.h"

#include "config/Settings.h"
#include "i18n/I18n.h"
#include "record/GifEncoder.h"
#include "util/Log.h"

#include <QBuffer>
#include <QDir>
#include <QFileInfo>
#include <QPainter>
#include <QProcess>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QTransform>
#include <QtEndian>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#if defined(__SSE2__)
#include <emmintrin.h>
#endif
#ifdef PINPIX_HAVE_ZLIB
#include <zlib.h>
#endif

namespace pinpix {

namespace {
constexpr int kCoarseStep = 2;  ///< 2 px coarse stride: any integer offset is
                                ///< at most +/-1 px off-grid.
constexpr int kRefineRadius
    = 2;  ///< Pixel-accurate refinement radius around each basin.
constexpr int kAnchorRows
    = 36;  ///< Max anchor rows evaluated per coarse candidate.
constexpr int kTopBasins
    = 8;  ///< Independent local minima forwarded to dense verification.
constexpr int kBasinGap
    = 12;  ///< Minimum separation (px) between distinct local minima.
constexpr double kTrimRatio
    = 0.85;  ///< Trimmed mean keeps the best 85% rows to tolerate fixed
             ///< bars/cursors while preventing aliasing.
constexpr double kFallbackResidual
    = 1.5;  ///< Triggers an exhaustive 1 px odd-offset fallback if residual
            ///< stays above this.
constexpr int kEdgeDeltaThresh
    = 24;  ///< Horizontal RGB delta threshold (exceeds +/-2 noise max of 12;
           ///< filters flat/divider lines).
constexpr int kTexturedMinEdges
    = 6;  ///< Minimum horizontal edges for a row to count as textured
          ///< (text/icons/badges).
// Per-channel tolerance for fixed bands/columns: absorbs +/-2/frame noise while
// catching real scroll motion.
constexpr double kBandTolerance = 6;
// Allow up to 1% mismatched pixels in a fixed row so an overlapping scrollbar
// thumb does not break header detection.
constexpr double kBandMismatchRatio = 0.01;
constexpr double kColumnUnstable
    = 0.10;  ///< Column mismatch rate above this indicates a moving scrollbar.
constexpr double kColumnBaseline
    = 4.0;  ///< Must also exceed the median content-column rate by this factor.
}  // namespace

namespace {
inline quint64 rowSadRgb32(const quint8* pa, const quint8* pb, int byteCount) {
  quint64 sum = 0;
  int     i   = 0;
#if defined(__SSE2__)
  __m128i acc = _mm_setzero_si128();
  for (; i + 16 <= byteCount; i += 16) {
    const __m128i va
        = _mm_loadu_si128(reinterpret_cast<const __m128i*>(pa + i));
    const __m128i vb
        = _mm_loadu_si128(reinterpret_cast<const __m128i*>(pb + i));
    acc = _mm_add_epi64(acc, _mm_sad_epu8(va, vb));
  }
  alignas(16) quint64 lanes[2];
  _mm_store_si128(reinterpret_cast<__m128i*>(lanes), acc);
  sum = lanes[0] + lanes[1];
#endif
  for (; i < byteCount; ++i) {
    sum += quint64(std::abs(int(pa[i]) - int(pb[i])));
  }
  return sum;
}

inline quint64 rowSadRgb32Strided(const quint8* pa,
                                  const quint8* pb,
                                  int           byteCount,
                                  int*          sampledPixels) {
  quint64 sum = 0;
  int     px  = 0;
#if defined(__SSE2__)
  __m128i acc = _mm_setzero_si128();
  for (int i = 0; i + 16 <= byteCount; i += 32) {
    const __m128i va
        = _mm_loadu_si128(reinterpret_cast<const __m128i*>(pa + i));
    const __m128i vb
        = _mm_loadu_si128(reinterpret_cast<const __m128i*>(pb + i));
    acc = _mm_add_epi64(acc, _mm_sad_epu8(va, vb));
    px += 4;
  }
  alignas(16) quint64 lanes[2];
  _mm_store_si128(reinterpret_cast<__m128i*>(lanes), acc);
  sum = lanes[0] + lanes[1];
#else
  for (int i = 0; i + 4 <= byteCount; i += 8) {
    sum += quint64(std::abs(int(pa[i]) - int(pb[i])))
           + quint64(std::abs(int(pa[i + 1]) - int(pb[i + 1])))
           + quint64(std::abs(int(pa[i + 2]) - int(pb[i + 2])));
    ++px;
  }
#endif
  *sampledPixels = px;
  return sum;
}

/// Counts strong horizontal edges (|dR|+|dG|+|dB| > 24 across 2 px) per row.
/// Blank margins, rules, and flat headers stay near 0; text, icons, and badges
/// score high.
QVector<int> computeRowEdgeCounts(const QImage& img,
                                  int           height,
                                  int           x0,
                                  int           x1) {
  QVector<int> counts(height, 0);
  for (int y = 0; y < height; ++y) {
    const QRgb* row   = reinterpret_cast<const QRgb*>(img.constScanLine(y));
    int         edges = 0;
    for (int x = x0 + 2; x < x1; x += 2) {
      const QRgb a = row[x];
      const QRgb b = row[x - 2];
      if (a == b) { continue; }
      const int d = qAbs(qRed(a) - qRed(b)) + qAbs(qGreen(a) - qGreen(b))
                    + qAbs(qBlue(a) - qBlue(b));
      if (d > kEdgeDeltaThresh) { ++edges; }
    }
    counts[y] = edges;
  }
  return counts;
}

double trimmedMean(QVector<double>& values, double keepRatio) {
  if (values.isEmpty()) { return std::numeric_limits<double>::max(); }
  const int keep = qMax(1, int(values.size() * keepRatio));
  if (keep < values.size()) {
    std::nth_element(values.begin(), values.begin() + keep, values.end());
  }
  double total = 0.0;
  for (int i = 0; i < keep; ++i) { total += values.at(i); }
  return total / double(keep);
}
}  // namespace

// Alignment.
ScrollAlign ScrollStitcher::align(const QImage& prev,
                                  const QImage& next,
                                  int           maxDy) {
  ScrollAlign result;
  if (prev.isNull() || next.isNull() || prev.width() != next.width()) {
    return result;
  }

  const int height = qMin(prev.height(), next.height());
  const int search = qBound(8, maxDy, qMax(8, height - 40));
  const int x0     = int(prev.width() * 0.08);
  const int x1     = int(prev.width() * 0.92);
  const int xSpan  = x1 - x0;
  if (xSpan <= 0) { return result; }
  const double invDenom  = 1.0 / double(xSpan * 3);
  const bool   bothRgb32 = prev.format() == QImage::Format_RGB32
                           && next.format() == QImage::Format_RGB32;

  const QVector<int> prevEdges = computeRowEdgeCounts(prev, height, x0, x1);
  const QVector<int> nextEdges = computeRowEdgeCounts(next, height, x0, x1);
  QVector<int>       prevTexRows;
  QVector<int>       nextTexRows;
  prevTexRows.reserve(height);
  nextTexRows.reserve(height);
  int totalTexturedRows = 0;
  for (int y = 0; y < height; ++y) {
    const bool pt = prevEdges.at(y) >= kTexturedMinEdges;
    const bool nt = nextEdges.at(y) >= kTexturedMinEdges;
    if (pt) { prevTexRows.append(y); }
    if (nt) { nextTexRows.append(y); }
    if (pt || nt) { ++totalTexturedRows; }
  }
  const bool pageHasTexture = totalTexturedRows >= 8;

  auto rowCost = [&](int yPrev, int yNext) -> double {
    quint64 sum = 0;
    if (bothRgb32) {
      const quint8* pa = prev.constScanLine(yPrev) + x0 * 4;
      const quint8* pb = next.constScanLine(yNext) + x0 * 4;
      sum              = rowSadRgb32(pa, pb, xSpan * 4);
    } else {
      const QRgb* a = reinterpret_cast<const QRgb*>(prev.constScanLine(yPrev));
      const QRgb* b = reinterpret_cast<const QRgb*>(next.constScanLine(yNext));
      for (int x = x0; x < x1; ++x) {
        if (a[x] == b[x]) { continue; }
        sum += quint64(qAbs(qRed(a[x]) - qRed(b[x])))
               + quint64(qAbs(qGreen(a[x]) - qGreen(b[x])))
               + quint64(qAbs(qBlue(a[x]) - qBlue(b[x])));
      }
    }
    return double(sum) * invDenom;
  };

  const bool useStridedCoarse = bothRgb32 && xSpan >= 512;
  auto       rowCostCoarse    = [&](int yPrev, int yNext) -> double {
    if (!useStridedCoarse) { return rowCost(yPrev, yNext); }
    const quint8* pa        = prev.constScanLine(yPrev) + x0 * 4;
    const quint8* pb        = next.constScanLine(yNext) + x0 * 4;
    int           sampledPx = 0;
    const quint64 sum       = rowSadRgb32Strided(pa, pb, xSpan * 4, &sampledPx);
    return sampledPx > 0 ? double(sum) / double(sampledPx * 3) : 0.0;
  };

  // Stage 1: coarse 2 px search over [-search, search] using pre-indexed
  // textured anchor rows and an 85% trimmed mean, retaining the top kTopBasins
  // independent local minima.
  result.candidates = (2 * search) / kCoarseStep + 1;
  QVector<int> sampleRows;
  sampleRows.reserve(kAnchorRows * 2);
  QVector<double> rowCosts;
  rowCosts.reserve(kAnchorRows * 2);

  const auto scoreCoarse = [&](int dy, double cutoff) -> double {
    const int y0   = qMax(0, dy);
    const int y1   = qMin(height, height + dy);
    const int span = y1 - y0;
    if (span < 60) { return std::numeric_limits<double>::max(); }
    const int from = y0 + span / 10;
    const int to   = y1 - span / 10;
    if (to <= from) { return std::numeric_limits<double>::max(); }

    sampleRows.clear();
    double     texturePenalty = 0.0;
    const auto pBeg
        = std::lower_bound(prevTexRows.cbegin(), prevTexRows.cend(), from);
    const auto      pEnd   = std::lower_bound(pBeg, prevTexRows.cend(), to);
    const qsizetype pCount = pEnd - pBeg;
    if (pCount >= 4) {
      if (pCount <= kAnchorRows) {
        for (auto it = pBeg; it != pEnd; ++it) { sampleRows.append(*it); }
      } else {
        for (int i = 0; i < kAnchorRows; ++i) {
          sampleRows.append(pBeg[qsizetype(qint64(i) * pCount / kAnchorRows)]);
        }
      }
    } else {
      const auto nBeg = std::lower_bound(nextTexRows.cbegin(),
                                         nextTexRows.cend(),
                                         from - dy);
      const auto nEnd = std::lower_bound(nBeg, nextTexRows.cend(), to - dy);
      const qsizetype nCount = nEnd - nBeg;
      if (nCount >= 4) {
        if (nCount <= kAnchorRows) {
          for (auto it = nBeg; it != nEnd; ++it) {
            sampleRows.append(*it + dy);
          }
        } else {
          for (int i = 0; i < kAnchorRows; ++i) {
            sampleRows.append(nBeg[qsizetype(qint64(i) * nCount / kAnchorRows)]
                              + dy);
          }
        }
      } else {
        if (pageHasTexture) { texturePenalty = 2.5; }
        const int rowStep = qMax(1, (to - from) / kAnchorRows);
        for (int y = from; y < to; y += rowStep) { sampleRows.append(y); }
      }
    }
    const int totalRows = sampleRows.size();
    if (totalRows <= 0) { return std::numeric_limits<double>::max(); }

    const int    keep      = qMax(1, int(totalRows * kTrimRatio));
    const int    drop      = totalRows - keep;
    const bool   useCutoff = cutoff < 1e12 && drop >= 0 && drop <= 16;
    const double cutoffSum = qMax(0.0, cutoff - texturePenalty) * double(keep);
    std::array<double, 16> topDropped{};
    int                    topCount = 0;
    double                 keptSum  = 0.0;

    rowCosts.clear();
    for (int y : std::as_const(sampleRows)) {
      const double cost = rowCostCoarse(y, y - dy);
      rowCosts.append(cost);
      if (useCutoff) {
        if (drop == 0) {
          keptSum += cost;
        } else if (topCount < drop) {
          topDropped[size_t(topCount++)] = cost;
        } else {
          int minIdx = 0;
          for (int k = 1; k < drop; ++k) {
            if (topDropped[size_t(k)] < topDropped[size_t(minIdx)]) {
              minIdx = k;
            }
          }
          if (cost > topDropped[size_t(minIdx)]) {
            keptSum += topDropped[size_t(minIdx)];
            topDropped[size_t(minIdx)] = cost;
          } else {
            keptSum += cost;
          }
        }
        if (keptSum >= cutoffSum) { return std::numeric_limits<double>::max(); }
      }
    }
    return trimmedMean(rowCosts, kTrimRatio) + texturePenalty;
  };

  struct Basin {
    int    dy    = 0;
    double score = std::numeric_limits<double>::max();
  };
  auto basinLess = [](const Basin& a, const Basin& c) {
    if (qAbs(a.score - c.score) > 0.05) { return a.score < c.score; }
    return qAbs(a.dy) < qAbs(c.dy);
  };
  QVector<Basin> basins;
  basins.reserve(kTopBasins + 1);
  auto considerCoarse = [&](int dy) {
    const double cutoff = (basins.size() >= kTopBasins)
                              ? basins.last().score + 0.5
                              : std::numeric_limits<double>::max();
    const double value  = scoreCoarse(dy, cutoff);
    if (value >= 1e12) { return; }
    for (Basin& b : basins) {
      if (qAbs(b.dy - dy) < kBasinGap) {
        if (basinLess({dy, value}, b)) {
          b.dy    = dy;
          b.score = value;
          std::sort(basins.begin(), basins.end(), basinLess);
        }
        return;
      }
    }
    basins.append({dy, value});
    std::sort(basins.begin(), basins.end(), basinLess);
    if (basins.size() > kTopBasins) { basins.resize(kTopBasins); }
  };

  // Expand outward from dy=0 so common small/medium steps tighten the cutoff
  // early.
  considerCoarse(0);
  for (int mag = kCoarseStep; mag <= search; mag += kCoarseStep) {
    considerCoarse(mag);
    considerCoarse(-mag);
  }
  // Check micro-scrolls [-3, 3] directly so 1-3 px steps are not missed by the
  // grid.
  for (int dy = -3; dy <= 3; ++dy) { considerCoarse(dy); }

  // Stage 2: refine the top basins and evaluate dense textured rows.
  // Computing both all-row and textured-row trimmed residuals prevents periodic
  // card lists from falsely matching on blank lines while mismatching
  // text/badges.
  struct DenseEval {
    double rankScore = std::numeric_limits<double>::max();
    double residual  = std::numeric_limits<double>::max();
  };
  QVector<double> allCosts;
  QVector<double> texCosts;
  auto            evaluateDense = [&](int dy) -> DenseEval {
    const int y0   = qMax(0, dy);
    const int y1   = qMin(height, height + dy);
    const int span = y1 - y0;
    if (span < 60) { return {}; }
    const int from = y0 + span / 10;
    const int to   = y1 - span / 10;
    if (to <= from) { return {}; }
    const int step = (to - from > 180) ? 2 : 1;
    allCosts.clear();
    texCosts.clear();
    allCosts.reserve((to - from) / step + 2);
    texCosts.reserve((to - from) / step + 2);
    for (int y = from; y < to; ++y) {
      const bool isTextured
          = qMax(prevEdges.at(y), nextEdges.at(y - dy)) >= kTexturedMinEdges;
      if (!isTextured && ((y - from) % step) != 0) { continue; }
      const double c = rowCost(y, y - dy);
      if (((y - from) % step) == 0) { allCosts.append(c); }
      if (isTextured) { texCosts.append(c); }
    }
    const double allScore   = trimmedMean(allCosts, kTrimRatio);
    const bool   hasTexture = texCosts.size() >= 4;
    const double texScore
        = hasTexture ? trimmedMean(texCosts, kTrimRatio) : allScore;
    const double texturePenalty = (!hasTexture && pageHasTexture) ? 2.5 : 0.0;
    DenseEval    out;
    out.rankScore = (hasTexture ? (0.8 * texScore + 0.2 * allScore) : allScore)
                    + texturePenalty;
    out.residual  = hasTexture ? qMax(allScore, texScore) : allScore;
    return out;
  };

  QVector<int> denseDys;
  denseDys.reserve(basins.size() * (2 * kRefineRadius + 1));
  const double bestCoarseScore = basins.isEmpty()
                                     ? std::numeric_limits<double>::max()
                                     : basins.first().score;
  for (int bi = 0; bi < basins.size(); ++bi) {
    const Basin& b = basins.at(bi);
    // Refine the top 2 basins and close runners-up (within 5.0); evaluate
    // others at center for confidence.
    const int rad
        = (bi < 2 || b.score <= bestCoarseScore + 5.0) ? kRefineRadius : 0;
    const int lo = qMax(-search, b.dy - rad);
    const int hi = qMin(search, b.dy + rad);
    for (int dy = lo; dy <= hi; ++dy) {
      if (!denseDys.contains(dy)) { denseDys.append(dy); }
    }
  }

  double bestRank     = std::numeric_limits<double>::max();
  double secondRank   = std::numeric_limits<double>::max();
  double bestResidual = std::numeric_limits<double>::max();
  int    bestDy       = 0;

  auto recordDense = [&](int dy) {
    const DenseEval ev = evaluateDense(dy);
    // When two candidates tie within 0.05, prefer larger overlap (smaller
    // |dy|).
    const bool clearlyBetter = (ev.rankScore + 0.05 < bestRank);
    const bool tiedPreferLargerOverlap
        = (qAbs(ev.rankScore - bestRank) <= 0.05 && qAbs(dy) < qAbs(bestDy));
    if (clearlyBetter || tiedPreferLargerOverlap) {
      if (qAbs(dy - bestDy) >= kBasinGap) {
        secondRank = qMin(secondRank, bestRank);
      }
      bestRank     = ev.rankScore;
      bestResidual = ev.residual;
      bestDy       = dy;
    } else if (qAbs(dy - bestDy) >= kBasinGap && ev.rankScore < secondRank) {
      secondRank = ev.rankScore;
    }
  };

  for (int dy : std::as_const(denseDys)) { recordDense(dy); }

  // Stage 3 fallback: if residual remains high (e.g. thin 1 px strokes
  // decorrelating at +/-1 px), sweep all remaining odd offsets to prevent
  // missed alignments.
  if (bestResidual > kFallbackResidual) {
    QVector<Basin> extraBasins;
    extraBasins.reserve(kTopBasins + 1);
    const double ceiling = bestRank + 0.5;
    for (int dy = -search + 1; dy <= search; dy += kCoarseStep) {
      if (denseDys.contains(dy)) { continue; }
      const double cutoff = (extraBasins.size() >= kTopBasins)
                                ? qMin(ceiling, extraBasins.last().score + 0.5)
                                : ceiling;
      const double value  = scoreCoarse(dy, cutoff);
      if (value >= 1e12) { continue; }
      bool merged = false;
      for (Basin& b : extraBasins) {
        if (qAbs(b.dy - dy) < kBasinGap) {
          if (basinLess({dy, value}, b)) {
            b.dy    = dy;
            b.score = value;
            std::sort(extraBasins.begin(), extraBasins.end(), basinLess);
          }
          merged = true;
          break;
        }
      }
      if (!merged) {
        extraBasins.append({dy, value});
        std::sort(extraBasins.begin(), extraBasins.end(), basinLess);
        if (extraBasins.size() > kTopBasins) { extraBasins.resize(kTopBasins); }
      }
    }
    for (const Basin& b : std::as_const(extraBasins)) {
      const int lo = qMax(-search, b.dy - 1);
      const int hi = qMin(search, b.dy + 1);
      for (int dy = lo; dy <= hi; ++dy) {
        if (!denseDys.contains(dy)) {
          denseDys.append(dy);
          recordDense(dy);
        }
      }
    }
  }

  result.dy         = bestDy;
  result.residual   = bestResidual;
  result.confidence = (secondRank < 1e12 && secondRank > 1e-6)
                          ? qMax(0.0, (secondRank - bestRank) / secondRank)
                          : 1.0;
  return result;
}

QImage ScrollStitcher::normalizeInput(const QImage& frame) const {
  if (frame.isNull()) { return {}; }
  QImage rgb = frame.convertToFormat(QImage::Format_RGB32);
  if (m_config.direction == Direction::Horizontal) {
    return rgb.transformed(QTransform().rotate(90));
  }
  return rgb;
}

QImage ScrollStitcher::denormalizeOutput(const QImage& verticalImage) const {
  if (verticalImage.isNull()) { return {}; }
  if (m_config.direction == Direction::Horizontal) {
    return verticalImage.transformed(QTransform().rotate(-90));
  }
  return verticalImage;
}

void ScrollStitcher::setManualTrim(int headPx, int tailPx) {
  m_manualHeadTrim = qMax(0, headPx);
  m_manualTailTrim = qMax(0, tailPx);
}

void ScrollStitcher::trimToOffset(int targetOffset) {
  const int clamped = qMax(0, targetOffset);
  while (m_frames.size() > 1 && m_offsets.last() > clamped) {
    m_frames.removeLast();
    m_offsets.removeLast();
  }
  m_totalDy = m_offsets.isEmpty() ? 0 : m_offsets.last();
}

// Accumulation.
void ScrollStitcher::start(const QImage& firstFrame) {
  m_frames.clear();
  m_offsets.clear();
  m_frameCount     = 0;
  m_fixedTop       = 0;
  m_fixedBottom    = 0;
  m_manualHeadTrim = 0;
  m_manualTailTrim = 0;
  m_worstRates.clear();
  m_previousOffset = 0;
  m_totalDy        = 0;
  m_rejected       = 0;
  m_noMovement     = 0;
  m_scrolledBack   = 0;
  m_previous       = normalizeInput(firstFrame);
  m_topConflict = m_bottomConflict = m_previous.height();
  if (m_previous.isNull()) { return; }
  m_frameCount = 1;
  m_worstRates.fill(0.0, m_previous.width());
  m_frames.append(m_previous);
  m_offsets.append(0);
  SS_INFO() << "[scroll] started stitching: firstFrame=" << m_previous.size()
            << " maxDy=" << m_config.maxDy;
}

ScrollStitcher::AbsorbResult ScrollStitcher::absorb(const QImage& frame) {
  AbsorbResult result;
  if (!started()) {
    start(frame);
    result.verdict = started() ? Verdict::Absorbed : Verdict::Rejected;
    return result;
  }
  const QImage next = normalizeInput(frame);
  if (next.isNull() || next.size() != m_previous.size()) {
    ++m_rejected;
    result.verdict = Verdict::Rejected;
    return result;
  }
  if (next == m_previous) {
    ++m_noMovement;
    result.residual = 0;
    return result;
  }

  const ScrollAlign aligned = align(m_previous, next, m_config.maxDy);
  result.dy                 = aligned.dy;
  result.residual           = aligned.residual;

  if (aligned.residual > m_config.rejectResidual) {
    // Skip unaligned frames (smooth-scroll intermediates, animations) without
    // updating m_previous so subsequent frames compare against the last trusted
    // frame.
    ++m_rejected;
    result.verdict = Verdict::Rejected;
    SS_INFO() << "[scroll] rejected frame: residual=" << aligned.residual
              << " dy=" << aligned.dy;
    return result;
  }

  if (aligned.dy < 0) {
    ++m_scrolledBack;
    result.verdict = Verdict::ScrolledBack;
    // Rollbacks move the reference back without appending; trim tail only if
    // reverseAutoTrim is enabled.
    m_previousOffset += aligned.dy;
    m_previous = next;
    if (m_config.reverseAutoTrim) {
      trimToOffset(m_previousOffset);
      if (!m_frames.isEmpty() && m_previousOffset > m_totalDy) {
        appendFrame(next, m_previousOffset);
        m_totalDy = m_previousOffset;
      }
    }
    return result;
  }

  if (aligned.dy == 0 || aligned.dy < m_config.minStep) {
    ++m_noMovement;
    // Accumulate sub-minStep positive motion into the next frame so consecutive
    // 1 px steps are not lost.
    if (aligned.dy == 0) { m_previous = next; }
    return result;
  }

  const int offset = m_previousOffset + aligned.dy;
  if (offset <= m_totalDy) {
    // Still inside the already-stitched range after a rollback; advance
    // reference without duplicating.
    m_previousOffset = offset;
    m_previous       = next;
    ++m_noMovement;
    return result;
  }
  if (qint64(offset) + next.height() > m_config.maxHeight) {
    result.verdict = Verdict::TooTall;
    return result;
  }

  result.verdict      = Verdict::Absorbed;
  result.absorbedRows = offset - m_totalDy;
  appendFrame(next, offset);
  m_previousOffset = m_totalDy = offset;
  m_previous                   = next;
  SS_INFO() << "[scroll] absorbed frame: dy=" << aligned.dy
            << " residual=" << aligned.residual << " totalDy=" << m_totalDy
            << " frames=" << m_frameCount;
  return result;
}

void ScrollStitcher::appendFrame(const QImage& next, int offset) {
  // Fixed bands can only shrink as the intersection across frames; compute
  // per-pair column stats once.
  const int   limit = next.height() / 3;
  const auto& first = m_frames.constFirst();
  m_fixedTop        = firstDifferentRow(first,
                                        next,
                                        m_frameCount == 1 ? limit : m_fixedTop,
                                        false,
                                        0);
  m_fixedBottom = firstDifferentRow(first,
                                    next,
                                    m_frameCount == 1 ? limit : m_fixedBottom,
                                    true,
                                    0);
  const int dy  = offset - m_totalDy;
  // A true stationary bar breaks shifted alignment; identical rows after
  // shifting may just be blank space. Keep candidate bounds until later frames
  // provide evidence, ignoring prior conflicts outside the shrunk bound.
  const auto& last = m_frames.constLast();
  m_topConflict    = firstDifferentRow(last,
                                       next,
                                       qMin(m_topConflict, m_fixedTop),
                                       false,
                                       dy);
  m_bottomConflict = firstDifferentRow(last,
                                       next,
                                       qMin(m_bottomConflict, m_fixedBottom),
                                       true,
                                       dy);
  const auto rates = columnMismatchRates(last, next, dy);
  for (int x = 0; x < rates.size(); ++x) {
    m_worstRates[x] = qMax(m_worstRates.at(x), rates.at(x));
  }
  ++m_frameCount;

  // For the last two frames A and B: if A still reaches the new frame and A->B
  // is smaller than the header band, replace B in place to avoid retaining
  // redundant headers on tiny steps.
  const int anchor = m_frames.size() - 2;
  if (anchor >= 0) {
    const int step    = m_totalDy - m_offsets.at(anchor);
    const int visible = next.height() - m_fixedTop - m_fixedBottom;
    if (step < m_fixedTop && step + dy <= visible) {
      m_frames.last()  = next;
      m_offsets.last() = offset;
      return;
    }

    // B covers the tail of A; retain A's header prefix in case the fixed band
    // shrinks or cropping is disabled.
    const int rows = step + m_fixedTop;
    if (anchor > 0 && rows < next.height()) {
      const QImage prefix = m_frames.at(anchor).copy(0, 0, next.width(), rows);
      if (!prefix.isNull()) { m_frames[anchor] = prefix; }
    }
  }
  m_frames.append(next);
  m_offsets.append(offset);
}

int ScrollStitcher::height() const {
  return started() ? m_totalDy + m_frames.constLast().height() : 0;
}

qint64 ScrollStitcher::retainedImageBytes() const {
  qint64 bytes            = 0;
  bool   includesPrevious = false;
  for (const auto& frame : m_frames) {
    bytes += frame.sizeInBytes();
    includesPrevious |= frame.constBits() == m_previous.constBits();
  }
  return includesPrevious ? bytes : bytes + m_previous.sizeInBytes();
}

// Fixed-band and scrollbar-column detection.
int ScrollStitcher::firstDifferentRow(const QImage& reference,
                                      const QImage& next,
                                      int           limit,
                                      bool          bottom,
                                      int           dy) {
  const int allowed = int(reference.width() * kBandMismatchRatio);
  // Inspect the middle 80% of columns to avoid edge scrollbars.
  const int xFrom = int(reference.width() * 0.1);
  const int xTo   = int(reference.width() * 0.9);
  for (int k = 0; k < limit && k + dy < reference.height(); ++k) {
    const int   y = bottom ? reference.height() - 1 - k : k;
    const auto* a = reinterpret_cast<const QRgb*>(
        reference.constScanLine(bottom ? y : y + dy));
    const auto* b = reinterpret_cast<const QRgb*>(
        next.constScanLine(bottom ? y - dy : y));
    if (std::memcmp(a + xFrom, b + xFrom, size_t(xTo - xFrom) * sizeof(QRgb))
        == 0) {
      continue;
    }
    int bad = 0;
    for (int x = xFrom; x < xTo; ++x) {
      if (a[x] == b[x]) { continue; }
      const int d = qMax(qMax(qAbs(qRed(a[x]) - qRed(b[x])),
                              qAbs(qGreen(a[x]) - qGreen(b[x]))),
                         qAbs(qBlue(a[x]) - qBlue(b[x])));
      if (d > kBandTolerance && ++bad > allowed) { return k; }
    }
  }
  return limit;
}

QVector<double> ScrollStitcher::columnMismatchRates(const QImage& prev,
                                                    const QImage& next,
                                                    int           dy) const {
  QVector<double> rates(prev.width(), 0.0);
  const int       height = qMin(prev.height(), next.height());
  // Exclude fixed headers/footers before computing column stats; otherwise
  // every column gets inflated mismatch rates and pushes the median above the
  // scrollbar threshold.
  const int bandTop    = fixedTopRows();
  const int bandBottom = fixedBottomRows();
  const int y0         = qMax(bandTop, qMax(0, dy) + bandTop);
  const int y1         = qMin(height - bandBottom, height + dy - bandBottom);
  if (y1 - y0 < 40) { return rates; }
  QVector<int> bad(prev.width(), 0);
  int          rows     = 0;
  const int    width    = prev.width();
  const size_t rowBytes = size_t(width) * sizeof(QRgb);
  for (int y = y0; y < y1; y += 4) {
    const QRgb* a = reinterpret_cast<const QRgb*>(prev.constScanLine(y));
    const QRgb* b = reinterpret_cast<const QRgb*>(next.constScanLine(y - dy));
    ++rows;
    if (std::memcmp(a, b, rowBytes) == 0) { continue; }
    for (int x = 0; x < width; ++x) {
      if (a[x] == b[x]) { continue; }
      const int d = qMax(qMax(qAbs(qRed(a[x]) - qRed(b[x])),
                              qAbs(qGreen(a[x]) - qGreen(b[x]))),
                         qAbs(qBlue(a[x]) - qBlue(b[x])));
      if (d > kBandTolerance) { ++bad[x]; }
    }
  }
  if (rows == 0) { return rates; }
  for (int x = 0; x < prev.width(); ++x) {
    rates[x] = double(bad.at(x)) / double(rows);
  }
  return rates;
}

QPair<int, int> ScrollStitcher::detectEdgeColumns() const {
  QPair<int, int> crop(0, 0);  // left, right
  if (m_frames.size() < 2) { return crop; }
  // Compare adjacent overlap mismatch rates: content columns align closely
  // while a moving scrollbar column spikes. Crop only contiguous edge columns
  // up to maxEdgeCrop.
  const auto&     worst  = m_worstRates;
  QVector<double> sorted = worst;
  std::sort(sorted.begin(), sorted.end());
  const double median = sorted.isEmpty() ? 0.0 : sorted.at(sorted.size() / 2);
  const double threshold = qMax(kColumnUnstable, kColumnBaseline * median);
  const int    width     = worst.size();
  const int    maxCrop   = qMax(0, m_config.maxEdgeCrop);
  for (int k = 1; k <= qMin(maxCrop, width); ++k) {
    if (worst.at(k - 1) >= threshold) {
      crop.first = k;
    } else {
      break;
    }
  }
  for (int k = 1; k <= qMin(maxCrop, width); ++k) {
    if (worst.at(width - k) >= threshold) {
      crop.second = k;
    } else {
      break;
    }
  }
  if (qEnvironmentVariableIsSet("PINPIX_SCROLL_DEBUG")) {
    double maxRate = 0;
    int    maxX    = -1;
    for (int x = 0; x < worst.size(); ++x) {
      if (worst.at(x) > maxRate) {
        maxRate = worst.at(x);
        maxX    = x;
      }
    }
    qWarning(
        "[scroll] column mismatch rates: max=%.3f @x=%d median=%.3f "
        "threshold=%.3f crop=%d/%d",
        maxRate,
        maxX,
        median,
        threshold,
        crop.first,
        crop.second);
  }
  return crop;
}

// Output rendering.
QSize ScrollStitcher::outputSize() const {
  if (m_frames.isEmpty()) { return {}; }
  const int top              = m_config.cropFixedBands ? fixedTopRows() : 0;
  const int bottom           = m_config.cropFixedBands ? fixedBottomRows() : 0;
  const QPair<int, int> crop = m_config.cropEdgeScrollbar
                                   ? detectEdgeColumns()
                                   : QPair<int, int>(0, 0);
  const int width   = m_frames.constFirst().width() - crop.first - crop.second;
  const int visible = m_frames.constFirst().height() - top - bottom;
  if (width <= 0 || visible <= 0) { return {}; }
  const int fullHeight = m_totalDy + visible;
  const int headTrim   = qBound(0, m_manualHeadTrim, qMax(0, fullHeight - 1));
  const int tailTrim
      = qBound(0, m_manualTailTrim, qMax(0, fullHeight - headTrim - 1));
  const int outHeight = fullHeight - headTrim - tailTrim;
  if (outHeight <= 0) { return {}; }
  return m_config.direction == Direction::Horizontal ? QSize(outHeight, width)
                                                     : QSize(width, outHeight);
}

QImage ScrollStitcher::image() const {
  if (m_frames.isEmpty()) { return QImage(); }
  const int top              = m_config.cropFixedBands ? fixedTopRows() : 0;
  const int bottom           = m_config.cropFixedBands ? fixedBottomRows() : 0;
  const QPair<int, int> crop = m_config.cropEdgeScrollbar
                                   ? detectEdgeColumns()
                                   : QPair<int, int>(0, 0);

  const int width   = m_frames.constFirst().width() - crop.first - crop.second;
  const int visible = m_frames.constFirst().height() - top - bottom;
  if (width <= 0 || visible <= 0) { return {}; }
  const int fullHeight = m_totalDy + visible;
  const int headTrim   = qBound(0, m_manualHeadTrim, qMax(0, fullHeight - 1));
  const int tailTrim
      = qBound(0, m_manualTailTrim, qMax(0, fullHeight - headTrim - 1));
  const int outHeight = fullHeight - headTrim - tailTrim;
  if (outHeight <= 0) { return {}; }
  // QImage supports >32767 rows (only QPainter coordinates cap at 32767);
  // memcpy rows directly within the memory budget so copy, save, history, and
  // editor export retain full height.
  constexpr qint64 kMaxImageBytes = 512LL * 1024 * 1024;
  const int        maxRowsByMemory
      = qMax(1, int(kMaxImageBytes / (qint64(width) * qint64(sizeof(QRgb)))));
  const int safeHeight = qMin(outHeight, maxRowsByMemory);
  QImage    result(width, safeHeight, QImage::Format_RGB32);
  if (result.isNull()) { return {}; }
  // Write each output row once in source pixel coordinates, independent of DPR
  // or row padding.
  for (int i = 0; i < m_frames.size(); ++i) {
    const QImage& frame  = m_frames.at(i);
    const int     offset = m_offsets.at(i);
    const int     end    = m_offsets.value(i + 1, fullHeight);
    const int     rows   = qMin(visible, end - offset);
    Q_ASSERT(top + rows <= frame.height());
    for (int y = 0; y < rows; ++y) {
      const int dstY = offset + y - headTrim;
      if (dstY < 0 || dstY >= safeHeight) { continue; }
      const auto* src
          = reinterpret_cast<const QRgb*>(frame.constScanLine(top + y));
      std::memcpy(result.scanLine(dstY),
                  src + crop.first,
                  size_t(width) * sizeof(QRgb));
    }
    // Preserve black gap when a single scroll step exceeds the cropped content
    // height.
    for (int y = offset + rows; y < end; ++y) {
      const int dstY = y - headTrim;
      if (dstY >= 0 && dstY < safeHeight) {
        std::fill_n(reinterpret_cast<QRgb*>(result.scanLine(dstY)),
                    width,
                    qRgb(0, 0, 0));
      }
    }
  }
  return denormalizeOutput(result);
}

QImage ScrollStitcher::previewThumbnail(int maxWidth, int maxHeight) const {
  if (m_frames.isEmpty()) { return {}; }
  const int top              = m_config.cropFixedBands ? fixedTopRows() : 0;
  const int bottom           = m_config.cropFixedBands ? fixedBottomRows() : 0;
  const QPair<int, int> crop = m_config.cropEdgeScrollbar
                                   ? detectEdgeColumns()
                                   : QPair<int, int>(0, 0);
  const int srcW    = m_frames.constFirst().width() - crop.first - crop.second;
  const int visible = m_frames.constFirst().height() - top - bottom;
  const int fullH   = m_totalDy + visible;
  if (srcW <= 0 || visible <= 0 || fullH <= 0) { return {}; }

  // Render directly into a downsampled thumbnail to avoid allocating a
  // full-size image every frame.
  const bool horiz = m_config.direction == Direction::Horizontal;
  const int  targetW
      = horiz ? qBound(32, maxHeight, 360) : qBound(32, maxWidth, 240);
  const int targetH
      = horiz ? qBound(32, maxWidth, 240) : qBound(48, maxHeight, 480);
  const double scale
      = qMin(double(targetW) / double(srcW), double(targetH) / double(fullH));
  const int outW = qMax(16, qRound(srcW * scale));
  const int outH = qMax(16, qRound(fullH * scale));
  QImage    thumb(outW, outH, QImage::Format_ARGB32_Premultiplied);
  thumb.fill(QColor(24, 26, 30));
  QPainter p(&thumb);
  p.setRenderHint(QPainter::SmoothPixmapTransform, true);
  for (int i = 0; i < m_frames.size(); ++i) {
    const QImage& frame  = m_frames.at(i);
    const int     offset = m_offsets.at(i);
    const int     end    = m_offsets.value(i + 1, fullH);
    const int     rows   = qMin(visible, end - offset);
    if (rows <= 0) { continue; }
    const QRect  srcRect(crop.first, top, srcW, rows);
    const QRectF dstRect(0, offset * scale, outW, qMax(1.0, rows * scale));
    p.drawImage(dstRect, frame, srcRect);
  }
  // Highlight the most recently absorbed frame.
  const int    lastOffset = m_offsets.last();
  const QRectF activeRect(0.5,
                          lastOffset * scale,
                          outW - 1.0,
                          qMax(4.0, visible * scale));
  p.setPen(QPen(QColor(61, 174, 255), 2));
  p.setBrush(QColor(61, 174, 255, 36));
  p.drawRect(activeRect);
  p.end();
  return denormalizeOutput(thumb);
}

QVector<QImage> ScrollStitcher::exportTiledChunks(int maxTileLength) const {
  QVector<QImage> chunks;
  if (m_frames.isEmpty()) { return chunks; }
  const int tileLen          = qBound(256, maxTileLength, 32000);
  const int top              = m_config.cropFixedBands ? fixedTopRows() : 0;
  const int bottom           = m_config.cropFixedBands ? fixedBottomRows() : 0;
  const QPair<int, int> crop = m_config.cropEdgeScrollbar
                                   ? detectEdgeColumns()
                                   : QPair<int, int>(0, 0);
  const int width   = m_frames.constFirst().width() - crop.first - crop.second;
  const int visible = m_frames.constFirst().height() - top - bottom;
  const int fullHeight = m_totalDy + visible;
  const int headTrim   = qBound(0, m_manualHeadTrim, qMax(0, fullHeight - 1));
  const int tailTrim
      = qBound(0, m_manualTailTrim, qMax(0, fullHeight - headTrim - 1));
  const int totalOut = fullHeight - headTrim - tailTrim;
  if (width <= 0 || visible <= 0 || totalOut <= 0) { return chunks; }

  for (int startRow = 0; startRow < totalOut; startRow += tileLen) {
    const int h = qMin(tileLen, totalOut - startRow);
    QImage    chunk(width, h, QImage::Format_RGB32);
    chunk.fill(Qt::black);
    for (int i = 0; i < m_frames.size(); ++i) {
      const QImage& frame    = m_frames.at(i);
      const int     offset   = m_offsets.at(i);
      const int     end      = m_offsets.value(i + 1, fullHeight);
      const int     rows     = qMin(visible, end - offset);
      const int     segStart = offset - headTrim;
      const int     segEnd   = segStart + rows;
      const int     y0       = qMax(startRow, segStart);
      const int     y1       = qMin(startRow + h, segEnd);
      for (int gy = y0; gy < y1; ++gy) {
        const int   frameY = top + (gy - segStart);
        const auto* src
            = reinterpret_cast<const QRgb*>(frame.constScanLine(frameY));
        std::memcpy(chunk.scanLine(gy - startRow),
                    src + crop.first,
                    size_t(width) * sizeof(QRgb));
      }
    }
    chunks.append(denormalizeOutput(chunk));
  }
  return chunks;
}

namespace {

#ifdef PINPIX_HAVE_ZLIB
bool writePngChunk(QIODevice&   out,
                   const char   type[4],
                   const uchar* data,
                   quint32      len) {
  uchar header[8];
  qToBigEndian<quint32>(len, header);
  std::memcpy(header + 4, type, 4);
  if (out.write(reinterpret_cast<const char*>(header), 8) != 8) {
    return false;
  }
  if (len > 0
      && out.write(reinterpret_cast<const char*>(data), qint64(len))
             != qint64(len)) {
    return false;
  }
  uLong crc = ::crc32(0L, Z_NULL, 0);
  crc       = ::crc32(crc, reinterpret_cast<const Bytef*>(type), 4);
  if (len > 0) {
    crc = ::crc32(crc, reinterpret_cast<const Bytef*>(data), len);
  }
  uchar crcBuf[4];
  qToBigEndian<quint32>(quint32(crc), crcBuf);
  return out.write(reinterpret_cast<const char*>(crcBuf), 4) == 4;
}

/// Streaming lossless 24-bit RGB PNG encoder: no 32767 px limit, no temp files,
/// constant memory.
bool writeVerticalLongPng(QIODevice&             out,
                          const QVector<QImage>& frames,
                          const QVector<int>&    offsets,
                          int                    totalDy,
                          int                    top,
                          int                    visible,
                          int                    cropLeft,
                          int                    width,
                          int                    headTrim,
                          int                    totalOut,
                          QString*               error) {
  static constexpr uchar kSig[8]{0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
  if (out.write(reinterpret_cast<const char*>(kSig), 8) != 8) {
    if (error) { *error = i18n::tr("Failed to write PNG signature"); }
    return false;
  }

  uchar ihdr[13]{};
  qToBigEndian<quint32>(quint32(width), ihdr);
  qToBigEndian<quint32>(quint32(totalOut), ihdr + 4);
  ihdr[8]  = 8;  // 8-bit depth
  ihdr[9]  = 2;  // RGB truecolour
  ihdr[10] = 0;
  ihdr[11] = 0;
  ihdr[12] = 0;
  if (!writePngChunk(out, "IHDR", ihdr, 13)) {
    if (error) { *error = i18n::tr("Failed to write PNG IHDR chunk"); }
    return false;
  }

  z_stream zs{};
  if (::deflateInit(&zs, 6) != Z_OK) {
    if (error) { *error = i18n::tr("Failed to initialize zlib deflate"); }
    return false;
  }
  struct ZGuard {
    z_stream* s;
    ~ZGuard() { ::deflateEnd(s); }
  } guard{&zs};

  std::vector<uchar> rowBuf(size_t(1 + width * 3), 0);
  std::vector<uchar> compBuf(65536);

  auto pump = [&](const uchar* inData, size_t inLen, int flushMode) -> bool {
    zs.next_in  = const_cast<Bytef*>(reinterpret_cast<const Bytef*>(inData));
    zs.avail_in = uInt(inLen);
    while (zs.avail_in > 0 || flushMode == Z_FINISH) {
      zs.next_out   = reinterpret_cast<Bytef*>(compBuf.data());
      zs.avail_out  = uInt(compBuf.size());
      const int ret = ::deflate(&zs, flushMode);
      if (ret == Z_STREAM_ERROR) {
        if (error) { *error = i18n::tr("PNG deflate stream error"); }
        return false;
      }
      const quint32 produced = quint32(compBuf.size() - zs.avail_out);
      if (produced > 0
          && !writePngChunk(out, "IDAT", compBuf.data(), produced)) {
        if (error) { *error = i18n::tr("Failed to write PNG IDAT chunk"); }
        return false;
      }
      if (flushMode == Z_FINISH && ret == Z_STREAM_END) { break; }
      if (flushMode == Z_NO_FLUSH && zs.avail_in == 0) { break; }
    }
    return true;
  };

  const int fullHeight  = totalDy + visible;
  int       emittedRows = 0;
  for (int i = 0; i < frames.size() && emittedRows < totalOut; ++i) {
    const QImage& frame  = frames.at(i);
    const int     offset = offsets.at(i);
    const int     end    = offsets.value(i + 1, fullHeight);
    const int     rows   = qMin(visible, end - offset);
    for (int y = 0; y < rows && emittedRows < totalOut; ++y) {
      const int dstY = offset + y - headTrim;
      if (dstY < 0 || dstY >= totalOut) { continue; }
      rowBuf[0] = 0;  // PNG Filter: None
      const auto* src
          = reinterpret_cast<const QRgb*>(frame.constScanLine(top + y))
            + cropLeft;
      uchar* dst = rowBuf.data() + 1;
      for (int x = 0; x < width; ++x) {
        const QRgb px = src[x];
        dst[0]        = uchar(qRed(px));
        dst[1]        = uchar(qGreen(px));
        dst[2]        = uchar(qBlue(px));
        dst += 3;
      }
      ++emittedRows;
      const int flush = (emittedRows == totalOut) ? Z_FINISH : Z_NO_FLUSH;
      if (!pump(rowBuf.data(), rowBuf.size(), flush)) { return false; }
    }
    for (int gy = offset + rows; gy < end && emittedRows < totalOut; ++gy) {
      const int dstY = gy - headTrim;
      if (dstY < 0 || dstY >= totalOut) { continue; }
      std::fill(rowBuf.begin(), rowBuf.end(), uchar(0));
      ++emittedRows;
      const int flush = (emittedRows == totalOut) ? Z_FINISH : Z_NO_FLUSH;
      if (!pump(rowBuf.data(), rowBuf.size(), flush)) { return false; }
    }
  }
  if (emittedRows < totalOut) {
    if (error) {
      *error = i18n::tr("Incomplete row data for ultra-long image");
    }
    return false;
  }
  if (!writePngChunk(out, "IEND", nullptr, 0)) {
    if (error) { *error = i18n::tr("Failed to write PNG IEND chunk"); }
    return false;
  }
  return true;
}
#endif

}  // namespace

bool ScrollStitcher::encodeLongPng(QByteArray* outBytes, QString* error) const {
  if (!outBytes) { return false; }
  outBytes->clear();
  if (m_frames.isEmpty()) {
    if (error) { *error = i18n::tr("No scrolling capture content to save"); }
    return false;
  }
  const QSize sz = outputSize();
  if (sz.isEmpty()) {
    if (error) { *error = i18n::tr("Scrolling capture rendering failed"); }
    return false;
  }
  if (!exceedsQImageLimit()) {
    const QImage img = image();
    if (img.isNull()) {
      if (error) { *error = i18n::tr("Scrolling capture rendering failed"); }
      return false;
    }
    QBuffer buf(outBytes);
    if (!buf.open(QIODevice::WriteOnly) || !img.save(&buf, "PNG")) {
      if (error) { *error = i18n::tr("PNG encoding failed"); }
      return false;
    }
    return true;
  }

#ifdef PINPIX_HAVE_ZLIB
  if (m_config.direction == Direction::Vertical) {
    const int top    = m_config.cropFixedBands ? fixedTopRows() : 0;
    const int bottom = m_config.cropFixedBands ? fixedBottomRows() : 0;
    const QPair<int, int> crop = m_config.cropEdgeScrollbar
                                     ? detectEdgeColumns()
                                     : QPair<int, int>(0, 0);
    const int width = m_frames.constFirst().width() - crop.first - crop.second;
    const int visible    = m_frames.constFirst().height() - top - bottom;
    const int fullHeight = m_totalDy + visible;
    const int headTrim   = qBound(0, m_manualHeadTrim, qMax(0, fullHeight - 1));
    const int tailTrim
        = qBound(0, m_manualTailTrim, qMax(0, fullHeight - headTrim - 1));
    const int totalOut = fullHeight - headTrim - tailTrim;
    QBuffer   buf(outBytes);
    if (!buf.open(QIODevice::WriteOnly)) {
      if (error) { *error = i18n::tr("Failed to allocate PNG memory buffer"); }
      return false;
    }
    return writeVerticalLongPng(buf,
                                m_frames,
                                m_offsets,
                                m_totalDy,
                                top,
                                visible,
                                crop.first,
                                width,
                                headTrim,
                                totalOut,
                                error);
  }
#endif

  // Fall back to temp file + ffmpeg merge for ultra-wide horizontal images or
  // builds without zlib.
  QTemporaryDir tmp;
  if (!tmp.isValid()) {
    if (error) { *error = i18n::tr("Failed to create temporary directory"); }
    return false;
  }
  const QString tmpPng = tmp.filePath(QStringLiteral("long.png"));
  if (!saveLongImage(tmpPng, error)) { return false; }
  QFile f(tmpPng);
  if (!f.open(QIODevice::ReadOnly)) {
    if (error) { *error = i18n::tr("Failed to read ultra-long image"); }
    return false;
  }
  *outBytes = f.readAll();
  return !outBytes->isEmpty();
}

bool ScrollStitcher::saveLongImage(const QString& path, QString* error) const {
  if (m_frames.isEmpty()) {
    if (error) { *error = i18n::tr("No scrolling capture content to save"); }
    return false;
  }
  const QSize fullSz = outputSize();
  if (fullSz.isEmpty()) {
    if (error) { *error = i18n::tr("Scrolling capture rendering failed"); }
    return false;
  }
  if (!exceedsQImageLimit()) {
    return Settings::saveImage(path, image(), error);
  }

  const QString suffix   = QFileInfo(path).suffix().toLower();
  const bool isPngTarget = suffix.isEmpty() || suffix == QLatin1String("png");
#ifdef PINPIX_HAVE_ZLIB
  if (isPngTarget && m_config.direction == Direction::Vertical) {
    const QFileInfo fi(path);
    if (!QDir().mkpath(fi.absolutePath())) {
      if (error) {
        *error = i18n::tr("Failed to create target directory: %1")
                     .arg(fi.absolutePath());
      }
      return false;
    }
    const int top    = m_config.cropFixedBands ? fixedTopRows() : 0;
    const int bottom = m_config.cropFixedBands ? fixedBottomRows() : 0;
    const QPair<int, int> crop = m_config.cropEdgeScrollbar
                                     ? detectEdgeColumns()
                                     : QPair<int, int>(0, 0);
    const int width = m_frames.constFirst().width() - crop.first - crop.second;
    const int visible    = m_frames.constFirst().height() - top - bottom;
    const int fullHeight = m_totalDy + visible;
    const int headTrim   = qBound(0, m_manualHeadTrim, qMax(0, fullHeight - 1));
    const int tailTrim
        = qBound(0, m_manualTailTrim, qMax(0, fullHeight - headTrim - 1));
    const int totalOut = fullHeight - headTrim - tailTrim;

    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
      if (error) {
        *error = i18n::tr("Failed to write file %1: %2")
                     .arg(path, out.errorString());
      }
      return false;
    }
    if (!writeVerticalLongPng(out,
                              m_frames,
                              m_offsets,
                              m_totalDy,
                              top,
                              visible,
                              crop.first,
                              width,
                              headTrim,
                              totalOut,
                              error)) {
      out.cancelWriting();
      return false;
    }
    if (!out.commit()) {
      if (error) {
        *error = i18n::tr("Failed to commit file %1: %2")
                     .arg(path, out.errorString());
      }
      return false;
    }
    return true;
  }
#else
  Q_UNUSED(isPngTarget)
#endif

  const auto chunks = exportTiledChunks(16000);
  if (chunks.isEmpty()) {
    if (error) { *error = i18n::tr("Scrolling capture rendering failed"); }
    return false;
  }
  if (chunks.size() == 1) {
    return Settings::saveImage(path, chunks.first(), error);
  }

  // Non-PNG or ultra-wide (>32767 px) images: write tiled chunks and merge
  // losslessly with ffmpeg.
  if (!GifEncoder::ffmpegAvailable()) {
    if (error) {
      *error = i18n::tr("Merging ultra-tall images requires system ffmpeg");
    }
    return false;
  }
  QTemporaryDir tmp;
  if (!tmp.isValid()) {
    if (error) { *error = i18n::tr("Failed to create temporary directory"); }
    return false;
  }
  QStringList args{QStringLiteral("-hide_banner"),
                   QStringLiteral("-loglevel"),
                   QStringLiteral("error")};
  for (int i = 0; i < chunks.size(); ++i) {
    const QString p = tmp.filePath(QStringLiteral("chunk_%1.png").arg(i));
    if (!chunks.at(i).save(p, "PNG")) {
      if (error) { *error = i18n::tr("Failed to write temporary chunk"); }
      return false;
    }
    args << QStringLiteral("-i") << p;
  }
  const QString stackFilter
      = m_config.direction == Direction::Horizontal
            ? QStringLiteral("hstack=inputs=%1").arg(chunks.size())
            : QStringLiteral("vstack=inputs=%1").arg(chunks.size());
  args << QStringLiteral("-filter_complex") << stackFilter
       << QStringLiteral("-y") << path;
  QProcess proc;
  proc.start(GifEncoder::ffmpegPath(), args);
  if (!proc.waitForFinished(120000) || proc.exitStatus() != QProcess::NormalExit
      || proc.exitCode() != 0) {
    if (error) {
      *error = i18n::tr("Failed to merge ultra-tall image: %1")
                   .arg(QString::fromLocal8Bit(proc.readAllStandardError())
                            .trimmed());
    }
    return false;
  }
  return true;
}

QString ScrollStitcher::report() const {
  const QPair<int, int> crop = edgeCropColumns();
  return i18n::tr(
             "Frames=%1 Offset=%2 RawH=%3 Header=%4 Footer=%5 CropLR=%6/%7 "
             "Rejected=%8 Unscrolled=%9 Rollback=%10")
      .arg(m_frameCount)
      .arg(m_totalDy)
      .arg(height())
      .arg(fixedTopRows())
      .arg(fixedBottomRows())
      .arg(crop.first)
      .arg(crop.second)
      .arg(m_rejected)
      .arg(m_noMovement)
      .arg(m_scrolledBack);
}

}  // namespace pinpix
