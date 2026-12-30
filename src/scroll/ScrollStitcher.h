// Pure overlap-matching image stitcher for scrolling screenshots (no UI
// dependencies).
//
// Algorithm overview:
//   - Exact overlap: require a unique full-width translation across the
//     search range. Unresolved repetitions leave the trusted viewport intact.
//   - Coarse search: dense grid over [-maxDy, maxDy] without row-mean
//   prefiltering
//     (row signatures produce false peaks on periodic layouts and miss true
//     offsets when fixed headers/footers are present).
//   - Scoring: a trimmed mean on central anchor rows limits the impact of
//     moving scrollbars, animations, and cursors.
//   - Refinement: pixel-accurate search around the top coarse basins.
//   - Verification: check full-width strokes, motion evidence and rival
//     translations before accepting a low residual or a stationary frame.
//
// Responsibilities:
//   1. align()           Displacement alignment between two frames.
//   2. absorb()          Incremental frame stitching with residual rejection
//   and idle detection.
//   3. image()/report()  Output generation with fixed-band and scrollbar-column
//   cropping.
#pragma once

#include <QImage>
#include <QRect>
#include <QString>
#include <QVector>

namespace pinpix {

/// Alignment result between two consecutive frames.
struct ScrollAlign {
  int dy = 0;  ///< >0 means content scrolled up by dy px (new frame reveals
               ///< content below).
  double residual = -1;  ///< Best candidate absolute residual (0 = exact match;
                         ///< higher = less reliable).
  int    candidates = 0;
  bool   ambiguous  = false;  ///< Two independent translations tie.
  double confidence
      = 0;  ///< (secondBest - best) / secondBest; diagnostic only.
};

class ScrollStitcher {
public:
  enum class Direction {
    Vertical,    ///< Vertical downward scroll (default).
    Horizontal,  ///< Horizontal rightward scroll.
  };

  struct Config {
    int maxDy = 520;  ///< Maximum single-step displacement; clamped to frame
                      ///< height by align().
    double rejectResidual
        = 6.0;  ///< Frames above this residual are rejected as unreliable.
    int  minStep = 2;  ///< Displacements below this are treated as no movement.
    int  maxHeight = 65536;  ///< Maximum stitched length along the scroll axis.
    bool cropFixedBands = true;     ///< Automatically crop headers/footers
                                    ///< stationary across frames.
    bool cropEdgeScrollbar = true;  ///< Automatically crop edge columns that
                                    ///< change every frame (scrollbars).
    int       maxEdgeCrop = 24;     ///< Maximum columns to crop per edge.
    Direction direction   = Direction::Vertical;  ///< Stitch direction.
    bool      reverseAutoTrim
        = false;  ///< Automatically trim stitched tail when scrolling backward.
  };

  enum class Verdict {
    Absorbed,      ///< Appended new content.
    NoMovement,    ///< No meaningful scroll (dy ~ 0).
    Rejected,      ///< Residual too high; frame skipped.
    ScrolledBack,  ///< Revisited already captured rows moving backward.
    TooTall,       ///< Reached maxHeight limit.
  };

  struct AbsorbResult {
    Verdict verdict      = Verdict::NoMovement;
    int     dy           = 0;
    int     absorbedRows = 0;
    double  residual     = -1;
  };

  ScrollStitcher() = default;
  explicit ScrollStitcher(const Config& config) : m_config(config) {}
  void          setConfig(const Config& config) { m_config = config; }
  const Config& config() const { return m_config; }

  /// Initializes stitching with the first frame, clearing previous state.
  void start(const QImage& firstFrame);
  bool started() const { return !m_frames.isEmpty(); }

  /// Absorbs the next frame according to alignment verdict.
  AbsorbResult absorb(const QImage& frame);

  /// Renders a complete image or returns null above the memory budget.
  /// Use saveLongImage, encodeLongPng, or exportTiledChunks for large output.
  QImage image() const;
  /// Final output dimensions after fixed-band, scrollbar, and manual trimming.
  QSize outputSize() const;
  bool  exceedsQImageLimit() const {
    const QSize sz = outputSize();
    return sz.width() > 32767 || sz.height() > 32767 || overImageBudget(sz);
  }
  /// Downsampled live preview highlighting the most recently stitched region.
  QImage previewThumbnail(int maxWidth = 180, int maxHeight = 320) const;
  /// Lossless tiled export keeping each chunk within QImage/QPainter limits.
  QVector<QImage> exportTiledChunks(int maxTileLength = 16000) const;
  /// Lossless streaming PNG encoder without the 32767 px QPainter limit.
  bool encodeLongPng(QByteArray* outBytes, QString* error = nullptr) const;
  /// Saves the full untruncated image (streams PNG or merges tiled chunks via
  /// ffmpeg when over the dimension or allocation limit).
  bool saveLongImage(const QString& path, QString* error = nullptr) const;
  /// Manual head/tail trim in pixels (top/bottom in vertical mode, left/right
  /// in horizontal mode).
  void setManualTrim(int headPx, int tailPx);
  int  manualHeadTrim() const { return m_manualHeadTrim; }
  int  manualTailTrim() const { return m_manualTailTrim; }
  /// Current raw stitched length along the scroll axis before fixed-band
  /// cropping.
  int height() const;
  /// Distance between the two outermost viewports, including head growth.
  int totalDy() const { return m_totalDy; }
  /// Detected crop metrics and statistics for diagnostics.
  int             fixedTopRows() const { return m_fixedTop; }
  int             fixedBottomRows() const { return m_fixedBottom; }
  QPair<int, int> edgeCropColumns() const { return detectEdgeColumns(); }
  int             frameCount() const { return m_frameCount; }
  /// Retained pixel memory in bytes, including rollback reference, excluding
  /// caller inputs and image() output.
  qint64 retainedImageBytes() const;
  void   noteRepeatedRejection() { ++m_rejected; }
  int    rejectedCount() const { return m_rejected; }
  int    noMovementCount() const { return m_noMovement; }
  int    scrolledBackCount() const { return m_scrolledBack; }
  int    recoveredCount() const { return m_recovered; }
  int    viewportOffset() const { return m_previousOffset; }
  /// Last confirmed full viewport in display orientation, for recovery UI.
  QImage  trustedViewport() const { return denormalizeOutput(m_previous); }
  QString report() const;

  /// Aligns two frames (static for unit testing).
  static ScrollAlign align(const QImage& prev, const QImage& next, int maxDy);

private:
  static bool overImageBudget(const QSize& size) {
    constexpr qint64 maxPixels = (512LL * 1024 * 1024) / sizeof(QRgb);
    return qint64(size.width()) * size.height() > maxPixels;
  }
  static int firstDifferentRow(const QImage& reference,
                               const QImage& next,
                               int           limit,
                               bool          bottom);
  QImage     normalizeInput(const QImage& frame) const;
  QImage     denormalizeOutput(const QImage& verticalImage) const;
  void       trimToOffset(int targetOffset, const QImage& next);
  // A slice maps a contiguous interval of the output to original source pixels.
  struct Slice {
    const QImage* frame;
    int           src;
    int           dst;
    int           rows;
  };
  QVector<Slice> slices(int top, int visible) const;
  void           setTail(const QImage& next, int offset, int seam);
  int            seamRow(int step) const;
  void           appendFrame(const QImage& next, int offset);
  void           prependFrame(const QImage& next, int rows);
  void observeOverlap(const QImage& earlier, const QImage& later, int dy);
  int  locateInCanvas(const QImage& next, double* residual) const;
  QPair<int, int> detectEdgeColumns() const;
  /// Per-column mismatch rate across overlapping rows.
  QVector<double> columnMismatchRates(const QImage& prev,
                                      const QImage& next,
                                      int           dy) const;

  Config m_config;
  // Full outer viewports allow growth at either end. Interior images contain
  // only the rows between adjacent seams, never copies of the fixed chrome.
  QVector<QImage> m_frames;
  QVector<int>    m_starts;  ///< First owned raw canvas row of each strip.
  int             m_frameCount  = 0;
  int             m_fixedTop    = 0;
  int             m_fixedBottom = 0;
  QVector<double> m_worstRates;
  QImage
      m_previous;  ///< Last trusted frame (rejected frames do not update this).
  /// Start row of m_previous in the stitched canvas (tracks rollbacks as the
  /// reference for the next frame).
  int m_previousOffset = 0;
  int m_totalDy        = 0;
  int m_manualHeadTrim = 0;
  int m_manualTailTrim = 0;
  int m_rejected       = 0;
  int m_noMovement     = 0;
  int m_scrolledBack   = 0;
  int m_recovered      = 0;
};

}  // namespace pinpix
