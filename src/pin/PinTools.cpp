#include "pin/PinTools.h"

#include "editor/AnnotationCanvas.h"
#include "i18n/I18n.h"
#include "ui/Theme.h"

#include <QAbstractButton>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainterPath>
#include <QRadialGradient>
#include <functional>
#include <utility>

namespace pinpix {
namespace {

const QColor                 kAccent(61, 174, 255);
const QColor                 kInk(228, 232, 240);
const std::array<QColor, 8>  kColors{QColor(255, 64, 64),
                                     QColor(255, 140, 0),
                                     QColor(255, 214, 10),
                                     QColor(60, 200, 90),
                                     kAccent,
                                     QColor(150, 110, 255),
                                     QColor(Qt::white),
                                     QColor(24, 24, 28)};
constexpr std::array<int, 4> kWidths{2, 4, 6, 10};
constexpr int                kUndo   = PinTools::toolOrder.size();
constexpr int                kRedo   = kUndo + 1;
constexpr int                kDelete = kRedo + 1;
constexpr int kFirstColor = kDelete + 4;  // Delete, full editor, cancel, done
constexpr int kFirstWidth = kFirstColor + kColors.size();
constexpr int kGrip       = 18;
constexpr int kPad        = 4;
constexpr int kPitch      = ui::spec::buttonHeight + 4;

// Use uniform 20 x 20 logical coordinates to avoid blank buttons when theme
// icons are missing.
void drawTool(QPainter& p, ToolKind tool) {
  switch (tool) {
    case ToolKind::Select:
      p.drawPolygon(QPolygonF{{3, 2},
                              {17, 9},
                              {11, 10},
                              {15, 16},
                              {12, 18},
                              {8, 12},
                              {4, 16}});
      break;
    case ToolKind::Rectangle:
      p.drawRoundedRect(QRectF(2, 4, 16, 12), 1.5, 1.5);
      break;
    case ToolKind::Ellipse:
      p.drawEllipse(QRectF(2, 3, 16, 14));
      break;
    case ToolKind::Arrow:
      p.drawLine(3, 17, 17, 3);
      p.drawPolyline(QPolygonF{{8, 3}, {17, 3}, {17, 12}});
      break;
    case ToolKind::Pen: {
      QPainterPath path(QPointF(2, 15));
      path.cubicTo(6, -2, 12, 1, 8, 11);
      path.cubicTo(5, 20, 13, 6, 14, 12);
      path.quadTo(15, 17, 18, 13);
      p.drawPath(path);
      break;
    }
    case ToolKind::Highlight:
      p.drawPolygon(QPolygonF{{5, 11}, {14, 2}, {18, 6}, {9, 15}});
      p.drawLine(5, 14, 6, 15);
      p.drawLine(2, 18, 13, 18);
      break;
    case ToolKind::Text:
      p.drawPolyline(QPolygonF{{3, 7}, {3, 4}, {17, 4}, {17, 7}});
      p.drawLine(10, 4, 10, 17);
      p.drawLine(7, 17, 13, 17);
      break;
    case ToolKind::Number:
      p.drawEllipse(QRectF(2, 2, 16, 16));
      p.drawPolyline(QPolygonF{{8, 8}, {10, 6}, {10, 14}});
      break;
    case ToolKind::Mosaic:
      for (int i = 0; i < 9; ++i) {
        QColor c = p.pen().color();
        c.setAlpha(i % 2 ? 90 : 255);
        p.fillRect(2 + i % 3 * 6, 2 + i / 3 * 6, 4, 4, c);
      }
      break;
    case ToolKind::Blur: {
      QRadialGradient glow(QPointF(10, 10), 9);
      QColor          c = p.pen().color();
      glow.setColorAt(0.15, c);
      c.setAlpha(0);
      glow.setColorAt(1, c);
      p.fillRect(QRectF(1, 1, 18, 18), glow);
      p.drawEllipse(QRectF(2, 2, 16, 16));
      break;
    }
    default:
      break;
  }
}

class PinButton final : public QAbstractButton {
public:
  using Icon = std::function<void(QPainter&)>;
  PinButton(QWidget* parent, Icon draw, bool primary)
      : QAbstractButton(parent), m_draw(std::move(draw)), m_primary(primary) {
    setFocusPolicy(Qt::NoFocus);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
  }

  void paintEvent(QPaintEvent*) override {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    if (!isEnabled()) { p.setOpacity(0.35); }
    const bool   hover = underMouse() && isEnabled();
    const QColor active(61, 174, 255, hover ? 90 : 60);
    const QColor normal(255, 255, 255, hover ? 30 : 0);
    const QColor base = m_primary ? (hover ? kAccent.lighter(112) : kAccent)
                                  : (isChecked() ? active : normal);
    p.setPen(Qt::NoPen);
    p.setBrush(isDown() ? QColor(61, 174, 255, 170) : base);
    p.drawRoundedRect(rect(), ui::spec::buttonRadius, ui::spec::buttonRadius);
    if (isChecked()) {
      p.setBrush(kAccent);
      p.drawRoundedRect(QRectF(width() / 2.0 - 5, height() - 3, 10, 2), 1, 1);
    }
    const qreal size = qMin(ui::spec::iconSize, qMin(width(), height()));
    p.translate((width() - size) / 2, (height() - size) / 2);
    p.scale(size / 20, size / 20);
    p.setBrush(Qt::NoBrush);
    p.setPen(
        QPen(m_primary ? QColor(15, 28, 40) : (isChecked() ? kAccent : kInk),
             1.8,
             Qt::SolidLine,
             Qt::RoundCap,
             Qt::RoundJoin));
    m_draw(p);
  }

private:
  Icon m_draw;
  bool m_primary;
};

QRect clamped(QRect bar, const QRect& surface) {
  bar.moveLeft(
      qBound(surface.left(), bar.left(), surface.right() - bar.width() + 1));
  bar.moveTop(
      qBound(surface.top(), bar.top(), surface.bottom() - bar.height() + 1));
  return bar;
}

}  // namespace

PinTools::PinTools(AnnotationCanvas* canvas, QWidget* parent)
    : QWidget(parent), m_canvas(canvas) {
  setObjectName(QStringLiteral("pinTools"));
  setAccessibleName(i18n::tr("Pin Annotation Toolbar"));
  setAttribute(Qt::WA_NoMousePropagation);
  setCursor(Qt::OpenHandCursor);
  const auto add = [this](const QString&  name,
                          const QString&  label,
                          const QString&  key,
                          PinButton::Icon draw,
                          auto            action,
                          bool            primary = false) {
    auto* button = new PinButton(this, std::move(draw), primary);
    button->setObjectName(name);
    button->setText(label);
    button->setAccessibleName(label);
    button->setAccessibleDescription(key);
    button->installEventFilter(this);
    connect(button, &QAbstractButton::clicked, this, action);
    m_buttons.append(button);
    return button;
  };
  int index = 0;
  for (ToolKind tool : toolOrder) {
    const QString key = QString::number(++index % 10);
    add(
        QStringLiteral("tool") + key,
        toolName(tool),
        key,
        [tool](QPainter& p) { drawTool(p, tool); },
        [this, tool] { chooseTool(tool); })
        ->setCheckable(true);
  }
  const auto historyIcon = [](bool redo) {
    return [redo](QPainter& p) {
      if (redo) {
        p.translate(20, 0);
        p.scale(-1, 1);
      }
      p.drawPolyline(QPolygonF{{7, 3}, {2, 8}, {7, 13}});
      QPainterPath path(QPointF(2, 8));
      path.lineTo(10, 8);
      path.quadTo(18, 8, 18, 16);
      p.drawPath(path);
    };
  };
  add(QStringLiteral("undo"),
      i18n::tr("Undo"),
      QStringLiteral("Ctrl+Z"),
      historyIcon(false),
      [canvas] { canvas->undo(); });
  add(QStringLiteral("redo"),
      i18n::tr("Redo"),
      QStringLiteral("Ctrl+Shift+Z"),
      historyIcon(true),
      [canvas] { canvas->redo(); });
  add(
      QStringLiteral("delete"),
      i18n::tr("Delete Selected"),
      QStringLiteral("Delete"),
      [](QPainter& p) {
        p.drawLine(3, 5, 17, 5);
        p.drawLine(8, 2, 12, 2);
        p.drawPolyline(QPolygonF{{5, 5}, {6, 17}, {14, 17}, {15, 5}});
        p.drawLine(10, 9, 10, 13);
      },
      [canvas] { canvas->deleteSelected(); });
  add(
      QStringLiteral("editor"),
      i18n::tr("Full Editor"),
      QStringLiteral("Ctrl+E"),
      [](QPainter& p) {
        p.drawPolyline(QPolygonF{{8, 4}, {3, 4}, {3, 17}, {16, 17}, {16, 12}});
        p.drawPolyline(QPolygonF{{11, 3}, {17, 3}, {17, 9}});
        p.drawLine(17, 3, 8, 12);
      },
      [this] {
        m_canvas->finishTextEditing();
        emit editorRequested();
      });
  add(
      QStringLiteral("cancel"),
      i18n::tr("Cancel Annotation"),
      QStringLiteral("Esc"),
      [](QPainter& p) {
        p.drawLine(4, 4, 16, 16);
        p.drawLine(4, 16, 16, 4);
      },
      &PinTools::cancelled);
  add(
      QStringLiteral("accept"),
      i18n::tr("Done"),
      i18n::tr("Space / Enter"),
      [](QPainter& p) { p.drawPolyline(QPolygonF{{3, 10}, {8, 15}, {17, 5}}); },
      [this] {
        m_canvas->finishTextEditing();
        emit accepted();
      },
      true);

  const QStringList names{i18n::tr("Red"),
                          i18n::tr("Orange"),
                          i18n::tr("Yellow"),
                          i18n::tr("Green"),
                          i18n::tr("Blue"),
                          i18n::tr("Purple"),
                          i18n::tr("White"),
                          i18n::tr("Black")};
  for (int i = 0; i < int(kColors.size()); ++i) {
    const QColor color = kColors[i];
    add(
        QStringLiteral("color") + color.name(),
        names.at(i),
        color.name(),
        [color](QPainter& p) {
          p.setBrush(color);
          p.setPen(QPen(QColor(255, 255, 255, 110), 1));
          p.drawEllipse(QRectF(2, 2, 16, 16));
        },
        [this, color] {
          m_canvas->setColor(color);
          syncButtons();
        })
        ->setCheckable(true);
  }
  for (int width : kWidths) {
    add(
        QStringLiteral("width%1").arg(width),
        i18n::tr("Thickness"),
        QStringLiteral("%1 px").arg(width),
        [width](QPainter& p) {
          p.setBrush(p.pen().color());
          p.setPen(Qt::NoPen);
          p.drawEllipse(QPointF(10, 10), width / 2.0 + 1, width / 2.0 + 1);
        },
        [this, width] {
          m_canvas->setStrokeWidth(width);
          syncButtons();
        })
        ->setCheckable(true);
  }
  connect(canvas,
          &AnnotationCanvas::documentChanged,
          this,
          &PinTools::syncButtons);
  connect(canvas,
          &AnnotationCanvas::selectionChanged,
          this,
          &PinTools::syncButtons);
  connect(canvas,
          &AnnotationCanvas::textEditingChanged,
          this,
          [this](bool active) {
            // Share the QLineEdit undo stack with Ctrl+Z during text entry
            // without committing the draft early.
            if (active) {
              if (auto* edit = m_canvas->findChild<QLineEdit*>()) {
                connect(edit,
                        &QLineEdit::textChanged,
                        this,
                        &PinTools::syncButtons,
                        Qt::UniqueConnection);
              }
            }
            syncButtons();
          });
  syncButtons();
}

void PinTools::chooseTool(ToolKind tool) {
  m_canvas->finishTextEditing();
  m_canvas->setTool(tool);
  syncButtons();
}

void PinTools::syncButtons() {
  const auto& doc   = m_canvas->document();
  const int   index = m_canvas->selectedIndex();
  const auto* selected
      = index >= 0 && index < doc.count() && !m_canvas->isEditingText()
            ? &doc.at(index)
            : nullptr;
  const QColor color = selected ? selected->color : m_canvas->color();
  const int    width = selected ? selected->width : m_canvas->strokeWidth();
  for (int i = 0; i < int(toolOrder.size()); ++i) {
    m_buttons[i]->setChecked(m_canvas->tool() == toolOrder[i]);
  }
  auto* edit
      = m_canvas->isEditingText() ? m_canvas->findChild<QLineEdit*>() : nullptr;
  m_buttons[kUndo]->setEnabled(edit ? edit->isUndoAvailable() : doc.canUndo());
  m_buttons[kRedo]->setEnabled(edit ? edit->isRedoAvailable() : doc.canRedo());
  m_buttons[kDelete]->setEnabled(selected && !selected->locked);
  for (int i = 0; i < int(kColors.size()); ++i) {
    m_buttons[kFirstColor + i]->setChecked(color == kColors[i]);
  }
  const bool text
      = edit
        || (selected ? selected->kind : m_canvas->tool()) == ToolKind::Text;
  const auto label = text ? i18n::tr("Font Size") : i18n::tr("Thickness");
  for (int i = 0; i < int(kWidths.size()); ++i) {
    auto* button = m_buttons[kFirstWidth + i];
    button->setChecked(width == kWidths[i]);
    if (button->text() != label) {
      Annotation sample;
      sample.width     = kWidths[i];
      const int pixels = text ? sample.textFont().pixelSize() : sample.width;
      button->setText(label);
      button->setAccessibleName(label);
      button->setAccessibleDescription(QStringLiteral("%1 px").arg(pixels));
    }
  }
  update();
}

void PinTools::positionBar(const QRect& target) {
  if (geometry() == target) { return; }
  setGeometry(target);
  emit geometryChanged();
}

void PinTools::place(const QRect& pin, const QRect& surface) {
  syncButtons();
  m_surface = surface;
  if (surface.isEmpty()) {
    positionBar(QRect(surface.topLeft(), QSize(0, 0)));
    return;
  }
  if (m_moved && width() <= surface.width() && height() <= surface.height()
      && !size().isEmpty()) {
    positionBar(clamped(geometry(), surface));
    return;
  }

  // 16 columns put tools and styles on one row each; 8 and 4 columns wrap
  // accordingly. Hints occupy the last 4 cells, always painted inside this
  // surface to avoid standalone tooltip windows on layer-shell.
  const int count   = int(m_buttons.size());
  auto      arrange = [this, count](const QRect& bar, int columns, int pitch) {
    const int left = kPad + kGrip;
    for (int i = 0; i < count; ++i) {
      const QRect cell(left + i % columns * pitch,
                       kPad + i / columns * pitch,
                       pitch,
                       pitch);
      m_buttons[i]->setGeometry(cell.adjusted(2, 2, -2, -2));
    }
    m_hint = QRect(left + count % columns * pitch,
                   kPad + count / columns * pitch,
                   qMin(columns, 4) * pitch,
                   pitch);
    positionBar(bar);
  };
  for (int pitch = kPitch; pitch >= 6; --pitch) {
    // Prefer preserving original hit-target size; shrink cells only if the
    // entire screen cannot fit them.
    QRect fallback;
    int   fallbackColumns = 0;
    for (int columns : {16, 8, 4, 32, 2, 1}) {
      const QSize size(2 * kPad + kGrip + columns * pitch,
                       2 * kPad + (count / columns + 1) * pitch);
      if (size.width() > surface.width() || size.height() > surface.height()) {
        continue;
      }
      const int    x = pin.center().x() - size.width() / 2;
      const int    y = pin.center().y() - size.height() / 2;
      const QPoint below(x, pin.bottom() + 1 + ui::spec::gap);
      const QPoint above(x, pin.top() - size.height() - ui::spec::gap);
      const QPoint right(pin.right() + 1 + ui::spec::gap, y);
      const QPoint left(pin.left() - size.width() - ui::spec::gap, y);
      for (const QPoint& pos : {below, above, right, left}) {
        const QRect bar = clamped(QRect(pos, size), surface);
        if (!bar.intersects(pin)) {
          arrange(bar, columns, pitch);
          return;
        }
      }
      if (fallback.isNull()) {
        const bool bottom
            = surface.bottom() - pin.bottom() >= pin.top() - surface.top();
        fallback        = clamped(QRect(bottom ? below : above, size), surface);
        fallbackColumns = columns;
      }
    }
    if (!fallback.isNull()) {
      arrange(fallback, fallbackColumns, pitch);
      return;
    }
  }
  // Only on tiny temporary surfaces might even the minimum grid fail to fit.
  arrange(surface, 4, 6);
}

void PinTools::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  p.setBrush(QColor(26, 28, 33, 245));
  p.setPen(QPen(QColor(255, 255, 255, 45), 1));
  p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5),
                    ui::spec::cardRadius,
                    ui::spec::cardRadius);
  p.setBrush(m_dragging ? kAccent : QColor(157, 169, 188));
  p.setPen(Qt::NoPen);
  for (int x : {10, 16}) {
    for (int y : {-6, 0, 6}) {
      p.drawEllipse(QPointF(x, height() / 2.0 + y), 1.4, 1.4);
    }
  }

  p.setPen(QColor(255, 255, 255, 38));
  for (int index : {kUndo, kDelete + 1, kFirstColor, kFirstWidth}) {
    const QRect button = m_buttons.at(index)->geometry();
    if (button.top() == m_buttons.at(index - 1)->y()) {
      const int x = button.left() - 2;
      p.drawLine(x, button.top() + 6, x, button.bottom() - 6);
    }
  }
  QString hint
      = i18n::tr("%1   ·   Drag toolbar").arg(toolName(m_canvas->tool()));
  if (m_dragging) {
    hint = i18n::tr("Release mouse to place");
  } else if (m_hovered) {
    hint = m_hovered->text() + QStringLiteral("   ")
           + m_hovered->accessibleDescription();
  }
  QFont f = font();
  f.setPixelSize(qBound(9, m_hint.height() / 3, 13));
  p.setFont(f);
  p.setPen(m_hovered ? kInk : QColor(194, 201, 214));
  p.drawText(
      m_hint,
      Qt::AlignCenter,
      p.fontMetrics().elidedText(hint, Qt::ElideRight, m_hint.width() - 4));
}

bool PinTools::eventFilter(QObject* watched, QEvent* event) {
  if (event->type() == QEvent::Enter || event->type() == QEvent::Leave) {
    auto* button = qobject_cast<QAbstractButton*>(watched);
    if (event->type() == QEvent::Enter) {
      m_hovered = button;
    } else if (m_hovered == button) {
      m_hovered = nullptr;
    }
    update();
  }
  return QWidget::eventFilter(watched, event);
}

void PinTools::mousePressEvent(QMouseEvent* event) {
  if (event->button() != Qt::LeftButton) { return; }
  m_dragging   = true;
  m_dragOffset = event->position().toPoint();
  setCursor(Qt::ClosedHandCursor);
  update();
}

void PinTools::mouseMoveEvent(QMouseEvent* event) {
  if (!m_dragging || !(event->buttons() & Qt::LeftButton)
      || m_surface.isEmpty()) {
    return;
  }
  const QPoint global = event->globalPosition().toPoint();
  const QPoint target
      = parentWidget() ? parentWidget()->mapFromGlobal(global) : global;
  m_moved = true;
  positionBar(clamped(QRect(target - m_dragOffset, size()), m_surface));
}

void PinTools::mouseReleaseEvent(QMouseEvent* event) {
  if (event->button() == Qt::LeftButton) {
    m_dragging = false;
    setCursor(Qt::OpenHandCursor);
    update();
  }
}

void PinTools::hideEvent(QHideEvent* event) {
  m_hovered  = nullptr;
  m_moved    = false;
  m_dragging = false;
  setCursor(Qt::OpenHandCursor);
  QWidget::hideEvent(event);
}

}  // namespace pinpix
