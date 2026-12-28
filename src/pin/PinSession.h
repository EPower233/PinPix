#pragma once

#include <QVector>
#include "pin/PinState.h"

namespace pinpix {

// Invoked only when user opts to restore pins; construction and empty-session
// queries do not create directories.
class PinSession {
public:
  explicit PinSession(const QString& storageRoot = {});
  // Validates state, project, and total group size only without encoding images
  // or touching disk. Empty array clears session.
  static bool fits(const QVector<PinState>& pins, QString* error = nullptr);
  bool        save(const QVector<PinState>& pins, QString* error = nullptr);
  QVector<PinState> load(QString* error = nullptr) const;
  bool              clear(QString* error = nullptr);

private:
  QString m_root;
};

}  // namespace pinpix
