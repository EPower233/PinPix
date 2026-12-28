#include "editor/AnnotationCanvas.h"
#include "i18n/I18n.h"
#include "pin/PinTools.h"
#include "pin/PinWindow.h"

#include <QKeyEvent>
#include <QWindow>

namespace pinpix {

void PinWindow::updateEditingGeometry() {
  if (!m_canvas || !m_tools) { return; }
  m_canvas->setGeometry(pinRectLocal());
  m_tools->place(pinRectLocal(), rect());
  updateInputMask();
}

void PinWindow::beginEditing() {
  if (isEditing() || m_through || m_image.isNull() || m_closed) { return; }
  if (specialContent()) {
    showFeedback(i18n::tr("Press Enter to freeze as image before annotating"));
    return;
  }
  setMenuOpen(false);
  if (m_textMode) { toggleTextMode(); }
  m_feedbackTimer.stop();
  m_showAnnotations = true;
  m_unmarked        = {};
  m_editThumbnail   = m_thumbnail;
  m_editOffset      = m_offset;
  if (!m_thumbnail.isEmpty()) { setThumbnail({}); }

  // The active canvas owns a copy-on-write transaction. Pin exports, undo on
  // existing pins, and the last committed snapshot stay intact until
  // acceptance.
  m_canvas = new AnnotationCanvas(this);
  m_canvas->setEmbedded(true);
  m_canvas->setLayeredImage(m_content);
  m_canvas->installEventFilter(this);
  m_tools = new PinTools(m_canvas, this);
  connect(m_tools, &PinTools::accepted, this, [this] { finishEditing(true); });
  connect(m_tools, &PinTools::cancelled, this, [this] {
    finishEditing(false);
  });
  connect(m_tools,
          &PinTools::editorRequested,
          this,
          &PinWindow::openFullEditor);
  connect(m_tools,
          &PinTools::geometryChanged,
          this,
          &PinWindow::updateInputMask);
  m_tools->chooseTool(m_content.layers.count() ? ToolKind::Select
                                               : ToolKind::Rectangle);
  updateEditingGeometry();
  m_canvas->show();
  m_tools->show();
  m_tools->raise();
  m_canvas->setFocus(Qt::OtherFocusReason);
  updateInputMask();
  invalidateView();
}

void PinWindow::finishEditing(bool accept) {
  if (!m_canvas) { return; }
  if (accept) {
    m_canvas->finishTextEditing();
    const LayeredImage next     = m_canvas->layeredImage();
    const auto         rendered = next.render();
    if (rendered.isNull()) {
      showFeedback(
          i18n::tr("Failed to composite pin. Please cancel or retry."));
      return;
    }
    m_content = next;
    m_image   = rendered;
    resetTextLayer();
  }
  auto* canvas = m_canvas;
  auto* tools  = m_tools;
  m_canvas     = nullptr;
  m_tools      = nullptr;
  canvas->removeEventFilter(this);
  tools->disconnect(this);
  tools->hide();
  canvas->hide();
  tools->deleteLater();
  canvas->deleteLater();
  m_thumbnail = m_editThumbnail;
  m_offset    = m_editOffset;
  clampOffset();
  refreshCursor();
  updateInputMask();
  if (!m_closed) { setFocus(Qt::OtherFocusReason); }
  invalidateView();
}

void PinWindow::openFullEditor() {
  if (specialContent()) {
    showFeedback(i18n::tr("Press Enter to freeze as image before editing"));
    return;
  }
  finishEditing(true);
  if (!isEditing()) { emit editRequested(m_image); }
}

bool PinWindow::eventFilter(QObject* object, QEvent* event) {
  if (object == windowHandle() && event
      && event->type() == QEvent::DevicePixelRatioChange) {
    syncAutoPixelRatio();
    return false;
  }
  if (object == m_canvas && event->type() == QEvent::KeyPress
      && editingKey(static_cast<QKeyEvent*>(event))) {
    return true;
  }
  return QWidget::eventFilter(object, event);
}

bool PinWindow::editingKey(QKeyEvent* event) {
  if (!m_canvas || m_canvas->isEditingText()) { return false; }
  const auto modifiers = event->modifiers() & ~Qt::KeypadModifier;
  const auto key       = event->key();
  if (modifiers == Qt::NoModifier) {
    if (key == Qt::Key_Space || key == Qt::Key_Return || key == Qt::Key_Enter
        || key == Qt::Key_Escape) {
      if (!event->isAutoRepeat()) { finishEditing(key != Qt::Key_Escape); }
    } else if (key >= Qt::Key_0 && key <= Qt::Key_9) {
      m_tools->chooseTool(
          PinTools::toolOrder[key == Qt::Key_0 ? 9 : key - Qt::Key_1]);
    } else if (key == Qt::Key_Delete) {
      m_canvas->deleteSelected();
    } else if (key == Qt::Key_BracketLeft || key == Qt::Key_BracketRight) {
      m_canvas->moveSelectedLayer(key == Qt::Key_BracketLeft ? -1 : 1);
    } else {
      return false;
    }
  } else if (modifiers == Qt::ControlModifier && key == Qt::Key_E) {
    if (!event->isAutoRepeat()) { openFullEditor(); }
  } else if (modifiers == Qt::ControlModifier && key == Qt::Key_Z) {
    m_canvas->undo();
  } else if ((modifiers == Qt::ControlModifier && key == Qt::Key_Y)
             || (modifiers == (Qt::ControlModifier | Qt::ShiftModifier)
                 && key == Qt::Key_Z)) {
    m_canvas->redo();
  } else if (modifiers == Qt::ControlModifier && key == Qt::Key_D) {
    m_canvas->duplicateSelected();
  } else {
    return false;
  }
  event->accept();
  return true;
}

}  // namespace pinpix
