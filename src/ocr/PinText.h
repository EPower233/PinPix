#pragma once

#include <QBitArray>
#include <QObject>
#include <QRectF>
#include <QString>
#include <QVector>

#include <optional>

class QFutureWatcherBase;
class QImage;
class QPainter;

namespace pinpix {

/// Selectable text in a pin. Selections and word boxes use source physical
/// pixels, independent of window position, DPR, and zoom.
class PinText final : public QObject {
  Q_OBJECT

public:
  explicit PinText(QObject* parent = nullptr);
  ~PinText() override;

  void recognize(const QImage& image);
  /// Import existing Tesseract TSV directly; coordinates are interpreted
  /// against imageSize.
  bool setTsv(const QByteArray& tsv, const QSize& imageSize);
  bool ready() const { return !m_words.isEmpty(); }

  void    begin(const QPointF& point);
  void    extend(const QPointF& point);
  void    clearSelection();
  QString selectedText() const;
  QString allText() const;
  void    paint(QPainter& p, const QRect& target) const;

signals:
  void changed();
  void failed(const QString& error);

private:
  struct Word {
    QString text;
    QRectF  box;
    int     line;
  };

  void    reset(const QSize& imageSize);
  bool    load(const QByteArray& tsv, const QSize& ocrSize);
  QString text(bool selectedOnly) const;

  QFutureWatcherBase*    m_job = nullptr;
  QSize                  m_imageSize;
  QVector<Word>          m_words;
  std::optional<QPointF> m_anchor;
  QBitArray              m_selected;
};

}  // namespace pinpix
