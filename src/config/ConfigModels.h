// Domain-grouped configuration snapshots returned by Settings.
// Keeps high-level modules decoupled from flat QSettings keys.
#pragma once

#include "core/Types.h"

#include <QPoint>
#include <QString>
#include <QStringList>

namespace pinpix {

struct CaptureConfig {
  bool         copyAfterCapture       = true;
  bool         autoSaveAfterCapture   = false;
  bool         openEditorAfterCapture = false;
  bool         keepShadowMargin       = true;
  bool         allScreens             = false;
  bool         includeCursor          = false;
  bool         showAlignmentGuides    = false;
  bool         showRuleOfThirds       = false;
  int          delaySeconds           = 0;
  int          detectionMode          = 2;
  int          detectionMargin        = 0;
  bool         accessibleDetection    = false;
  QString      saveDir;
  QString      filenameTemplate;
  QString      colorFormatTemplate;
  CaptureStyle defaultStyle;
  int          exportQuality       = 92;
  bool         historyEnabled      = true;
  int          historyMaxCount     = 30;
  int          historyMaxMiB       = 256;
  bool         selectionHistoryOn  = true;
  int          selectionHistoryMax = 20;
};

struct PinConfig {
  int     zoomStep        = 10;
  int     zoomAnchor      = 0;
  int     defaultOpacity  = 100;
  bool    border          = true;
  bool    autoOcr         = false;
  int     historyMaxCount = 20;
  QString historySortOrder;
  QString placementPolicy;
  QString duplicatePolicy;
  bool    restoreSession = false;
  QString leftDblClickAction;
  QString middleClickAction;
  QString wheelAction;
  QString ctrlWheelAction;
};

struct RecordConfig {
  QString format;
  bool    lossless         = true;
  int     fps              = 15;
  int     countdownSeconds = 0;
  bool    quickAutoMp4     = false;
  bool    systemAudio      = false;
  bool    microphone       = false;
  QString systemSource;
  QString micSource;
  int     systemVolume  = 100;
  int     micVolume     = 100;
  bool    inputHud      = false;
  bool    webcamEnabled = false;
  QString webcamDevice;
  int     webcamCorner = 3;
};

struct AiConfig {
  QString ocrEngine;
  QString bgRemovalEngine;
  QString inpaintEngine;
  QString formulaEngine;
  QString formulaModelDir;
  QString formulaCliCommand;
  QString formulaVlmEndpoint;
  QString formulaVlmModel;
  QString formulaVlmApiKey;
};

struct UiConfig {
  QString language;
  QString themeMode;
  QString fontFamily;
  int     fontSize         = 0;
  double  toolbarIconScale = 1.0;
  bool    trayPersistent   = true;
  bool    floatingBall     = false;
  QPoint  floatingBallPos;
  QString trayLeftClickAction;
  QString trayDoubleClickAction;
  QString trayMiddleClickAction;
};

}  // namespace pinpix
