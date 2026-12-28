// Context-scoped built-in shortcut map (P32: capture overlay / pin / editor;
// supports customization, conflict check, and reset)
#pragma once

#include <QKeySequence>
#include <QString>
#include <QVector>

class QKeyEvent;

namespace pinpix {

class ShortcutMap {
public:
  enum class Context {
    Overlay,
    Pin,
    Editor,
  };

  struct Entry {
    Context context = Context::Pin;
    QString actionId;
    QString label;
    QString defaultSequence;
    QString sequence;
  };

  static QString        contextKey(Context ctx);
  static QVector<Entry> entries(Context ctx);
  static QString        sequenceFor(Context ctx, const QString& actionId);

  /// Check if another action in the same context already binds this key;
  /// returns conflicting action label or empty string.
  static QString findConflict(Context        ctx,
                              const QString& sequence,
                              const QString& excludeActionId = {});

  /// Write binding; rejects and populates *conflictLabel if a conflict exists
  /// in the same context.
  static bool setSequence(Context        ctx,
                          const QString& actionId,
                          const QString& sequence,
                          QString*       conflictLabel = nullptr);

  /// Match key event to an action ID in the given context (empty if unmatched)
  static QString matchAction(Context ctx, const QKeyEvent* event);

  static void resetContext(Context ctx);
  static void resetAll();
};

}  // namespace pinpix
