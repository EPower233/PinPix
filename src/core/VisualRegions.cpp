#include "core/VisualRegions.h"

#include <algorithm>
#include <cstdlib>
#include <utility>

namespace pinpix {
namespace {

// Keep at most 8 candidate edges plus the clip boundary per side so 4-edge
// combinations stay O(1) independent of image resolution.
constexpr int limit   = 9;
constexpr int samples = 15;
// Reject individual glyphs and tiny icon fragments.
constexpr int minSide = 16;
constexpr int minArea = 480;

int difference(QRgb a, QRgb b) {
  return std::max({std::abs(qRed(a) - qRed(b)),
                   std::abs(qGreen(a) - qGreen(b)),
                   std::abs(qBlue(a) - qBlue(b))});
}

struct Cut {
  QRgb a, b;

  // Both adjacent cross-sections must show contrast, with at least one side
  // smooth (allowing arbitrary texture inside images/cards).
  bool continues(Cut other) const {
    return difference(a, b) >= 7 && difference(other.a, other.b) >= 7
           && (difference(a, other.a) <= 8 || difference(b, other.b) <= 8);
  }
};

struct Edge {
  int pos;
  int support;
};
using Edges = QVector<Edge>;

// n is the normal axis, t is the tangent axis; edge n lies between pixels n-1
// and n. All internal intervals are half-open [start, end).
class Axis {
public:
  Axis(const QImage& image, QRect bounds, QPoint point, bool horizontalEdge)
      : frame(image),
        horizontal(horizontalEdge),
        first(horizontal ? bounds.top() : bounds.left()),
        end(horizontal ? bounds.bottom() + 1 : bounds.right() + 1),
        startT(horizontal ? bounds.left() : bounds.top()),
        endT(horizontal ? bounds.right() + 1 : bounds.bottom() + 1),
        cursor(horizontal ? point.y() : point.x()),
        cursorT(horizontal ? point.x() : point.y()) {
    switch (frame.format()) {
      case QImage::Format_RGB32:
      case QImage::Format_ARGB32:
      case QImage::Format_ARGB32_Premultiplied:
        bits   = frame.constBits();
        stride = frame.bytesPerLine();
        break;
      default:
        break;  // Sample other formats directly to avoid converting the whole
                // frame on hover.
    }
  }

  Edges scan(int direction) const {
    Edges     edges;
    const int stop = direction < 0 ? first : end;
    const int from = std::max(startT, cursorT - 18);
    const int to   = std::min(endT - 1, cursorT + 18);
    for (int n = direction < 0 ? cursor : cursor + 1; n != stop;
         n += direction) {
      // Scan a short parallel band without depending on the cursor pixel color,
      // tolerating text, icons, and rounded corners.
      int support  = 0;
      Cut previous = cut(n, from);
      for (int t = from + 3; t <= to; t += 3) {
        const auto current = cut(n, t);
        support += previous.continues(current);
        previous = current;
      }
      if (support < 2 || isRamp(n)) { continue; }

      // Favor long edges alongside nearby short edges so outer panels aren't
      // crowded out.
      for (int offset : {-211, -103, -67, -43, 43, 67, 103, 211}) {
        if (aligned(n, cursorT + offset)) { support += 2; }
      }
      // Inner and outer sides of a stroke are typically 1-2 px apart; prefer
      // the outer edge on ties.
      if (!edges.isEmpty() && std::abs(n - edges.last().pos) <= 2) {
        if (support >= edges.last().support) { edges.last() = {n, support}; }
        continue;
      }
      edges.append(Edge{n, support});
    }
    if (edges.size() >= limit) {
      // Always keep the 3 nearest and the outermost edge; rank the middle
      // candidates by support.
      std::partial_sort(edges.begin() + 3,
                        edges.begin() + limit - 2,
                        edges.end() - 1,
                        [this](Edge a, Edge b) {
                          if (a.support != b.support) {
                            return a.support > b.support;
                          }
                          return std::abs(a.pos - cursor)
                                 < std::abs(b.pos - cursor);
                        });
      edges[limit - 2] = edges.last();
      edges.resize(limit - 1);
    }
    edges.append(Edge{stop, 0});
    return edges;
  }

  int score(Edge line, int lo, int hi) const {
    if (!line.support) { return samples - 2; }
    // When borrowing a clip boundary, adjacent real edges must reach it flush.
    if ((lo == startT && !aligned(line.pos, lo))
        || (hi == endT && !aligned(line.pos, hi - 2))) {
      return 0;
    }
    // A line continuing past both corners is likely a divider, grid line, or
    // another panel.
    const int through
        = (lo > startT && aligned(line.pos, std::max(startT, lo - 4)))
          + (hi < endT && aligned(line.pos, std::min(endT - 2, hi + 2)));
    if (through == 2) { return 0; }
    // Inset from corners to allow rounded rects while still verifying edge
    // continuity.
    const int inset       = std::min(16, (hi - lo) / 3);
    const int firstSample = lo + (lo == startT ? 2 : inset);
    const int lastSample  = hi - (hi == endT ? 2 : inset) - 2;
    // Explicitly check both endpoints and the cursor projection to avoid
    // bridging gaps between widgets.
    const int anchor = std::clamp(cursorT, firstSample, lastSample);
    if ((!aligned(line.pos, firstSample) && !aligned(line.pos, firstSample + 3))
        || (!aligned(line.pos, lastSample)
            && !aligned(line.pos, lastSample - 3))
        || (!aligned(line.pos, anchor) && !aligned(line.pos, anchor - 2)
            && !aligned(line.pos, anchor + 2))) {
      return 0;
    }
    int hits = 0;
    for (int i = 0; i < samples; ++i) {
      const int t
          = firstSample + i * (lastSample - firstSample) / (samples - 1);
      if (aligned(line.pos, t)) {
        ++hits;
      } else if (!aligned(line.pos, t - 3) && !aligned(line.pos, t + 3)) {
        return 0;
      }
      if (i - hits >= 3) { return 0; }
    }
    // Extra samples on long edges prevent fixed intervals from aliasing with
    // button rows.
    const int step = std::max(4, (lastSample - firstSample) / 96);
    for (int t = firstSample + step; t < lastSample; t += step) {
      if (!aligned(line.pos, t) && !aligned(line.pos, t - 2)
          && !aligned(line.pos, t + 2)) {
        return 0;
      }
    }
    return hits - through * 4;
  }

private:
  QRgb pixel(int x, int y) const {
    if (bits) { return reinterpret_cast<const QRgb*>(bits + y * stride)[x]; }
    return frame.pixel(x, y);
  }

  Cut cut(int n, int t) const {
    if (horizontal) { return {pixel(t, n - 1), pixel(t, n)}; }
    return {pixel(n - 1, t), pixel(n, t)};
  }

  bool isRamp(int n) const {
    // Steep gradients can exceed the per-pixel threshold; reject 3 consecutive
    // equal steps.
    if (n <= first + 1 || n + 1 >= end) { return false; }
    const auto [a, b] = cut(n, cursorT);
    const auto before = cut(n - 1, cursorT).a, after = cut(n + 1, cursorT).b;
    const int  delta = difference(a, b);
    return delta >= 7 && difference(before, after) >= 3 * delta - 2
           && difference(before, a) <= delta + 2
           && difference(b, after) <= delta + 2;
  }

  bool aligned(int n, int t) const {
    return t >= startT && t + 1 < endT && cut(n, t).continues(cut(n, t + 1));
  }

  const QImage& frame;
  bool          horizontal;
  int           first, end, startT, endT, cursor, cursorT;
  const uchar*  bits   = nullptr;
  qsizetype     stride = 0;
};

// Memoize segment scores reused across multiple candidate rectangles.
struct Scores {
  unsigned char value[limit][limit][limit]{};

  Scores(const Axis&  axis,
         const Edges& lines,
         const Edges& starts,
         const Edges& ends) {
    for (int i = 0; i < lines.size(); ++i) {
      for (int a = 0; a < starts.size(); ++a) {
        for (int b = 0; b < ends.size(); ++b) {
          if (ends[b].pos - starts[a].pos >= minSide) {
            value[i][a][b] = axis.score(lines[i], starts[a].pos, ends[b].pos);
          }
        }
      }
    }
  }
};

qint64 area(QRect rect) {
  return qint64(rect.width()) * rect.height();
}

struct Match {
  QRect rect;
  int   score;
};

}  // namespace

QVector<QRect> visualRegionsAt(const QImage& frame,
                               QPoint        point,
                               const QRect&  bounds) {
  const QRect clip = bounds.intersected(frame.rect());
  if (frame.isNull() || !bounds.isValid() || !clip.contains(point)
      || clip.width() < minSide || clip.height() < minSide) {
    return {};
  }

  const Axis x(frame, clip, point, false), y(frame, clip, point, true);
  // Require at least one real edge on each axis so full-width/height dividers
  // alone never match.
  const auto left = x.scan(-1), right = x.scan(1);
  if (left.size() == 1 && right.size() == 1) { return {}; }
  const auto top = y.scan(-1), bottom = y.scan(1);
  if (top.size() == 1 && bottom.size() == 1) { return {}; }
  const Scores   ls(x, left, top, bottom), rs(x, right, top, bottom);
  const Scores   ts(y, top, left, right), bs(y, bottom, left, right);
  QVector<Match> candidates;
  for (int l = 0; l < left.size(); ++l) {
    for (int r = 0; r < right.size(); ++r) {
      if (!left[l].support && !right[r].support) { continue; }
      for (int t = 0; t < top.size(); ++t) {
        if (!ts.value[t][l][r]) { continue; }
        for (int b = 0; b < bottom.size(); ++b) {
          if (!ls.value[l][t][b] || !rs.value[r][t][b] || !bs.value[b][l][r]) {
            continue;
          }
          if (!top[t].support && !bottom[b].support) { continue; }
          const QRect rect(left[l].pos,
                           top[t].pos,
                           right[r].pos - left[l].pos,
                           bottom[b].pos - top[t].pos);
          const int   score = ls.value[l][t][b] + rs.value[r][t][b]
                              + ts.value[t][l][r] + bs.value[b][l][r];
          if (score >= samples * 4 - 7 && area(rect) >= minArea) {
            candidates.append(Match{rect, score});
          }
        }
      }
    }
  }
  // Build a single nesting chain at this point: pick highest-scoring boxes
  // first and drop intersecting or near-duplicate rectangles.
  std::sort(candidates.begin(),
            candidates.end(),
            [](const Match& a, const Match& b) {
              if (a.score != b.score) { return a.score > b.score; }
              return area(a.rect) < area(b.rect);
            });
  QVector<QRect> result;
  for (const auto& match : std::as_const(candidates)) {
    const auto& rect = match.rect;
    const bool  conflict
        = std::any_of(result.cbegin(), result.cend(), [&](QRect other) {
            if (!rect.contains(other) && !other.contains(rect)) { return true; }
            const int shared = (std::abs(rect.left() - other.left()) < 4)
                               + (std::abs(rect.right() - other.right()) < 4)
                               + (std::abs(rect.top() - other.top()) < 4)
                               + (std::abs(rect.bottom() - other.bottom()) < 4);
            return shared >= 3;
          });
    if (!conflict) { result.append(rect); }
  }
  std::sort(result.begin(), result.end(), [](QRect a, QRect b) {
    return area(a) < area(b);
  });
  return result;
}

}  // namespace pinpix
