#include "overlay/OverlayToolbar.h"

#include "geometry/ScreenMapper.h"
#include "i18n/I18n.h"
#include "overlay/OverlayStyle.h"
#include "ui/Theme.h"

#include <QFontMetricsF>
#include <QPainter>
#include <QPainterPath>

#include <cmath>

namespace pinpix {

using namespace overlay_style;

QVector<QColor> OverlayToolbar::palette() {
  // Common annotation colors (red default matching the editor, plus white and
  // black).
  return {QColor(255, 64, 64),
          QColor(255, 140, 0),
          QColor(255, 214, 10),
          QColor(60, 200, 90),
          QColor(0, 200, 220),
          QColor(61, 174, 255),
          QColor(150, 110, 255),
          QColor(255, 90, 190),
          QColor(255, 255, 255),
          QColor(24, 24, 28)};
}

QVector<ToolKind> OverlayToolbar::toolOrder() {
  // First 9 tools map to keys 1-9; Blur is placed last without a digit
  // shortcut.
  return {ToolKind::Select,
          ToolKind::Rectangle,
          ToolKind::Ellipse,
          ToolKind::Arrow,
          ToolKind::Pen,
          ToolKind::Highlight,
          ToolKind::Text,
          ToolKind::Number,
          ToolKind::Mosaic,
          ToolKind::Blur};
}

QVector<ToolKind> OverlayToolbar::extraTools() {
  return {ToolKind::Polyline,
          ToolKind::Spotlight,
          ToolKind::Magnifier,
          ToolKind::Watermark,
          ToolKind::Eraser,
          ToolKind::Inpaint};
}

QString OverlayToolbar::panelName(Panel panel) {
  switch (panel) {
    case Panel::Color:
      return QStringLiteral("Color");
    case Panel::Width:
      return QStringLiteral("Width");
    case Panel::MoreTools:
      return QStringLiteral("MoreTools");
    case Panel::None:
      break;
  }
  return QStringLiteral("None");
}

void OverlayToolbar::reset() {
  m_panel            = Panel::None;
  m_hoverCell        = -1;
  m_pressedCell      = -1;
  m_hoverSwatch      = -1;
  m_hoverExtraTool   = -1;
  m_hoverWidthHandle = false;
  m_widthDragging    = false;
}

void OverlayToolbar::closePanel() {
  m_panel         = Panel::None;
  m_widthDragging = false;
}

void OverlayToolbar::togglePanel(Panel panel) {
  m_panel = (m_panel == panel) ? Panel::None : panel;
  if (panel == Panel::MoreTools) {
    m_hoverExtraTool = -1;
  } else if (panel == Panel::Color) {
    m_hoverSwatch = -1;
  } else if (panel == Panel::Width) {
    m_hoverWidthHandle = false;
  }
}

int OverlayToolbar::takePressedCell() {
  const int pressed = m_pressedCell;
  m_pressedCell     = -1;
  return pressed;
}

void OverlayToolbar::beginWidthDrag(int originalWidth) {
  m_originalWidth = originalWidth;
  m_widthDragging = true;
}

bool OverlayToolbar::updateHover(const Context& ctx, const QPointF& position) {
  bool dirty = false;
  if (m_panel == Panel::Color) {
    const int swatch = colorIndexAt(ctx, position);
    if (swatch != m_hoverSwatch) {
      m_hoverSwatch = swatch;
      dirty         = true;
    }
  } else if (m_panel == Panel::MoreTools) {
    const int idx = extraToolIndexAt(ctx, position);
    if (idx != m_hoverExtraTool) {
      m_hoverExtraTool = idx;
      dirty            = true;
    }
  } else if (m_panel == Panel::Width) {
    const bool onHandle
        = widthHandleRect(ctx).adjusted(-6, -6, 6, 6).contains(position);
    if (onHandle != m_hoverWidthHandle) {
      m_hoverWidthHandle = onHandle;
      dirty              = true;
    }
  }
  const int cell = cellIndexAt(ctx, position);
  if (cell != m_hoverCell) {
    m_hoverCell = cell;
    dirty       = true;
  }
  return dirty;
}

QRectF OverlayToolbar::panelAnchorRect(const Context& ctx, Panel panel) const {
  const QVector<BarCell> cells = barCells(ctx);
  BarCell::Kind          kind  = BarCell::Kind::WidthPicker;
  if (panel == Panel::Color) {
    kind = BarCell::Kind::ColorSwatch;
  } else if (panel == Panel::MoreTools) {
    kind = BarCell::Kind::MoreTools;
  }
  for (const BarCell& cell : cells) {
    if (cell.kind == kind) { return cell.rect; }
  }
  return toolbarRect(ctx);
}

QRectF OverlayToolbar::colorButtonRect(const Context& ctx) const {
  return panelAnchorRect(ctx, Panel::Color);
}

QRectF OverlayToolbar::widthButtonRect(const Context& ctx) const {
  return panelAnchorRect(ctx, Panel::Width);
}

QRectF OverlayToolbar::moreToolsButtonRect(const Context& ctx) const {
  return panelAnchorRect(ctx, Panel::MoreTools);
}

QRectF OverlayToolbar::recordButtonRect(const Context& ctx) const {
  for (const BarCell& cell : barCells(ctx)) {
    if (cell.kind == BarCell::Kind::Record) { return cell.rect; }
  }
  return {};
}

QRectF OverlayToolbar::swatchRect(const Context& ctx, int index) const {
  if (index < 0) { return QRectF(); }
  const QRectF panel = panelRect(ctx);
  if (panel.isEmpty()) { return QRectF(); }
  const int column = index % kSwatchColumns;
  const int row    = index / kSwatchColumns;
  return QRectF(panel.left() + kSwatchPad + column * (kSwatchSize + kSwatchGap),
                panel.top() + kSwatchPad + row * (kSwatchSize + kSwatchGap),
                kSwatchSize,
                kSwatchSize);
}

QRectF OverlayToolbar::panelRect(const Context& ctx) const {
  if (m_panel == Panel::None) { return QRectF(); }
  QSizeF size(kPanelColorWidth, 54);
  if (m_panel == Panel::Color) {
    size = QSizeF(kPanelColorWidth, kPanelColorHeight);
  } else if (m_panel == Panel::MoreTools) {
    size = QSizeF(236, 78);
  }
  const QRectF anchor    = panelAnchorRect(ctx, m_panel);
  const QRectF bar       = toolbarRect(ctx);
  const QRectF selection = ctx.localSelection;
  const bool   barBelow  = bar.top() >= selection.bottom();
  const double surfW     = ctx.surfaceSize.width();
  const double surfH     = ctx.surfaceSize.height();

  // Place away from the selection without overlapping the toolbar, matching
  // hover tooltips.
  double y = barBelow ? bar.bottom() + 6 : bar.top() - size.height() - 6;
  if (y < 4 || y + size.height() > surfH - 4) {
    y = barBelow ? bar.top() - size.height() - 6 : bar.bottom() + 6;
  }
  if (y < 4 || y + size.height() > surfH - 4) {
    y = qBound(4.0, y, qMax(4.0, surfH - size.height() - 4));
  }

  double x = anchor.center().x() - size.width() / 2.0;
  x        = qBound(4.0, x, qMax(4.0, surfW - size.width() - 4));
  return QRectF(x, y, size.width(), size.height());
}

QRectF OverlayToolbar::extraToolRect(const Context& ctx, int index) const {
  const QVector<ToolKind> tools = extraTools();
  if (index < 0 || index >= tools.size() || m_panel != Panel::MoreTools) {
    return QRectF();
  }
  const QRectF panel = panelRect(ctx);
  if (panel.isEmpty()) { return QRectF(); }
  constexpr int    cols  = 3;
  constexpr double pad   = 8.0;
  constexpr double gap   = 6.0;
  const double     cellW = (panel.width() - 2 * pad - (cols - 1) * gap) / cols;
  const double     cellH = 28.0;
  const int        col   = index % cols;
  const int        row   = index / cols;
  return QRectF(panel.left() + pad + col * (cellW + gap),
                panel.top() + pad + row * (cellH + gap),
                cellW,
                cellH);
}

int OverlayToolbar::extraToolIndexAt(const Context& ctx,
                                     const QPointF& position) const {
  if (m_panel != Panel::MoreTools) { return -1; }
  const QVector<ToolKind> tools = extraTools();
  for (int i = 0; i < tools.size(); ++i) {
    if (extraToolRect(ctx, i).contains(position)) { return i; }
  }
  return -1;
}

int OverlayToolbar::colorIndexAt(const Context& ctx,
                                 const QPointF& position) const {
  if (m_panel != Panel::Color) { return -1; }
  const QVector<QColor> colors = palette();
  for (int i = 0; i < colors.size(); ++i) {
    if (swatchRect(ctx, i).contains(position)) { return i; }
  }
  return -1;
}

QRectF OverlayToolbar::widthTrackRect(const Context& ctx) const {
  const QRectF panel = panelRect(ctx);
  if (m_panel != Panel::Width || panel.isEmpty()) { return QRectF(); }
  return QRectF(panel.left() + 16, panel.top() + 36, panel.width() - 32, 4);
}

QRectF OverlayToolbar::widthHandleRect(const Context& ctx) const {
  const QRectF track = widthTrackRect(ctx);
  if (track.isEmpty()) { return QRectF(); }
  const double span = qMax(1, maxWidth() - minWidth());
  const double t    = double(ctx.annotationWidth - minWidth()) / double(span);
  const double x    = track.left() + t * track.width();
  return QRectF(x - 7.0, track.center().y() - 7.0, 14.0, 14.0);
}

int OverlayToolbar::widthFromPosition(const Context& ctx,
                                      const QPointF& position) const {
  const QRectF track = widthTrackRect(ctx);
  if (track.isEmpty()) { return ctx.annotationWidth; }
  const double t
      = qBound(0.0,
               (position.x() - track.left()) / qMax(1.0, track.width()),
               1.0);
  return minWidth() + qRound(t * (maxWidth() - minWidth()));
}

QString OverlayToolbar::selectionSizeText(const Context& ctx) const {
  const QString base
      = QStringLiteral("%1 × %2")
            .arg(ScreenMapper::roundCoord(ctx.logicalSelection.width()))
            .arg(ScreenMapper::roundCoord(ctx.logicalSelection.height()));
  return ctx.aspectRatioLocked ? (base + QStringLiteral(" [Lock]")) : base;
}

QVector<OverlayToolbar::BarCell> OverlayToolbar::buildBarCells(
    const Context& ctx) const {
  using Kind                    = BarCell::Kind;
  const QVector<ToolKind> tools = toolOrder();
  QVector<Kind>           actions{Kind::Ocr,
                                  Kind::Qr,
                                  Kind::Editor,
                                  Kind::Scroll,
                                  Kind::Record,
                                  Kind::Pin,
                                  Kind::Save,
                                  Kind::Confirm,
                                  Kind::Cancel};
  if (ctx.liveAvailable) {
    actions.insert(actions.indexOf(Kind::Save), Kind::LivePin);
  }
  const double available
      = ctx.surfaceSize.width() - 16.0 - 2 * kBarPad;  // 8 px margin each side.
  const int count
      = int(tools.size() + actions.size()) + 3;  // MoreTools + Color + Width.
  const int    buttonWidth = count * kBtnSize + (count - 1) * kBtnGap;
  const int    groupGap = available >= buttonWidth + 3 * (kGroupGap - kBtnGap)
                              ? kGroupGap
                              : kBtnGap;
  const double oneRow   = buttonWidth + 3 * (groupGap - kBtnGap);
  const QFontMetricsF metrics(ctx.font);
  const double        labelWidth
      = qMax(metrics.horizontalAdvance(selectionSizeText(ctx)),
             metrics.horizontalAdvance(QStringLiteral("8888 × 8888")))
        + kGroupGap;
  const bool   showSize = oneRow + labelWidth + groupGap <= available;
  const double actionWidth
      = actions.size() * (kBtnSize + kBtnGap) - kBtnGap + groupGap - kBtnGap;

  QVector<BarCell> cells;
  double           x   = kBarPad;
  double           y   = 0;
  const auto       add = [&](Kind kind, bool newGroup = false) -> BarCell& {
    const double w = kind == Kind::SizeText ? labelWidth : kBtnSize;
    if (x > kBarPad) { x += newGroup ? groupGap : kBtnGap; }
    // On narrow screens, wrap the action group as a block before individual
    // buttons so actions stay clickable.
    const double needed = kind == Kind::Ocr ? actionWidth : w;
    if (x > kBarPad && x + needed > kBarPad + available) {
      x = kBarPad;
      y += kBarHeight;
    }
    BarCell cell;
    cell.kind            = kind;
    cell.separatorBefore = newGroup && x > kBarPad && groupGap > kBtnGap;
    cell.rect = QRectF(x, y + (kBarHeight - kBtnSize) / 2.0, w, kBtnSize);
    x += w;
    cells.append(cell);
    return cells.last();
  };
  for (int i = 0; i < tools.size(); ++i) {
    BarCell& cell  = add(Kind::Tool);
    cell.tool      = tools.at(i);
    cell.keyNumber = i < 9 ? i + 1 : 0;
  }
  add(Kind::MoreTools);
  add(Kind::ColorSwatch, true);
  add(Kind::WidthPicker);
  if (showSize) { add(Kind::SizeText, true); }
  for (const Kind kind : actions) {
    add(kind, kind == Kind::Ocr || kind == Kind::Pin);
  }
  return cells;
}

QSizeF OverlayToolbar::toolbarSize(const Context& ctx) const {
  const QVector<BarCell> cells = buildBarCells(ctx);
  double                 right = 0.0;
  for (const BarCell& cell : cells) { right = qMax(right, cell.rect.right()); }
  return QSizeF(right + kBarPad,
                cells.last().rect.center().y() + kBarHeight / 2.0);
}

QRectF OverlayToolbar::toolbarRect(const Context& ctx) const {
  const QSizeF size      = toolbarSize(ctx);
  const QRectF selection = ctx.localSelection;
  const QRectF full(0, 0, ctx.surfaceSize.width(), ctx.surfaceSize.height());
  const double margin = 8.0;

  // Prefer below the selection; fall back to above or clamp inside the
  // viewport.
  double y = selection.bottom() + margin;
  if (y + size.height() > full.bottom() - margin) {
    y = selection.top() - size.height() - margin;
  }
  if (y < margin) {
    y = qBound(margin,
               selection.bottom() + margin,
               qMax(margin, full.bottom() - size.height() - margin));
  }

  double x = selection.left();
  x = qBound(margin, x, qMax(margin, full.right() - size.width() - margin));
  return QRectF(x, y, size.width(), size.height());
}

QVector<OverlayToolbar::BarCell> OverlayToolbar::barCells(
    const Context& ctx) const {
  QVector<BarCell> cells  = buildBarCells(ctx);
  const QPointF    origin = toolbarRect(ctx).topLeft();
  for (BarCell& cell : cells) { cell.rect.translate(origin); }
  return cells;
}

QVector<OverlayToolbar::ToolButton> OverlayToolbar::toolButtons(
    const Context& ctx) const {
  QVector<ToolButton>    buttons;
  const QVector<BarCell> cells = barCells(ctx);
  for (const BarCell& cell : cells) {
    if (cell.kind == BarCell::Kind::Tool) {
      buttons.append({cell.tool, cell.rect, cell.keyNumber});
    }
  }
  return buttons;
}

QVector<OverlayToolbar::ActionButton> OverlayToolbar::actionButtons(
    const Context& ctx) const {
  QVector<ActionButton>  buttons;
  const QVector<BarCell> cells = barCells(ctx);
  for (const BarCell& cell : cells) {
    if (cell.kind == BarCell::Kind::Confirm) {
      buttons.append({true, cell.rect});
    } else if (cell.kind == BarCell::Kind::Cancel) {
      buttons.append({false, cell.rect});
    }
  }
  return buttons;
}

int OverlayToolbar::cellIndexAt(const Context& ctx,
                                const QPointF& position) const {
  const QVector<BarCell> cells = barCells(ctx);
  for (int i = 0; i < cells.size(); ++i) {
    if (cells.at(i).rect.contains(position)) { return i; }
  }
  return -1;
}

void OverlayToolbar::draw(QPainter& painter, const Context& ctx) const {
  const QRectF bar = toolbarRect(ctx);
  painter.save();
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setPen(QPen(kBarBorder, 1.0));
  painter.setBrush(kBarBg);
  painter.drawRoundedRect(bar, 8, 8);

  const QVector<BarCell> cells = barCells(ctx);
  const QRectF           iconBox
      = QRectF(0, 0, kBtnSize - 2 * kIconInset, kBtnSize - 2 * kIconInset);
  const bool hasBarcodes
      = ctx.detectedBarcodes && !ctx.detectedBarcodes->isEmpty();

  for (int i = 0; i < cells.size(); ++i) {
    const BarCell& cell = cells.at(i);
    if (cell.separatorBefore) {
      const double sx = cell.rect.left() - kGroupGap / 2.0;
      painter.setPen(QPen(kSeparator, 1.0));
      const double cy = cell.rect.center().y();
      painter.drawLine(QPointF(sx, cy - 12), QPointF(sx, cy + 12));
    }

    const bool hovered = (i == m_hoverCell);
    const bool pressed = (i == m_pressedCell);
    QRectF     box     = cell.rect;
    box.moveTopLeft(cell.rect.topLeft() + QPointF(kIconInset, kIconInset));
    box.setSize(iconBox.size());

    switch (cell.kind) {
      case BarCell::Kind::Tool: {
        const bool active = (cell.tool == ctx.currentTool);
        if (pressed || active || hovered) {
          painter.setPen(Qt::NoPen);
          painter.setBrush(pressed ? kBtnPress
                                   : (active ? kBtnActive : kBtnHover));
          painter.drawRoundedRect(cell.rect, 6, 6);
        }
        const QColor  tint      = active ? kAccent : kIconColor;
        const QPixmap themeIcon = ui::tintedIcon(toolIconFor(cell.tool),
                                                 box.size().toSize(),
                                                 ctx.devicePixelRatio,
                                                 tint);
        if (!themeIcon.isNull()) {
          painter.drawPixmap(box, themeIcon, QRectF(themeIcon.rect()));
        } else {
          drawToolIcon(painter, cell.tool, box, tint);
        }
        break;
      }
      case BarCell::Kind::MoreTools: {
        const bool active = (m_panel == Panel::MoreTools)
                            || extraTools().contains(ctx.currentTool);
        if (pressed || active || hovered) {
          painter.setPen(Qt::NoPen);
          painter.setBrush(pressed ? kBtnPress
                                   : (active ? kBtnActive : kBtnHover));
          painter.drawRoundedRect(cell.rect, 6, 6);
        }
        const QColor dotColor = active ? kAccent : kIconColor;
        painter.setPen(Qt::NoPen);
        painter.setBrush(dotColor);
        const double cy = cell.rect.center().y();
        const double cx = cell.rect.center().x();
        for (const double dx : {-5.5, 0.0, 5.5}) {
          painter.drawEllipse(QPointF(cx + dx, cy), 1.8, 1.8);
        }
        break;
      }
      case BarCell::Kind::ColorSwatch: {
        if (pressed || m_panel == Panel::Color || hovered) {
          painter.setPen(Qt::NoPen);
          painter.setBrush(
              pressed ? kBtnPress
                      : (m_panel == Panel::Color ? kBtnActive : kBtnHover));
          painter.drawRoundedRect(cell.rect, 6, 6);
        }
        const double inset = kIconInset - 1.0;
        drawSwatch(painter,
                   cell.rect.adjusted(inset, inset, -inset, -inset),
                   ctx.annotationColor,
                   false,
                   false);
        break;
      }
      case BarCell::Kind::WidthPicker: {
        if (pressed || m_panel == Panel::Width || hovered) {
          painter.setPen(Qt::NoPen);
          painter.setBrush(
              pressed ? kBtnPress
                      : (m_panel == Panel::Width ? kBtnActive : kBtnHover));
          painter.drawRoundedRect(cell.rect, 6, 6);
        }
        const double thickness
            = qBound(2.0, double(ctx.annotationWidth), box.height());
        painter.setPen(Qt::NoPen);
        painter.setBrush(kIconColor);
        painter.drawRoundedRect(QRectF(box.left(),
                                       box.center().y() - thickness / 2.0,
                                       box.width(),
                                       thickness),
                                thickness / 2.0,
                                thickness / 2.0);
        break;
      }
      case BarCell::Kind::SizeText:
        painter.setPen(kSizeTextColor);
        painter.drawText(cell.rect, Qt::AlignCenter, selectionSizeText(ctx));
        break;
      case BarCell::Kind::LivePin: {
        painter.save();
        if (pressed || hovered) {
          painter.setPen(Qt::NoPen);
          painter.setBrush(pressed ? kBtnPress : kBtnHover);
          painter.drawRoundedRect(cell.rect, 6, 6);
        }
        painter.translate(box.topLeft());
        painter.scale(box.width() / 20., box.height() / 20.);
        painter.setPen(
            QPen(kIconColor, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(Qt::NoBrush);
        if (!ctx.liveTargetValid) { painter.setOpacity(.38); }
        painter.drawRoundedRect(QRectF(1.5, 2.5, 17, 15), 2, 2);
        painter.drawLine(QPointF(2, 6), QPointF(18, 6));
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(67, 213, 160));
        painter.drawPolygon(QPolygonF{{8, 8}, {14, 11.5}, {8, 15}});
        painter.restore();
        break;
      }
      case BarCell::Kind::Editor: {
        painter.save();
        if (pressed || hovered) {
          painter.setPen(Qt::NoPen);
          painter.setBrush(pressed ? kBtnPress : kBtnHover);
          painter.drawRoundedRect(cell.rect, 6, 6);
        }
        painter.translate(box.topLeft());
        painter.scale(box.width() / 20.0, box.height() / 20.0);
        painter.setPen(
            QPen(kIconColor, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(Qt::NoBrush);
        painter.drawPolygon(QPolygonF{{10, 1}, {19, 5.5}, {10, 10}, {1, 5.5}});
        for (const double y : {10., 14.5}) {
          painter.drawPolyline(QPolygonF{{1, y}, {10, y + 4.5}, {19, y}});
        }
        painter.restore();
        break;
      }
      case BarCell::Kind::Qr: {
        painter.save();
        painter.setPen(Qt::NoPen);
        if (pressed || hovered) {
          painter.setBrush(pressed ? kBtnPress : kBtnHover);
          painter.drawRoundedRect(cell.rect, 6, 6);
        }
        painter.translate(box.topLeft());
        painter.scale(box.width() / 16.0, box.height() / 16.0);
        painter.setBrush(kIconColor);
        for (const QPoint origin : {QPoint(0, 0), QPoint(9, 0), QPoint(0, 9)}) {
          painter.setPen(QPen(kIconColor, 1.6));
          painter.setBrush(Qt::NoBrush);
          painter.drawRect(QRectF(origin + QPoint(1, 1), QSizeF(5, 5)));
          painter.fillRect(QRectF(origin + QPoint(3, 3), QSizeF(1.4, 1.4)),
                           kIconColor);
        }
        for (const QPoint dot : {QPoint(9, 9),
                                 QPoint(13, 9),
                                 QPoint(11, 11),
                                 QPoint(9, 14),
                                 QPoint(14, 13)}) {
          painter.fillRect(QRectF(dot, QSizeF(2, 2)), kIconColor);
        }
        painter.restore();
        if (hasBarcodes) {
          painter.save();
          painter.setPen(QPen(QColor(20, 24, 28), 1.2));
          painter.setBrush(QColor(52, 211, 153));
          painter.drawEllipse(
              QPointF(cell.rect.right() - 5.0, cell.rect.top() + 5.0),
              3.5,
              3.5);
          painter.restore();
        }
        break;
      }
      case BarCell::Kind::Ocr: {
        if (pressed || hovered) {
          painter.setPen(Qt::NoPen);
          painter.setBrush(pressed ? kBtnPress : kBtnHover);
          painter.drawRoundedRect(cell.rect, 6, 6);
        }
        drawOcrIcon(painter, box, kIconColor);
        break;
      }
      case BarCell::Kind::Scroll: {
        if (pressed || hovered) {
          painter.setPen(Qt::NoPen);
          painter.setBrush(pressed ? kBtnPress : kBtnHover);
          painter.drawRoundedRect(cell.rect, 6, 6);
        }
        drawScrollIcon(painter, box, kIconColor);
        break;
      }
      case BarCell::Kind::Record: {
        if (pressed || hovered) {
          painter.setPen(Qt::NoPen);
          painter.setBrush(pressed ? kBtnPress : kBtnHover);
          painter.drawRoundedRect(cell.rect, 6, 6);
        }
        painter.save();
        painter.translate(box.topLeft());
        painter.setPen(
            QPen(kIconColor, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(QRectF(0.5, 3, 12, 12), 2, 2);
        const QPointF lens[]{{12.5, 7}, {17.5, 4}, {17.5, 14}, {12.5, 11}};
        painter.drawPolygon(lens, 4);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(0xff, 0x5b, 0x62));
        painter.drawEllipse(QPointF(6.5, 9), 3, 3);
        painter.restore();
        break;
      }
      case BarCell::Kind::Pin: {
        if (pressed || hovered) {
          painter.setPen(Qt::NoPen);
          painter.setBrush(pressed ? kBtnPress : kBtnHover);
          painter.drawRoundedRect(cell.rect, 6, 6);
        }
        drawPinIcon(painter, box, kIconColor);
        break;
      }
      case BarCell::Kind::Save: {
        if (pressed || hovered) {
          painter.setPen(Qt::NoPen);
          painter.setBrush(pressed ? kBtnPress : kBtnHover);
          painter.drawRoundedRect(cell.rect, 6, 6);
        }
        const QPixmap icon = ui::tintedIcon(ui::iconSave(),
                                            box.size().toSize(),
                                            ctx.devicePixelRatio,
                                            kIconColor);
        if (!icon.isNull()) {
          painter.drawPixmap(box, icon, QRectF(icon.rect()));
        } else {
          painter.save();
          painter.setPen(QPen(kIconColor, 1.6, Qt::SolidLine, Qt::RoundCap));
          painter.setBrush(Qt::NoBrush);
          painter.translate(box.topLeft());
          const QPointF outline[]{{1, 1}, {13, 1}, {17, 5}, {17, 17}, {1, 17}};
          painter.drawPolygon(outline, 5);
          painter.drawRect(QRectF(5, 1, 7, 5));
          painter.drawRect(QRectF(5, 10, 8, 7));
          painter.restore();
        }
        break;
      }
      case BarCell::Kind::Confirm:
      case BarCell::Kind::Cancel: {
        const bool confirm = (cell.kind == BarCell::Kind::Confirm);
        if (confirm) {
          painter.setPen(Qt::NoPen);
          painter.setBrush(pressed ? QColor(0x2f, 0x92, 0xdb) : kAccent);
          painter.drawRoundedRect(cell.rect, 6, 6);
        } else if (hovered || pressed) {
          painter.setPen(Qt::NoPen);
          painter.setBrush(pressed ? kBtnPress : kBtnHover);
          painter.drawRoundedRect(cell.rect, 6, 6);
        }
        drawActionIcon(painter,
                       confirm,
                       box,
                       confirm ? QColor(255, 255, 255) : kIconColor);
        break;
      }
    }
  }

  // Suppress hover tooltips while a popup panel is open to avoid overlapping
  // them.
  if (m_hoverCell >= 0 && m_hoverCell < cells.size() && m_pressedCell < 0
      && m_panel == Panel::None) {
    drawCellBubble(painter, ctx, cells.at(m_hoverCell));
  }
  painter.restore();
}

void OverlayToolbar::drawCellBubble(QPainter&      painter,
                                    const Context& ctx,
                                    const BarCell& cell) const {
  QString text;
  switch (cell.kind) {
    case BarCell::Kind::Tool:
      text = toolName(cell.tool);
      if (cell.keyNumber > 0) {
        text += QStringLiteral("  %1").arg(cell.keyNumber);
      }
      break;
    case BarCell::Kind::Confirm:
      text = i18n::tr("Done  Enter    Copy  Ctrl+C / Double-click");
      break;
    case BarCell::Kind::Pin:
      text = i18n::tr("Pin  Ctrl+T / Middle-click");
      break;
    case BarCell::Kind::Save:
      text = i18n::tr("Save  Ctrl+S    Quick Save  Ctrl+Shift+S");
      break;
    case BarCell::Kind::Scroll:
      text = i18n::tr("Scrolling Capture  Ctrl+L");
      break;
    case BarCell::Kind::Record:
      text = i18n::tr("Record Region  Ctrl+G");
      break;
    case BarCell::Kind::LivePin:
      text
          = ctx.liveTargetValid
                ? i18n::tr("Live Window Pin  Ctrl+Shift+T")
                : i18n::tr("Please select the content area of the same window");
      break;
    case BarCell::Kind::Editor:
      text = i18n::tr("Open Layer Editor  E");
      break;
    case BarCell::Kind::Qr:
      if (ctx.detectedBarcodes && !ctx.detectedBarcodes->isEmpty()) {
        const auto& first   = ctx.detectedBarcodes->first();
        QString     preview = first.text.simplified();
        if (preview.size() > 36) {
          preview = preview.left(35) + QStringLiteral("…");
        }
        text = i18n::tr("Auto-detected %1 code(s) (%2: %3)  Q")
                   .arg(ctx.detectedBarcodes->size())
                   .arg(first.format, preview);
      } else {
        text = i18n::tr("Scan QR / Barcode  Q");
      }
      break;
    case BarCell::Kind::Ocr:
      text = i18n::tr("Recognize  Shift+C    Recognize & Copy  Ctrl+Shift+C");
      break;
    case BarCell::Kind::MoreTools:
      if (extraTools().contains(ctx.currentTool)) {
        text = i18n::tr("More Annotations · Current: %1")
                   .arg(toolName(ctx.currentTool));
      } else {
        text = i18n::tr(
            "More Annotations (Polyline / Spotlight / Magnifier / Watermark / "
            "Eraser / De-watermark)");
      }
      break;
    case BarCell::Kind::ColorSwatch:
      text = i18n::tr("Color  %1    Alt Zoom · C Pick")
                 .arg(ctx.annotationColor.name());
      break;
    case BarCell::Kind::WidthPicker:
      text = i18n::tr("Thickness  %1 px").arg(ctx.annotationWidth);
      break;
    case BarCell::Kind::Cancel:
      text = i18n::tr("Cancel  Esc");
      break;
    case BarCell::Kind::SizeText:
      return;
  }

  const QFontMetricsF metrics(ctx.font);
  const double        w     = metrics.horizontalAdvance(text) + 18;
  const double        h     = metrics.height() + 9;
  const double        surfW = ctx.surfaceSize.width();
  const double        surfH = ctx.surfaceSize.height();

  // Place tooltip on the side away from the selection so it does not cover
  // annotations.
  const QRectF bar               = toolbarRect(ctx);
  const QRectF selection         = ctx.localSelection;
  const bool   barBelowSelection = bar.top() >= selection.bottom();
  double       y = barBelowSelection ? bar.bottom() + 6 : bar.top() - h - 6;
  if (y < 4 || y + h > surfH - 4) {
    y = barBelowSelection ? bar.top() - h - 6 : bar.bottom() + 6;
  }
  if (y < 4 || y + h > surfH - 4) {
    y = qBound(4.0, y, qMax(4.0, surfH - h - 4));
  }

  QRectF box(cell.rect.center().x() - w / 2.0, y, w, h);
  box.moveLeft(qBound(4.0, box.left(), qMax(4.0, surfW - w - 4)));

  const QColor previousPen = painter.pen().color();
  painter.setPen(Qt::NoPen);
  painter.setBrush(QColor(0, 0, 0, 216));
  painter.drawRoundedRect(box, 5, 5);
  painter.setPen(QColor(240, 243, 248));
  painter.drawText(box, Qt::AlignCenter, text);
  painter.setPen(previousPen);
}

void OverlayToolbar::drawSwatch(QPainter&     painter,
                                const QRectF& box,
                                const QColor& color,
                                bool          selected,
                                bool          hovered) {
  if (box.isEmpty()) { return; }
  painter.setPen(Qt::NoPen);
  painter.setBrush(color);
  painter.drawRoundedRect(box, 5, 5);
  if (selected || hovered) {
    painter.setPen(QPen(selected ? kAccent : QColor(255, 255, 255, 190),
                        selected ? 2.5 : 1.5));
    painter.setBrush(Qt::NoBrush);
    painter.drawRoundedRect(box.adjusted(-2.0, -2.0, 2.0, 2.0), 7, 7);
  }
}

void OverlayToolbar::drawPanel(QPainter& painter, const Context& ctx) const {
  if (m_panel == Panel::None) { return; }
  const QRectF panel = panelRect(ctx);
  if (panel.isEmpty()) { return; }

  painter.save();
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setPen(QPen(kBarBorder, 1.0));
  painter.setBrush(kBarBg);
  painter.drawRoundedRect(panel, 8, 8);

  if (m_panel == Panel::Color) {
    const QVector<QColor> colors = palette();
    for (int i = 0; i < colors.size(); ++i) {
      drawSwatch(painter,
                 swatchRect(ctx, i),
                 colors.at(i),
                 colors.at(i) == ctx.annotationColor,
                 i == m_hoverSwatch);
    }
  } else if (m_panel == Panel::MoreTools) {
    const QVector<ToolKind> tools     = extraTools();
    QFont                   labelFont = ctx.font;
    labelFont.setPixelSize(11);
    painter.setFont(labelFont);
    for (int i = 0; i < tools.size(); ++i) {
      const ToolKind kind    = tools.at(i);
      const QRectF   r       = extraToolRect(ctx, i);
      const bool     active  = (ctx.currentTool == kind);
      const bool     hovered = (i == m_hoverExtraTool);
      if (active || hovered) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(active ? kBtnActive : kBtnHover);
        painter.drawRoundedRect(r, 5, 5);
      }
      const QColor tint = active ? kAccent : kIconColor;
      const QRectF iconBox(r.left() + 6, r.center().y() - 7, 14, 14);
      drawToolIcon(painter, kind, iconBox, tint);
      painter.setPen(tint);
      painter.drawText(QRectF(iconBox.right() + 4,
                              r.top(),
                              r.right() - iconBox.right() - 6,
                              r.height()),
                       Qt::AlignLeft | Qt::AlignVCenter,
                       toolName(kind));
    }
  } else {
    const QRectF track  = widthTrackRect(ctx);
    const QRectF handle = widthHandleRect(ctx);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(255, 255, 255, 42));
    painter.drawRoundedRect(track, 2, 2);
    QRectF filled = track;
    filled.setRight(handle.center().x());
    painter.setBrush(kAccent);
    painter.drawRoundedRect(filled, 2, 2);
    painter.setBrush(m_hoverWidthHandle || m_widthDragging
                         ? kAccent
                         : QColor(240, 243, 248));
    painter.setPen(QPen(QColor(20, 22, 26), 1.0));
    painter.drawEllipse(handle);
    painter.setPen(kSizeTextColor);
    painter.drawText(
        QRectF(panel.left() + 12, panel.top() + 6, panel.width() - 24, 16),
        Qt::AlignLeft | Qt::AlignVCenter,
        i18n::tr("Thickness %1 px").arg(ctx.annotationWidth));
  }
  painter.restore();
}

void OverlayToolbar::drawToolIcon(QPainter&     painter,
                                  ToolKind      kind,
                                  const QRectF& box,
                                  const QColor& color) {
  painter.save();
  painter.setRenderHint(QPainter::Antialiasing, true);
  const double w = box.width();
  const double h = box.height();
  QPen         pen(color, 1.6);
  pen.setJoinStyle(Qt::RoundJoin);
  pen.setCapStyle(Qt::RoundCap);
  painter.setPen(pen);
  painter.setBrush(Qt::NoBrush);

  switch (kind) {
    case ToolKind::Select: {
      QPainterPath path;
      path.moveTo(box.left() + w * 0.30, box.top());
      path.lineTo(box.left() + w * 0.30, box.top() + h * 0.92);
      path.lineTo(box.left() + w * 0.49, box.top() + h * 0.72);
      path.lineTo(box.left() + w * 0.62, box.bottom());
      path.lineTo(box.left() + w * 0.76, box.top() + h * 0.93);
      path.lineTo(box.left() + w * 0.63, box.top() + h * 0.66);
      path.lineTo(box.left() + w * 0.86, box.top() + h * 0.63);
      path.closeSubpath();
      painter.drawPath(path);
      break;
    }
    case ToolKind::Rectangle:
      painter.drawRoundedRect(
          QRectF(box.left(), box.top() + h * 0.14, w, h * 0.72),
          1.5,
          1.5);
      break;
    case ToolKind::Ellipse:
      painter.drawEllipse(
          QRectF(box.left(), box.top() + h * 0.12, w, h * 0.76));
      break;
    case ToolKind::Arrow: {
      const QPointF tail(box.left() + w * 0.12, box.bottom() - h * 0.12);
      const QPointF head(box.right() - w * 0.12, box.top() + h * 0.12);
      painter.drawLine(tail, head);
      const double angle = std::atan2(head.y() - tail.y(), head.x() - tail.x());
      const double length = w * 0.34;
      for (const double offset : {-0.55, 0.55}) {
        painter.drawLine(
            head,
            head
                - QPointF(std::cos(angle + offset), std::sin(angle + offset))
                      * length);
      }
      break;
    }
    case ToolKind::Pen: {
      QPainterPath path;
      path.moveTo(box.left(), box.bottom() - h * 0.25);
      path.cubicTo(box.left() + w * 0.25,
                   box.top() - h * 0.15,
                   box.left() + w * 0.55,
                   box.bottom() + h * 0.15,
                   box.right(),
                   box.top() + h * 0.25);
      painter.drawPath(path);
      break;
    }
    case ToolKind::Highlight: {
      QColor highlight = color;
      highlight.setAlpha(120);
      QPen highlighter(highlight, qMax(3.0, h * 0.38));
      highlighter.setCapStyle(Qt::FlatCap);
      painter.setPen(highlighter);
      painter.drawLine(QPointF(box.left() + w * 0.08, box.bottom() - h * 0.18),
                       QPointF(box.right() - w * 0.08, box.top() + h * 0.18));
      break;
    }
    case ToolKind::Text:
      painter.drawLine(QPointF(box.left() + w * 0.08, box.top() + h * 0.12),
                       QPointF(box.right() - w * 0.08, box.top() + h * 0.12));
      painter.drawLine(QPointF(box.center().x(), box.top() + h * 0.12),
                       QPointF(box.center().x(), box.bottom() - h * 0.06));
      break;
    case ToolKind::Number: {
      painter.setPen(Qt::NoPen);
      painter.setBrush(color);
      painter.drawEllipse(QRectF(box.left() + w * 0.11,
                                 box.top() + h * 0.11,
                                 w * 0.78,
                                 h * 0.78));
      QPen digit(QColor(22, 24, 28), 1.3);
      digit.setJoinStyle(Qt::RoundJoin);
      digit.setCapStyle(Qt::RoundCap);
      painter.setPen(digit);
      painter.setBrush(Qt::NoBrush);
      QPainterPath one;
      one.moveTo(box.center().x() - w * 0.12, box.top() + h * 0.42);
      one.lineTo(box.center().x() + w * 0.01, box.top() + h * 0.31);
      one.lineTo(box.center().x() + w * 0.01, box.top() + h * 0.71);
      one.moveTo(box.center().x() - w * 0.10, box.top() + h * 0.71);
      one.lineTo(box.center().x() + w * 0.12, box.top() + h * 0.71);
      painter.drawPath(one);
      break;
    }
    case ToolKind::Blur: {
      painter.drawRoundedRect(
          QRectF(box.left(), box.top() + h * 0.16, w, h * 0.68),
          2,
          2);
      QColor soft = color;
      soft.setAlpha(110);
      painter.setPen(Qt::NoPen);
      painter.setBrush(soft);
      painter.drawEllipse(box.center(), w * 0.17, h * 0.17);
      break;
    }
    case ToolKind::Mosaic: {
      const QRectF frame(box.left(), box.top() + h * 0.14, w, h * 0.72);
      painter.drawRect(frame);
      painter.setPen(Qt::NoPen);
      painter.setBrush(color);
      const double cw = frame.width() / 2.0;
      const double ch = frame.height() / 2.0;
      painter.drawRect(QRectF(frame.left(), frame.top(), cw, ch));
      painter.drawRect(QRectF(frame.left() + cw, frame.top() + ch, cw, ch));
      break;
    }
    case ToolKind::Polyline: {
      QPainterPath path;
      path.moveTo(box.left() + w * 0.10, box.bottom() - h * 0.20);
      path.lineTo(box.left() + w * 0.44, box.top() + h * 0.22);
      path.lineTo(box.right() - w * 0.10, box.bottom() - h * 0.30);
      painter.drawPath(path);
      break;
    }
    case ToolKind::Spotlight: {
      painter.drawRoundedRect(QRectF(box.left() + w * 0.06,
                                     box.top() + h * 0.14,
                                     w * 0.88,
                                     h * 0.72),
                              2,
                              2);
      painter.drawEllipse(box.center(), w * 0.22, h * 0.22);
      break;
    }
    case ToolKind::Magnifier: {
      painter.drawEllipse(QRectF(box.left() + w * 0.08,
                                 box.top() + h * 0.08,
                                 w * 0.62,
                                 h * 0.62));
      painter.drawLine(
          QPointF(box.left() + w * 0.60, box.top() + h * 0.60),
          QPointF(box.right() - w * 0.08, box.bottom() - h * 0.08));
      break;
    }
    case ToolKind::Watermark: {
      painter.drawLine(QPointF(box.left() + w * 0.10, box.bottom() - h * 0.16),
                       QPointF(box.right() - w * 0.10, box.top() + h * 0.16));
      painter.drawLine(QPointF(box.left() + w * 0.10, box.top() + h * 0.45),
                       QPointF(box.left() + w * 0.52, box.top() + h * 0.14));
      painter.drawLine(
          QPointF(box.left() + w * 0.48, box.bottom() - h * 0.14),
          QPointF(box.right() - w * 0.10, box.bottom() - h * 0.45));
      break;
    }
    case ToolKind::Eraser: {
      QPainterPath p;
      p.moveTo(box.left() + w * 0.26, box.bottom() - h * 0.14);
      p.lineTo(box.left() + w * 0.08, box.center().y() + h * 0.06);
      p.lineTo(box.center().x() + w * 0.04, box.top() + h * 0.14);
      p.lineTo(box.right() - w * 0.08, box.center().y() - h * 0.04);
      p.lineTo(box.center().x() + w * 0.06, box.bottom() - h * 0.14);
      p.closeSubpath();
      painter.drawPath(p);
      painter.drawLine(
          QPointF(box.left() + w * 0.26, box.bottom() - h * 0.14),
          QPointF(box.right() - w * 0.08, box.bottom() - h * 0.14));
      break;
    }
    case ToolKind::Inpaint: {
      const QPointF c = box.center();
      painter.drawLine(QPointF(c.x(), box.top() + h * 0.10),
                       QPointF(c.x(), box.bottom() - h * 0.10));
      painter.drawLine(QPointF(box.left() + w * 0.10, c.y()),
                       QPointF(box.right() - w * 0.10, c.y()));
      painter.drawLine(
          QPointF(box.left() + w * 0.24, box.top() + h * 0.24),
          QPointF(box.right() - w * 0.24, box.bottom() - h * 0.24));
      break;
    }
    default:
      break;
  }
  painter.restore();
}

void OverlayToolbar::drawOcrIcon(QPainter&     painter,
                                 const QRectF& box,
                                 const QColor& color) {
  painter.save();
  painter.setRenderHint(QPainter::Antialiasing, true);
  const double w = box.width();
  const double h = box.height();
  QPen         pen(color, 1.6);
  pen.setCapStyle(Qt::RoundCap);
  pen.setJoinStyle(Qt::RoundJoin);
  painter.setPen(pen);
  painter.setBrush(Qt::NoBrush);
  painter.drawRoundedRect(QRectF(box.left(), box.top() + h * 0.16, w, h * 0.68),
                          2,
                          2);
  painter.drawLine(QPointF(box.left() + w * 0.18, box.top() + h * 0.38),
                   QPointF(box.right() - w * 0.18, box.top() + h * 0.38));
  painter.drawLine(QPointF(box.left() + w * 0.18, box.top() + h * 0.60),
                   QPointF(box.left() + w * 0.62, box.top() + h * 0.60));
  painter.restore();
}

void OverlayToolbar::drawScrollIcon(QPainter&     painter,
                                    const QRectF& box,
                                    const QColor& color) {
  painter.save();
  painter.setRenderHint(QPainter::Antialiasing, true);
  const double w = box.width();
  const double h = box.height();
  QPen         pen(color, 1.6);
  pen.setCapStyle(Qt::RoundCap);
  painter.setPen(pen);
  painter.setBrush(Qt::NoBrush);
  painter.drawLine(QPointF(box.left(), box.top() + h * 0.12),
                   QPointF(box.right(), box.top() + h * 0.12));
  painter.drawLine(QPointF(box.left(), box.bottom() - h * 0.12),
                   QPointF(box.right(), box.bottom() - h * 0.12));
  const double cx = box.center().x();
  painter.drawLine(QPointF(cx, box.top() + h * 0.28),
                   QPointF(cx, box.bottom() - h * 0.32));
  painter.drawLine(QPointF(cx - w * 0.16, box.bottom() - h * 0.48),
                   QPointF(cx, box.bottom() - h * 0.32));
  painter.drawLine(QPointF(cx + w * 0.16, box.bottom() - h * 0.48),
                   QPointF(cx, box.bottom() - h * 0.32));
  painter.restore();
}

void OverlayToolbar::drawPinIcon(QPainter&     painter,
                                 const QRectF& box,
                                 const QColor& color) {
  painter.save();
  painter.setRenderHint(QPainter::Antialiasing, true);
  const double w = box.width();
  const double h = box.height();
  QPen         pen(color, 1.8);
  pen.setCapStyle(Qt::RoundCap);
  painter.setPen(pen);
  painter.setBrush(Qt::NoBrush);
  painter.drawLine(QPointF(box.left() + w * 0.20, box.bottom() - h * 0.12),
                   QPointF(box.left() + w * 0.58, box.top() + h * 0.46));
  painter.setPen(Qt::NoPen);
  painter.setBrush(color);
  painter.save();
  painter.translate(box.center().x() + w * 0.14, box.center().y() - h * 0.16);
  painter.rotate(45);
  painter.drawRoundedRect(QRectF(-w * 0.21, -h * 0.21, w * 0.42, h * 0.42),
                          2,
                          2);
  painter.restore();
  painter.restore();
}

void OverlayToolbar::drawActionIcon(QPainter&     painter,
                                    bool          confirm,
                                    const QRectF& box,
                                    const QColor& color) {
  painter.save();
  painter.setRenderHint(QPainter::Antialiasing, true);
  QPen pen(color, 2.0);
  pen.setJoinStyle(Qt::RoundJoin);
  pen.setCapStyle(Qt::RoundCap);
  painter.setPen(pen);
  painter.setBrush(Qt::NoBrush);
  if (confirm) {
    QPainterPath path;
    path.moveTo(box.left() + box.width() * 0.10,
                box.top() + box.height() * 0.54);
    path.lineTo(box.left() + box.width() * 0.38,
                box.top() + box.height() * 0.80);
    path.lineTo(box.left() + box.width() * 0.92,
                box.top() + box.height() * 0.18);
    painter.drawPath(path);
  } else {
    painter.drawLine(
        box.topLeft() + QPointF(box.width() * 0.14, box.height() * 0.14),
        box.bottomRight() - QPointF(box.width() * 0.14, box.height() * 0.14));
    painter.drawLine(
        box.topRight() + QPointF(-box.width() * 0.14, box.height() * 0.14),
        box.bottomLeft() + QPointF(box.width() * 0.14, -box.height() * 0.14));
  }
  painter.restore();
}

QString OverlayToolbar::toolIconDiagnostics() {
  QStringList             missing;
  const QVector<ToolKind> tools = toolOrder();
  for (ToolKind kind : tools) {
    if (toolIconFor(kind).isNull()) { missing << toolName(kind); }
  }
  return i18n::tr("Theme icons=%1/%2 missing=%3%4")
      .arg(tools.size() - missing.size())
      .arg(tools.size())
      .arg(missing.isEmpty() ? QStringLiteral("(none)")
                             : missing.join(QLatin1Char(',')))
      .arg(missing.isEmpty()
               ? QString()
               : i18n::tr("(These buttons use custom-drawn fallback)"));
}

}  // namespace pinpix
