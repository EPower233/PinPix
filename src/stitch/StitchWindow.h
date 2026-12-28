// Freeform image collage/stitching tool with vertical, horizontal, and freeform
// layouts and draft recovery.
#pragma once

#include <QColor>
#include <QImage>
#include <QPointF>
#include <QPointer>
#include <QRectF>
#include <QSize>
#include <QString>
#include <QVector>
#include <QWidget>

#include <functional>

class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QListWidget;
class QSpinBox;

namespace pinpix {

enum class StitchMode {
  Vertical,
  Horizontal,
  Freeform,
};

enum class StitchAlign {
  Start,
  Center,
  End,
};

struct StitchItem {
  QString id;
  QString label;
  QImage  image;
  QPointF pos{0, 0};          ///< Canvas position in Freeform mode.
  double  scale       = 1.0;  ///< 0.1 .. 4.0
  double  rotationDeg = 0.0;
  int     zOrder      = 0;

  QSizeF transformedSize() const;
  QRectF boundingRect() const;
};

class StitchDocument {
public:
  StitchMode  mode    = StitchMode::Vertical;
  StitchAlign align   = StitchAlign::Center;
  int         spacing = 12;
  int         padding = 16;
  QColor background   = Qt::white;  ///< alpha == 0 for transparent background.
  QSize  freeformCanvasSize;  ///< Auto-computed from item bounds when empty.
  QVector<StitchItem> items;

  int  addImage(const QImage& img, const QString& label = {});
  bool removeAt(int index);
  bool moveOrder(int from, int to);
  bool bringForward(int index);
  bool sendBackward(int index);

  /// Computes item rectangles for the active mode (including alignment,
  /// spacing, and padding).
  QVector<QRectF> computeLayout(QSize* canvasSizeOut = nullptr) const;
  /// Renders the final stitched image.
  QImage render() const;

  // Draft persistence and crash recovery.
  static QString defaultDraftDir();
  static bool    hasDraft(const QString& draftDir = {});
  bool saveDraft(const QString& draftDir = {}, QString* error = nullptr) const;
  static bool loadDraft(StitchDocument* out,
                        const QString&  draftDir = {},
                        QString*        error    = nullptr);
  static void clearDraft(const QString& draftDir = {});
};

class StitchCanvasWidget;

class StitchWindow : public QWidget {
  Q_OBJECT

public:
  using ImagesSupplier = std::function<QVector<QPair<QString, QImage>>()>;

  explicit StitchWindow(QWidget* parent = nullptr);

  void setPinsSupplier(ImagesSupplier supplier) {
    m_pinsSupplier = std::move(supplier);
  }
  void setHistorySupplier(ImagesSupplier supplier) {
    m_historySupplier = std::move(supplier);
  }

  void addImage(const QImage& image, const QString& label = {});
  const StitchDocument& document() const { return m_doc; }

signals:
  void copyRequested(const QImage& image);
  void saveRequested(const QImage& image);
  void pinRequested(const QImage& image);
  void editRequested(const QImage& image);

protected:
  void dragEnterEvent(QDragEnterEvent* event) override;
  void dropEvent(QDropEvent* event) override;
  void closeEvent(QCloseEvent* event) override;

private:
  void buildUi();
  void refreshAll(bool persistDraft = true);
  void syncControlsFromSelection();
  void importFiles();
  void importClipboard();
  void importFromSupplier(const ImagesSupplier& supplier,
                          const QString&        emptyMsg);

  StitchDocument m_doc;
  int            m_selected         = -1;
  bool           m_updatingControls = false;
  ImagesSupplier m_pinsSupplier;
  ImagesSupplier m_historySupplier;

  StitchCanvasWidget* m_canvas      = nullptr;
  QListWidget*        m_itemList    = nullptr;
  QComboBox*          m_modeCombo   = nullptr;
  QComboBox*          m_alignCombo  = nullptr;
  QSpinBox*           m_spacingSpin = nullptr;
  QSpinBox*           m_paddingSpin = nullptr;
  QDoubleSpinBox*     m_scaleSpin   = nullptr;
  QDoubleSpinBox*     m_rotateSpin  = nullptr;
  QLabel*             m_infoLabel   = nullptr;
};

}  // namespace pinpix
