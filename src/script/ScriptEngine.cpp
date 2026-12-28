#include "script/ScriptEngine.h"

#include "i18n/I18n.h"
#include "util/Log.h"

#include <QCursor>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QUuid>

#ifdef PINPIX_HAVE_QML
#include <QJSEngine>
#include <QJSValue>
#endif

namespace pinpix {
namespace {
constexpr const char* kCustomScriptsKey = "scripts/customActionsJson";
}  // namespace

// ── ScriptActionStore ───────────────────────────────────────────
QVector<ScriptActionItem> ScriptActionStore::builtinPresets() {
  return {
      {QStringLiteral("preset_screenshot"),
       i18n::tr("Capture & Annotate"),
       QStringLiteral("Ctrl+1"),
       QStringLiteral("pixpin.screenShotAndEdit()"),
       true,
       true,
       true},
      {QStringLiteral("preset_custom_shot"),
       i18n::tr("Custom Capture / Presets"),
       QStringLiteral("Alt+1"),
       QStringLiteral("pixpin.openCustomScreenShot()"),
       true,
       true,
       true},
      {QStringLiteral("preset_shot_copy"),
       i18n::tr("Quick Capture & Copy"),
       QStringLiteral("Ctrl+Alt+1"),
       QStringLiteral("pixpin.screenShot(ShotAction.Copy)"),
       true,
       true,
       true},
      {QStringLiteral("preset_pin_clipboard"),
       i18n::tr("Pin Clipboard"),
       QStringLiteral("Ctrl+2"),
       QStringLiteral("pixpin.pinFromClipBoard()"),
       true,
       true,
       true},
      {QStringLiteral("preset_restore_pin"),
       i18n::tr("Reopen Last Closed Pin"),
       QStringLiteral("Ctrl+3"),
       QStringLiteral("pixpin.restoreLastClosedPin()"),
       true,
       true,
       true},
      {QStringLiteral("preset_switch_group"),
       i18n::tr("Switch Pin Group"),
       QStringLiteral("Ctrl+`"),
       QStringLiteral("pixpin.switchPinGroup()"),
       false,
       true,
       true},
      {QStringLiteral("preset_close_pins"),
       i18n::tr("Close All Pins"),
       QStringLiteral("Alt+2"),
       QStringLiteral("pixpin.closeAllPin()"),
       true,
       true,
       true},
      {QStringLiteral("preset_toggle_pins"),
       i18n::tr("Hide / Show All Pins"),
       QStringLiteral("Ctrl+Shift+2"),
       QStringLiteral("pixpin.hideOrShowAllPin()"),
       true,
       true,
       true},
      {QStringLiteral("preset_hide_except_selected"),
       i18n::tr("Hide Unselected Pins"),
       QString(),
       QStringLiteral("pixpin.hideOrShowPinsExceptSelected()"),
       false,
       true,
       true},
      {QStringLiteral("preset_pin_file"),
       i18n::tr("Pin Selected File"),
       QStringLiteral("Alt+`"),
       QStringLiteral("pixpin.pinSelectedFile()"),
       false,
       true,
       true},
      {QStringLiteral("preset_penetration"),
       i18n::tr("Toggle Click-through"),
       QString(),
       QStringLiteral("pixpin.trigMousePenetration()"),
       false,
       true,
       true},
      {QStringLiteral("preset_disable_shortcuts"),
       i18n::tr("Temporarily Disable / Enable Other Shortcuts"),
       QString(),
       QStringLiteral("pixpin.disableShortcuts(!pixpin.isDisableShortcuts())"),
       false,
       true,
       true},
      {QStringLiteral("preset_stitching"),
       i18n::tr("Open Free Collage Window"),
       QString(),
       QStringLiteral("pixpin.openStitching()"),
       true,
       true,
       true},
  };
}

QVector<ScriptActionItem> ScriptActionStore::loadAll() {
  QVector<ScriptActionItem> list = builtinPresets();
  const QByteArray          raw
      = QSettings().value(QLatin1String(kCustomScriptsKey)).toByteArray();
  if (raw.isEmpty()) { return list; }
  const QJsonArray arr = QJsonDocument::fromJson(raw).array();
  for (const QJsonValue& v : arr) {
    const QJsonObject o = v.toObject();
    ScriptActionItem  item;
    item.id         = o.value(QStringLiteral("id")).toString();
    item.title      = o.value(QStringLiteral("title")).toString();
    item.shortcut   = o.value(QStringLiteral("shortcut")).toString();
    item.script     = o.value(QStringLiteral("script")).toString();
    item.showOnTray = o.value(QStringLiteral("showOnTray")).toBool(false);
    item.enabled    = o.value(QStringLiteral("enabled")).toBool(true);
    item.builtin    = o.value(QStringLiteral("builtin")).toBool(false);
    if (item.id.isEmpty() || item.title.isEmpty()) { continue; }
    bool replaced = false;
    for (auto& existing : list) {
      if (existing.id == item.id) {
        existing = item;
        replaced = true;
        break;
      }
    }
    if (!replaced) { list.append(item); }
  }
  return list;
}

void ScriptActionStore::saveCustom(const QVector<ScriptActionItem>& items) {
  QJsonArray arr;
  for (const auto& item : items) {
    QJsonObject o;
    o.insert(QStringLiteral("id"), item.id);
    o.insert(QStringLiteral("title"), item.title);
    o.insert(QStringLiteral("shortcut"), item.shortcut);
    o.insert(QStringLiteral("script"), item.script);
    o.insert(QStringLiteral("showOnTray"), item.showOnTray);
    o.insert(QStringLiteral("enabled"), item.enabled);
    o.insert(QStringLiteral("builtin"), item.builtin);
    arr.append(o);
  }
  QSettings().setValue(QLatin1String(kCustomScriptsKey),
                       QJsonDocument(arr).toJson(QJsonDocument::Compact));
}

void ScriptActionStore::upsert(const ScriptActionItem& item) {
  QVector<ScriptActionItem> list  = loadAll();
  bool                      found = false;
  for (auto& existing : list) {
    if (existing.id == item.id) {
      existing = item;
      found    = true;
      break;
    }
  }
  if (!found) { list.append(item); }
  saveCustom(list);
}

void ScriptActionStore::removeById(const QString& id) {
  QVector<ScriptActionItem> list = loadAll();
  list.erase(std::remove_if(list.begin(),
                            list.end(),
                            [&](const ScriptActionItem& it) {
                              return it.id == id && !it.builtin;
                            }),
             list.end());
  saveCustom(list);
}

void ScriptActionStore::resetAll() {
  QSettings().remove(QLatin1String(kCustomScriptsKey));
}

// ── PixPinScriptApi ─────────────────────────────────────────────
PixPinScriptApi::PixPinScriptApi(const ScriptHostBridge& bridge,
                                 QObject*                parent)
    : QObject(parent), m_bridge(bridge) {}

QRect PixPinScriptApi::rectFromVariant(const QVariantMap& map) {
  if (map.isEmpty()) { return {}; }
  return QRect(map.value(QStringLiteral("x")).toInt(),
               map.value(QStringLiteral("y")).toInt(),
               map.value(QStringLiteral("width")).toInt(),
               map.value(QStringLiteral("height")).toInt());
}

void PixPinScriptApi::screenShot(int afterSelectShotArea) {
  if (m_bridge.screenShot) { m_bridge.screenShot(afterSelectShotArea); }
}
void PixPinScriptApi::screenShotAndEdit() {
  screenShot(Edit);
}
void PixPinScriptApi::screenShotAndCopy() {
  screenShot(Copy);
}
void PixPinScriptApi::screenShotAndPin() {
  screenShot(Pin);
}
void PixPinScriptApi::screenShotAndCopyOcr() {
  screenShot(CopyOcrText);
}
void PixPinScriptApi::openCustomScreenShot() {
  if (m_bridge.openCustomScreenShot) { m_bridge.openCustomScreenShot(); }
}
void PixPinScriptApi::delayScreenShot(int  delaySeconds,
                                      bool hasPos,
                                      int  posX,
                                      int  posY,
                                      bool hasSize,
                                      int  width,
                                      int  height) {
  QRect r;
  if (hasSize && width > 0 && height > 0) {
    r = QRect(hasPos ? posX : 0, hasPos ? posY : 0, width, height);
  }
  if (m_bridge.delayScreenShot) {
    m_bridge.delayScreenShot(qBound(0, delaySeconds, 60), r);
  }
}
void PixPinScriptApi::delayScreenShotWithTips(int                delaySeconds,
                                              const QVariantMap& shotRect) {
  if (m_bridge.delayScreenShot) {
    m_bridge.delayScreenShot(qBound(0, delaySeconds, 60),
                             rectFromVariant(shotRect));
  }
}
QVariantMap PixPinScriptApi::genRect(int x,
                                     int y,
                                     int width,
                                     int height) const {
  return {{QStringLiteral("x"), x},
          {QStringLiteral("y"), y},
          {QStringLiteral("width"), width},
          {QStringLiteral("height"), height}};
}
QVariantMap PixPinScriptApi::genRectUnderCursor(int width, int height) const {
  const QPoint p = QCursor::pos();
  return genRect(p.x() - width / 2, p.y() - height / 2, width, height);
}
QVariantMap PixPinScriptApi::getSpRect(int type) const {
  const QRect r
      = m_bridge.getSpecialRect ? m_bridge.getSpecialRect(type) : QRect();
  return genRect(r.x(), r.y(), r.width(), r.height());
}
void PixPinScriptApi::directScreenShot(const QVariantMap& shotRect,
                                       int                shotAction) {
  if (m_bridge.directScreenShot) {
    m_bridge.directScreenShot(rectFromVariant(shotRect), shotAction, {});
  }
}
void PixPinScriptApi::directScreenShotAndSaveTo(const QVariantMap& shotRect,
                                                const QString&     filePath) {
  if (m_bridge.directScreenShot) {
    m_bridge.directScreenShot(rectFromVariant(shotRect), QuickSave, filePath);
  }
}
void PixPinScriptApi::directScreenShotSpRect(int type, int shotAction) {
  const QRect r
      = m_bridge.getSpecialRect ? m_bridge.getSpecialRect(type) : QRect();
  if (m_bridge.directScreenShot) {
    m_bridge.directScreenShot(r, shotAction, {});
  }
}
void PixPinScriptApi::pinFromClipBoard() {
  if (m_bridge.pinFromClipboard) { m_bridge.pinFromClipboard(); }
}
void PixPinScriptApi::pinFromCilpBoard() {
  pinFromClipBoard();
}
void PixPinScriptApi::pinSelectedFile() {
  pinFromClipBoard();
}
void PixPinScriptApi::pinFromFiles(const QStringList& files) {
  if (m_bridge.pinFromFiles) { m_bridge.pinFromFiles(files); }
}
void PixPinScriptApi::restoreLastClosedPin() {
  if (m_bridge.restoreLastClosedPin) { m_bridge.restoreLastClosedPin(); }
}
void PixPinScriptApi::closeAllPin() {
  if (m_bridge.closeAllPins) { m_bridge.closeAllPins(); }
}
void PixPinScriptApi::destoryAllPin() {
  closeAllPin();
}
void PixPinScriptApi::hideOrShowAllPin() {
  if (m_bridge.hideOrShowAllPins) { m_bridge.hideOrShowAllPins(); }
}
void PixPinScriptApi::hideOrShowPinsExceptSelected() {
  if (m_bridge.hideOrShowPinsExceptSelected) {
    m_bridge.hideOrShowPinsExceptSelected();
  }
}
bool PixPinScriptApi::isAllPinHide() const {
  return m_bridge.isAllPinHidden ? m_bridge.isAllPinHidden() : false;
}
void PixPinScriptApi::switchPinGroup(const QString& groupName) {
  if (m_bridge.switchPinGroup) { m_bridge.switchPinGroup(groupName); }
}
void PixPinScriptApi::trigMousePenetration() {
  if (m_bridge.toggleMousePenetration) { m_bridge.toggleMousePenetration(); }
}
int PixPinScriptApi::saveAllPinImageTo(const QString& dirPath) {
  return m_bridge.saveAllPinImagesTo ? m_bridge.saveAllPinImagesTo(dirPath) : 0;
}
void PixPinScriptApi::openLongScreenShot(int x, int y, int width, int height) {
  if (m_bridge.openLongScreenShot) {
    m_bridge.openLongScreenShot(QRect(x, y, width, height));
  }
}
void PixPinScriptApi::openGifScreenShot(int x, int y, int width, int height) {
  if (m_bridge.openGifScreenShot) {
    m_bridge.openGifScreenShot(QRect(x, y, width, height));
  }
}
void PixPinScriptApi::gifShotPause() {
  if (m_bridge.gifShotPause) { m_bridge.gifShotPause(); }
}
void PixPinScriptApi::openStitching() {
  if (m_bridge.openStitching) { m_bridge.openStitching(); }
}
void PixPinScriptApi::translateClipboard() {
  if (m_bridge.translateClipboard) { m_bridge.translateClipboard(); }
}
void PixPinScriptApi::openConfigurationWindow() {
  if (m_bridge.openConfigurationWindow) { m_bridge.openConfigurationWindow(); }
}
void PixPinScriptApi::disableShortcuts(bool checked) {
  if (m_bridge.setDisableShortcuts) { m_bridge.setDisableShortcuts(checked); }
}
bool PixPinScriptApi::isDisableShortcuts() const {
  return m_bridge.isDisableShortcuts ? m_bridge.isDisableShortcuts() : false;
}
void PixPinScriptApi::log(const QString& message) {
  SS_INFO() << "[script]" << message;
  if (m_bridge.logMessage) { m_bridge.logMessage(message); }
}

// ── ScriptEngine ────────────────────────────────────────────────
ScriptEngine::ScriptEngine(const ScriptHostBridge& bridge, QObject* parent)
    : QObject(parent), m_api(new PixPinScriptApi(bridge, this)) {
#ifdef PINPIX_HAVE_QML
  m_js            = std::make_unique<QJSEngine>();
  QJSValue global = m_js->globalObject();
  global.setProperty(QStringLiteral("pixpin"), m_js->newQObject(m_api));

  QJSValue shotAction = m_js->newObject();
  shotAction.setProperty(QStringLiteral("Edit"), int(PixPinScriptApi::Edit));
  shotAction.setProperty(QStringLiteral("Copy"), int(PixPinScriptApi::Copy));
  shotAction.setProperty(QStringLiteral("Pin"), int(PixPinScriptApi::Pin));
  shotAction.setProperty(QStringLiteral("LongShot"),
                         int(PixPinScriptApi::LongShot));
  shotAction.setProperty(QStringLiteral("GifShot"),
                         int(PixPinScriptApi::GifShot));
  shotAction.setProperty(QStringLiteral("CopyOcrText"),
                         int(PixPinScriptApi::CopyOcrText));
  shotAction.setProperty(QStringLiteral("Save"), int(PixPinScriptApi::Save));
  shotAction.setProperty(QStringLiteral("QuickSave"),
                         int(PixPinScriptApi::QuickSave));
  shotAction.setProperty(QStringLiteral("Translate"),
                         int(PixPinScriptApi::Translate));
  shotAction.setProperty(QStringLiteral("Close"), int(PixPinScriptApi::Close));
  shotAction.setProperty(QStringLiteral("OcrTable"),
                         int(PixPinScriptApi::OcrTable));
  shotAction.setProperty(QStringLiteral("LatexRecognition"),
                         int(PixPinScriptApi::LatexRecognition));
  shotAction.setProperty(QStringLiteral("WinRoi"),
                         int(PixPinScriptApi::WinRoi));
  shotAction.setProperty(QStringLiteral("Print"), int(PixPinScriptApi::Print));
  shotAction.setProperty(QStringLiteral("CopyQRCodeText"),
                         int(PixPinScriptApi::CopyQRCodeText));
  shotAction.setProperty(QStringLiteral("AirDrop"),
                         int(PixPinScriptApi::AirDrop));
  shotAction.setProperty(QStringLiteral("NoAction"),
                         int(PixPinScriptApi::NoAction));
  shotAction.setProperty(QStringLiteral("ImageEdit"),
                         int(PixPinScriptApi::ImageEdit));
  shotAction.setProperty(QStringLiteral("OcrDocument"),
                         int(PixPinScriptApi::OcrDocument));
  shotAction.setProperty(QStringLiteral("StitchImages"),
                         int(PixPinScriptApi::StitchImages));
  global.setProperty(QStringLiteral("ShotAction"), shotAction);

  QJSValue pixConst = m_js->newObject();
  pixConst.setProperty(QStringLiteral("SpRectScreenUnderMouse"),
                       int(PixPinScriptApi::SpRectScreenUnderMouse));
  pixConst.setProperty(QStringLiteral("SpRectAllScreen"),
                       int(PixPinScriptApi::SpRectAllScreen));
  pixConst.setProperty(QStringLiteral("SpRectWindowUnderMouse"),
                       int(PixPinScriptApi::SpRectWindowUnderMouse));
  pixConst.setProperty(QStringLiteral("SpRectLastShotRect"),
                       int(PixPinScriptApi::SpRectLastShotRect));
  pixConst.setProperty(QStringLiteral("SpRectActiveWindow"),
                       int(PixPinScriptApi::SpRectActiveWindow));
  global.setProperty(QStringLiteral("PixConst"), pixConst);
  global.setProperty(QStringLiteral("SpecialRectType"), pixConst);
#endif
}

ScriptEngine::~ScriptEngine() = default;

bool ScriptEngine::isAvailable() {
#ifdef PINPIX_HAVE_QML
  return true;
#else
  return false;
#endif
}

ScriptEngine::EvalResult ScriptEngine::evaluate(const QString& code,
                                                const QString& fileName) {
  EvalResult res;
#ifdef PINPIX_HAVE_QML
  if (!m_js) {
    res.error = i18n::tr("Script engine not initialized");
    return res;
  }
  const QJSValue val = m_js->evaluate(code, fileName);
  if (val.isError()) {
    res.ok        = false;
    res.error     = val.toString();
    res.errorLine = val.property(QStringLiteral("lineNumber")).toInt();
    return res;
  }
  res.ok = true;
  if (!val.isUndefined() && !val.isNull()) { res.value = val.toString(); }
#else
  Q_UNUSED(code)
  Q_UNUSED(fileName)
  res.error = i18n::tr("Qt6::Qml script engine is not enabled in this build");
#endif
  return res;
}

ScriptEngine::EvalResult ScriptEngine::evaluateFile(const QString& path) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
    EvalResult res;
    res.error
        = i18n::tr("Failed to read script file: %1").arg(file.errorString());
    return res;
  }
  return evaluate(QString::fromUtf8(file.readAll()), path);
}

}  // namespace pinpix
