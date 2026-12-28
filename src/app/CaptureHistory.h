#pragma once

#include "editor/LayeredImage.h"

#include <QDateTime>
#include <QImage>
#include <QList>
#include <QObject>

#include <memory>

namespace pinpix {

// Stores only current-session captures and layers without writing temp files or
// config.
class CaptureHistory final : public QObject {
  Q_OBJECT

public:
  explicit CaptureHistory(QObject* parent = nullptr);
  CaptureHistory(QObject* parent, qsizetype byteLimit);
  ~CaptureHistory() override;

  void add(const QImage& image);
  void addLayered(const LayeredImage& content, const QImage& preview);
  void showBrowser();

  /// Dynamically update capture history toggle, count limit, and byte limit
  /// (S23)
  void      setLimits(bool enabled, int maxCount, qsizetype maxBytes);
  void      clear();
  bool      isEnabled() const { return m_enabled; }
  int       maxCount() const { return m_maxCount; }
  qsizetype byteLimit() const { return m_byteLimit; }
  int       count() const { return m_entries.size(); }
  QImage    imageAt(int index) const;

signals:
  void pinRequested(const QImage& image);
  void editRequested(const QImage& image);
  void pinLayersRequested(const LayeredImage& content);
  void editLayersRequested(const LayeredImage& content);
  void copyRequested(const QImage& image);
  void saveRequested(const QImage& image);

private:
  struct Entry {
    LayeredImage editable;  // Only layered or transformed captures need to
                            // retain documents.
    QImage pixels;  // Plain capture or composited preview; the latter can be
                    // dropped under memory pressure.
    qsizetype bytes = 0;
    QDateTime time  = QDateTime::currentDateTime();

    bool  layered() const { return !editable.isNull(); }
    QSize size() const {
      return layered() ? editable.displaySize() : pixels.size();
    }
    qsizetype releasePreview();
  };
  class Browser;
  void insert(Entry entry, const QImage& preview);
  void removeAt(int row);

  static constexpr int       kMaxCount     = 30;
  static constexpr qsizetype kMaxBytes     = 256 * 1024 * 1024;
  static constexpr qsizetype kHardMaxBytes = 2048LL * 1024 * 1024;
  bool                       m_enabled     = true;
  int                        m_maxCount    = kMaxCount;
  qsizetype                  m_byteLimit;
  qsizetype                  m_bytes = 0;
  QList<Entry>               m_entries;  // Newest first
  std::unique_ptr<Browser>   m_browser;
};

}  // namespace pinpix
