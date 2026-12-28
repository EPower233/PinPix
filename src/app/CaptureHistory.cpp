#include "app/CaptureHistory.h"

#include "i18n/I18n.h"
#include "ui/Theme.h"

#include <QComboBox>
#include <QDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QLocale>
#include <QMessageBox>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QShortcut>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include <cstring>
#include <utility>

namespace pinpix {
namespace {

QIcon thumbnailIcon(const QImage& image, const QSize& iconSize) {
  if (image.isNull()) { return {}; }
  QImage thumbnail = image.scaled(iconSize * 2,
                                  Qt::KeepAspectRatio,
                                  Qt::SmoothTransformation);
  thumbnail.setDevicePixelRatio(2);
  return QIcon(QPixmap::fromImage(thumbnail));
}

// Entries with evicted preview caches may contain heavy blur; composite lazily
// when the list actually requests the icon, then keep only the thumbnail so
// scrolling or repainting does not recompute it.
class DeferredThumbnail final : public QListWidgetItem {
public:
  DeferredThumbnail(const QString&      text,
                    const LayeredImage& source,
                    const QSize&        iconSize)
      : QListWidgetItem(text), m_source(source), m_iconSize(iconSize) {}

  QVariant data(int role) const override {
    if (role != Qt::DecorationRole) { return QListWidgetItem::data(role); }
    if (!m_source.isNull()) {
      m_icon   = thumbnailIcon(m_source.render(), m_iconSize);
      m_source = {};
    }
    return m_icon;
  }

private:
  mutable LayeredImage m_source;
  QSize                m_iconSize;
  mutable QIcon        m_icon;
};

// Preview and export share the same pixel layout; allocate the full canvas only
// when executing an operation.
struct Composition {
  struct Frame {
    QImage       preview;
    LayeredImage deferred;  // Under tight budget, only preview thumbnails and
                            // composite one-by-one on export.

    QSize size() const {
      return deferred.isNull() ? preview.size() : deferred.displaySize();
    }
    QImage output() const {
      return deferred.isNull() ? preview : deferred.render();
    }
  };
  QList<Frame> images;
  bool         vertical = true;
  QSize        size{0, 0};
  QString      error;

  void measure(qsizetype byteLimit) {
    if (images.size() == 1) {
      // Single ultra-tall captures (>32767px) can be copied/exported directly
      // without QPainter redraw, bypassing the 32767 dimension limit.
      size = images.first().size();
      return;
    }
    // Multi-image stitching uses a QPainter raster canvas, constrained by the
    // 32767 coordinate limit.
    constexpr int maxSide = 32767;
    qint64        width = 0, height = 0;
    for (const Frame& frame : images) {
      const QSize pixels = frame.size();
      width              = vertical ? qMax<qint64>(width, pixels.width())
                                    : width + pixels.width();
      height             = vertical ? height + pixels.height()
                                    : qMax<qint64>(height, pixels.height());
    }
    if (width > maxSide || height > maxSide) {
      error = i18n::tr(
                  "Collage edge cannot exceed %1 px. Please select fewer "
                  "images or switch orientation.")
                  .arg(maxSide);
    } else if (width * height * 4 > byteLimit) {
      error = i18n::tr(
                  "Collage exceeds %1. Please select fewer images or switch "
                  "orientation.")
                  .arg(QLocale().formattedDataSize(byteLimit));
    } else {
      size = QSize(int(width), int(height));
    }
  }

  bool draw(QPainter& painter, bool fullResolution = false) const {
    QPoint origin;
    for (const Frame& frame : images) {
      const QImage image = fullResolution ? frame.output() : frame.preview;
      const QSize  size  = frame.size();
      if (image.isNull() || (fullResolution && image.size() != size)) {
        return false;
      }
      // During preview, downsample if any dimension exceeds 16384px before
      // passing to QPainter to avoid hitting coordinate limits
      if (!fullResolution
          && (image.width() > 16384 || image.height() > 16384)) {
        const QImage thumb = image.scaled(qMin(image.width(), 2048),
                                          qMin(image.height(), 2048),
                                          Qt::KeepAspectRatio,
                                          Qt::SmoothTransformation);
        painter.drawImage(QRect(origin, size), thumb, thumb.rect());
      } else {
        // Use raw pixels so high-DPI captures are not scaled down by logical
        // size.
        painter.drawImage(QRect(origin, size), image, image.rect());
      }
      origin += vertical ? QPoint(0, size.height()) : QPoint(size.width(), 0);
    }
    return true;
  }

  QImage render() const {
    if (images.isEmpty() || size.isEmpty()) { return {}; }
    if (images.size() == 1) { return images.first().output(); }
    QImage canvas(size, QImage::Format_ARGB32);
    if (canvas.isNull()) { return {}; }
    canvas.fill(Qt::transparent);
    QPainter painter(&canvas);
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    const bool complete = draw(painter, true);
    painter.end();
    return complete ? canvas : QImage();
  }
};

class Preview final : public QWidget {
public:
  explicit Preview(QWidget* parent) : QWidget(parent) {
    setMinimumSize(160, 160);
    setAccessibleName(i18n::tr("Screenshot Preview"));
  }

  void setComposition(Composition composition) {
    m_composition = std::move(composition);
    update();
  }

  const Composition& composition() const { return m_composition; }

protected:
  void paintEvent(QPaintEvent*) override {
    QPainter painter(this);
    painter.fillRect(rect(), palette().base());
    if (m_composition.size.isEmpty()) {
      painter.setPen(palette().color(QPalette::Text));
      painter.drawText(rect().adjusted(10, 10, -10, -10),
                       Qt::AlignCenter | Qt::TextWordWrap,
                       m_composition.error.isEmpty()
                           ? i18n::tr("No screenshots yet\nScreenshots from "
                                      "this session will appear here")
                           : m_composition.error);
      return;
    }
    // Draw shared source image directly; resizing the window avoids caching
    // multiple previews.
    const QSize area = size() - QSize(20, 20);
    const QSize natural
        = m_composition.images.size() == 1
                  && m_composition.images.first().deferred.isNull()
              ? m_composition.images.first()
                    .preview.deviceIndependentSize()
                    .toSize()
              : m_composition.size;
    const QSize fit = natural.boundedTo(area);
    QRect       target(QPoint(),
                       m_composition.size.scaled(fit, Qt::KeepAspectRatio)
                           .expandedTo(QSize(1, 1)));
    target.moveCenter(rect().center());
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.translate(target.topLeft());
    painter.scale(qreal(target.width()) / m_composition.size.width(),
                  qreal(target.height()) / m_composition.size.height());
    if (!m_composition.draw(painter)) {
      painter.resetTransform();
      painter.fillRect(rect(), palette().base());
      painter.setPen(palette().color(QPalette::Text));
      painter.drawText(rect(),
                       Qt::AlignCenter,
                       i18n::tr("Failed to generate preview"));
    }
  }

private:
  Composition m_composition;
};

}  // namespace

class CaptureHistory::Browser final : public QDialog {
public:
  explicit Browser(CaptureHistory& history) : m_history(history) {
    setObjectName(QStringLiteral("captureHistoryBrowser"));
    setWindowTitle(i18n::tr("PinPix · Screenshot History"));
    setWindowIcon(ui::appIcon());
    resize(920, 560);

    auto*         layout  = new QVBoxLayout(this);
    constexpr int padding = ui::spec::cardPadding;
    layout->setContentsMargins(padding, padding, padding, padding);
    layout->setSpacing(ui::spec::gap);
    auto* header = new QHBoxLayout;
    m_summary    = new QLabel(this);
    header->addWidget(m_summary);
    header->addStretch();
    m_clear = new QPushButton(i18n::tr("Clear History…"), this);
    m_clear->setObjectName(QStringLiteral("clearHistory"));
    m_clear->setAutoDefault(false);
    header->addWidget(m_clear);
    layout->addLayout(header);

    auto* content = new QHBoxLayout;
    content->setSpacing(ui::spec::gap);
    m_list = new QListWidget(this);
    m_list->setAccessibleName(
        i18n::tr("Screenshot list, ordered newest to oldest"));
    m_list->setIconSize(QSize(90, 60));
    m_list->setMinimumWidth(235);
    m_list->setSpacing(3);
    m_list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    content->addWidget(m_list, 1);
    m_preview = new Preview(this);
    content->addWidget(m_preview, 2);
    layout->addLayout(content, 1);

    auto* mode = new QHBoxLayout;
    mode->setSpacing(ui::spec::gap);
    m_mode = new QComboBox(this);
    m_mode->setObjectName(QStringLiteral("historyMode"));
    m_mode->setAccessibleName(i18n::tr("Single or Collage"));
    m_mode->addItems({i18n::tr("Single"),
                      i18n::tr("Vertical Stitch"),
                      i18n::tr("Horizontal Collage")});
    mode->addWidget(m_mode);
    m_hint = new QLabel(this);
    m_hint->setObjectName(QStringLiteral("historyHint"));
    m_hint->setWordWrap(true);
    mode->addWidget(m_hint, 1);
    layout->addLayout(mode);

    auto* actions = new QHBoxLayout;
    actions->setSpacing(ui::spec::gap);
    auto button = [this, actions](const QString&      name,
                                  const QIcon&        icon,
                                  const QString&      text,
                                  const QKeySequence& key) {
      auto* b = new QPushButton(icon, text, this);
      b->setObjectName(name);
      b->setAutoDefault(false);
      auto* shortcut = new QShortcut(key, this);
      shortcut->setAutoRepeat(false);
      connect(shortcut, &QShortcut::activated, b, &QPushButton::click);
      b->setToolTip(QStringLiteral("%1 (%2)").arg(
          text,
          key.toString(QKeySequence::NativeText)));
      actions->addWidget(b);
      m_actions.append(b);
      return b;
    };
    m_remove = button(QStringLiteral("deleteCapture"),
                      ui::iconDelete(),
                      i18n::tr("Delete"),
                      QKeySequence::Delete);
    actions->addStretch();
    auto* copy = button(QStringLiteral("copyCapture"),
                        ui::iconCopy(),
                        i18n::tr("Copy"),
                        QKeySequence::Copy);
    auto* save = button(QStringLiteral("saveCapture"),
                        ui::iconSaveAs(),
                        i18n::tr("Save As…"),
                        QKeySequence::Save);
    auto* edit = button(QStringLiteral("editCapture"),
                        ui::iconEdit(),
                        i18n::tr("Edit"),
                        QKeySequence(Qt::CTRL | Qt::Key_E));
    auto* pin  = button(QStringLiteral("pinCapture"),
                        ui::icon(QStringLiteral("window-pin")),
                        i18n::tr("Pin"),
                        QKeySequence(Qt::Key_Return));
    layout->addLayout(actions);

    connect(m_mode,
            &QComboBox::currentIndexChanged,
            this,
            &Browser::changeMode);
    connect(m_list, &QListWidget::currentRowChanged, this, [this] {
      if (!joining()) { updatePreview(); }
    });
    connect(m_list, &QListWidget::itemSelectionChanged, this, [this] {
      if (joining()) { updatePreview(); }
    });
    connect(m_list, &QListWidget::itemDoubleClicked, this, [this, pin] {
      if (!joining()) { pin->click(); }
    });
    connect(new QShortcut(QKeySequence(Qt::Key_Enter), this),
            &QShortcut::activated,
            pin,
            &QPushButton::click);
    connect(m_remove, &QPushButton::clicked, this, &Browser::removeSelected);
    connect(m_clear, &QPushButton::clicked, this, &Browser::confirmClear);
    connect(copy, &QPushButton::clicked, this, [this] {
      request(&CaptureHistory::copyRequested);
    });
    connect(save, &QPushButton::clicked, this, [this] {
      request(&CaptureHistory::saveRequested);
    });
    connect(edit, &QPushButton::clicked, this, [this] {
      request(&CaptureHistory::editRequested,
              &CaptureHistory::editLayersRequested);
    });
    connect(pin, &QPushButton::clicked, this, [this] {
      request(&CaptureHistory::pinRequested,
              &CaptureHistory::pinLayersRequested);
    });
    connect(this, &QDialog::finished, this, [this] {
      if (m_confirmation) { m_confirmation->reject(); }
      const QSignalBlocker block(m_list);
      m_order.clear();
      m_list->clear();
      m_preview->setComposition({});
    });
  }

  void populate() {
    const QSignalBlocker block(m_list);
    m_order.clear();
    m_list->clear();
    m_mode->setCurrentIndex(0);
    for (const Entry& entry : std::as_const(m_history.m_entries)) {
      insertThumbnail(m_list->count(), entry);
    }
    refresh(0);
    m_list->setFocus();
  }

  void added(const QImage& preview) {
    // Global shortcut captures may still arrive while user confirms clear;
    // prevent stale confirmation from deleting new entries.
    if (m_confirmation) { m_confirmation->reject(); }
    const QSignalBlocker block(m_list);
    insertThumbnail(0, m_history.m_entries.constFirst(), preview);
    while (m_list->count() > m_history.m_entries.size()) {
      m_order.removeOne(m_list->item(m_list->count() - 1));
      delete m_list->takeItem(m_list->count() - 1);
    }
    refresh(0);
  }

private:
  void insertThumbnail(int           row,
                       const Entry&  entry,
                       const QImage& preview = {}) {
    // Generate thumbnails only when the browser is open; reuse existing
    // composited results when available.
    QString text
        = QStringLiteral("%1\n%2 × %3")
              .arg(entry.time.toString(QStringLiteral("MM-dd  HH:mm:ss")))
              .arg(entry.size().width())
              .arg(entry.size().height());
    if (entry.layered()) {
      text += entry.editable.layers.count()
                  ? i18n::tr("\nEditable · %1 layers")
                        .arg(entry.editable.layers.count())
                  : i18n::tr("\nEditable");
    }
    QListWidgetItem* item;
    if (entry.pixels.isNull() && preview.size() != entry.size()) {
      item = new DeferredThumbnail(text, entry.editable, m_list->iconSize());
    } else {
      const QImage& image = entry.pixels.isNull() ? preview : entry.pixels;
      item
          = new QListWidgetItem(thumbnailIcon(image, m_list->iconSize()), text);
    }
    const int lines = entry.layered() ? 3 : 2;
    item->setSizeHint(QSize(220, qMax(68, fontMetrics().height() * lines + 8)));
    item->setData(Qt::UserRole, item->text());
    m_list->insertItem(row, item);
  }

  void refresh(int row) {
    m_summary->setText(
        i18n::tr("%1 images · %2  In-memory only; cleared on exit")
            .arg(m_list->count())
            .arg(QLocale().formattedDataSize(m_history.m_bytes)));
    m_summary->setToolTip(
        i18n::tr("Keeps up to %1 most recent items; total limit for images, "
                 "layers, and previews is %2.")
            .arg(m_history.m_maxCount)
            .arg(QLocale().formattedDataSize(m_history.m_byteLimit)));
    // Adding a new capture may also evict preview caches of existing entries.
    for (int i = 0; i < m_list->count(); ++i) {
      const auto& entry = m_history.m_entries.at(i);
      m_list->item(i)->setToolTip(QStringLiteral("%1 · %2").arg(
          entry.time.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")),
          QLocale().formattedDataSize(entry.bytes)));
    }
    m_clear->setEnabled(m_list->count() > 0);
    m_mode->setEnabled(m_list->count() >= 2 || joining());
    if (!joining()) { m_list->setCurrentRow(qMin(row, m_list->count() - 1)); }
    updatePreview();
  }

  bool joining() const { return m_mode->currentIndex() != 0; }

  void changeMode() {
    const QSignalBlocker block(m_list);
    const auto           mode = joining() ? QAbstractItemView::MultiSelection
                                          : QAbstractItemView::SingleSelection;
    if (mode != m_list->selectionMode()) {
      // Preserve order when toggling stitch direction; user picks the first
      // image when entering stitch mode.
      m_list->clearSelection();
      m_list->setSelectionMode(mode);
      m_order.clear();
      if (!joining() && m_list->count()) {
        m_list->setCurrentRow(qMax(0, m_list->currentRow()),
                              QItemSelectionModel::ClearAndSelect);
      }
    }
    m_mode->setEnabled(m_list->count() >= 2 || joining());
    updatePreview();
    m_list->setFocus();
  }

  Composition::Frame frame(int row) const {
    const Entry& entry = m_history.m_entries.at(row);
    if (!entry.pixels.isNull()) { return {entry.pixels, {}}; }
    const QIcon icon = m_list->item(row)->icon();
    return {icon.pixmap(m_list->iconSize() * 2).toImage(), entry.editable};
  }

  void updatePreview() {
    const QSignalBlocker block(m_list);
    Composition          composition;
    if (joining()) {
      m_order.removeIf(
          [](const QListWidgetItem* item) { return !item->isSelected(); });
      for (auto* item : m_list->selectedItems()) {
        if (!m_order.contains(item)) { m_order.append(item); }
      }
      for (auto* item : std::as_const(m_order)) {
        composition.images.append(frame(m_list->row(item)));
      }
      composition.vertical = m_mode->currentIndex() == 1;
      if (composition.images.isEmpty()) {
        composition.error
            = i18n::tr("Select at least two screenshots in order");
      } else {
        composition.measure(m_history.m_byteLimit);
      }
      QString hint = i18n::tr(
                         "%1 selected · Click to select in order, click again "
                         "to deselect · Stitching merges layers")
                         .arg(m_order.size());
      if (m_order.size() >= 2 && !composition.size.isEmpty()) {
        hint += QStringLiteral(" · %1 × %2")
                    .arg(composition.size.width())
                    .arg(composition.size.height());
      }
      m_hint->setText(hint);
    } else {
      const int row = m_list->currentRow();
      if (row >= 0 && row < m_history.m_entries.size()) {
        composition.images.append(frame(row));
        composition.size = composition.images.first().size();
      }
      const bool layered = !composition.images.isEmpty()
                           && m_history.m_entries.at(row).layered();
      m_hint->setText(layered
                          ? i18n::tr("Edit and Pin preserve layers; Copy and "
                                     "Save As flatten to composite image")
                          : i18n::tr("Double-click a screenshot to pin; switch "
                                     "to Stitch for multi-select"));
    }
    for (int row = 0; row < m_list->count(); ++row) {
      auto*      item  = m_list->item(row);
      QString    text  = item->data(Qt::UserRole).toString();
      const auto index = m_order.indexOf(item);
      if (index >= 0) {
        text.insert(text.indexOf(QLatin1Char('\n')) + 1,
                    QStringLiteral("[%1]  ").arg(index + 1));
      }
      item->setText(text);
    }
    const bool valid
        = !composition.size.isEmpty() && (!joining() || m_order.size() >= 2);
    for (auto* action : std::as_const(m_actions)) { action->setEnabled(valid); }
    m_remove->setEnabled(valid && !joining());
    m_preview->setComposition(std::move(composition));
  }

  void request(void (CaptureHistory::*signal)(const QImage&),
               void (CaptureHistory::*layerSignal)(const LayeredImage&)
               = nullptr) {
    // Receivers may open dialogs or trigger new captures; do not hold list
    // element references across signals.
    if (layerSignal && !joining()) {
      const int row = m_list->currentRow();
      if (row < 0 || row >= m_history.m_entries.size()) { return; }
      const LayeredImage content = m_history.m_entries.at(row).editable;
      if (!content.isNull()) {
        accept();
        emit(m_history.*layerSignal)(content);
        return;
      }
    }
    const QImage image = m_preview->composition().render();
    if (image.isNull()) {
      m_hint->setText(
          i18n::tr("Failed to composite image. Please free up memory or select "
                   "fewer images."));
      return;
    }
    if (layerSignal) { accept(); }
    emit(m_history.*signal)(image);
  }

  void removeSelected() {
    const int row = m_list->currentRow();
    if (row < 0) { return; }
    const QSignalBlocker block(m_list);
    m_history.removeAt(row);
    delete m_list->takeItem(row);
    refresh(row);
    m_list->setFocus();
  }

  void confirmClear() {
    auto* box = new QMessageBox(
        QMessageBox::Question,
        i18n::tr("Clear Screenshot History"),
        i18n::tr(
            "Clear screenshot history and layers for this session? The latest "
            "result, active pins, and saved files will not be affected."),
        QMessageBox::NoButton,
        this);
    m_confirmation = box;
    box->setAttribute(Qt::WA_DeleteOnClose);
    auto* clear
        = box->addButton(i18n::tr("Clear"), QMessageBox::DestructiveRole);
    auto* cancel = box->addButton(i18n::tr("Cancel"), QMessageBox::RejectRole);
    box->setDefaultButton(cancel);
    box->setEscapeButton(cancel);
    connect(box,
            &QMessageBox::buttonClicked,
            this,
            [this, clear](QAbstractButton* button) {
              if (button == clear) {
                m_history.m_entries.clear();
                m_history.m_bytes = 0;
                populate();
              }
            });
    box->open();
  }

  CaptureHistory&         m_history;
  QListWidget*            m_list;
  QComboBox*              m_mode;
  QList<QListWidgetItem*> m_order;
  QLabel*                 m_hint;
  Preview*                m_preview;
  QLabel*                 m_summary;
  QPushButton*            m_clear;
  QPushButton*            m_remove;
  QList<QPushButton*>     m_actions;
  QPointer<QMessageBox>   m_confirmation;
};

CaptureHistory::CaptureHistory(QObject* parent)
    : CaptureHistory(parent, kMaxBytes) {}

CaptureHistory::CaptureHistory(QObject* parent, qsizetype byteLimit)
    : QObject(parent),
      m_byteLimit(qBound(qsizetype(0), byteLimit, kHardMaxBytes)) {}

CaptureHistory::~CaptureHistory() = default;

void CaptureHistory::setLimits(bool enabled, int maxCount, qsizetype maxBytes) {
  m_enabled   = enabled;
  m_maxCount  = qBound(1, maxCount, 200);
  m_byteLimit = qBound(qsizetype(0), maxBytes, kHardMaxBytes);
  while (m_entries.size() > m_maxCount) { removeAt(m_entries.size() - 1); }
  while (m_bytes > m_byteLimit && !m_entries.isEmpty()) {
    removeAt(m_entries.size() - 1);
  }
  if (m_browser && m_browser->isVisible()) { m_browser->populate(); }
}

void CaptureHistory::clear() {
  m_entries.clear();
  m_bytes = 0;
  if (m_browser && m_browser->isVisible()) { m_browser->populate(); }
}

void CaptureHistory::add(const QImage& image) {
  if (!m_enabled || image.isNull() || image.sizeInBytes() > m_byteLimit) {
    return;
  }
  const qsizetype needed = image.sizeInBytes();
  // When full, evict the oldest entry first and reuse its resident buffer to
  // avoid repeated mmap/munmap page-fault jitter on 4K captures
  QImage     reused;
  const auto takeReusable = [&](Entry& victim) {
    if (reused.isNull() && !victim.pixels.isNull() && victim.pixels.isDetached()
        && victim.pixels.size() == image.size()
        && victim.pixels.format() == image.format()
        && victim.pixels.bytesPerLine() == image.bytesPerLine()) {
      reused = std::move(victim.pixels);
    }
  };
  while (m_entries.size() >= m_maxCount) {
    takeReusable(m_entries.last());
    removeAt(m_entries.size() - 1);
  }
  const qsizetype remaining = m_byteLimit - needed;
  for (int i = m_entries.size() - 1; i >= 0 && m_bytes > remaining; --i) {
    m_bytes -= m_entries[i].releasePreview();
  }
  while (m_bytes > remaining && !m_entries.isEmpty()) {
    takeReusable(m_entries.last());
    removeAt(m_entries.size() - 1);
  }

  // Backend may provide an external buffer reused on the next frame; retain
  // only an independent pixel copy.
  Entry entry;
  if (!reused.isNull()) {
    std::memcpy(reused.bits(), image.constBits(), size_t(needed));
    reused.setDevicePixelRatio(image.devicePixelRatio());
    entry.pixels = std::move(reused);
  } else {
    entry.pixels = image.copy();
  }
  entry.bytes = entry.pixels.sizeInBytes();
  insert(std::move(entry), {});
}

void CaptureHistory::addLayered(const LayeredImage& content,
                                const QImage&       preview) {
  if (!m_enabled || content.isNull()) { return; }
  if (!content.hasLayers() && content.orientation.isIdentity()) {
    add(preview.isNull() ? content.base : preview);
    return;
  }
  if (content.estimatedBytes() > m_byteLimit) { return; }

  Entry entry;
  entry.editable      = content;
  entry.editable.base = content.base.copy();
  if (entry.editable.isNull()) { return; }
  entry.bytes = entry.editable.estimatedBytes();
  // Only share the base image directly when all layers are undone and no
  // transforms exist; otherwise re-composite so passing the base image never
  // bypasses mosaic or other redactions.
  if (preview.constBits() == content.base.constBits()) {
    if (!content.layers.count() && content.orientation.isIdentity()) {
      entry.pixels = entry.editable.base;
    }
    insert(std::move(entry), {});
    return;
  }
  insert(std::move(entry), preview);
}

qsizetype CaptureHistory::Entry::releasePreview() {
  if (!layered() || pixels.isNull()
      || pixels.constBits() == editable.base.constBits()) {
    return 0;
  }
  const qsizetype released = pixels.sizeInBytes();
  pixels                   = {};
  bytes -= released;
  return released;
}

void CaptureHistory::insert(Entry entry, const QImage& preview) {
  if (entry.bytes <= 0 || entry.bytes > m_byteLimit) { return; }

  while (m_entries.size() >= m_maxCount) { removeAt(m_entries.size() - 1); }
  // Reclaim old composite caches before evicting old captures; rebuildable
  // previews must not evict documents.
  const qsizetype remaining = m_byteLimit - entry.bytes;
  for (int i = m_entries.size() - 1; i >= 0 && m_bytes > remaining; --i) {
    m_bytes -= m_entries[i].releasePreview();
  }
  while (m_bytes > remaining) { removeAt(m_entries.size() - 1); }

  if (entry.layered() && entry.pixels.isNull() && preview.size() == entry.size()
      && preview.sizeInBytes() <= remaining - m_bytes) {
    QImage snapshot = preview.copy();
    if (snapshot.sizeInBytes() <= remaining - m_bytes) {
      entry.bytes += snapshot.sizeInBytes();
      entry.pixels = std::move(snapshot);
    }
  }
  m_bytes += entry.bytes;
  m_entries.prepend(std::move(entry));
  if (m_browser && m_browser->isVisible()) { m_browser->added(preview); }
}

void CaptureHistory::removeAt(int row) {
  m_bytes -= m_entries.at(row).bytes;
  m_entries.removeAt(row);
}

QImage CaptureHistory::imageAt(int index) const {
  if (index < 0 || index >= m_entries.size()) { return {}; }
  const auto& entry = m_entries.at(index);
  if (!entry.pixels.isNull()) { return entry.pixels; }
  return entry.layered() ? entry.editable.render() : QImage();
}

void CaptureHistory::showBrowser() {
  if (!m_browser) { m_browser = std::make_unique<Browser>(*this); }
  if (!m_browser->isVisible()) { m_browser->populate(); }
  m_browser->showNormal();
  m_browser->raise();
  m_browser->activateWindow();
}

}  // namespace pinpix
