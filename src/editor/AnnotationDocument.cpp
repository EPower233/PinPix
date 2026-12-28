#include "editor/AnnotationDocument.h"

#include <utility>

namespace pinpix {

namespace {

qsizetype storageBytes(const QVector<Annotation>& items) {
  qsizetype bytes = items.capacity() * qsizetype(sizeof(Annotation));
  for (const Annotation& item : items) {
    bytes += item.points.capacity() * qsizetype(sizeof(QPointF));
    bytes += item.text.capacity() * qsizetype(sizeof(QChar));
  }
  return bytes;
}

// Compress translations only for long strokes when forward/reverse point
// arithmetic is bit-exact, preventing cumulative rounding drift across repeated
// undo/redo.
bool exactStrokeTranslation(const Annotation& before,
                            const Annotation& after,
                            QPointF&          delta) {
  if ((before.kind != ToolKind::Pen && before.kind != ToolKind::Highlight)
      || before.points.size() < 128
      || before.points.size() != after.points.size()) {
    return false;
  }
  Annotation restyled = before;
  restyled.points     = after.points;
  if (restyled != after) { return false; }
  delta = after.points.first() - before.points.first();
  if (delta.isNull()) { return false; }
  for (qsizetype i = 0; i < before.points.size(); ++i) {
    const QPointF& a       = before.points.at(i);
    const QPointF& b       = after.points.at(i);
    const QPointF  forward = a + delta;
    const QPointF  reverse = b - delta;
    if (forward.x() != b.x() || forward.y() != b.y() || reverse.x() != a.x()
        || reverse.y() != a.y()) {
      return false;
    }
  }
  return true;
}

}  // namespace

qsizetype AnnotationDocument::estimatedBytes() const {
  qsizetype bytes = sizeof(*this) + storageBytes(m_items);
  for (const auto* stack : {&m_undoStack, &m_redoStack}) {
    bytes += stack->capacity() * qsizetype(sizeof(Change));
    for (const Change& change : *stack) { bytes += change.bytes; }
  }
  return bytes;
}

void AnnotationDocument::retain(QVector<Change>& stack, Change change) {
  change.offset = m_offset;
  change.bytes  = storageBytes(change.saved);
  stack.append(std::move(change));
  if (stack.size() > kMaxUndoDepth) { stack.removeFirst(); }

  // Count only extra layers retained by history. When over budget, drop the
  // step farthest from the current state while keeping contiguous history on
  // both sides.
  qsizetype bytes = 0;
  for (const Change& entry : std::as_const(m_undoStack)) {
    bytes += entry.bytes;
  }
  for (const Change& entry : std::as_const(m_redoStack)) {
    bytes += entry.bytes;
  }
  while (bytes > kMaxHistoryBytes) {
    auto& older
        = m_undoStack.size() > m_redoStack.size() ? m_undoStack : m_redoStack;
    bytes -= older.constFirst().bytes;
    older.removeFirst();
  }
  ++m_revision;
}

void AnnotationDocument::record(Change change) {
  m_redoStack.clear();
  retain(m_undoStack, std::move(change));
}

void AnnotationDocument::add(const Annotation& annotation) {
  m_items.append(annotation);
  record(Change(Action::Remove, count() - 1));
}

void AnnotationDocument::update(int index, const Annotation& annotation) {
  if (!validIndex(index) || at(index) == annotation) { return; }
  Annotation previous   = at(index);
  const bool samePoints = previous.points == annotation.points;
  QPointF    delta;
  if (!samePoints && exactStrokeTranslation(previous, annotation, delta)) {
    m_items[index] = annotation;
    record(Change(Action::Translate, index, 0, {}, -delta));
    return;
  }
  // Style/visibility edits omit point copies so later translations avoid
  // detaching point buffers.
  if (samePoints) { previous.points = QVector<QPointF>(); }
  m_items[index] = annotation;
  record(Change(samePoints ? Action::Style : Action::Replace,
                index,
                0,
                {previous}));
}

void AnnotationDocument::removeAt(int index) {
  if (validIndex(index)) {
    record(Change(Action::Insert, index, 0, {m_items.takeAt(index)}));
  }
}

void AnnotationDocument::clear() {
  if (!m_items.isEmpty()) {
    record(Change(Action::SwapAll, 0, 0, std::exchange(m_items, {})));
  }
}

void AnnotationDocument::reset(const QVector<Annotation>& annotations) {
  m_items = annotations;
  m_undoStack.clear();
  m_redoStack.clear();
  m_offset = {};
  ++m_revision;
}

bool AnnotationDocument::moveLayer(int from, int to) {
  if (from == to || !validIndex(from) || !validIndex(to)) { return false; }
  m_items.move(from, to);
  record(Change(Action::Move, to, from));
  return true;
}

int AnnotationDocument::duplicateLayer(int index, QPointF delta) {
  if (!validIndex(index)) { return -1; }
  Annotation copy = at(index);
  copy.locked     = false;
  copy.translateCoordinates(delta);
  m_items.insert(index + 1, std::move(copy));
  record(Change(Action::Remove, index + 1));
  return index + 1;
}

void AnnotationDocument::setVisible(int index, bool visible) {
  if (!validIndex(index) || at(index).visible == visible) { return; }
  Annotation changed = at(index);
  changed.visible    = visible;
  update(index, changed);
}

void AnnotationDocument::setLocked(int index, bool locked) {
  if (!validIndex(index) || at(index).locked == locked) { return; }
  Annotation changed = at(index);
  changed.locked     = locked;
  update(index, changed);
}

int AnnotationDocument::renumberSequential(NumberStyle style) {
  QVector<Annotation> updated      = m_items;
  quint64             seq          = 1;
  int                 changedCount = 0;
  for (Annotation& item : updated) {
    if (item.kind != ToolKind::Number) { continue; }
    const QString nextText = formatNumberLabel(seq++, style);
    if (item.text != nextText || item.numberStyle != style) {
      item.text        = nextText;
      item.numberStyle = style;
      ++changedCount;
    }
  }
  if (changedCount > 0) {
    QVector<Annotation> previous = std::exchange(m_items, std::move(updated));
    record(Change(Action::SwapAll, 0, 0, std::move(previous)));
  }
  return changedCount;
}

bool AnnotationDocument::replay(QVector<Change>& from,
                                QVector<Change>& to,
                                int*             trackedSelection) {
  if (from.isEmpty()) { return false; }

  Change        change = from.takeLast();
  const QPointF delta  = m_offset - change.offset;
  if (!delta.isNull()) {
    for (Annotation& item : change.saved) { item.translateCoordinates(delta); }
  }

  // Invert the change in place so undo and redo share one replay path.
  // Track selection by index to distinguish overlapping layers with identical
  // styles.
  int       selected = trackedSelection && validIndex(*trackedSelection)
                           ? *trackedSelection
                           : -1;
  const int index    = change.index;
  switch (change.action) {
    case Action::Remove:
      if (selected == index) {
        selected = -1;
      } else if (selected > index) {
        --selected;
      }
      change.saved.append(m_items.takeAt(index));
      change.action = Action::Insert;
      break;
    case Action::Insert:
      if (selected >= index) { ++selected; }
      m_items.insert(index, change.saved.takeFirst());
      change.action = Action::Remove;
      break;
    case Action::Style:
      change.saved.first().points.swap(m_items[index].points);
      [[fallthrough]];
    case Action::Replace:
      std::swap(m_items[index], change.saved.first());
      break;
    case Action::Move:
      if (selected == index) {
        selected = change.destination;
      } else if (index < selected && selected <= change.destination) {
        --selected;
      } else if (change.destination <= selected && selected < index) {
        ++selected;
      }
      m_items.move(index, change.destination);
      std::swap(change.index, change.destination);
      break;
    case Action::Translate:
      m_items[index].translateCoordinates(change.translation);
      change.translation = -change.translation;
      break;
    case Action::SwapAll:
      selected = -1;
      m_items.swap(change.saved);
      break;
  }
  if (trackedSelection) { *trackedSelection = selected; }
  retain(to, std::move(change));
  return true;
}

bool AnnotationDocument::undo(int* trackedSelection) {
  return replay(m_undoStack, m_redoStack, trackedSelection);
}

bool AnnotationDocument::redo(int* trackedSelection) {
  return replay(m_redoStack, m_undoStack, trackedSelection);
}

void AnnotationDocument::translateAll(const QPointF& delta) {
  if (delta.isNull()) { return; }
  m_offset += delta;
  for (Annotation& annotation : m_items) {
    annotation.translateCoordinates(delta);
  }
  ++m_revision;
}

}  // namespace pinpix
