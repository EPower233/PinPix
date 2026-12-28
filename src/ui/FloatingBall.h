// Desktop quick-capture floating ball (S02): click to capture, drag with edge
// snap, right-click context menu
#pragma once

#include <QPoint>
#include <QWidget>

namespace pinpix {

class FloatingBall final : public QWidget {
  Q_OBJECT

public:
  explicit FloatingBall(QWidget* parent = nullptr);

  void showAt(const QPoint& pos);
  bool layerShellApplied() const { return m_layerShellApplied; }

signals:
  void captureRequested();
  void actionRequested(const QString& action);
  void hideRequested();
  void positionChanged(const QPoint& pos);

protected:
  void paintEvent(QPaintEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;
  void enterEvent(QEnterEvent* event) override;
  void leaveEvent(QEvent* event) override;
  void contextMenuEvent(QContextMenuEvent* event) override;

private:
  QPoint clampToScreen(const QPoint& pos) const;

  bool   m_hovered           = false;
  bool   m_pressed           = false;
  bool   m_dragging          = false;
  bool   m_layerShellApplied = false;
  QPoint m_pressGlobal;
  QPoint m_startPos;
};

}  // namespace pinpix
