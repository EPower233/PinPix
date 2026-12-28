#include "editor/LayerPanel.h"

#include "editor/AnnotationCanvas.h"
#include "i18n/I18n.h"
#include "ui/Theme.h"

#include <QAbstractListModel>
#include <QAction>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QListView>
#include <QScopedValueRollback>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QToolButton>
#include <QVBoxLayout>

namespace pinpix {

namespace {

QIcon swatch(const QColor& color, const QPalette& palette) {
  QPixmap icon(36, 36);
  icon.setDevicePixelRatio(2);
  icon.fill(Qt::transparent);
  QPainter painter(&icon);
  painter.setRenderHint(QPainter::Antialiasing);
  painter.setPen(palette.color(QPalette::Mid));
  painter.setBrush(color);
  painter.drawRoundedRect(QRectF(1, 1, 16, 16), 4, 4);
  return QIcon(icon);
}

}  // namespace

// Displays layers top-to-bottom directly from the document without per-item
// widgets or path copies.
class LayerListModel final : public QAbstractListModel {
public:
  explicit LayerListModel(AnnotationCanvas* canvas, QObject* parent)
      : QAbstractListModel(parent), m_canvas(canvas) {}

  int rowCount(const QModelIndex& parent = {}) const override {
    return parent.isValid() ? 0 : m_count;
  }

  int layer(const QModelIndex& index) const {
    return m_count - index.row() - 1;
  }

  QVariant data(const QModelIndex& index, int role) const override {
    const int   i   = layer(index);
    const auto& doc = m_canvas->document();
    if (!index.isValid() || i < 0 || i >= doc.count()) { return {}; }
    const auto& item = doc.at(i);
    switch (role) {
      case Qt::DisplayRole:
      case Qt::AccessibleTextRole: {
        QString title
            = QStringLiteral("%1   %2").arg(i + 1).arg(toolName(item.kind));
        if (item.locked) { title += i18n::tr(" · Locked"); }
        if (!item.visible) { title += i18n::tr(" · Hidden"); }
        if (item.kind == ToolKind::Text || item.kind == ToolKind::Number) {
          title += QStringLiteral("   ") + item.text.left(80).simplified();
        }
        return title;
      }
      case Qt::DecorationRole:
        return isRegionEffect(item.kind) ? QVariant()
                                         : QVariant::fromValue(item.color);
      case Qt::CheckStateRole:
        return item.visible ? Qt::Checked : Qt::Unchecked;
      case Qt::ToolTipRole:
        return i18n::tr(
            "Check to show, uncheck to hide. Select an item to adjust its "
            "style and order.");
      default:
        return {};
    }
  }

  Qt::ItemFlags flags(const QModelIndex& index) const override {
    return QAbstractListModel::flags(index) | Qt::ItemIsUserCheckable;
  }

  bool setData(const QModelIndex& index,
               const QVariant&    value,
               int                role) override {
    const int i = layer(index);
    if (role != Qt::CheckStateRole || !index.isValid() || i < 0
        || i >= m_canvas->document().count()) {
      return false;
    }
    m_canvas->finishTextEditing();
    m_canvas->selectAnnotation(i);
    m_canvas->setSelectedVisible(value.toInt() == Qt::Checked);
    return true;
  }

  void refresh() {
    const auto& doc = m_canvas->document();
    if (m_count != doc.count()) {
      beginResetModel();
      m_count = doc.count();
      endResetModel();
    } else if (m_count) {
      // A newly opened project can have the same layer count and revision as
      // the previous one.
      emit dataChanged(index(0, 0), index(m_count - 1, 0));
    }
  }

private:
  AnnotationCanvas* m_canvas;
  int               m_count = 0;
};

LayerPanel::LayerPanel(AnnotationCanvas* canvas, QWidget* parent)
    : QWidget(parent), m_canvas(canvas) {
  setObjectName(QStringLiteral("layerPanel"));
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(12, 10, 12, 10);
  layout->setSpacing(8);

  auto* styles = new QGridLayout;
  m_color      = new QToolButton(this);
  m_color->setObjectName(QStringLiteral("layerColor"));
  m_color->setText(i18n::tr("Color"));
  m_color->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
  m_color->setIconSize(QSize(18, 18));
  m_color->setToolTip(
      i18n::tr("Change color of selected layer or new annotations"));
  connect(m_color, &QToolButton::clicked, this, [this] {
    const int    i       = m_canvas->selectedIndex();
    const QColor current = i >= 0 && i < m_canvas->document().count()
                               ? m_canvas->document().at(i).color
                               : m_canvas->color();
    const auto   color
        = QColorDialog::getColor(current, this, i18n::tr("Annotation Color"));
    if (color.isValid()) {
      m_canvas->setColor(color);
      refresh();
    }
  });
  styles->addWidget(m_color, 0, 0);
  m_widthLabel = new QLabel(this);
  m_width      = new QSpinBox(this);
  m_width->setObjectName(QStringLiteral("layerWidth"));
  m_width->setRange(1, 128);
  m_width->setKeyboardTracking(false);
  m_widthLabel->setBuddy(m_width);
  styles->addWidget(m_widthLabel, 0, 1, Qt::AlignRight);
  styles->addWidget(m_width, 0, 2);
  connect(m_width,
          &QSpinBox::valueChanged,
          m_canvas,
          &AnnotationCanvas::setStrokeWidth);

  auto* opacityLabel = new QLabel(i18n::tr("Opacity"), this);
  m_opacity          = new QSpinBox(this);
  m_opacity->setObjectName(QStringLiteral("layerOpacity"));
  m_opacity->setRange(0, 100);
  m_opacity->setSuffix(QStringLiteral("%"));
  m_opacity->setKeyboardTracking(false);
  opacityLabel->setBuddy(m_opacity);
  m_slider = new QSlider(Qt::Horizontal, this);
  m_slider->setRange(0, 100);
  m_slider->setTracking(false);  // emit one undo entry per drag
  m_slider->setAccessibleName(opacityLabel->text());
  styles->addWidget(opacityLabel, 1, 0);
  styles->addWidget(m_slider, 1, 1);
  styles->addWidget(m_opacity, 1, 2);
  styles->setColumnStretch(1, 1);
  connect(m_slider, &QSlider::valueChanged, m_opacity, &QSpinBox::setValue);
  connect(m_opacity, &QSpinBox::valueChanged, this, [this](int percent) {
    m_canvas->setSelectedOpacity(percent / 100.0);
  });
  layout->addLayout(styles);

  auto* flags = new QHBoxLayout;
  m_filled    = new QCheckBox(i18n::tr("Filled Shape"), this);
  m_filled->setObjectName(QStringLiteral("layerFilled"));
  m_filled->setToolTip(i18n::tr("Applies to rectangles and ellipses"));
  m_locked = new QCheckBox(i18n::tr("Lock"), this);
  m_locked->setObjectName(QStringLiteral("layerLocked"));
  m_locked->setToolTip(
      i18n::tr("Once locked, you can reorder, copy, and toggle visibility"));
  connect(m_filled,
          &QCheckBox::clicked,
          m_canvas,
          &AnnotationCanvas::setSelectedFilled);
  connect(m_locked,
          &QCheckBox::clicked,
          m_canvas,
          &AnnotationCanvas::setSelectedLocked);
  flags->addWidget(m_filled);
  flags->addStretch();
  flags->addWidget(m_locked);
  layout->addLayout(flags);

  // Extended shape, stroke, arrow, and numbering controls.
  auto* extFlags = new QHBoxLayout;
  m_dashed       = new QCheckBox(i18n::tr("Dashed"), this);
  m_dashed->setObjectName(QStringLiteral("layerDashed"));
  m_smooth = new QCheckBox(i18n::tr("Smooth"), this);
  m_smooth->setObjectName(QStringLiteral("layerSmooth"));
  m_brushMode = new QCheckBox(i18n::tr("Smudge"), this);
  m_brushMode->setObjectName(QStringLiteral("layerBrushMode"));
  connect(m_dashed,
          &QCheckBox::clicked,
          m_canvas,
          &AnnotationCanvas::setSelectedDashed);
  connect(m_smooth,
          &QCheckBox::clicked,
          m_canvas,
          &AnnotationCanvas::setSelectedSmoothStroke);
  connect(m_brushMode,
          &QCheckBox::clicked,
          m_canvas,
          &AnnotationCanvas::setSelectedBrushMode);
  extFlags->addWidget(m_dashed);
  extFlags->addWidget(m_smooth);
  extFlags->addWidget(m_brushMode);
  layout->addLayout(extFlags);

  auto* extGrid  = new QGridLayout;
  m_cornerRadius = new QSpinBox(this);
  m_cornerRadius->setObjectName(QStringLiteral("layerCornerRadius"));
  m_cornerRadius->setRange(0, 128);
  m_cornerRadius->setSuffix(QStringLiteral("px"));
  m_cornerRadius->setKeyboardTracking(false);
  connect(m_cornerRadius,
          &QSpinBox::valueChanged,
          m_canvas,
          &AnnotationCanvas::setSelectedCornerRadius);
  m_rotation = new QSpinBox(this);
  m_rotation->setObjectName(QStringLiteral("layerRotation"));
  m_rotation->setRange(-180, 180);
  m_rotation->setSuffix(QStringLiteral("°"));
  m_rotation->setKeyboardTracking(false);
  connect(m_rotation, &QSpinBox::valueChanged, this, [this](int deg) {
    m_canvas->setSelectedRotation(double(deg));
  });
  extGrid->addWidget(new QLabel(i18n::tr("Rounded Corners"), this), 0, 0);
  extGrid->addWidget(m_cornerRadius, 0, 1);
  extGrid->addWidget(new QLabel(i18n::tr("Rotate"), this), 0, 2);
  extGrid->addWidget(m_rotation, 0, 3);

  m_arrowStyle = new QComboBox(this);
  m_arrowStyle->setObjectName(QStringLiteral("layerArrowStyle"));
  m_arrowStyle->addItems({i18n::tr("Single Arrow"),
                          i18n::tr("Double Arrow"),
                          i18n::tr("Dimension Line")});
  connect(m_arrowStyle, &QComboBox::currentIndexChanged, this, [this](int idx) {
    if (!m_syncing && idx >= 0) {
      m_canvas->setSelectedArrowStyle(static_cast<ArrowStyle>(idx));
    }
  });
  m_shapeVariant = new QComboBox(this);
  m_shapeVariant->setObjectName(QStringLiteral("layerShapeVariant"));
  m_shapeVariant->addItems(
      {i18n::tr("Ellipse"), i18n::tr("Ring"), i18n::tr("Sector")});
  connect(m_shapeVariant,
          &QComboBox::currentIndexChanged,
          this,
          [this](int idx) {
            if (!m_syncing && idx >= 0) {
              m_canvas->setSelectedShapeVariant(static_cast<ShapeVariant>(idx));
            }
          });
  extGrid->addWidget(m_arrowStyle, 1, 0, 1, 2);
  extGrid->addWidget(m_shapeVariant, 1, 2, 1, 2);

  m_numberStyle = new QComboBox(this);
  m_numberStyle->setObjectName(QStringLiteral("layerNumberStyle"));
  m_numberStyle->addItems({QStringLiteral("1,2,3"),
                           QStringLiteral("A,B,C"),
                           QStringLiteral("a,b,c"),
                           QStringLiteral("I,II,III")});
  connect(m_numberStyle,
          &QComboBox::currentIndexChanged,
          this,
          [this](int idx) {
            if (!m_syncing && idx >= 0) {
              m_canvas->setNumberStyle(static_cast<NumberStyle>(idx));
            }
          });
  m_renumber = new QToolButton(this);
  m_renumber->setObjectName(QStringLiteral("layerRenumber"));
  m_renumber->setText(i18n::tr("Renumber Steps"));
  connect(m_renumber,
          &QToolButton::clicked,
          m_canvas,
          &AnnotationCanvas::renumberNumbers);
  extGrid->addWidget(m_numberStyle, 2, 0, 1, 2);
  extGrid->addWidget(m_renumber, 2, 2, 1, 2);
  layout->addLayout(extGrid);

  m_title         = new QLabel(this);
  QFont titleFont = font();
  titleFont.setBold(true);
  m_title->setFont(titleFont);
  layout->addSpacing(4);
  layout->addWidget(m_title);
  m_model = new LayerListModel(canvas, this);
  m_list  = new QListView(this);
  m_list->setObjectName(QStringLiteral("layerList"));
  m_list->setAccessibleName(i18n::tr("Annotation layers; check to show"));
  m_list->setModel(m_model);
  m_list->setUniformItemSizes(true);
  m_list->setSpacing(2);
  m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  m_list->setTextElideMode(Qt::ElideRight);
  m_list->setMinimumHeight(qMax(80, 3 * fontMetrics().height()));
  m_list->setStyleSheet(
      QStringLiteral("QListView::item { padding: 4px 2px; }"));
  layout->addWidget(m_list, 1);
  connect(m_list->selectionModel(),
          &QItemSelectionModel::currentChanged,
          this,
          [this](const QModelIndex& index) {
            if (!m_syncing && index.isValid()) {
              emit layerChosen(m_model->layer(index));
            }
          });
  // A newly drawn annotation is already current; clicking it still switches to
  // the Select tool.
  connect(m_list, &QListView::clicked, this, [this](const QModelIndex& index) {
    if (index.isValid() && m_canvas->tool() != ToolKind::Select) {
      emit layerChosen(m_model->layer(index));
    }
  });

  auto* actions = new QHBoxLayout;
  actions->setSpacing(4);
  const auto addButton = [this, actions](const QString& text,
                                         const QString& key,
                                         const QString& name,
                                         auto           callback) {
    auto* action = new QAction(text, this);
    action->setObjectName(name);
    action->setShortcut(QKeySequence(key));
    action->setToolTip(i18n::tr("%1 Layer (%2)").arg(text, key));
    connect(action, &QAction::triggered, this, callback);
    m_canvas->addAction(
        action);  // keep shortcuts active when the sidebar is collapsed
    auto* button = new QToolButton(this);
    button->setDefaultAction(action);
    button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    button->setMinimumHeight(ui::spec::buttonHeight);
    actions->addWidget(button);
    return action;
  };
  m_up        = addButton(i18n::tr("Move Up"),
                          QStringLiteral("]"),
                          QStringLiteral("layerUp"),
                          [this] { m_canvas->moveSelectedLayer(1); });
  m_down      = addButton(i18n::tr("Move Down"),
                          QStringLiteral("["),
                          QStringLiteral("layerDown"),
                          [this] { m_canvas->moveSelectedLayer(-1); });
  m_duplicate = addButton(i18n::tr("Copy"),
                          QStringLiteral("Ctrl+D"),
                          QStringLiteral("layerDuplicate"),
                          [this] { m_canvas->duplicateSelected(); });
  m_delete    = addButton(i18n::tr("Delete"),
                          QStringLiteral("Del"),
                          QStringLiteral("layerDelete"),
                          [this] { m_canvas->deleteSelected(); });
  layout->addLayout(actions);
  auto* info
      = new QLabel(i18n::tr("Base image is locked. Projects preserve the "
                            "unredacted base image and hidden annotations; "
                            "exported images contain only the visible result."),
                   this);
  info->setWordWrap(true);
  auto policy = info->sizePolicy();
  policy.setHorizontalPolicy(QSizePolicy::Ignored);
  info->setSizePolicy(policy);
  layout->addWidget(info);
  refresh();
}

void LayerPanel::finishEditing() {
  // Auto-commit is disabled while typing; shortcuts do not trigger focus-out,
  // so commit explicitly.
  if (m_width->hasFocus()) { m_width->interpretText(); }
  if (m_opacity->hasFocus()) { m_opacity->interpretText(); }
}

void LayerPanel::refresh() {
  const auto&       doc      = m_canvas->document();
  const int         i        = m_canvas->selectedIndex();
  const Annotation* item     = i >= 0 && i < doc.count() ? &doc.at(i) : nullptr;
  const bool        editable = item && !item->locked;
  const auto        kind     = item ? item->kind : m_canvas->tool();
  const bool        hasColor = !isRegionEffect(kind);
  m_title->setText(i18n::tr("Layer  %1").arg(doc.count()));
  {
    const QScopedValueRollback<bool> guard(m_syncing, true);
    m_model->refresh();
    const auto current
        = item ? m_model->index(doc.count() - 1 - i, 0) : QModelIndex();
    if (current != m_list->currentIndex()) {
      m_list->setCurrentIndex(current);
      if (current.isValid()) { m_list->scrollTo(current); }
    }
  }
  m_locked->setEnabled(item);
  m_locked->setChecked(item && item->locked);
  m_filled->setEnabled(
      editable && (kind == ToolKind::Rectangle || kind == ToolKind::Ellipse));
  m_filled->setChecked(item && item->filled);
  m_delete->setEnabled(editable);
  m_up->setEnabled(item && i < doc.count() - 1);
  m_down->setEnabled(item && i > 0);
  m_duplicate->setEnabled(item);
  m_color->setEnabled((!item || editable) && hasColor);
  m_color->setIcon(swatch(item ? item->color : m_canvas->color(), palette()));
  m_widthLabel->setText(kind == ToolKind::Text ? i18n::tr("Font Size")
                        : isRegionEffect(kind) ? i18n::tr("Intensity")
                                               : i18n::tr("Thickness"));
  m_width->setAccessibleName(m_widthLabel->text());
  m_width->setToolTip(kind == ToolKind::Text
                          ? i18n::tr("Font size step × 4, minimum 10 px")
                          : QString());
  m_width->setEnabled(!item || editable);
  m_slider->setEnabled(editable);
  m_opacity->setEnabled(editable);
  const QSignalBlocker widthBlock(m_width);
  const QSignalBlocker opacityBlock(m_opacity);
  const QSignalBlocker sliderBlock(m_slider);
  const QSignalBlocker cornerBlock(m_cornerRadius);
  const QSignalBlocker rotBlock(m_rotation);
  const QSignalBlocker arrowBlock(m_arrowStyle);
  const QSignalBlocker shapeBlock(m_shapeVariant);
  const QSignalBlocker numBlock(m_numberStyle);
  m_dashed->setEnabled(editable);
  m_dashed->setChecked(item && item->dashed);
  m_smooth->setEnabled(editable
                       && (kind == ToolKind::Pen || kind == ToolKind::Polyline
                           || kind == ToolKind::Highlight));
  m_smooth->setChecked(item && item->smoothStroke);
  m_brushMode->setEnabled(isRegionEffect(kind));
  m_brushMode->setChecked(item ? item->brushMode : false);
  m_cornerRadius->setEnabled(
      editable && (kind == ToolKind::Rectangle || kind == ToolKind::Spotlight));
  m_cornerRadius->setValue(item ? item->cornerRadius : 0);
  m_rotation->setEnabled(
      editable && (kind == ToolKind::Rectangle || kind == ToolKind::Ellipse));
  m_rotation->setValue(item ? qRound(item->rotationDeg) : 0);
  m_arrowStyle->setEnabled(editable && kind == ToolKind::Arrow);
  m_arrowStyle->setCurrentIndex(item ? int(item->arrowStyle) : 0);
  m_shapeVariant->setEnabled(editable && kind == ToolKind::Ellipse);
  m_shapeVariant->setCurrentIndex(item ? int(item->shapeVariant) : 0);
  m_numberStyle->setCurrentIndex(int(m_canvas->numberStyle()));
  m_width->setValue(item ? item->width : m_canvas->strokeWidth());
  const int percent = item ? qRound(item->opacity * 100) : 100;
  m_opacity->setValue(percent);
  m_slider->setValue(percent);
}

}  // namespace pinpix
