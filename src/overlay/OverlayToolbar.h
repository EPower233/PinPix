// Custom-painted annotation toolbar and popup panels (color palette, stroke
// width slider, extra tools) composed into Overlay without child QWidgets so
// Wayland layer-shell input regions stay exact.
#pragma once

#include "editor/Annotation.h"
#include "ocr/QrReader.h"

#include <QColor>
#include <QFont>
#include <QPointF>
#include <QRectF>
#include <QSize>
#include <QSizeF>
#include <QString>
#include <QVector>

class QPainter;

namespace pinpix {

class OverlayToolbar {
public:
  enum class Panel { None, Color, Width, MoreTools };

  struct ToolButton {
    ToolKind kind = ToolKind::Select;
    QRectF   rect;           ///< Overlay-local coordinates.
    int      keyNumber = 0;  ///< 1-9, or 0 if unbound (currently Blur).
  };

  struct ActionButton {
    bool   confirm = true;  ///< true = confirm, false = cancel.
    QRectF rect;
  };

  /// Single toolbar cell shared by painting and hit testing.
  struct BarCell {
    enum class Kind {
      Tool,
      MoreTools,
      ColorSwatch,
      WidthPicker,
      SizeText,
      Ocr,
      Qr,
      Editor,
      Scroll,
      Record,
      Pin,
      LivePin,
      Save,
      Confirm,
      Cancel
    };
    Kind     kind            = Kind::Tool;
    ToolKind tool            = ToolKind::Select;
    int      keyNumber       = 0;
    int      separatorBefore = 0;
    QRectF   rect;
  };

  /// Read-only snapshot supplied by Overlay for layout, hit testing, and paint.
  struct Context {
    QSize                       surfaceSize;
    QRectF                      localSelection;
    QRectF                      logicalSelection;
    QFont                       font;
    double                      devicePixelRatio = 1.0;
    ToolKind                    currentTool      = ToolKind::Select;
    QColor                      annotationColor{255, 64, 64};
    int                         annotationWidth   = 4;
    bool                        aspectRatioLocked = false;
    bool                        liveAvailable     = false;
    bool                        liveTargetValid   = false;
    const QVector<BarcodeItem>* detectedBarcodes  = nullptr;
  };

  static QVector<QColor>   palette();
  static QVector<ToolKind> toolOrder();
  static QVector<ToolKind> extraTools();
  static int               minWidth() { return 1; }
  static int               maxWidth() { return 24; }
  static QString           toolIconDiagnostics();
  static QString           panelName(Panel panel);

  // Lifecycle & interaction state
  void  reset();
  void  closePanel();
  void  togglePanel(Panel panel);
  Panel openPanel() const { return m_panel; }
  int   hoveredCellIndex() const { return m_hoverCell; }
  int   pressedCellIndex() const { return m_pressedCell; }
  void  setPressedCell(int cell) { m_pressedCell = cell; }
  int   takePressedCell();
  bool  isWidthDragging() const { return m_widthDragging; }
  int   originalWidth() const { return m_originalWidth; }
  void  beginWidthDrag(int originalWidth);
  void  endWidthDrag() { m_widthDragging = false; }

  /// Updates hover state for the toolbar and any open popup panel.
  /// Returns true when the overlay should repaint.
  bool updateHover(const Context& ctx, const QPointF& position);

  // Layout & hit testing (overlay-local coordinates)
  QRectF                toolbarRect(const Context& ctx) const;
  QVector<BarCell>      barCells(const Context& ctx) const;
  QVector<ToolButton>   toolButtons(const Context& ctx) const;
  QVector<ActionButton> actionButtons(const Context& ctx) const;
  int  cellIndexAt(const Context& ctx, const QPointF& position) const;
  bool contains(const Context& ctx, const QPointF& position) const {
    return toolbarRect(ctx).contains(position);
  }

  QRectF panelRect(const Context& ctx) const;
  QRectF panelAnchorRect(const Context& ctx, Panel panel) const;
  QRectF colorButtonRect(const Context& ctx) const;
  QRectF widthButtonRect(const Context& ctx) const;
  QRectF moreToolsButtonRect(const Context& ctx) const;
  QRectF recordButtonRect(const Context& ctx) const;
  QRectF swatchRect(const Context& ctx, int index) const;
  QRectF extraToolRect(const Context& ctx, int index) const;
  QRectF widthTrackRect(const Context& ctx) const;
  QRectF widthHandleRect(const Context& ctx) const;
  int    colorIndexAt(const Context& ctx, const QPointF& position) const;
  int    extraToolIndexAt(const Context& ctx, const QPointF& position) const;
  int    widthFromPosition(const Context& ctx, const QPointF& position) const;

  // Custom painting
  void draw(QPainter& painter, const Context& ctx) const;
  void drawPanel(QPainter& painter, const Context& ctx) const;

private:
  QString          selectionSizeText(const Context& ctx) const;
  QVector<BarCell> buildBarCells(const Context& ctx) const;
  QSizeF           toolbarSize(const Context& ctx) const;
  void             drawCellBubble(QPainter&      painter,
                                  const Context& ctx,
                                  const BarCell& cell) const;
  static void      drawSwatch(QPainter&     painter,
                              const QRectF& box,
                              const QColor& color,
                              bool          selected,
                              bool          hovered);
  static void      drawToolIcon(QPainter&     painter,
                                ToolKind      kind,
                                const QRectF& box,
                                const QColor& color);
  static void      drawActionIcon(QPainter&     painter,
                                  bool          confirm,
                                  const QRectF& box,
                                  const QColor& color);
  static void      drawPinIcon(QPainter&     painter,
                               const QRectF& box,
                               const QColor& color);
  static void      drawScrollIcon(QPainter&     painter,
                                  const QRectF& box,
                                  const QColor& color);
  static void      drawOcrIcon(QPainter&     painter,
                               const QRectF& box,
                               const QColor& color);

  Panel m_panel            = Panel::None;
  int   m_hoverCell        = -1;
  int   m_pressedCell      = -1;
  int   m_hoverSwatch      = -1;
  int   m_hoverExtraTool   = -1;
  bool  m_hoverWidthHandle = false;
  bool  m_widthDragging    = false;
  int   m_originalWidth    = 4;
};

}  // namespace pinpix
