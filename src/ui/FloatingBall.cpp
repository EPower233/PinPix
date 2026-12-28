#include "ui/FloatingBall.h"

#include "i18n/I18n.h"
#include "platform/FloatingSurface.h"
#include "ui/Theme.h"

#include <QContextMenuEvent>
#include <QGuiApplication>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScreen>

namespace pinpix {

FloatingBall::FloatingBall(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("floatingBall"));
  setWindowTitle(i18n::tr("PinPix Floating Ball"));
  setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool);
  setAttribute(Qt::WA_TranslucentBackground, true);
  setAttribute(Qt::WA_NoSystemBackground, true);
  setFixedSize(48, 48);
  setCursor(Qt::PointingHandCursor);
  setToolTip(
      i18n::tr("Click to capture · Drag to move · Right-click for menu"));
}

void FloatingBall::showAt(const QPoint& pos) {
  QPoint target = pos;
  if (target.x() < 0 && target.y() < 0) {
    if (const auto* screen = QGuiApplication::primaryScreen()) {
      const QRect avail = screen->availableGeometry();
      target            = QPoint(avail.right() - width() - 24,
                                 avail.center().y() - height() / 2);
    } else {
      target = QPoint(40, 200);
    }
  }
  target = clampToScreen(target);
  move(target);
  m_layerShellApplied
      = FloatingSurface::apply(this,
                               {FloatingSurface::Role::AnchoredPanel,
                                FloatingSurface::Keyboard::None,
                                QStringLiteral("pinpix-floating-ball"),
                                true});
  if (m_layerShellApplied) {
    if (const auto* screen = QGuiApplication::screenAt(target)) {
      const QRect g = screen->geometry();
      FloatingSurface::setMargins(
          this,
          QMargins(target.x() - g.x(), target.y() - g.y(), 0, 0),
          m_layerShellApplied);
    }
  }
  show();
  raise();
}

QPoint FloatingBall::clampToScreen(const QPoint& pos) const {
  const auto* screen
      = QGuiApplication::screenAt(pos + QPoint(width() / 2, height() / 2));
  if (!screen) { screen = QGuiApplication::primaryScreen(); }
  if (!screen) { return pos; }
  const QRect g = screen->availableGeometry();
  return QPoint(qBound(g.left(), pos.x(), qMax(g.left(), g.right() - width())),
                qBound(g.top(), pos.y(), qMax(g.top(), g.bottom() - height())));
}

void FloatingBall::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);

  const QRectF circle = QRectF(rect()).adjusted(3, 3, -3, -3);
  p.setPen(QPen(QColor(255, 255, 255, m_hovered ? 120 : 60), 1.5));
  p.setBrush(m_pressed ? QColor(0x28, 0x84, 0xcc, 240)
                       : (m_hovered ? QColor(0x3d, 0xae, 0xff, 236)
                                    : QColor(32, 36, 44, 224)));
  p.drawEllipse(circle);

  // Minimal viewfinder crosshair icon
  const QRectF icon = circle.adjusted(11, 11, -11, -11);
  QPen iconPen(Qt::white, 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
  p.setPen(iconPen);
  p.setBrush(Qt::NoBrush);
  const double arm = icon.width() * 0.30;
  p.drawLine(icon.topLeft(), icon.topLeft() + QPointF(arm, 0));
  p.drawLine(icon.topLeft(), icon.topLeft() + QPointF(0, arm));
  p.drawLine(icon.topRight(), icon.topRight() + QPointF(-arm, 0));
  p.drawLine(icon.topRight(), icon.topRight() + QPointF(0, arm));
  p.drawLine(icon.bottomLeft(), icon.bottomLeft() + QPointF(arm, 0));
  p.drawLine(icon.bottomLeft(), icon.bottomLeft() + QPointF(0, -arm));
  p.drawLine(icon.bottomRight(), icon.bottomRight() + QPointF(-arm, 0));
  p.drawLine(icon.bottomRight(), icon.bottomRight() + QPointF(0, -arm));
  p.setPen(Qt::NoPen);
  p.setBrush(m_hovered ? Qt::white : QColor(0x3d, 0xae, 0xff));
  p.drawEllipse(icon.center(), 3.0, 3.0);
}

void FloatingBall::mousePressEvent(QMouseEvent* event) {
  if (event->button() != Qt::LeftButton) { return; }
  m_pressed     = true;
  m_dragging    = false;
  m_pressGlobal = event->globalPosition().toPoint();
  m_startPos    = pos();
  update();
}

void FloatingBall::mouseMoveEvent(QMouseEvent* event) {
  if (!m_pressed) { return; }
  const QPoint delta = event->globalPosition().toPoint() - m_pressGlobal;
  if (!m_dragging && delta.manhattanLength() >= 6) { m_dragging = true; }
  if (m_dragging) {
    const QPoint next = clampToScreen(m_startPos + delta);
    move(next);
    if (m_layerShellApplied) {
      if (const auto* screen = QGuiApplication::screenAt(next)) {
        const QRect g = screen->geometry();
        FloatingSurface::setMargins(
            this,
            QMargins(next.x() - g.x(), next.y() - g.y(), 0, 0),
            m_layerShellApplied);
      }
    }
  }
}

void FloatingBall::mouseReleaseEvent(QMouseEvent* event) {
  if (event->button() != Qt::LeftButton || !m_pressed) { return; }
  const bool wasDrag = m_dragging;
  m_pressed          = false;
  m_dragging         = false;
  update();
  if (wasDrag) {
    emit positionChanged(pos());
  } else if (rect().contains(event->position().toPoint())) {
    emit captureRequested();
  }
}

void FloatingBall::enterEvent(QEnterEvent*) {
  m_hovered = true;
  update();
}

void FloatingBall::leaveEvent(QEvent*) {
  m_hovered = false;
  update();
}

void FloatingBall::contextMenuEvent(QContextMenuEvent* event) {
  QMenu menu(this);
  connect(menu.addAction(i18n::tr("Capture Now")),
          &QAction::triggered,
          this,
          &FloatingBall::captureRequested);
  connect(
      menu.addAction(i18n::tr("Delayed Capture (3 s)")),
      &QAction::triggered,
      this,
      [this]() { emit actionRequested(QStringLiteral("capture-delay:3")); });
  connect(menu.addAction(i18n::tr("Custom Capture / Presets…")),
          &QAction::triggered,
          this,
          [this]() { emit actionRequested(QStringLiteral("custom-capture")); });
  connect(menu.addAction(i18n::tr("Pin Clipboard")),
          &QAction::triggered,
          this,
          [this]() { emit actionRequested(QStringLiteral("pin-clipboard")); });
  connect(menu.addAction(i18n::tr("Record Screen…")),
          &QAction::triggered,
          this,
          [this]() { emit actionRequested(QStringLiteral("record")); });
  menu.addSeparator();
  connect(menu.addAction(i18n::tr("Hide Floating Ball")),
          &QAction::triggered,
          this,
          &FloatingBall::hideRequested);
  menu.exec(event->globalPos());
}

}  // namespace pinpix
