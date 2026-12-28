#include "config/CapturePreset.h"

#include "i18n/I18n.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>

namespace pinpix {

namespace {
constexpr const char* kPresetsKey = "capture/presetsJson";
}

QVector<CapturePreset> CapturePresetStore::builtInPresets() {
  return {
      {i18n::tr("1080p Window (1920×1080)"),
       false,
       {0, 0},
       {1920, 1080},
       0,
       true,
       QStringLiteral("edit")},
      {i18n::tr("720p Demo (1280×720)"),
       false,
       {0, 0},
       {1280, 720},
       0,
       true,
       QStringLiteral("edit")},
      {i18n::tr("Document Figure (800×600)"),
       false,
       {0, 0},
       {800, 600},
       0,
       true,
       QStringLiteral("edit")},
      {i18n::tr("Square Card (512×512)"),
       false,
       {0, 0},
       {512, 512},
       0,
       true,
       QStringLiteral("copy")},
      {i18n::tr("3 s Delayed Fullscreen"),
       false,
       {0, 0},
       {1920, 1080},
       3,
       false,
       QStringLiteral("edit")},
  };
}

QVector<CapturePreset> CapturePresetStore::load() {
  const QByteArray raw
      = QSettings().value(QLatin1String(kPresetsKey)).toByteArray();
  if (raw.isEmpty()) { return builtInPresets(); }
  const QJsonDocument doc = QJsonDocument::fromJson(raw);
  if (!doc.isArray()) { return builtInPresets(); }
  QVector<CapturePreset> result;
  for (const QJsonValue& v : doc.array()) {
    const QJsonObject obj = v.toObject();
    CapturePreset     p;
    p.name        = obj.value(QStringLiteral("name")).toString().trimmed();
    p.usePosition = obj.value(QStringLiteral("usePosition")).toBool(false);
    p.position    = QPoint(obj.value(QStringLiteral("x")).toInt(0),
                           obj.value(QStringLiteral("y")).toInt(0));
    p.size        = QSize(
        qBound(16, obj.value(QStringLiteral("width")).toInt(800), 16384),
        qBound(16, obj.value(QStringLiteral("height")).toInt(600), 16384));
    p.delaySeconds
        = qBound(0, obj.value(QStringLiteral("delaySeconds")).toInt(0), 60);
    p.lockSizeDrag = obj.value(QStringLiteral("lockSizeDrag")).toBool(false);
    p.action
        = obj.value(QStringLiteral("action")).toString(QStringLiteral("edit"));
    if (p.isValid()) { result.append(p); }
  }
  return result.isEmpty() ? builtInPresets() : result;
}

void CapturePresetStore::save(const QVector<CapturePreset>& presets) {
  QJsonArray array;
  for (const CapturePreset& p : presets) {
    if (!p.isValid()) { continue; }
    array.append(QJsonObject{
        {QStringLiteral("name"), p.name.trimmed()},
        {QStringLiteral("usePosition"), p.usePosition},
        {QStringLiteral("x"), p.position.x()},
        {QStringLiteral("y"), p.position.y()},
        {QStringLiteral("width"), p.size.width()},
        {QStringLiteral("height"), p.size.height()},
        {QStringLiteral("delaySeconds"), qBound(0, p.delaySeconds, 60)},
        {QStringLiteral("lockSizeDrag"), p.lockSizeDrag},
        {QStringLiteral("action"), p.action},
    });
  }
  QSettings().setValue(QLatin1String(kPresetsKey),
                       QJsonDocument(array).toJson(QJsonDocument::Compact));
}

void CapturePresetStore::upsert(const CapturePreset& preset) {
  if (!preset.isValid()) { return; }
  QVector<CapturePreset> presets = load();
  bool                   updated = false;
  for (CapturePreset& existing : presets) {
    if (existing.name == preset.name.trimmed()) {
      existing      = preset;
      existing.name = preset.name.trimmed();
      updated       = true;
      break;
    }
  }
  if (!updated) {
    CapturePreset copy = preset;
    copy.name          = preset.name.trimmed();
    presets.append(copy);
  }
  save(presets);
}

bool CapturePresetStore::remove(const QString& name) {
  QVector<CapturePreset> presets = load();
  const qsizetype        before  = presets.size();
  presets.removeIf([&](const CapturePreset& p) { return p.name == name; });
  if (presets.size() == before) { return false; }
  save(presets);
  return true;
}

CapturePreset CapturePresetStore::findByName(const QString& name, bool* found) {
  for (const CapturePreset& p : load()) {
    if (p.name.compare(name.trimmed(), Qt::CaseInsensitive) == 0) {
      if (found) { *found = true; }
      return p;
    }
  }
  if (found) { *found = false; }
  return {};
}

}  // namespace pinpix
