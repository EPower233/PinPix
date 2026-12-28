#pragma once

#include <QWidget>

class QAction;
class QCheckBox;
class QComboBox;
class QLabel;
class QListView;
class QSlider;
class QSpinBox;
class QToolButton;

namespace pinpix {

class AnnotationCanvas;
class LayerListModel;

class LayerPanel : public QWidget {
  Q_OBJECT

public:
  explicit LayerPanel(AnnotationCanvas* canvas, QWidget* parent = nullptr);
  void finishEditing();
  void refresh();

signals:
  void layerChosen(int index);

private:
  AnnotationCanvas* m_canvas;
  LayerListModel*   m_model;
  QListView*        m_list;
  QLabel*           m_title;
  QCheckBox*        m_locked;
  QCheckBox*        m_filled;
  QCheckBox*        m_dashed       = nullptr;
  QCheckBox*        m_smooth       = nullptr;
  QCheckBox*        m_brushMode    = nullptr;
  QSpinBox*         m_cornerRadius = nullptr;
  QSpinBox*         m_rotation     = nullptr;
  QComboBox*        m_arrowStyle   = nullptr;
  QComboBox*        m_shapeVariant = nullptr;
  QComboBox*        m_numberStyle  = nullptr;
  QToolButton*      m_renumber     = nullptr;
  QAction*          m_up;
  QAction*          m_down;
  QAction*          m_duplicate;
  QAction*          m_delete;
  QLabel*           m_widthLabel;
  QSpinBox*         m_width;
  QSlider*          m_slider;
  QSpinBox*         m_opacity;
  QToolButton*      m_color;
  bool              m_syncing = false;
};

}  // namespace pinpix
