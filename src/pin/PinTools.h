#pragma once

#include "editor/Annotation.h"

#include <QWidget>
#include <array>

class QAbstractButton;

namespace pinpix {

class AnnotationCanvas;

/// Floating toolbar on the same surface as the pin canvas. Shortcuts are
/// dispatched by PinWindow.
class PinTools final : public QWidget {
  Q_OBJECT

public:
  explicit PinTools(AnnotationCanvas* canvas, QWidget* parent);

  // Matches screenshot annotation 1-9 order, with 0 mapped to blur.
  static constexpr std::array<ToolKind, 10> toolOrder{ToolKind::Select,
                                                      ToolKind::Rectangle,
                                                      ToolKind::Ellipse,
                                                      ToolKind::Arrow,
                                                      ToolKind::Pen,
                                                      ToolKind::Highlight,
                                                      ToolKind::Text,
                                                      ToolKind::Number,
                                                      ToolKind::Mosaic,
                                                      ToolKind::Blur};

  void chooseTool(ToolKind tool);
  void place(const QRect& pinRect, const QRect& surface);

signals:
  void accepted();
  void cancelled();
  void editorRequested();
  void geometryChanged();

protected:
  void paintEvent(QPaintEvent*) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;
  void hideEvent(QHideEvent* event) override;
  bool eventFilter(QObject* watched, QEvent* event) override;

private:
  void syncButtons();
  void positionBar(const QRect& target);

  AnnotationCanvas*         m_canvas;
  QVector<QAbstractButton*> m_buttons;
  QAbstractButton*          m_hovered = nullptr;
  QRect                     m_surface;
  QRect                     m_hint;
  QPoint                    m_dragOffset;
  bool                      m_dragging = false;
  bool                      m_moved    = false;
};

}  // namespace pinpix
