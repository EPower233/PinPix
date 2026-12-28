// JavaScript custom action and preset script engine.
// Exposes the pixpin, ShotAction, and PixConst / SpecialRectType APIs with 13
// built-in presets.
#pragma once

#include <QObject>
#include <QRect>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVariantMap>
#include <QVector>

#include <functional>
#include <memory>

class QJSEngine;

namespace pinpix {

/// Single script action entry (built-in preset or user-defined script).
struct ScriptActionItem {
  QString id;
  QString title;
  QString shortcut;
  QString script;
  bool    showOnTray = false;
  bool    enabled    = true;
  bool    builtin    = false;
};

/// Persistent store for the 13 built-in preset actions and user custom scripts.
class ScriptActionStore {
public:
  static QVector<ScriptActionItem> builtinPresets();
  static QVector<ScriptActionItem> loadAll();
  static void saveCustom(const QVector<ScriptActionItem>& items);
  static void upsert(const ScriptActionItem& item);
  static void removeById(const QString& id);
  static void resetAll();
};

/// Host bridge mapping JS script calls to Application actions.
struct ScriptHostBridge {
  std::function<void(int shotAction)>                  screenShot;
  std::function<void(int delaySec, const QRect& rect)> delayScreenShot;
  std::function<
      void(const QRect& rect, int shotAction, const QString& savePath)>
                                                directScreenShot;
  std::function<QRect(int specialRectType)>     getSpecialRect;
  std::function<void()>                         openCustomScreenShot;
  std::function<void()>                         pinFromClipboard;
  std::function<void(const QStringList& files)> pinFromFiles;
  std::function<void()>                         restoreLastClosedPin;
  std::function<void()>                         closeAllPins;
  std::function<void()>                         hideOrShowAllPins;
  std::function<void()>                         hideOrShowPinsExceptSelected;
  std::function<bool()>                         isAllPinHidden;
  std::function<void(const QString& groupName)> switchPinGroup;
  std::function<void()>                         toggleMousePenetration;
  std::function<void(bool disabled)>            setDisableShortcuts;
  std::function<bool()>                         isDisableShortcuts;
  std::function<void()>                         openConfigurationWindow;
  std::function<void()>                         openStitching;
  std::function<void(const QRect& rect)>        openLongScreenShot;
  std::function<void(const QRect& rect)>        openGifScreenShot;
  std::function<void()>                         gifShotPause;
  std::function<void()>                         translateClipboard;
  std::function<int(const QString& dirPath)>    saveAllPinImagesTo;
  std::function<void(const QString& message)>   logMessage;
};

/// Global `pixpin` object exposed to QJSEngine.
class PixPinScriptApi : public QObject {
  Q_OBJECT

public:
  explicit PixPinScriptApi(const ScriptHostBridge& bridge,
                           QObject*                parent = nullptr);

  // ShotAction enum values (0..19)
  enum ShotActionEnum {
    Edit             = 0,
    Copy             = 1,
    Pin              = 2,
    LongShot         = 3,
    GifShot          = 4,
    CopyOcrText      = 5,
    Save             = 6,
    QuickSave        = 7,
    Translate        = 8,
    Close            = 9,
    OcrTable         = 10,
    LatexRecognition = 11,
    WinRoi           = 12,
    Print            = 13,
    CopyQRCodeText   = 14,
    AirDrop          = 15,
    NoAction         = 16,
    ImageEdit        = 17,
    OcrDocument      = 18,
    StitchImages     = 19,
  };
  Q_ENUM(ShotActionEnum)

  enum SpecialRectType {
    SpRectScreenUnderMouse = 0,
    SpRectAllScreen        = 1,
    SpRectWindowUnderMouse = 2,
    SpRectLastShotRect     = 3,
    SpRectActiveWindow     = 4,
  };
  Q_ENUM(SpecialRectType)

  // Capture and annotation
  Q_INVOKABLE void screenShot(int afterSelectShotArea = Edit);
  Q_INVOKABLE void screenShotAndEdit();
  Q_INVOKABLE void screenShotAndCopy();
  Q_INVOKABLE void screenShotAndPin();
  Q_INVOKABLE void screenShotAndCopyOcr();
  Q_INVOKABLE void openCustomScreenShot();
  Q_INVOKABLE void delayScreenShot(int  delaySeconds,
                                   bool hasPos  = false,
                                   int  posX    = 0,
                                   int  posY    = 0,
                                   bool hasSize = false,
                                   int  width   = 0,
                                   int  height  = 0);
  Q_INVOKABLE void delayScreenShotWithTips(int                delaySeconds,
                                           const QVariantMap& shotRect = {});
  Q_INVOKABLE QVariantMap genRect(int x, int y, int width, int height) const;
  Q_INVOKABLE QVariantMap genRectUnderCursor(int width, int height) const;
  Q_INVOKABLE QVariantMap getSpRect(int type) const;
  Q_INVOKABLE void        directScreenShot(const QVariantMap& shotRect,
                                           int                shotAction = Copy);
  Q_INVOKABLE void        directScreenShotAndSaveTo(const QVariantMap& shotRect,
                                                    const QString&     filePath);
  Q_INVOKABLE void directScreenShotSpRect(int type, int shotAction = Copy);

  // Pins
  Q_INVOKABLE void pinFromClipBoard();
  Q_INVOKABLE void
  pinFromCilpBoard();  // Legacy spelling alias for script compatibility.
  Q_INVOKABLE void pinSelectedFile();
  Q_INVOKABLE void pinFromFiles(const QStringList& files);
  Q_INVOKABLE void restoreLastClosedPin();
  Q_INVOKABLE void closeAllPin();
  Q_INVOKABLE void
  destoryAllPin();  // Legacy spelling alias for script compatibility.
  Q_INVOKABLE void hideOrShowAllPin();
  Q_INVOKABLE void hideOrShowPinsExceptSelected();
  Q_INVOKABLE bool isAllPinHide() const;
  Q_INVOKABLE void switchPinGroup(const QString& groupName = {});
  Q_INVOKABLE void trigMousePenetration();
  Q_INVOKABLE int  saveAllPinImageTo(const QString& dirPath);

  // Long screenshot, recording, stitching, and system actions
  Q_INVOKABLE void openLongScreenShot(int x      = 0,
                                      int y      = 0,
                                      int width  = 0,
                                      int height = 0);
  Q_INVOKABLE void openGifScreenShot(int x      = 0,
                                     int y      = 0,
                                     int width  = 0,
                                     int height = 0);
  Q_INVOKABLE void gifShotPause();
  Q_INVOKABLE void openStitching();
  Q_INVOKABLE void translateClipboard();
  Q_INVOKABLE void openConfigurationWindow();
  Q_INVOKABLE void disableShortcuts(bool checked);
  Q_INVOKABLE bool isDisableShortcuts() const;
  Q_INVOKABLE void log(const QString& message);

private:
  static QRect     rectFromVariant(const QVariantMap& map);
  ScriptHostBridge m_bridge;
};

class ScriptEngine : public QObject {
  Q_OBJECT

public:
  struct EvalResult {
    bool    ok = false;
    QString value;
    QString error;
    int     errorLine = -1;
  };

  explicit ScriptEngine(const ScriptHostBridge& bridge,
                        QObject*                parent = nullptr);
  ~ScriptEngine() override;

  static bool isAvailable();
  EvalResult  evaluate(const QString& code,
                       const QString& fileName = QStringLiteral("script.js"));
  EvalResult  evaluateFile(const QString& path);

private:
  PixPinScriptApi* m_api = nullptr;
#ifdef PINPIX_HAVE_QML
  std::unique_ptr<QJSEngine> m_js;
#endif
};

}  // namespace pinpix
