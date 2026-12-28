// Custom capture presets: fixed size/position/delay/action management and
// custom capture dialog (S04 / S05 / S06)
#pragma once

#include <QPoint>
#include <QSize>
#include <QString>
#include <QVector>

namespace pinpix {

struct CapturePreset {
  QString name;
  bool    usePosition = false;
  QPoint  position{0, 0};
  QSize   size{800, 600};
  int     delaySeconds = 0;
  bool    lockSizeDrag
      = false;  ///< Move freely within the overlay while keeping size locked
  QString action = QStringLiteral("edit");  ///< edit|copy|pin|save|quickSave

  bool isValid() const {
    return !name.trimmed().isEmpty() && size.width() >= 16
           && size.height() >= 16;
  }
  bool operator==(const CapturePreset&) const = default;
};

class CapturePresetStore {
public:
  static QVector<CapturePreset> builtInPresets();
  static QVector<CapturePreset> load();
  static void                   save(const QVector<CapturePreset>& presets);
  static void                   upsert(const CapturePreset& preset);
  static bool                   remove(const QString& name);
  static CapturePreset findByName(const QString& name, bool* found = nullptr);
};

}  // namespace pinpix
