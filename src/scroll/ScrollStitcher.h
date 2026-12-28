// Pure overlap-matching image stitcher for scrolling screenshots (no UI
// dependencies).
//
// Algorithm overview:
//   - Coarse search: dense grid over [-maxDy, maxDy] without row-mean
//   prefiltering
//     (row signatures produce false peaks on periodic layouts and miss true
//     offsets when fixed headers/footers are present).
//   - Scoring: full-width anchor rows in the middle 80% of the overlap using a
//   trimmed
//     mean to reject moving scrollbars, animations, and cursors.
//   - Refinement: pixel-accurate search around the top coarse basins.
//   - Rejection: absolute residual of the best match filters out unaligned
//   frames.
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
    ScrolledBack,  ///< Scrolled backward (dy < 0); not appended by default.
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

  /// Renders the stitched image (bounded by memory limits; use saveLongImage,
  /// encodeLongPng, or exportTiledChunks for untruncated ultra-long output).
  QImage image() const;
  /// Final output dimensions after fixed-band, scrollbar, and manual trimming.
  QSize outputSize() const;
  bool  exceedsQImageLimit() const {
    const QSize sz = outputSize();
    return sz.width() > 32767 || sz.height() > 32767;
  }
  /// Downsampled live preview highlighting the most recently stitched region.
  QImage previewThumbnail(int maxWidth = 180, int maxHeight = 320) const;
  /// Lossless tiled export keeping each chunk within QImage/QPainter limits.
  QVector<QImage> exportTiledChunks(int maxTileLength = 16000) const;
  /// Lossless streaming PNG encoder without the 32767 px QPainter limit.
  bool encodeLongPng(QByteArray* outBytes, QString* error = nullptr) const;
  /// Saves the full untruncated image (streams PNG or merges tiled chunks via
  /// ffmpeg when >32767 px).
  bool saveLongImage(const QString& path, QString* error = nullptr) const;
  /// Manual head/tail trim in pixels (top/bottom in vertical mode, left/right
  /// in horizontal mode).
  void setManualTrim(int headPx, int tailPx);
  int  manualHeadTrim() const { return m_manualHeadTrim; }
  int  manualTailTrim() const { return m_manualTailTrim; }
  /// Current raw stitched length along the scroll axis before fixed-band
  /// cropping.
  int height() const;
  /// Cumulative absorbed displacement in rows.
  int totalDy() const { return m_totalDy; }
  /// Detected crop metrics and statistics for diagnostics.
  int fixedTopRows() const {
    return m_topConflict < m_fixedTop ? m_fixedTop : 0;
  }
  int fixedBottomRows() const {
    return m_bottomConflict < m_fixedBottom ? m_fixedBottom : 0;
  }
  QPair<int, int> edgeCropColumns() const { return detectEdgeColumns(); }
  int             frameCount() const { return m_frameCount; }
  /// Retained pixel memory in bytes, including rollback reference, excluding
  /// caller inputs and image() output.
  qint64  retainedImageBytes() const;
  int     rejectedCount() const { return m_rejected; }
  int     noMovementCount() const { return m_noMovement; }
  int     scrolledBackCount() const { return m_scrolledBack; }
  QString report() const;

  /// Aligns two frames (static for unit testing).
  static ScrollAlign align(const QImage& prev, const QImage& next, int maxDy);

private:
  static int      firstDifferentRow(const QImage& reference,
                                    const QImage& next,
                                    int           limit,
                                    bool          bottom,
                                    int           dy);
  QImage          normalizeInput(const QImage& frame) const;
  QImage          denormalizeOutput(const QImage& verticalImage) const;
  void            trimToOffset(int targetOffset);
  void            appendFrame(const QImage& next, int offset);
  QPair<int, int> detectEdgeColumns() const;
  /// Per-column mismatch rate across overlapping rows.
  QVector<double> columnMismatchRates(const QImage& prev,
                                      const QImage& next,
                                      int           dy) const;

  Config m_config;
  // First frame is kept for band detection, last two for small-step coalescing,
  // and middle frames trimmed to used prefixes.
  QVector<QImage> m_frames;
  QVector<int> m_offsets;  ///< Strictly increasing start row of each retained
                           ///< frame in the stitched canvas.
  int m_frameCount  = 0;
  int m_fixedTop    = 0;
  int m_fixedBottom = 0;
  // Earliest row from each edge showing post-alignment differences; uniform
  // margins are not cropped.
  int             m_topConflict    = 0;
  int             m_bottomConflict = 0;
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
};

}  // namespace pinpix
