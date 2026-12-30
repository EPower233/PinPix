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
// Ignore isolated differences in a fixed row. Cap the allowance on wide
// monitors so even a short line number can end a band.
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

// A flat overlap or a single small cursor on an empty page cannot establish
// scroll distance. Look for separated vertical changes without discarding
// low-contrast or one-pixel detail in genuine exact matches.
bool spansContent(const QImage& image, int from, int to) {
  const size_t bytes   = size_t(image.width()) * sizeof(QRgb);
  const auto   changed = [&](int y) {
    return std::memcmp(image.constScanLine(y - 1),
                       image.constScanLine(y),
                       bytes)
           != 0;
  };
  int first = from + 1;
  while (first < to && !changed(first)) { ++first; }
  for (int y = to - 1; y >= first + 20; --y) {
    if (changed(y)) { return true; }
  }
  return false;
}

// A pointer can obscure a few rows, but it cannot change the digits in
// several different cards. Count *separated* lines with contradictory
// strokes, not a percentage of all the (mostly blank) pixels. The same test
// is required when matching a new frame against compacted canvas strips.
class StrokeCheck {
public:
  // A short overlap may contain just one identifying line. Trimming out
  // its digits can turn a jump past the viewport into a reverse scroll.
  explicit StrokeCheck(int rows, int displacement = 0)
      : m_spacing(qBound(20, rows / 8, 32)),
        m_limit(rows < 170 ? 2 : 3),
        m_strictBody(rows < 96 && displacement > rows) {}

  bool agrees(const QRgb* a, const QRgb* b, int width, int y) {
    if ((y - m_body.last < m_spacing && y - m_sides.last < m_spacing)
        || std::memcmp(a, b, size_t(width) * sizeof(QRgb)) == 0) {
      return true;
    }
    const int inset = qMin(128, width / 8);
    int       body  = 0;
    int       sides = 0;
    for (int x = 1; x < width; ++x) {
      if (a[x] == b[x] && a[x - 1] == b[x - 1]) { continue; }
      const int ga   = qGray(a[x]) - qGray(a[x - 1]);
      const int gb   = qGray(b[x]) - qGray(b[x - 1]);
      const int diff = qAbs(ga - gb);
      // A tint changes contrast without removing or reversing the stroke.
      if (diff < 32 || 2 * diff <= qMax(qAbs(ga), qAbs(gb))) { continue; }
      if (x >= inset && x < width - inset) {
        ++body;
      } else {
        ++sides;
      }
      if (body >= 2 && sides >= 4) { break; }
    }
    // A moving corner badge and a cursor over the text are independent.
    // Do not combine them into two contradictory lines of the same label.
    // A flat scrollbar contributes at most one transition per edge.
    return (body < 2 || (!m_strictBody && count(m_body, y)))
           && (sides < 4 || count(m_sides, y));
  }

private:
  struct Region {
    int last          = -32;
    int disagreements = 0;
  };
  bool count(Region& region, int y) const {
    if (y - region.last < m_spacing) { return true; }
    region.last = y;
    return ++region.disagreements < m_limit;
  }
  int    m_spacing;
  int    m_limit;
  bool   m_strictBody;
  Region m_body, m_sides;
};
}  // namespace

// Alignment.
ScrollAlign ScrollStitcher::align(const QImage& prev,
                                  const QImage& next,
                                  int           maxDy) {
  ScrollAlign result;
  if (prev.isNull() || next.isNull() || prev.width() != next.width()) {
    return result;
  }

  // align() is also a public entry point. SSE and QRgb accesses require four
  // bytes per pixel even if the caller supplies RGB888 or a grayscale image.
  if (prev.format() != QImage::Format_RGB32
      || next.format() != QImage::Format_RGB32) {
    return align(prev.convertToFormat(QImage::Format_RGB32),
                 next.convertToFormat(QImage::Format_RGB32),
                 maxDy);
  }
  const int height = qMin(prev.height(), next.height());
  const int search = qBound(8, maxDy, qMax(8, height - 40));
  const int x0     = int(prev.width() * 0.08);
  const int x1     = int(prev.width() * 0.92);
  const int xSpan  = x1 - x0;
  if (xSpan <= 0) { return result; }
  const double invDenom = 1.0 / double(xSpan * 3);
  // A distinctive row near a viewport edge may have scrolled out of view.
  // Its only remaining copy could be a different period of the same pattern.
  // Check all integer shifts (including odd and reverse shifts) against the
  // full-width overlap. Only byte-identical stationary bands are skipped here,
  // so a faint or narrow line number can still disambiguate two candidates.
  if (prev.height() == next.height()) {
    const size_t bytes    = size_t(prev.width()) * sizeof(QRgb);
    const auto   equalRow = [&](int a, int b) {
      return std::memcmp(prev.constScanLine(a), next.constScanLine(b), bytes)
             == 0;
    };
    QVector<int> changedRows;
    changedRows.reserve(height);
    for (int y = 0; y < height; ++y) {
      if (!equalRow(y, y)) { changedRows.append(y); }
    }
    if (changedRows.isEmpty()) {
      result.residual = 0.0;
      return result;
    }
    const int first = qMin(height / 3, changedRows.first());
    const int last  = qMax(height - height / 3, changedRows.last() + 1);
    int       exact = 0;
    for (int dy = -search; dy <= search; ++dy) {
      if (!dy || height - qAbs(dy) < 60) { continue; }
      const int begin = first + qMax(0, dy);
      const int end   = last + qMin(0, dy);
      if (end - begin < 24) { continue; }
      // Check for motion on both sides of the translation. A pointer entering
      // a white page can change rows in only one of these two intervals.
      const auto lo
          = std::lower_bound(changedRows.cbegin(), changedRows.cend(), begin);
      const auto hi = std::lower_bound(lo, changedRows.cend(), end);
      if (hi - lo < 3) { continue; }
      const auto other = std::lower_bound(changedRows.cbegin(),
                                          changedRows.cend(),
                                          begin - dy);
      if (changedRows.cend() - other < 3 || other[2] >= end - dy) { continue; }
      const int pivot = lo[(hi - lo) / 2];
      if (!equalRow(pivot, pivot - dy) || !equalRow(*lo, *lo - dy)
          || !equalRow(*(hi - 1), *(hi - 1) - dy)) {
        continue;
      }
      int y = begin;
      while (y < end && equalRow(y, y - dy)) { ++y; }
      if (y != end) { continue; }
      if (!spansContent(prev, begin, end)) { continue; }
      ++result.candidates;
      if (exact != 0) {
        result.ambiguous = true;
        result.residual  = 0.0;
        return result;
      }
      exact = dy;
    }
    if (exact != 0) {
      result.dy         = exact;
      result.residual   = 0.0;
      result.confidence = 1.0;
      return result;
    }
  }

  // Stationary chrome must not count as overlap. In particular two white
  // bars on unrelated pages can otherwise match perfectly at a large dy.
  const bool sameSize = prev.height() == next.height();
  const int  top
      = sameSize ? firstDifferentRow(prev, next, height / 3, false) : 0;
  const int bottom
      = sameSize ? firstDifferentRow(prev, next, height / 3, true) : 0;
  const auto body = [&](int dy) {
    const int start  = qMax(0, dy);
    const int end    = height + qMin(0, dy);
    const int margin = (end - start) / 10;
    return QPair<int, int>{start + qMax(top, margin),
                           end - qMax(bottom, margin)};
  };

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
    const quint8* pa = prev.constScanLine(yPrev) + x0 * 4;
    const quint8* pb = next.constScanLine(yNext) + x0 * 4;
    return double(rowSadRgb32(pa, pb, xSpan * 4)) * invDenom;
  };

  const bool useStridedCoarse = xSpan >= 512;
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
    const auto [from, to] = body(dy);
    if (to - from < 24) { return std::numeric_limits<double>::max(); }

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
    if (a.score != c.score) { return a.score < c.score; }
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

  // On repeated chat cards a wrong translation can align the same headings
  // and blank margins. Measure the fraction of *changed* samples explained by
  // the translation. Take evidence across the width, including narrow text
  // columns outside the central SAD window. Bound the cost on 4K monitors.
  const auto motionError = [&](int dy, int from, int to) {
    const int     stride      = qMax(1, (prev.width() + 383) / 384);
    const int     step        = qMax(1, (to - from) / 360);
    int           active      = 0;
    int           missed      = 0;
    int           matchesA    = 0;
    int           matchesB    = 0;
    constexpr int detailStep  = 2;
    int           edgeSamples = 0;
    int           edgeMisses  = 0;
    const auto    changed     = [](QRgb a, QRgb b) {
      return qAbs(qRed(a) - qRed(b)) > 10 || qAbs(qGreen(a) - qGreen(b)) > 10
             || qAbs(qBlue(a) - qBlue(b)) > 10;
    };
    for (int y = from; y < to; y += step) {
      const auto* a = reinterpret_cast<const QRgb*>(prev.constScanLine(y));
      const auto* b = reinterpret_cast<const QRgb*>(next.constScanLine(y - dy));
      const auto* refA = reinterpret_cast<const QRgb*>(next.constScanLine(y));
      const auto* refB
          = reinterpret_cast<const QRgb*>(prev.constScanLine(y - dy));
      for (int x = 0; x < prev.width(); x += stride) {
        const bool movedA = changed(a[x], refA[x]);
        const bool movedB = changed(b[x], refB[x]);
        if (!movedA && !movedB) { continue; }
        ++active;
        if (changed(a[x], b[x])) {
          ++missed;
        } else {
          matchesA += movedA;
          matchesB += movedB;
        }
        if (x + detailStep >= prev.width()) { continue; }
        // A pointer highlight can tint many pixels but leaves the edges
        // of text intact. Different row numbers change edge polarity or
        // remove the stroke. Give these disagreements a separate vote.
        const int gradA = qGray(a[x + detailStep]) - qGray(a[x]);
        const int gradB = qGray(b[x + detailStep]) - qGray(b[x]);
        const int peak  = qMax(qAbs(gradA), qAbs(gradB));
        if (peak >= 30) {
          ++edgeSamples;
          if (qAbs(gradA - gradB) * 2 > peak) { ++edgeMisses; }
        }
      }
    }
    const double mismatch = active >= 12 ? double(missed) / active : 1.0;
    // With enough distinct strokes, downweight color-only changes.
    const double cost
        = edgeSamples >= 48
              ? 4.0 * mismatch + 32.0 * double(edgeMisses) / edgeSamples
              : 16.0 * mismatch;
    // A large flat animated region (e.g. pointer glow) can dominate the
    // changed-pixel count. Independent matching strokes still establish
    // motion, provided the full-width contradiction check also passed.
    const bool strokesAgree = edgeSamples >= 48 && edgeMisses * 5 < edgeSamples;
    const bool supported
        = (matchesA >= 6 && matchesB >= 6 && mismatch <= 0.48) || strokesAgree;
    return QPair<bool, double>{supported, cost};
  };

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
    const auto [from, to] = body(dy);
    if (to - from < 24) { return {}; }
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
    // A few line numbers or badges can distinguish otherwise identical
    // cards. Keep their evidence for ranking even if the robust residual
    // trims those rows. Limit each row's influence on animated pages.
    const auto& evidence  = texCosts.size() >= 4 ? texCosts : allCosts;
    double      untrimmed = 0;
    for (const double v : evidence) { untrimmed += qMin(v, 24.0); }
    untrimmed /= evidence.size();
    const double allScore   = trimmedMean(allCosts, kTrimRatio);
    const bool   hasTexture = texCosts.size() >= 4;
    const double texScore
        = hasTexture ? trimmedMean(texCosts, kTrimRatio) : allScore;
    const double texturePenalty = (!hasTexture && pageHasTexture) ? 2.5 : 0.0;
    DenseEval    out;
    out.rankScore = (hasTexture ? (0.8 * texScore + 0.2 * allScore) : allScore)
                    + texturePenalty + 0.20 * untrimmed;
    out.residual  = hasTexture ? qMax(allScore, texScore) : allScore;
    if (out.residual <= 8.0) {
      // Include dy=0: repeated layouts may look stationary after trimming
      // precisely the rows on which their labels differ.
      const int   checkFrom = dy ? from : 0;
      const int   checkTo   = dy ? to : height;
      StrokeCheck check(checkTo - checkFrom, qAbs(dy));
      for (int y = checkFrom; y < checkTo; ++y) {
        const auto* a = reinterpret_cast<const QRgb*>(prev.constScanLine(y));
        const auto* b
            = reinterpret_cast<const QRgb*>(next.constScanLine(y - dy));
        if (!check.agrees(a, b, prev.width(), y - checkFrom)) { return {}; }
      }
      if (dy) {
        const auto [supported, penalty] = motionError(dy, from, to);
        if (!supported || !spansContent(prev, from, to)
            || !spansContent(next, from - dy, to - dy)) {
          return {};
        }
        out.rankScore += penalty;
      }
    }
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
    // When two candidates tie within numeric precision, prefer larger overlap
    // (smaller |dy|).
    if (ev.rankScore >= 1e12) { return; }
    const bool clearlyBetter = (ev.rankScore + 1e-6 < bestRank);
    const bool tiedPreferLargerOverlap
        = (qAbs(ev.rankScore - bestRank) <= 1e-6 && qAbs(dy) < qAbs(bestDy));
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
    const double ceiling  = bestRank + 0.5;
    const int    firstOdd = -search + (search % 2 == 0 ? 1 : 0);
    for (int dy = firstOdd; dy <= search; dy += kCoarseStep) {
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

  result.dy       = bestDy;
  result.residual = bestResidual;
  // Distinct but equally perfect translations provide no direction. Do not
  // extend the canvas by arbitrarily choosing the smallest movement.
  result.ambiguous  = bestRank < 1e12 && secondRank <= bestRank + 1e-6;
  result.confidence = secondRank >= 1e12 ? 1.0
                      : secondRank <= 1e-6
                          ? 0.0
                          : qMax(0.0, (secondRank - bestRank) / secondRank);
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

// Raw canvas coordinates are independent of any crop chosen at export.
// In particular a blinking icon must not move a seam that was already used.
QVector<ScrollStitcher::Slice> ScrollStitcher::slices(int top,
                                                      int visible) const {
  QVector<Slice> out;
  out.reserve(m_frames.size());
  const int end = top + m_totalDy + visible;
  for (int i = 0; i < m_frames.size(); ++i) {
    const int start = qMax(top, m_starts.at(i));
    const int stop  = qMin(end, m_starts.value(i + 1, end));
    if (start >= stop) { continue; }
    const int origin = i == m_frames.size() - 1 ? m_totalDy : m_starts.at(i);
    const int src    = start - origin;
    if (src < 0 || src + stop - start > m_frames.at(i).height()) { return {}; }
    out.append({&m_frames.at(i), src, start - top, stop - start});
  }
  return out;
}

// Join inside the common body, away from pinned toolbars, sticky headings,
// partially painted rows and the leading/trailing edges of a scrolling view.
int ScrollStitcher::seamRow(int step) const {
  const int h    = m_frames.constFirst().height();
  const int low  = step + fixedTopRows();
  const int high = h - fixedBottomRows();
  return low <= high ? (low + high) / 2 : (step + h) / 2;
}

void ScrollStitcher::setTail(const QImage& next, int offset, int seam) {
  // Only the last viewport is stored in full at this end. As it becomes
  // interior, copy the exact contributed rows, even after a 1 px movement.
  if (m_frames.size() > 1) {
    const int  start = m_starts.last();
    const auto strip = m_frames.constLast().copy(0,
                                                 start - m_totalDy,
                                                 next.width(),
                                                 seam - start);
    m_frames.last()  = strip;
  }
  m_frames.append(next);
  m_starts.append(seam);
  m_totalDy = offset;
}

void ScrollStitcher::trimToOffset(int offset, const QImage& next) {
  if (offset <= 0) {
    m_frames  = {next};
    m_starts  = {0};
    m_totalDy = 0;
    return;
  }
  const int seam = offset + seamRow(0);
  if (seam > m_starts.last()) {
    setTail(next, offset, seam);
    return;
  }
  // The exposed interior strip is already stored starting at its seam.
  // It can be read up to the new cut even when its suffix is no longer used.
  while (m_frames.size() > 1 && m_starts.last() >= seam) {
    m_frames.removeLast();
    m_starts.removeLast();
  }
  m_frames.append(next);
  m_starts.append(seam);
  m_totalDy = offset;
}

// Search the strips already owned by the canvas, including compacted strips.
// This is a recovery path after a failed local alignment, not a second copy of
// the page. A match must be unique and verified at full resolution.
int ScrollStitcher::locateInCanvas(const QImage& next, double* residual) const {
  if (m_config.reverseAutoTrim || m_totalDy <= 0) { return -1; }
  const int top     = fixedTopRows();
  const int visible = next.height() - top - fixedBottomRows();
  const int x0      = next.width() / 10;
  const int span    = next.width() - x0 * 2;
  if (visible < 60 || span < 16) { return -1; }

  // Every pointer refers to a row of the original, unscaled canvas. Ignore the
  // stationary UI and never bridge a gap left by an incomplete overlap.
  QVector<const uchar*> rows(m_totalDy + visible, nullptr);
  const auto            strips = slices(top, visible);
  if (strips.isEmpty()) { return -1; }
  for (const auto& part : strips) {
    for (int y = 0; y < part.rows; ++y) {
      rows[part.dst + y] = part.frame->constScanLine(part.src + y);
    }
  }

  // Prefer rows with detail in different parts of the viewport. Flat space,
  // recurring separators and stationary UI alone cannot establish a match.
  const auto   edges = computeRowEdgeCounts(next, next.height(), x0, x0 + span);
  QVector<int> anchors;
  for (int band = 1; band <= 8; ++band) {
    const int  from = top + visible * band / 10;
    const int  to   = top + visible * (band + 1) / 10;
    const auto peak
        = std::max_element(edges.cbegin() + from, edges.cbegin() + to);
    if (*peak >= kTexturedMinEdges) {
      anchors.append(int(peak - edges.cbegin()) - top);
    }
  }
  if (anchors.size() < 3) { return -1; }
  const double limit = qMin(3.0, m_config.rejectResidual);
  auto         cost  = [&](int start, int y) {
    return double(rowSadRgb32(rows.at(start + y) + x0 * 4,
                              next.constScanLine(top + y) + x0 * 4,
                              span * 4))
           / (span * 3.0);
  };
  int found      = -1;
  int candidates = 0;
  for (int start = 0; start <= m_totalDy; ++start) {
    // Check a single textured row before doing any dense work. Cap the
    // candidate budget on repetitive pages instead of guessing a position.
    if (cost(start, anchors.first()) > limit) { continue; }
    if (++candidates > 32) { return -1; }
    double sum = 0;
    for (const int y : anchors) { sum += cost(start, y); }
    if (sum > limit * anchors.size()) { continue; }
    double total = 0;
    for (int y = 0; y < visible; ++y) {
      total += cost(start, y);
      if (total > limit * visible) { break; }
    }
    const double score = qMax(total / visible, sum / anchors.size());
    if (score > limit) { continue; }
    StrokeCheck check(visible);
    bool        verified = true;
    for (int y = 0; y < visible; ++y) {
      const auto* a = reinterpret_cast<const QRgb*>(rows.at(start + y));
      const auto* b
          = reinterpret_cast<const QRgb*>(next.constScanLine(top + y));
      if (!check.agrees(a, b, next.width(), y)) {
        verified = false;
        break;
      }
    }
    if (!verified) { continue; }
    if (found >= 0) { return -1; }
    found     = start;
    *residual = score;
  }
  return found;
}

// Accumulation.
void ScrollStitcher::start(const QImage& firstFrame) {
  m_frames.clear();
  m_starts.clear();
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
  m_recovered      = 0;
  m_previous       = normalizeInput(firstFrame);
  if (m_previous.isNull()) { return; }
  m_frameCount = 1;
  m_worstRates.fill(0.0, m_previous.width());
  m_frames.append(m_previous);
  m_starts.append(0);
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

  if (aligned.ambiguous || aligned.residual > m_config.rejectResidual) {
    // A fast reversal can leave the local search window. Re-anchor only
    // within known content; a historical match must never add unseen rows.
    double error = 0;
    // A unique match *inside* history cannot resolve a tie against content
    // that could be just outside it. Preserve the trusted viewport on ties.
    const int known = aligned.ambiguous ? -1 : locateInCanvas(next, &error);
    if (known >= 0) {
      result.dy        = known - m_previousOffset;
      result.residual  = error;
      result.verdict   = Verdict::NoMovement;
      m_previous       = next;
      m_previousOffset = known;
      ++m_recovered;
      SS_INFO() << "[scroll] relocated inside captured content: offset="
                << known;
      return result;
    }
    // Skip unaligned frames (smooth-scroll intermediates, animations) without
    // updating m_previous so subsequent frames compare against the last trusted
    // frame.
    ++m_rejected;
    result.verdict = Verdict::Rejected;
    if (m_rejected <= 3 || (m_rejected % 20) == 0) {
      SS_INFO() << "[scroll] rejected frame: residual=" << aligned.residual
                << " dy=" << aligned.dy << " ambiguous=" << aligned.ambiguous
                << " rejected=" << m_rejected;
    }
    return result;
  }

  const int offset = m_previousOffset + aligned.dy;
  if (offset < 0 && !m_config.reverseAutoTrim) {
    // The origin is the current upper (or left) edge, not the first shot.
    // Rebase all strip offsets so the exporters can read them in page order.
    if (-offset < m_config.minStep) {
      ++m_noMovement;
      return result;
    }
    if (qint64(height()) - offset > m_config.maxHeight) {
      result.verdict = Verdict::TooTall;
      return result;
    }
    result.verdict      = Verdict::Absorbed;
    result.absorbedRows = -offset;
    prependFrame(next, -offset);
    m_previousOffset = 0;
    m_previous       = next;
    SS_INFO() << "[scroll] prepended rows=" << -offset
              << " totalDy=" << m_totalDy;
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
      m_previousOffset = qMax(0, m_previousOffset);
      trimToOffset(m_previousOffset, next);
    }
    return result;
  }

  if (aligned.dy == 0 || aligned.dy < m_config.minStep) {
    ++m_noMovement;
    // A non-identical idle frame is not a new origin. Keep the viewport
    // tied to the saved pixels and accumulate sub-minStep movement.
    return result;
  }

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

namespace {
inline int colorDistance(QRgb a, QRgb b) {
  return qMax(qMax(qAbs(qRed(a) - qRed(b)), qAbs(qGreen(a) - qGreen(b))),
              qAbs(qBlue(a) - qBlue(b)));
}

// Matching rows alone cannot tell a pinned toolbar from repeated content
// or the blank margin before the next note. Only cut on a shared, visible
// boundary. In the absence of one, retain the entire outer band once.
int bandBoundary(const QImage& a,
                 const QImage& b,
                 int           limit,
                 bool          bottom,
                 int           dy) {
  const int w = a.width();
  for (int k = qMin(limit, a.height() - dy); k > 0; --k) {
    const int   y = bottom ? a.height() - k : k;
    const auto* p = reinterpret_cast<const QRgb*>(a.constScanLine(y - 1));
    const auto* q = reinterpret_cast<const QRgb*>(a.constScanLine(y));
    const auto* r = reinterpret_cast<const QRgb*>(b.constScanLine(y - 1));
    const auto* s = reinterpret_cast<const QRgb*>(b.constScanLine(y));
    int         contrasts = 0;
    for (int x = 0; x < w; ++x) {
      if (colorDistance(p[x], q[x]) > kBandTolerance
          && colorDistance(r[x], s[x]) > kBandTolerance) {
        ++contrasts;
      }
    }
    if (contrasts <= w / 2) { continue; }
    // The edge of a recurring card is stationary at an exact multiple
    // of the card pitch. Unlike a pinned bar, its last "fixed" row also
    // matches when translated by the measured scroll step.
    const auto* fixed   = bottom ? q : r;
    const auto* shifted = reinterpret_cast<const QRgb*>(
        bottom ? b.constScanLine(y - dy) : a.constScanLine(y - 1 + dy));
    int conflicts = 0;
    for (int x = 0; x < w; ++x) {
      if (colorDistance(fixed[x], shifted[x]) > kBandTolerance) { ++conflicts; }
    }
    if (conflicts > w / 2) { return k; }
  }
  return 0;
}

// A scrollbar is a narrow, straight track with a solid or nearly solid
// thumb. A pointer passing near an edge, a moving badge, or a textured
// gutter can have the same high mismatch rate but not this shape.
bool isEdgeTrack(const QImage& frame, int columns, bool right) {
  if (columns < 2 || columns >= frame.width() / 3) { return false; }
  const int x         = right ? frame.width() - columns : 0;
  const int neighbor  = right ? x - 1 : columns;
  int       flatRows  = 0;
  int       separated = 0;
  int       changes   = 0;
  QRgb      last      = 0;
  for (int y = 0; y < frame.height(); ++y) {
    const auto* row  = reinterpret_cast<const QRgb*>(frame.constScanLine(y));
    const QRgb  edge = row[x];
    if (y > 0 && colorDistance(edge, last) > kBandTolerance) { ++changes; }
    last      = edge;
    bool flat = true;
    for (int i = 1; i < columns; ++i) {
      if (colorDistance(row[x + i], edge) > kBandTolerance) {
        flat = false;
        break;
      }
    }
    if (!flat) { continue; }
    ++flatRows;
    if (colorDistance(edge, row[neighbor]) > kBandTolerance) { ++separated; }
  }
  return flatRows >= frame.height() * 0.98 && separated > frame.height() / 2
         && changes <= 8;
}
}  // namespace

void ScrollStitcher::observeOverlap(const QImage& earlier,
                                    const QImage& later,
                                    int           dy) {
  // Fixed bands can only shrink as the intersection across frames; compute
  // per-pair column stats once.
  const int limit = earlier.height() / 3;
  m_fixedTop      = firstDifferentRow(earlier,
                                      later,
                                      m_frameCount == 1 ? limit : m_fixedTop,
                                      false);
  m_fixedBottom   = firstDifferentRow(earlier,
                                      later,
                                      m_frameCount == 1 ? limit : m_fixedBottom,
                                      true);
  m_fixedTop      = bandBoundary(earlier, later, m_fixedTop, false, dy);
  m_fixedBottom   = bandBoundary(earlier, later, m_fixedBottom, true, dy);
  const auto rates = columnMismatchRates(earlier, later, dy);
  for (int x = 0; x < rates.size(); ++x) {
    m_worstRates[x] = qMax(m_worstRates.at(x), rates.at(x));
  }
  ++m_frameCount;
}

void ScrollStitcher::prependFrame(const QImage& next, int rows) {
  observeOverlap(next, m_frames.constFirst(), rows);
  int cut = seamRow(rows) - rows;
  if (m_frames.size() > 1) {
    const int end = m_starts.at(1);
    cut           = qBound(0, cut, end - 1);
    m_frames.first()
        = m_frames.constFirst().copy(0, cut, next.width(), end - cut);
  }
  m_starts.first() = cut;
  for (int& start : m_starts) { start += rows; }
  m_frames.prepend(next);
  m_starts.prepend(0);
  m_totalDy += rows;
}

void ScrollStitcher::appendFrame(const QImage& next, int offset) {
  const int dy = offset - m_totalDy;
  observeOverlap(m_frames.constLast(), next, dy);
  const int seam = qMax(m_starts.last() + 1, m_totalDy + seamRow(dy));
  setTail(next, offset, seam);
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
                                      bool          bottom) {
  const int allowed = qMin(6, int(reference.width() * kBandMismatchRatio));
  // Count detail in the margins too. Flat scrollbars can change many
  // pixels but have very few horizontal transitions.
  const int xFrom = int(reference.width() * 0.1);
  const int xTo   = int(reference.width() * 0.9);
  for (int k = 0; k < limit; ++k) {
    const int   y = bottom ? reference.height() - 1 - k : k;
    const auto* a = reinterpret_cast<const QRgb*>(reference.constScanLine(y));
    const auto* b = reinterpret_cast<const QRgb*>(next.constScanLine(y));
    if (std::memcmp(a, b, size_t(reference.width()) * sizeof(QRgb)) == 0) {
      continue;
    }
    int bad = 0, details = 0;
    for (int x = 0; x < reference.width(); ++x) {
      if (colorDistance(a[x], b[x]) <= kBandTolerance) { continue; }
      if (x >= xFrom && x < xTo && ++bad > allowed) { return k; }
      if (x > 0
          && (colorDistance(a[x], a[x - 1]) > kBandTolerance
              || colorDistance(b[x], b[x - 1]) > kBandTolerance)
          && ++details >= 4) {
        return k;
      }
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
      if (colorDistance(a[x], b[x]) > kBandTolerance) { ++bad[x]; }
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
  // Never turn the safety cap into a proposed cut through a wider object.
  const auto confirmed = [&](int columns, bool right) {
    if (columns <= 0 || columns >= width) { return false; }
    const int neighbor = right ? width - 1 - columns : columns;
    return worst.at(neighbor) < threshold
           && isEdgeTrack(m_frames.constFirst(), columns, right)
           && isEdgeTrack(m_frames.constLast(), columns, right);
  };
  if (!confirmed(crop.first, false)) { crop.first = 0; }
  if (!confirmed(crop.second, true)) { crop.second = 0; }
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
  // Never offer a prefix of the page as a complete image to history or
  // the clipboard. Long-image exporters can stream the original strips.
  if (overImageBudget(QSize(width, outHeight))) { return {}; }
  QImage result(width, outHeight, QImage::Format_RGB32);
  if (result.isNull()) { return {}; }
  // Write each output row once in source pixel coordinates, independent of DPR
  // or row padding.
  const auto strips = slices(top, visible);
  if (strips.isEmpty()) { return {}; }
  for (const auto& part : strips) {
    const int dst  = part.dst - headTrim;
    const int from = qMax(0, -dst);
    const int to   = qMin(part.rows, outHeight - dst);
    for (int y = from; y < to; ++y) {
      std::memcpy(result.scanLine(dst + y),
                  part.frame->constScanLine(part.src + y) + 4 * crop.first,
                  size_t(width) * sizeof(QRgb));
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
  for (const auto& part : slices(top, visible)) {
    const QRect  srcRect(crop.first, part.src, srcW, part.rows);
    const QRectF dstRect(0,
                         part.dst * scale,
                         outW,
                         qMax(1.0, part.rows * scale));
    p.drawImage(dstRect, *part.frame, srcRect);
  }
  // Track the live viewport even on a reversal through known content.
  const int    lastOffset = qBound(0, m_previousOffset, m_totalDy);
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

  const auto strips = slices(top, visible);
  if (strips.isEmpty()) { return {}; }
  for (int startRow = 0; startRow < totalOut; startRow += tileLen) {
    const int h = qMin(tileLen, totalOut - startRow);
    QImage    chunk(width, h, QImage::Format_RGB32);
    if (chunk.isNull()) { return {}; }
    for (const auto& part : strips) {
      const int segStart = part.dst - headTrim;
      const int y0       = qMax(startRow, segStart);
      const int y1       = qMin(startRow + h, segStart + part.rows);
      for (int gy = y0; gy < y1; ++gy) {
        const int   frameY = part.src + gy - segStart;
        const auto* src
            = reinterpret_cast<const QRgb*>(part.frame->constScanLine(frameY));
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
template <typename Slices>
bool writeVerticalLongPng(QIODevice&    out,
                          const Slices& strips,
                          int           cropLeft,
                          int           width,
                          int           headTrim,
                          int           totalOut,
                          QString*      error) {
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

  int emittedRows = 0;
  for (const auto& part : strips) {
    for (int y = 0; y < part.rows && emittedRows < totalOut; ++y) {
      const int dstY = part.dst + y - headTrim;
      if (dstY < 0 || dstY >= totalOut) { continue; }
      rowBuf[0]       = 0;  // PNG Filter: None
      const auto* src = reinterpret_cast<const QRgb*>(
                            part.frame->constScanLine(part.src + y))
                        + cropLeft;
      uchar*      dst = rowBuf.data() + 1;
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
                                slices(top, visible),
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
                              slices(top, visible),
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
             .arg(m_scrolledBack)
         + QStringLiteral(" Recovered=%1").arg(m_recovered);
}

}  // namespace pinpix
