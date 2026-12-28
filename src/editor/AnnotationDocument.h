// Annotation document. Each history entry records only reverse-op deltas; full
// snapshots are stored only on clear/renumber.
#pragma once

#include "editor/Annotation.h"

#include <QVector>

namespace pinpix {

class AnnotationDocument {
public:
  static constexpr int       kMaxUndoDepth    = 200;
  static constexpr qsizetype kMaxHistoryBytes = 32 * 1024 * 1024;

  void add(const Annotation& annotation);
  void update(int index, const Annotation& annotation);
  void removeAt(int index);
  void clear();
  void reset(const QVector<Annotation>&
                 annotations);  ///< Replaces layers and clears history.

  /// Layers are ordered bottom-to-top; `to` is the destination index after
  /// moving.
  bool moveLayer(int from, int to);
  /// Inserts an unlocked copy immediately above `index`; returns the new index
  /// or -1 on failure.
  int  duplicateLayer(int index, QPointF delta = QPointF(12, 12));
  void setVisible(int index, bool visible);
  void setLocked(int index, bool locked);
  /// Renumbers all Number annotations sequentially in layer order as a single
  /// undoable step.
  int renumberSequential(NumberStyle style = NumberStyle::Decimal);

  /// Optional tracked selection follows layer moves; cleared to -1 on removal
  /// and not auto-selected on restore.
  bool undo(int* trackedSelection = nullptr);
  bool redo(int* trackedSelection = nullptr);
  bool canUndo() const { return !m_undoStack.isEmpty(); }
  bool canRedo() const { return !m_redoStack.isEmpty(); }

  /// Keeps all layers (including hidden and locked) anchored to screen content
  /// when the selection origin changes. Translates live layers immediately;
  /// history entries are rebased on replay via the stored offset.
  void translateAll(const QPointF& delta);

  const QVector<Annotation>& items() const { return m_items; }
  int                        count() const { return m_items.size(); }
  const Annotation&          at(int index) const { return m_items.at(index); }
  int                        revision() const { return m_revision; }
  /// Estimated memory footprint of the document and history stacks (shared
  /// buffers counted independently).
  qsizetype estimatedBytes() const;

private:
  enum class Action {
    Remove,
    Insert,
    Replace,
    Style,
    Move,
    Translate,
    SwapAll
  };
  struct Change {
    Action              action;
    int                 index       = 0;
    int                 destination = 0;
    QVector<Annotation> saved;
    QPointF             translation;
    QPointF             offset;
    qsizetype           bytes = 0;

    explicit Change(Action              a,
                    int                 idx   = 0,
                    int                 dst   = 0,
                    QVector<Annotation> items = {},
                    QPointF             delta = {})
        : action(a),
          index(idx),
          destination(dst),
          saved(std::move(items)),
          translation(delta) {}
  };

  bool validIndex(int index) const { return index >= 0 && index < count(); }
  void record(Change change);
  bool replay(QVector<Change>& from,
              QVector<Change>& to,
              int*             trackedSelection);
  void retain(QVector<Change>& stack, Change change);

  QVector<Annotation> m_items;
  QVector<Change>     m_undoStack;
  QVector<Change>     m_redoStack;
  QPointF             m_offset;
  int                 m_revision = 0;
};

}  // namespace pinpix
