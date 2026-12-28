#include "config/ShortcutMap.h"
#include "i18n/I18n.h"

#include <QKeyCombination>
#include <QKeyEvent>
#include <QSettings>

namespace pinpix {
namespace {

struct DefaultBinding {
  ShortcutMap::Context ctx;
  const char*          id;
  const char*          label;
  const char*          seq;
};

constexpr DefaultBinding kDefaults[] = {
    // Overlay
    {ShortcutMap::Context::Overlay, "copy", "Copy Selection", "Ctrl+C"},
    {ShortcutMap::Context::Overlay, "save", "Save Selection", "Ctrl+S"},
    {ShortcutMap::Context::Overlay, "pin", "Pin", "Ctrl+T"},
    {ShortcutMap::Context::Overlay, "print", "Print Selection", "Ctrl+P"},
    {ShortcutMap::Context::Overlay, "refresh", "Refresh Base Image", "F5"},
    {ShortcutMap::Context::Overlay, "guides", "Toggle Alignment Guides", "G"},
    {ShortcutMap::Context::Overlay,
     "all-screens",
     "Toggle Cross-Screen Selection",
     "M"},
    {ShortcutMap::Context::Overlay,
     "include-cursor",
     "Toggle Include Cursor",
     "P"},
    {ShortcutMap::Context::Overlay, "lock-aspect", "Lock Aspect Ratio", "K"},
    {ShortcutMap::Context::Overlay,
     "freehand",
     "Freehand Lasso Selection",
     "F"},
    {ShortcutMap::Context::Overlay, "polygon", "Polygon Selection", "V"},
    {ShortcutMap::Context::Overlay,
     "multi-region",
     "Multi-region Composite Selection",
     "U"},
    // Pin
    {ShortcutMap::Context::Pin, "copy", "Copy Pin", "Ctrl+C"},
    {ShortcutMap::Context::Pin, "save", "Save Pin", "Ctrl+S"},
    {ShortcutMap::Context::Pin, "actual-size", "Original Size 1:1", "Ctrl+0"},
    {ShortcutMap::Context::Pin, "full-editor", "Open Layer Editor", "Ctrl+E"},
    {ShortcutMap::Context::Pin, "duplicate", "Duplicate Pin", "Ctrl+D"},
    {ShortcutMap::Context::Pin, "topmost", "Toggle Always on Top", "Ctrl+T"},
    {ShortcutMap::Context::Pin, "rotate-left", "Rotate 90° Left", "Shift+R"},
    {ShortcutMap::Context::Pin, "edit", "In-Place Annotation", "Space"},
    {ShortcutMap::Context::Pin, "qr", "Scan QR Code", "Q"},
    {ShortcutMap::Context::Pin, "ocr", "OCR Text", "O"},
    {ShortcutMap::Context::Pin, "text-mode", "Select Pin Text", "T"},
    {ShortcutMap::Context::Pin, "thumbnail", "Thumbnail Mode", "M"},
    {ShortcutMap::Context::Pin, "through", "Click-through", "P"},
    {ShortcutMap::Context::Pin, "lock", "Lock position and size", "L"},
    {ShortcutMap::Context::Pin, "rotate-right", "Rotate 90° Right", "R"},
    {ShortcutMap::Context::Pin, "flip-h", "Flip Horizontal", "H"},
    {ShortcutMap::Context::Pin, "flip-v", "Flip Vertically", "V"},
    {ShortcutMap::Context::Pin, "reset-orient", "Reset Orientation", "0"},
    {ShortcutMap::Context::Pin, "fit", "Fit to Screen", "F"},
    // Editor
    {ShortcutMap::Context::Editor, "save", "Save Project / Image", "Ctrl+S"},
    {ShortcutMap::Context::Editor, "copy", "Copy Result", "Ctrl+C"},
    {ShortcutMap::Context::Editor, "print", "Print Preview", "Ctrl+P"},
    {ShortcutMap::Context::Editor, "undo", "Undo", "Ctrl+Z"},
    {ShortcutMap::Context::Editor, "redo", "Redo", "Ctrl+Shift+Z"},
    {ShortcutMap::Context::Editor, "layers", "Toggle Layers Panel", "F7"},
};

QString settingsKey(ShortcutMap::Context ctx, const QString& actionId) {
  return QStringLiteral("shortcuts/%1/%2")
      .arg(ShortcutMap::contextKey(ctx), actionId);
}

QString normalizeSeq(const QString& seq) {
  const QKeySequence ks(seq.trimmed());
  return ks.isEmpty() ? QString() : ks.toString(QKeySequence::PortableText);
}

QString reservedConflict(ShortcutMap::Context ctx,
                         const QString&       norm,
                         const QString&       excludeActionId) {
  struct Reserved {
    const char* seq;
    const char* label;
  };
  if (norm == QLatin1String("Esc") || norm == QLatin1String("Escape")) {
    return i18n::tr("Cancel / Back");
  }

  if (ctx == ShortcutMap::Context::Overlay) {
    static constexpr Reserved kOverlayReserved[] = {
        {"Shift+F5", "Continuous Refresh Background"},
        {"Return", "Confirm Selection"},
        {"Enter", "Confirm Selection"},
        {"Del", "Delete Annotation"},
        {"Delete", "Delete Annotation"},
        {"Ctrl+Z", "Undo Annotation"},
        {"Ctrl+Shift+Z", "Redo Annotation"},
        {"Ctrl+Y", "Redo Annotation"},
        {"Ctrl+D", "Duplicate Annotation Layer"},
        {"Ctrl+A", "Select Full Screen"},
        {"Ctrl+B", "Toggle Border & Corner Style"},
        {"Ctrl+L", "Scrolling Capture"},
        {"Ctrl+G", "Screen Recording"},
        {"Ctrl+O", "OCR"},
        {"Ctrl+Shift+C", "OCR and Copy Text"},
        {"Ctrl+Shift+S", "Quick Save"},
        {"Ctrl+Shift+T", "Live Window Pin"},
        {"Shift+C", "OCR"},
        {"F2", "Fine-Tune Selection Geometry"},
        {"R", "Reuse Last Selection"},
        {"Shift+R", "Cycle Selection History"},
        {"E", "Open in Editor"},
        {"[", "Move Layer Down"},
        {"]", "Move Layer Up"},
        {"0", "Select Tool"},
        {"1", "Tool Shortcut"},
        {"2", "Tool Shortcut"},
        {"3", "Tool Shortcut"},
        {"4", "Tool Shortcut"},
        {"5", "Tool Shortcut"},
        {"6", "Tool Shortcut"},
        {"7", "Tool Shortcut"},
        {"8", "Tool Shortcut"},
        {"9", "Tool Shortcut"},
        {"Up", "Nudge Selection"},
        {"Down", "Nudge Selection"},
        {"Left", "Nudge Selection"},
        {"Right", "Nudge Selection"},
    };
    for (const auto& r : kOverlayReserved) {
      if (normalizeSeq(QString::fromLatin1(r.seq)) == norm) {
        return i18n::tr(r.label);
      }
    }
  } else if (ctx == ShortcutMap::Context::Editor) {
    static constexpr Reserved kEditorReserved[] = {
        {"Ctrl+O", "Open Project"},
        {"Ctrl+Shift+S", "Export Image"},
        {"Ctrl+Alt+S", "Quick Export"},
        {"Ctrl+T", "Pin to Desktop"},
        {"Ctrl+Return", "Apply to Pin"},
        {"Ctrl+Enter", "Apply to Pin"},
        {"Ctrl+D", "Duplicate Annotation Layer"},
        {"Del", "Delete Selected Annotation"},
        {"Delete", "Delete Selected Annotation"},
        {"[", "Move Layer Down"},
        {"]", "Move Layer Up"},
        {"Ctrl+0", "Fit to Window"},
        {"Ctrl+1", "100% Actual Size"},
        {"Ctrl+-", "Zoom Out"},
        {"Ctrl+=", "Zoom In"},
        {"Ctrl++", "Zoom In"},
        {"0", "Tool Shortcut"},
        {"1", "Tool Shortcut"},
        {"2", "Tool Shortcut"},
        {"3", "Tool Shortcut"},
        {"4", "Tool Shortcut"},
        {"5", "Tool Shortcut"},
        {"6", "Tool Shortcut"},
        {"7", "Tool Shortcut"},
        {"8", "Tool Shortcut"},
        {"9", "Tool Shortcut"},
    };
    for (const auto& r : kEditorReserved) {
      if (normalizeSeq(QString::fromLatin1(r.seq)) == norm) {
        return i18n::tr(r.label);
      }
    }
    // Ctrl+Y serves as a fixed backup alias when Redo remains at default
    // Ctrl+Shift+Z
    if (excludeActionId != QLatin1String("redo")
        && norm == normalizeSeq(QStringLiteral("Ctrl+Y"))
        && ShortcutMap::sequenceFor(ShortcutMap::Context::Editor,
                                    QStringLiteral("redo"))
               == normalizeSeq(QStringLiteral("Ctrl+Shift+Z"))) {
      return i18n::tr("Redo");
    }
  } else if (ctx == ShortcutMap::Context::Pin) {
    if (norm == normalizeSeq(QStringLiteral("1"))) {
      return i18n::tr("Original Size 1:1");
    }
  }
  return {};
}

}  // namespace

QString ShortcutMap::contextKey(Context ctx) {
  switch (ctx) {
    case Context::Overlay:
      return QStringLiteral("overlay");
    case Context::Pin:
      return QStringLiteral("pin");
    case Context::Editor:
      return QStringLiteral("editor");
  }
  return QStringLiteral("pin");
}

QVector<ShortcutMap::Entry> ShortcutMap::entries(Context ctx) {
  QVector<Entry> result;
  QSettings      s;
  for (const auto& d : kDefaults) {
    if (d.ctx != ctx) { continue; }
    Entry e;
    e.context         = ctx;
    e.actionId        = QString::fromLatin1(d.id);
    e.label           = i18n::tr(d.label);
    e.defaultSequence = normalizeSeq(QString::fromLatin1(d.seq));
    const QString key = settingsKey(ctx, e.actionId);
    e.sequence        = s.contains(key) ? normalizeSeq(s.value(key).toString())
                                        : e.defaultSequence;
    result.append(std::move(e));
  }
  return result;
}

QString ShortcutMap::sequenceFor(Context ctx, const QString& actionId) {
  QSettings     s;
  const QString key = settingsKey(ctx, actionId);
  if (s.contains(key)) { return normalizeSeq(s.value(key).toString()); }
  for (const auto& d : kDefaults) {
    if (d.ctx == ctx && actionId == QLatin1String(d.id)) {
      return normalizeSeq(QString::fromLatin1(d.seq));
    }
  }
  return {};
}

QString ShortcutMap::findConflict(Context        ctx,
                                  const QString& sequence,
                                  const QString& excludeActionId) {
  const QString norm = normalizeSeq(sequence);
  if (norm.isEmpty()) { return {}; }
  if (const QString reserved = reservedConflict(ctx, norm, excludeActionId);
      !reserved.isEmpty()) {
    return reserved;
  }
  for (const auto& e : entries(ctx)) {
    if (e.actionId == excludeActionId) { continue; }
    if (!e.sequence.isEmpty() && e.sequence == norm) { return e.label; }
  }
  return {};
}

bool ShortcutMap::setSequence(Context        ctx,
                              const QString& actionId,
                              const QString& sequence,
                              QString*       conflictLabel) {
  if (conflictLabel) { conflictLabel->clear(); }
  const QString norm     = normalizeSeq(sequence);
  const QString conflict = findConflict(ctx, norm, actionId);
  if (!conflict.isEmpty()) {
    if (conflictLabel) { *conflictLabel = conflict; }
    return false;
  }
  QSettings s;
  s.setValue(settingsKey(ctx, actionId), norm);
  return true;
}

QString ShortcutMap::matchAction(Context ctx, const QKeyEvent* event) {
  if (!event || event->key() == Qt::Key_unknown) { return {}; }
  const auto mods = event->modifiers()
                    & (Qt::ShiftModifier | Qt::ControlModifier | Qt::AltModifier
                       | Qt::MetaModifier);
  const QKeySequence pressed(QKeyCombination(mods, Qt::Key(event->key())));
  const QString      norm = pressed.toString(QKeySequence::PortableText);
  if (norm.isEmpty()) { return {}; }
  for (const auto& e : entries(ctx)) {
    if (!e.sequence.isEmpty() && e.sequence == norm) { return e.actionId; }
  }
  return {};
}

void ShortcutMap::resetContext(Context ctx) {
  QSettings s;
  s.remove(QStringLiteral("shortcuts/%1").arg(contextKey(ctx)));
}

void ShortcutMap::resetAll() {
  QSettings s;
  s.remove(QStringLiteral("shortcuts"));
}

}  // namespace pinpix
