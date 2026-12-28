#include "i18n/I18n.h"
#include "overlay/Overlay.h"
#include "overlay/OverlayStyle.h"

#include "core/SelectionModel.h"

#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QScreen>
#include <QSettings>
#include <QSpinBox>
#include <QVBoxLayout>

namespace pinpix {

using namespace overlay_style;

void Overlay::finishRectSelection(const QRectF& logical) {
  SelectionResult result;
  result.logicalRect = logical;
  result.style       = m_defaultStyle;
  if (const auto* screen
      = QGuiApplication::screenAt(logical.center().toPoint())) {
    result.outputName = screen->name();
  }
  emit selectionFinished(result);
}

void Overlay::finishIrregularSelection(SelectionShape            shape,
                                       const QVector<QPolygonF>& addLocal,
                                       const QVector<QPolygonF>& subLocal,
                                       bool                      curved) {
  if (addLocal.isEmpty()) { return; }
  QRectF localBounds;
  for (const QPolygonF& poly : addLocal) { localBounds |= poly.boundingRect(); }
  localBounds = localBounds.intersected(QRectF(rect())).toAlignedRect();
  if (localBounds.width() < 2.0 || localBounds.height() < 2.0) { return; }

  SelectionResult result;
  result.mode          = SelectionMode::Rect;
  result.shape         = shape;
  result.curvedPolygon = curved;
  result.logicalRect
      = QRectF(toLogical(localBounds.topLeft()), localBounds.size());
  result.style = m_defaultStyle;
  for (const QPolygonF& poly : addLocal) {
    QPolygonF logicalPoly;
    logicalPoly.reserve(poly.size());
    for (const QPointF& pt : poly) { logicalPoly.append(toLogical(pt)); }
    result.customRegions.append(logicalPoly);
  }
  for (const QPolygonF& poly : subLocal) {
    QPolygonF logicalPoly;
    logicalPoly.reserve(poly.size());
    for (const QPointF& pt : poly) { logicalPoly.append(toLogical(pt)); }
    result.subtractedRegions.append(logicalPoly);
  }
  if (const auto* screen
      = QGuiApplication::screenAt(result.logicalRect.center().toPoint())) {
    result.outputName = screen->name();
  }
  m_freehandLocal.clear();
  m_polygonLocal.clear();
  m_multiAddLocal.clear();
  m_multiSubLocal.clear();
  emit selectionFinished(result);
}

void Overlay::setPresetSize(const QSize& size) {
  m_presetSize = (size.width() >= 16 && size.height() >= 16) ? size : QSize();
  if (isVisible()) { update(); }
}

void Overlay::setSelectionShape(SelectionShape shape) {
  m_selectionShape = shape;
  m_freehandLocal.clear();
  m_polygonLocal.clear();
  m_multiAddLocal.clear();
  m_multiSubLocal.clear();
  m_multiSubtracting = false;
  switch (shape) {
    case SelectionShape::Rect:
      showNotice(i18n::tr("Rectangle Selection Mode"));
      break;
    case SelectionShape::Freehand:
      showNotice(
          i18n::tr("Freehand lasso selection: hold Left-click to draw a closed "
                   "outline"));
      break;
    case SelectionShape::Polygon:
      showNotice(
          i18n::tr("Polygon selection: Left-click to add point · B to toggle "
                   "curve · Double-click/Enter to close"));
      break;
    case SelectionShape::MultiRegion:
      showNotice(
          i18n::tr("Multi-selection mode: Left-click to add · Alt+Left-click "
                   "to subtract · Enter to confirm"));
      break;
  }
  update();
}

void Overlay::setCurvedPolygon(bool curved) {
  m_curvedPolygon = curved;
  showNotice(curved ? i18n::tr("Polygon curve mode: Smooth curve")
                    : i18n::tr("Polygon curve mode: Sharp corners"));
  update();
}

void Overlay::setAspectRatioLocked(bool locked) {
  m_aspectRatioLocked = locked;
  const QRectF r      = localSelectionRect();
  if (locked && r.height() > 0.0) { m_lockedRatio = r.width() / r.height(); }
  showNotice(locked ? i18n::tr("Aspect ratio locked (%1 : 1)")
                          .arg(m_lockedRatio, 0, 'f', 2)
                    : i18n::tr("Aspect ratio lock disabled"));
  update();
}

void Overlay::setAlignmentGuidesEnabled(bool enabled) {
  m_alignmentGuides = enabled;
  if (isVisible()) { update(); }
}

void Overlay::setRuleOfThirdsEnabled(bool enabled) {
  m_ruleOfThirds = enabled;
  if (isVisible()) { update(); }
}

void Overlay::setIncludeCursor(bool include) {
  m_includeCursor = include;
  if (isVisible()) { update(); }
}

void Overlay::setCaptureStyle(const CaptureStyle& style) {
  m_defaultStyle    = style;
  m_selection.style = style;
  if (isVisible()) { update(); }
}

void Overlay::openGeometryDialog() {
  if (!isAnnotating()) { return; }
  releaseKeyboard();
  QDialog dlg(this);
  dlg.setWindowTitle(i18n::tr("Fine-tune selection and appearance"));
  auto* root = new QVBoxLayout(&dlg);
  auto* form = new QFormLayout();

  const QRectF cur   = localSelectionRect().toAlignedRect();
  auto*        xSpin = new QSpinBox(&dlg);
  xSpin->setRange(0, qMax(0, width() - int(kMinSelection)));
  xSpin->setValue(int(cur.left()));
  auto* ySpin = new QSpinBox(&dlg);
  ySpin->setRange(0, qMax(0, height() - int(kMinSelection)));
  ySpin->setValue(int(cur.top()));
  auto* wSpin = new QSpinBox(&dlg);
  wSpin->setRange(int(kMinSelection), qMax(int(kMinSelection), width()));
  wSpin->setValue(int(cur.width()));
  auto* hSpin = new QSpinBox(&dlg);
  hSpin->setRange(int(kMinSelection), qMax(int(kMinSelection), height()));
  hSpin->setValue(int(cur.height()));
  auto* lockCheck = new QCheckBox(i18n::tr("Lock Aspect Ratio"), &dlg);
  lockCheck->setChecked(m_aspectRatioLocked);

  auto* radiusSpin = new QSpinBox(&dlg);
  radiusSpin->setRange(0, 128);
  radiusSpin->setSuffix(QStringLiteral(" px"));
  radiusSpin->setValue(m_selection.style.cornerRadius);
  auto* borderSpin = new QSpinBox(&dlg);
  borderSpin->setRange(0, 32);
  borderSpin->setSuffix(QStringLiteral(" px"));
  borderSpin->setValue(m_selection.style.borderWidth);
  auto* shadowSpin = new QSpinBox(&dlg);
  shadowSpin->setRange(0, 48);
  shadowSpin->setSuffix(QStringLiteral(" px"));
  shadowSpin->setValue(m_selection.style.shadowRadius);

  const double ratio   = cur.height() > 0.0 ? cur.width() / cur.height() : 1.0;
  bool         syncing = false;
  QObject::connect(wSpin, &QSpinBox::valueChanged, &dlg, [&](int w) {
    if (!syncing && lockCheck->isChecked() && ratio > 0.0) {
      syncing = true;
      hSpin->setValue(qMax(int(kMinSelection), qRound(w / ratio)));
      syncing = false;
    }
  });
  QObject::connect(hSpin, &QSpinBox::valueChanged, &dlg, [&](int h) {
    if (!syncing && lockCheck->isChecked() && ratio > 0.0) {
      syncing = true;
      wSpin->setValue(qMax(int(kMinSelection), qRound(h * ratio)));
      syncing = false;
    }
  });

  auto* posRow = new QHBoxLayout();
  posRow->addWidget(new QLabel(QStringLiteral("X"), &dlg));
  posRow->addWidget(xSpin);
  posRow->addWidget(new QLabel(QStringLiteral("Y"), &dlg));
  posRow->addWidget(ySpin);
  form->addRow(i18n::tr("Position"), posRow);

  auto* sizeRow = new QHBoxLayout();
  sizeRow->addWidget(wSpin);
  sizeRow->addWidget(new QLabel(QStringLiteral("×"), &dlg));
  sizeRow->addWidget(hSpin);
  form->addRow(i18n::tr("Size"), sizeRow);
  form->addRow(QString(), lockCheck);
  form->addRow(i18n::tr("Corner Radius"), radiusSpin);
  form->addRow(i18n::tr("Border Width"), borderSpin);
  form->addRow(i18n::tr("Shadow Radius"), shadowSpin);
  root->addLayout(form);

  auto* buttons
      = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel,
                             &dlg);
  root->addWidget(buttons);
  QObject::connect(buttons,
                   &QDialogButtonBox::accepted,
                   &dlg,
                   &QDialog::accept);
  QObject::connect(buttons,
                   &QDialogButtonBox::rejected,
                   &dlg,
                   &QDialog::reject);

  if (dlg.exec() == QDialog::Accepted) {
    applySelectionLocal(
        QRectF(xSpin->value(), ySpin->value(), wSpin->value(), hSpin->value()));
    m_aspectRatioLocked = lockCheck->isChecked();
    if (m_aspectRatioLocked && hSpin->value() > 0) {
      m_lockedRatio = double(wSpin->value()) / double(hSpin->value());
    }
    CaptureStyle style = m_selection.style;
    style.cornerRadius = radiusSpin->value();
    style.borderWidth  = borderSpin->value();
    if (style.borderWidth > 0 && style.borderColor.alpha() == 0) {
      style.borderColor = kAccent;
    }
    style.shadowRadius = shadowSpin->value();
    setCaptureStyle(style);
  }
  if (isVisible()) {
    activateWindow();
    setFocus(Qt::OtherFocusReason);
    grabKeyboard();
  }
}

void Overlay::recallSelection(bool newer) {
  const QVariantList history = QSettings().value(kSelectionHistory).toList();
  const int          step    = newer ? -1 : 1;
  const QRectF       surface
      = QRectF(rect()).intersected(QRectF(m_frozenFrame.rect()));
  for (int i = m_historyIndex + step; i >= 0 && i < history.size(); i += step) {
    const QRectF local = toLocal(history.at(i).toRectF()).intersected(surface);
    if (local.width() < 2 || local.height() < 2) {
      continue;  // Skip historical regions that are no longer visible (e.g.,
                 // unplugged monitor).
    }
    m_historyIndex = i;
    if (isAnnotating()) {
      replaceSelectionLocal(
          local);  // Keeps existing annotations anchored to screen coordinates.
    } else {
      finishRectSelection(QRectF(toLogical(local.topLeft()), local.size()));
    }
    return;
  }
}

QVector<QPointF> Overlay::handlePoints() const {
  const QRectF r = toLocal(m_selection.logicalRect);
  if (r.isEmpty()) { return {}; }
  return {r.topLeft(),
          QPointF(r.center().x(), r.top()),
          r.topRight(),
          QPointF(r.left(), r.center().y()),
          QPointF(r.right(), r.center().y()),
          r.bottomLeft(),
          QPointF(r.center().x(), r.bottom()),
          r.bottomRight()};
}

QPointF Overlay::toImage(const QPointF& local) const {
  return local - toLocal(m_selection.logicalRect).topLeft();
}

QPointF Overlay::toLogical(const QPointF& local) const {
  return QPointF(local.x() + m_virtualGeometry.x(),
                 local.y() + m_virtualGeometry.y());
}

QRectF Overlay::toLocal(const QRectF& logical) const {
  return QRectF(logical.x() - m_virtualGeometry.x(),
                logical.y() - m_virtualGeometry.y(),
                logical.width(),
                logical.height());
}

void Overlay::updateHover(const QPointF& local) {
  m_smart.move(local.toPoint());
}

QRectF Overlay::currentDragRect() const {
  return toLocal(
      normalizeDragRect(toLogical(m_dragStart), toLogical(m_dragCurrent)));
}

// Selection resizing and moving (8 handles, 4 edges, interior drag; annotations
// stay screen-anchored).

Overlay::Grip Overlay::gripAt(const QPointF& local) const {
  const QRectF rect = toLocal(m_selection.logicalRect);
  if (!rect.isValid()) { return Grip::None; }
  const double t          = kGripTolerance;
  const bool   nearLeft   = qAbs(local.x() - rect.left()) <= t;
  const bool   nearRight  = qAbs(local.x() - rect.right()) <= t;
  const bool   nearTop    = qAbs(local.y() - rect.top()) <= t;
  const bool   nearBottom = qAbs(local.y() - rect.bottom()) <= t;
  const bool   insideX
      = local.x() >= rect.left() - t && local.x() <= rect.right() + t;
  const bool insideY
      = local.y() >= rect.top() - t && local.y() <= rect.bottom() + t;
  if (!insideX || !insideY) { return Grip::None; }

  // Prioritize corners over edges since corner targets are smaller.
  if (nearLeft && nearTop) { return Grip::TopLeft; }
  if (nearRight && nearTop) { return Grip::TopRight; }
  if (nearLeft && nearBottom) { return Grip::BottomLeft; }
  if (nearRight && nearBottom) { return Grip::BottomRight; }
  if (nearLeft) { return Grip::Left; }
  if (nearRight) { return Grip::Right; }
  if (nearTop) { return Grip::Top; }
  if (nearBottom) { return Grip::Bottom; }
  if (rect.contains(local)) { return Grip::Inside; }
  return Grip::None;
}

Qt::CursorShape Overlay::cursorForGrip(Grip grip) {
  switch (grip) {
    case Grip::TopLeft:
    case Grip::BottomRight:
      return Qt::SizeFDiagCursor;
    case Grip::TopRight:
    case Grip::BottomLeft:
      return Qt::SizeBDiagCursor;
    case Grip::Left:
    case Grip::Right:
      return Qt::SizeHorCursor;
    case Grip::Top:
    case Grip::Bottom:
      return Qt::SizeVerCursor;
    case Grip::Inside:
      return Qt::SizeAllCursor;
    case Grip::None:
      break;
  }
  return Qt::CrossCursor;
}

void Overlay::updateCursorFor(const QPointF& local) {
  const Grip grip = gripAt(local);
  if (grip == Grip::Inside && m_currentTool != ToolKind::Select) {
    setCursor(Qt::CrossCursor);  // Drawing tools draw inside the selection
                                 // instead of moving it.
  } else if (grip != Grip::None) {
    setCursor(cursorForGrip(grip));
  } else {
    setCursor(m_currentTool == ToolKind::Select ? Qt::ArrowCursor
                                                : Qt::CrossCursor);
  }
}

void Overlay::selectionPress(const QPointF& local, Grip grip) {
  commitTextDraft();
  m_grip          = grip;
  m_selectionDrag = true;
  m_gripStartRect = toLocal(m_selection.logicalRect).toAlignedRect();
  m_gripStartPos  = local;
}

void Overlay::selectionMoveTo(const QPointF&        local,
                              Qt::KeyboardModifiers modifiers) {
  if (!m_selectionDrag) { return; }
  QPointF delta = local - m_gripStartPos;
  if (m_grip == Grip::Inside && modifiers.testFlag(Qt::ShiftModifier)) {
    if (qAbs(delta.x()) >= qAbs(delta.y())) {
      delta.setY(0);
    } else {
      delta.setX(0);
    }
  }
  QRectF next = m_gripStartRect;
  switch (m_grip) {
    case Grip::Inside:
      // Preserve selection dimensions when clamped against desktop edges.
      next.moveLeft(qBound(0.0,
                           qreal(qRound(next.left() + delta.x())),
                           qMax(0.0, width() - next.width())));
      next.moveTop(qBound(0.0,
                          qreal(qRound(next.top() + delta.y())),
                          qMax(0.0, height() - next.height())));
      break;
    case Grip::TopLeft:
      next.setTopLeft(m_gripStartRect.topLeft() + delta);
      break;
    case Grip::Top:
      next.setTop(m_gripStartRect.top() + delta.y());
      break;
    case Grip::TopRight:
      next.setTopRight(m_gripStartRect.topRight() + delta);
      break;
    case Grip::Left:
      next.setLeft(m_gripStartRect.left() + delta.x());
      break;
    case Grip::Right:
      next.setRight(m_gripStartRect.right() + delta.x());
      break;
    case Grip::BottomLeft:
      next.setBottomLeft(m_gripStartRect.bottomLeft() + delta);
      break;
    case Grip::Bottom:
      next.setBottom(m_gripStartRect.bottom() + delta.y());
      break;
    case Grip::BottomRight:
      next.setBottomRight(m_gripStartRect.bottomRight() + delta);
      break;
    case Grip::None:
      return;
  }
  if (m_grip != Grip::Inside) {
    // Preserve the opposite edge when the pointer leaves the output or
    // crosses the minimum size. Clamping the origin alone moves that edge.
    if (!modifiers.testFlag(Qt::AltModifier)) {
      const auto fixed = m_gripStartRect;
      if (next.left() != fixed.left()) {
        next.setLeft(
            qBound(0., next.left(), qMax(0., fixed.right() - kMinSelection)));
      }
      if (next.top() != fixed.top()) {
        next.setTop(
            qBound(0., next.top(), qMax(0., fixed.bottom() - kMinSelection)));
      }
      if (next.right() != fixed.right()) {
        next.setRight(
            qBound(qMin(double(width()), fixed.left() + kMinSelection),
                   next.right(),
                   double(width())));
      }
      if (next.bottom() != fixed.bottom()) {
        next.setBottom(
            qBound(qMin(double(height()), fixed.top() + kMinSelection),
                   next.bottom(),
                   double(height())));
      }
    }
    const auto original  = m_gripStartRect;
    const bool symmetric = modifiers.testFlag(Qt::AltModifier);
    const bool lockRatio
        = modifiers.testFlag(Qt::ShiftModifier) || m_aspectRatioLocked;
    if (symmetric) {
      next                = next.normalized();
      const auto   center = original.center();
      const double w      = qMin(
          2.0 * qMin(center.x(), width() - center.x()),
          qMax(kMinSelection,
               original.width() + (next.width() - original.width()) * 2));
      const double h = qMin(
          2.0 * qMin(center.y(), height() - center.y()),
          qMax(kMinSelection,
               original.height() + (next.height() - original.height()) * 2));
      next.setSize(QSizeF(w, h));
      next.moveCenter(center);
    }
    if (lockRatio && original.width() > 0 && original.height() > 0) {
      const bool   left   = m_grip == Grip::Left || m_grip == Grip::TopLeft
                            || m_grip == Grip::BottomLeft;
      const bool   right  = m_grip == Grip::Right || m_grip == Grip::TopRight
                            || m_grip == Grip::BottomRight;
      const bool   top    = m_grip == Grip::Top || m_grip == Grip::TopLeft
                            || m_grip == Grip::TopRight;
      const bool   bottom = m_grip == Grip::Bottom || m_grip == Grip::BottomLeft
                            || m_grip == Grip::BottomRight;
      const double ax     = symmetric || !(left || right) ? .5 : left ? 1. : 0.;
      const double ay     = symmetric || !(top || bottom) ? .5 : top ? 1. : 0.;
      const QPointF fixed(original.x() + ax * original.width(),
                          original.y() + ay * original.height());
      const double  sx = qAbs(next.width()) / original.width();
      const double  sy = qAbs(next.height()) / original.height();
      const double  scale
          = !(top || bottom) || ((left || right) && qAbs(sx - 1) > qAbs(sy - 1))
                ? sx
                : sy;
      const auto limit = [](double origin, double size, double anchor) {
        return anchor == 0.   ? size - origin
               : anchor == 1. ? origin
                              : 2 * qMin(origin, size - origin);
      };
      const double high
          = qMin(limit(fixed.x(), width(), ax) / original.width(),
                 limit(fixed.y(), height(), ay) / original.height());
      const double low
          = kMinSelection / qMin(original.width(), original.height());
      const auto size = original.size() * qBound(qMin(low, high), scale, high);
      next = QRectF(fixed - QPointF(size.width() * ax, size.height() * ay),
                    size);
    }
  }
  // Normalize inverted drags; applySelectionLocal enforces minimum size and
  // surface bounds.
  applySelectionLocal(next.normalized().toAlignedRect());
}

void Overlay::applySelectionLocal(const QRectF& localRect) {
  const QRectF full(0, 0, width(), height());
  const QRectF aligned = localRect.toAlignedRect();
  const double x
      = qBound(0.0, aligned.left(), qMax(0.0, full.width() - kMinSelection));
  const double y
      = qBound(0.0, aligned.top(), qMax(0.0, full.height() - kMinSelection));
  const double w = qBound(kMinSelection,
                          aligned.width(),
                          qMax(kMinSelection, full.width() - x));
  const double h = qBound(kMinSelection,
                          aligned.height(),
                          qMax(kMinSelection, full.height() - y));
  replaceSelectionLocal(QRectF(x, y, w, h));
}

QRegion Overlay::selectionDamage() const {
  if (m_alignmentGuides) { return QRegion(rect()); }
  const auto box = localSelectionRect().toAlignedRect();
  QRegion    damage(box.adjusted(-8, -8, 8, 8));
  // The frozen pixels are identical within the overlapping interiors of
  // two unannotated selections. Only the two outlines and dimmed strips
  // need painting. Layer effects can depend on their whole crop.
  if (!m_document.count() && !m_drawing && !m_textDraftActive && !m_ruleOfThirds
      && box.width() > 16 && box.height() > 16) {
    damage -= box.adjusted(8, 8, -8, -8);
  }
  damage += toolbarRect().toAlignedRect().adjusted(-14, -14, 14, 14);
  if (m_toolbar.openPanel() != Panel::None) {
    damage += panelRect().toAlignedRect().adjusted(-14, -14, 14, 14);
  }
  if (m_toolbar.hoveredCellIndex() >= 0) {
    damage += toolbarRect().toAlignedRect().adjusted(-280, -72, 280, 72);
  }
  return damage;
}

void Overlay::replaceSelectionLocal(const QRectF& next) {
  const QRectF oldLocal = localSelectionRect();
  if (next == oldLocal) { return; }

  QRegion damage = selectionDamage();
  // Annotations are anchored to screen content: counter-translate them (and the
  // undo/redo history) whenever the selection origin moves.
  const QPointF delta = oldLocal.topLeft() - next.topLeft();
  m_document.translateAll(delta);

  m_selection.mode        = SelectionMode::Rect;
  m_selection.window      = {};
  m_selection.logicalRect = QRectF(toLogical(next.topLeft()), next.size());
  const auto* screen
      = QGuiApplication::screenAt(m_selection.logicalRect.center().toPoint());
  m_selection.outputName = screen ? screen->name() : QString();

  m_frozenSelection = {};
  refreshComposed();
  damage += selectionDamage();
  damage
      += QRegion(oldLocal.toAlignedRect()).xored(QRegion(next.toAlignedRect()));
  emit selectionChanged(m_selection.logicalRect);
  update(damage);
}

void Overlay::selectAllSurface() {
  applySelectionLocal(QRectF(0, 0, width(), height()));
}

void Overlay::nudgeSelection(double dx, double dy) {
  if (dx == 0.0 && dy == 0.0) { return; }
  QRectF next = toLocal(m_selection.logicalRect).toAlignedRect();
  next.translate(dx, dy);
  // Keep selection size intact when nudging against surface edges.
  const QRectF full(0, 0, width(), height());
  if (next.left() < 0) { next.moveLeft(0); }
  if (next.top() < 0) { next.moveTop(0); }
  if (next.right() > full.right()) { next.moveRight(full.right()); }
  if (next.bottom() > full.bottom()) { next.moveBottom(full.bottom()); }
  applySelectionLocal(next);
}

}  // namespace pinpix
