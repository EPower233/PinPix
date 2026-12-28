// Overlay canvas painting: selection, in-place annotation, guides/grid,
// irregular selections, and prompts.
#include "i18n/I18n.h"
#include "overlay/Overlay.h"
#include "overlay/OverlayStyle.h"

#include "core/CapturePostProcess.h"
#include "geometry/ScreenMapper.h"

#include <QFontMetrics>
#include <QPainter>
#include <QPainterPath>

namespace pinpix {

using namespace overlay_style;

QRect Overlay::liveCard() const {
  QRect card(0, 0, qBound(1, width() - 16, 434), qMin(164, height()));
  card.moveCenter(rect().center());
  return card;
}

QRect Overlay::liveProceed() const {
  const auto card = liveCard();
  return QRect(card.center().x() + 4,
               card.bottom() - 50,
               card.width() / 2 - 20,
               36);
}

void Overlay::drawFrozenFrame(QPainter& painter) const {
  if (!m_frozenPhysicalFrame.isNull()) {
    // Draw the native-resolution frozen frame with its capture DPR so
    // fractional and integer HiDPI surfaces (125%/150%/200%) render crisp 1:1
    // physical pixels without logical downscale averaging.
    QImage display = m_frozenPhysicalFrame;
    display.setDevicePixelRatio(m_frozenScale > 0.0 ? m_frozenScale : 1.0);
    const bool exactScale
        = painter.device()
          && qFuzzyCompare(painter.device()->devicePixelRatioF(),
                           display.devicePixelRatio());
    const bool prevSmooth
        = painter.renderHints().testFlag(QPainter::SmoothPixmapTransform);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, !exactScale);
    painter.drawImage(QPointF(0, 0), display);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, prevSmooth);
    return;
  }
  if (!m_frozenFrame.isNull()) {
    painter.drawImage(QPointF(0, 0), m_frozenFrame);
  }
}

void Overlay::paintAnnotating(QPainter& painter) {
  const QRectF full(0, 0, width(), height());
  const QRectF selection = toLocal(m_selection.logicalRect);

  // 1) Frozen desktop rendered 1:1 from the virtual-desktop origin.
  if (hasFrozenFrame()) {
    drawFrozenFrame(painter);
  } else {
    painter.fillRect(full, QColor(20, 22, 26));
  }

  // 2) Dim only outside the selection so pixels inside remain unaltered 1:1.
  const QColor dim(0, 0, 0, kDimAlpha);
  const bool   irregularOrRounded = (m_selection.shape != SelectionShape::Rect
                                     && !m_selection.customRegions.isEmpty())
                                    || m_selection.style.cornerRadius > 0;
  if (irregularOrRounded) {
    QPainterPath outer;
    outer.addRect(full);
    const QPainterPath clipLocal
        = buildSelectionClipPath(m_selection,
                                 m_selection.logicalRect.topLeft(),
                                 1.0)
              .translated(selection.topLeft());
    painter.fillPath(outer.subtracted(clipLocal), dim);
  } else {
    painter.fillRect(QRectF(full.left(),
                            full.top(),
                            full.width(),
                            selection.top() - full.top()),
                     dim);
    painter.fillRect(QRectF(full.left(),
                            selection.bottom(),
                            full.width(),
                            full.bottom() - selection.bottom()),
                     dim);
    painter.fillRect(QRectF(full.left(),
                            selection.top(),
                            selection.left() - full.left(),
                            selection.height()),
                     dim);
    painter.fillRect(QRectF(selection.right(),
                            selection.top(),
                            full.right() - selection.right(),
                            selection.height()),
                     dim);
  }

  // 3) Annotations (composite + active draft/selection), clipped to the
  // selection.
  drawAnnotations(painter, selection);

  // 4) Optional alignment guides and rule-of-thirds grid.
  drawGuidesAndGrid(painter, selection);

  // 5) Selection border and 8 resize handles.
  painter.setRenderHint(QPainter::Antialiasing, false);
  painter.setPen(QPen(kAccent, 2.0));
  painter.setBrush(Qt::NoBrush);
  if (irregularOrRounded) {
    painter.setRenderHint(QPainter::Antialiasing, true);
    const QPainterPath clipLocal
        = buildSelectionClipPath(m_selection,
                                 m_selection.logicalRect.topLeft(),
                                 1.0)
              .translated(selection.topLeft());
    painter.drawPath(clipLocal);
    painter.setRenderHint(QPainter::Antialiasing, false);
  } else {
    painter.drawRect(selection);
  }

  painter.setPen(QPen(QColor(255, 255, 255), 1.0));
  painter.setBrush(kAccent);
  for (const QPointF& point : handlePoints()) {
    painter.drawRect(QRectF(point.x() - 3.5, point.y() - 3.5, 7.0, 7.0));
  }

  // 6) Custom-painted toolbar and popup panels on top.
  const auto toolbarCtx = toolbarContext();
  m_toolbar.draw(painter, toolbarCtx);
  m_toolbar.drawPanel(painter, toolbarCtx);
}

void Overlay::paintEvent(QPaintEvent*) {
  QPainter painter(this);
  if (m_blankMode != BlankMode::None) {
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.fillRect(rect(), Qt::transparent);
    return;
  }
  painter.setRenderHint(QPainter::Antialiasing, false);

  if (m_stage == Stage::Annotating) {
    paintAnnotating(painter);
  } else {
    paintSelecting(painter);
  }
  m_loupe.draw(painter,
               m_frozenPhysicalFrame,
               m_frozenScale,
               size(),
               isAnnotating() && m_currentTool != ToolKind::Select);
  if (!m_notice.isEmpty()) {
    painter.save();
    const QFontMetrics metrics(font());
    const int w = qMin(width(), metrics.horizontalAdvance(m_notice) + 32);
    QRect     badge((width() - w) / 2, 20, w, metrics.height() + 20);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(28, 32, 39, 244));
    painter.drawRoundedRect(badge, 6, 6);
    painter.setPen(Qt::white);
    painter.drawText(
        badge,
        Qt::AlignCenter,
        metrics.elidedText(m_notice, Qt::ElideRight, qMax(1, w - 12)));
    painter.restore();
  }
  if (m_livePrompt == ConfirmAction::Plain) { return; }
  painter.resetTransform();
  painter.setClipping(false);
  painter.fillRect(rect(), QColor(0, 0, 0, 128));
  painter.setRenderHint(QPainter::Antialiasing);
  painter.setPen(Qt::NoPen);
  painter.setBrush(QColor(31, 36, 45));
  const QRect card = liveCard(), proceed = liveProceed();
  painter.drawRoundedRect(card, 12, 12);
  painter.setPen(Qt::white);
  QFont label = font();
  label.setPixelSize(14);
  painter.setFont(label);
  const bool record = m_livePrompt == ConfirmAction::Record;
  const bool live   = m_livePrompt == ConfirmAction::LivePin;
  const auto app
      = QFontMetrics(label).elidedText(liveTarget().appId.simplified(),
                                       Qt::ElideRight,
                                       140);
  painter.drawText(
      card.adjusted(16, 8, -16, -56),
      Qt::AlignVCenter | Qt::TextWordWrap,
      live ? i18n::tr("Continuously mirrors %1 without overlapping windows. "
                      "Annotations and redactions are not preserved. Space to "
                      "pause, Enter to freeze.")
                 .arg(app)
      : record
          ? i18n::tr("Screen recording captures live pixels inside the region "
                     "directly. Mosaic, blur, and other annotations are hidden "
                     "and underlying content will appear in the recording.")
          : i18n::tr(
                "Scrolling capture will re-capture the selected region. "
                "Mosaic, blur, and other annotations will be lost, and the "
                "original underlying content will appear in the capture."));
  painter.drawText(
      QRect(card.left() + 12, proceed.top(), proceed.width(), proceed.height()),
      Qt::AlignCenter,
      i18n::tr("Back to Edit  Esc"));
  painter.setPen(Qt::NoPen);
  painter.setBrush(QColor(0, 114, 105));
  painter.drawRoundedRect(proceed, 7, 7);
  painter.setPen(Qt::white);
  painter.drawText(proceed,
                   Qt::AlignCenter,
                   live     ? i18n::tr("Start Live Pin  ↵")
                   : record ? i18n::tr("Resume Recording  ↵")
                            : i18n::tr("Resume Scrolling Capture  ↵"));
}

void Overlay::paintSelecting(QPainter& painter) {
  // Display the same frame that will be exported, even if a menu lost focus
  // and disappeared from the live desktop when this overlay was shown.
  if (hasFrozenFrame()) { drawFrozenFrame(painter); }
  painter.fillRect(rect(), QColor(0, 0, 0, kDimAlpha));

  if (m_passiveSibling || (!m_dragging && !m_peerSelectionRect.isEmpty())) {
    if (!m_peerSelectionRect.isEmpty()) {
      const QRectF peerLocal
          = toLocal(m_peerSelectionRect).intersected(QRectF(rect()));
      if (peerLocal.width() >= 1.0 && peerLocal.height() >= 1.0) {
        if (hasFrozenFrame()) {
          painter.save();
          painter.setClipRect(peerLocal);
          drawFrozenFrame(painter);
          painter.restore();
        }
        painter.setPen(QPen(kAccent, 2.0));
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(peerLocal);
      }
    }
    return;
  }

  // Fixed-size placement mode.
  if (!m_presetSize.isEmpty()) {
    const double pw = qMin<double>(m_presetSize.width(), width());
    const double ph = qMin<double>(m_presetSize.height(), height());
    const double px
        = qBound(0.0, m_pointerLocal.x() - pw * 0.5, qMax(0.0, width() - pw));
    const double py
        = qBound(0.0, m_pointerLocal.y() - ph * 0.5, qMax(0.0, height() - ph));
    const QRectF box(px, py, pw, ph);
    if (hasFrozenFrame()) {
      painter.save();
      painter.setClipRect(box);
      drawFrozenFrame(painter);
      painter.restore();
    }
    drawGuidesAndGrid(painter, box);
    painter.setPen(QPen(kAccent, 2.0));
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(box);
    drawInfoBox(
        painter,
        QPoint(int(box.left()), int(box.bottom()) + 6),
        i18n::tr("Fixed Size %1 × %2").arg(qRound(pw)).arg(qRound(ph)),
        i18n::tr(
            "Move mouse to position · Left-click to confirm · Esc to cancel"));
    return;
  }

  // Irregular and multi-region selection modes.
  if (m_selectionShape != SelectionShape::Rect) {
    drawIrregularSelecting(painter);
    return;
  }

  if (hasFrozenFrame() && (m_dragging || m_hasHover)) {
    painter.save();
    painter.setClipRect(m_dragging ? currentDragRect()
                                   : QRectF(m_smart.current().rect));
    drawFrozenFrame(painter);
    painter.restore();
  }
  if (m_dragging) {
    const QRectF selection = currentDragRect();
    if (!hasFrozenFrame()) {
      painter.fillRect(selection, QColor(61, 174, 255, 40));
    }
    drawGuidesAndGrid(painter, selection);
    QPen pen(kAccent, 2.0, Qt::SolidLine);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(selection);
    drawInfoBox(
        painter,
        QPoint(int(selection.left()), int(selection.bottom()) + 6),
        QStringLiteral("%1 %2 × %3")
            .arg(m_intent == Intent::Record ? i18n::tr("Recording Region")
                                            : i18n::tr("Region"))
            .arg(ScreenMapper::roundCoord(selection.width()))
            .arg(ScreenMapper::roundCoord(selection.height())),
        m_intent == Intent::Record
            ? i18n::tr("Release left button to start recording")
            : i18n::tr("Release left button to capture"));
    return;
  }

  if (m_hasHover) {
    const QRectF frame = QRectF(m_smart.current().rect);
    QPen         pen(Qt::white, 2.0, Qt::DashLine);
    pen.setDashPattern({6, 4});
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(frame);

    QString label;
    switch (m_smart.current().kind) {
      case SmartSelection::Kind::Element:
        label = i18n::tr("Widget");
        break;
      case SmartSelection::Kind::Client:
        label = i18n::tr("Window Content");
        break;
      case SmartSelection::Kind::Window:
        label = i18n::tr("Window");
        break;
      case SmartSelection::Kind::Screen:
        label = i18n::tr("Current Screen");
        break;
    }
    const QString title = QStringLiteral("%1    %2 × %3")
                              .arg(label)
                              .arg(qRound(frame.width()))
                              .arg(qRound(frame.height()));
    const QString detail
        = m_intent == Intent::Record ? i18n::tr("Click to record window area")
          : !hasFrozenFrame()        ? i18n::tr("Click to select window")
          : m_smart.mode() == 1
              ? i18n::tr("Click to select    Tab: detect controls")
          : m_smart.count() < 2
              ? i18n::tr("Click to select    Tab: windows only")
              : i18n::tr("%1 / %2    Wheel: switch layer    Tab: windows only")
                    .arg(m_smart.index() + 1)
                    .arg(m_smart.count());
    drawInfoBox(painter, QPoint(int(frame.left()), m_infoY), title, detail);
    return;
  }

  // Top-center hint banner when no window is hovered.
  painter.setPen(QColor(255, 255, 255));
  const QString hint
      = m_intent == Intent::Record
            ? i18n::tr(
                  "Drag to select recording region · Click a window to record "
                  "it · Esc or right-click to cancel")
        : m_smart.mode() == 0
            ? i18n::tr(
                  "Drag to select · Tab Enable OCR · Alt Magnify · C Pick "
                  "Color · Esc Exit")
            : i18n::tr(
                  "Drag to select · Tab Toggle OCR · Alt Magnify · C Pick "
                  "Color · R Last Selection · Esc Exit");
  const QFontMetrics metrics(painter.font());
  const QRect        box((width() - metrics.horizontalAdvance(hint)) / 2 - 16,
                         28,
                         metrics.horizontalAdvance(hint) + 32,
                         metrics.height() + 16);
  painter.setPen(Qt::NoPen);
  painter.setBrush(QColor(0, 0, 0, 200));
  painter.drawRoundedRect(box, 8, 8);
  painter.setPen(QColor(255, 255, 255));
  painter.drawText(box, Qt::AlignCenter, hint);
}

void Overlay::drawGuidesAndGrid(QPainter&     painter,
                                const QRectF& selection) const {
  if ((!m_alignmentGuides && !m_ruleOfThirds) || selection.isEmpty()) {
    return;
  }
  painter.save();
  painter.setRenderHint(QPainter::Antialiasing, false);
  if (m_alignmentGuides) {
    QPen guidePen(QColor(0x3d, 0xae, 0xff, 150), 1.0, Qt::DashLine);
    painter.setPen(guidePen);
    painter.drawLine(QPointF(0, selection.top()),
                     QPointF(width(), selection.top()));
    painter.drawLine(QPointF(0, selection.bottom()),
                     QPointF(width(), selection.bottom()));
    painter.drawLine(QPointF(selection.left(), 0),
                     QPointF(selection.left(), height()));
    painter.drawLine(QPointF(selection.right(), 0),
                     QPointF(selection.right(), height()));
    // Highlight center guides when close to the canvas midpoint.
    const QPointF center = selection.center();
    if (qAbs(center.x() - width() * 0.5) <= 4.0) {
      painter.setPen(QPen(QColor(255, 214, 10, 210), 1.0, Qt::SolidLine));
      painter.drawLine(QPointF(width() * 0.5, 0),
                       QPointF(width() * 0.5, height()));
    }
    if (qAbs(center.y() - height() * 0.5) <= 4.0) {
      painter.setPen(QPen(QColor(255, 214, 10, 210), 1.0, Qt::SolidLine));
      painter.drawLine(QPointF(0, height() * 0.5),
                       QPointF(width(), height() * 0.5));
    }
  }
  if (m_ruleOfThirds && selection.width() >= 24.0
      && selection.height() >= 24.0) {
    QPen gridPen(QColor(255, 255, 255, 130), 1.0, Qt::DotLine);
    painter.setPen(gridPen);
    const double x1 = selection.left() + selection.width() / 3.0;
    const double x2 = selection.left() + selection.width() * 2.0 / 3.0;
    const double y1 = selection.top() + selection.height() / 3.0;
    const double y2 = selection.top() + selection.height() * 2.0 / 3.0;
    painter.drawLine(QPointF(x1, selection.top()),
                     QPointF(x1, selection.bottom()));
    painter.drawLine(QPointF(x2, selection.top()),
                     QPointF(x2, selection.bottom()));
    painter.drawLine(QPointF(selection.left(), y1),
                     QPointF(selection.right(), y1));
    painter.drawLine(QPointF(selection.left(), y2),
                     QPointF(selection.right(), y2));
  }
  painter.restore();
}

void Overlay::drawIrregularSelecting(QPainter& painter) const {
  painter.save();
  painter.setRenderHint(QPainter::Antialiasing, true);

  if (m_selectionShape == SelectionShape::Freehand) {
    if (m_freehandLocal.size() >= 2) {
      QPainterPath path;
      path.addPolygon(m_freehandLocal);
      path.closeSubpath();
      if (hasFrozenFrame()) {
        painter.save();
        painter.setClipPath(path);
        drawFrozenFrame(painter);
        painter.restore();
      }
      painter.setPen(QPen(kAccent, 2.0));
      painter.setBrush(Qt::NoBrush);
      painter.drawPath(path);
    }
    drawInfoBox(painter,
                QPoint(24, 24),
                i18n::tr("Freehand Lasso Capture"),
                i18n::tr("Hold left button to draw freehand contour · F Return "
                         "to rectangle · Esc Cancel"));
    painter.restore();
    return;
  }

  if (m_selectionShape == SelectionShape::Polygon) {
    if (!m_polygonLocal.isEmpty()) {
      QPolygonF preview = m_polygonLocal;
      preview.append(m_pointerLocal);
      SelectionResult dummy;
      dummy.shape         = SelectionShape::Polygon;
      dummy.curvedPolygon = m_curvedPolygon;
      dummy.customRegions = {preview};
      dummy.logicalRect   = preview.boundingRect();
      const QPainterPath path
          = buildSelectionClipPath(dummy, QPointF(0, 0), 1.0);
      if (hasFrozenFrame() && m_polygonLocal.size() >= 2) {
        painter.save();
        painter.setClipPath(path);
        drawFrozenFrame(painter);
        painter.restore();
      }
      painter.setPen(QPen(kAccent, 2.0));
      painter.setBrush(Qt::NoBrush);
      painter.drawPath(path);
      painter.setBrush(Qt::white);
      for (const QPointF& pt : m_polygonLocal) {
        painter.drawEllipse(pt, 4.0, 4.0);
      }
    }
    drawInfoBox(
        painter,
        QPoint(24, 24),
        i18n::tr("Polygon Capture (%1 pts · %2)")
            .arg(m_polygonLocal.size())
            .arg(m_curvedPolygon ? i18n::tr("Curve") : i18n::tr("Polyline")),
        i18n::tr("Left-click to add point · B to toggle curve · Backspace to "
                 "undo point · Double-click/Enter to close"));
    painter.restore();
    return;
  }

  if (m_selectionShape == SelectionShape::MultiRegion) {
    SelectionResult dummy;
    dummy.shape             = SelectionShape::MultiRegion;
    dummy.customRegions     = m_multiAddLocal;
    dummy.subtractedRegions = m_multiSubLocal;
    if (m_dragging) {
      const QRectF r = currentDragRect();
      if (r.width() >= 2.0 && r.height() >= 2.0) {
        if (m_multiSubtracting) {
          dummy.subtractedRegions.append(QPolygonF(r));
        } else {
          dummy.customRegions.append(QPolygonF(r));
        }
      }
    }
    if (!dummy.customRegions.isEmpty()) {
      const QPainterPath path
          = buildSelectionClipPath(dummy, QPointF(0, 0), 1.0);
      if (hasFrozenFrame()) {
        painter.save();
        painter.setClipPath(path);
        drawFrozenFrame(painter);
        painter.restore();
      }
      painter.setPen(QPen(kAccent, 2.0));
      painter.setBrush(Qt::NoBrush);
      painter.drawPath(path);
    }
    drawInfoBox(painter,
                QPoint(24, 24),
                i18n::tr("Multi-selection Composite (+%1 / -%2)")
                    .arg(m_multiAddLocal.size())
                    .arg(m_multiSubLocal.size()),
                i18n::tr("Drag/click to add · Alt+Left-click to subtract · "
                         "Right-click to undo · Enter to finish"));
    painter.restore();
  }
}

}  // namespace pinpix
