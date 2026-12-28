#include "stitch/StitchWindow.h"

#include "i18n/I18n.h"
#include "ui/Theme.h"
#include "util/Log.h"

#include <QApplication>
#include <QClipboard>
#include <QColorDialog>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTransform>
#include <QUuid>
#include <QVBoxLayout>
#include <QtMath>

#include <algorithm>
#include <cmath>

namespace pinpix {

QSizeF StitchItem::transformedSize() const {
  if (image.isNull()) { return {}; }
  const double s = qBound(0.1, scale, 4.0);
  const double w = image.width() * s;
  const double h = image.height() * s;
  if (qFuzzyIsNull(rotationDeg)) { return {w, h}; }
  const double rad = qDegreesToRadians(rotationDeg);
  const double c   = std::abs(std::cos(rad));
  const double sn  = std::abs(std::sin(rad));
  return {w * c + h * sn, w * sn + h * c};
}

QRectF StitchItem::boundingRect() const {
  return QRectF(pos, transformedSize());
}

// ── StitchDocument ──────────────────────────────────────────────
int StitchDocument::addImage(const QImage& img, const QString& label) {
  if (img.isNull()) { return -1; }
  StitchItem item;
  item.id = QUuid::createUuid().toString(QUuid::Id128).left(10);
  item.label
      = label.isEmpty() ? i18n::tr("Image %1").arg(items.size() + 1) : label;
  item.image  = img;
  item.zOrder = items.size();
  item.pos = QPointF(padding + items.size() * 24, padding + items.size() * 24);
  items.append(std::move(item));
  return items.size() - 1;
}

bool StitchDocument::removeAt(int index) {
  if (index < 0 || index >= items.size()) { return false; }
  items.removeAt(index);
  return true;
}

bool StitchDocument::moveOrder(int from, int to) {
  if (from < 0 || from >= items.size() || to < 0 || to >= items.size()
      || from == to) {
    return false;
  }
  items.move(from, to);
  for (int i = 0; i < items.size(); ++i) { items[i].zOrder = i; }
  return true;
}

bool StitchDocument::bringForward(int index) {
  if (index < 0 || index >= items.size()) { return false; }
  int maxZ = items.at(index).zOrder;
  for (const auto& it : items) { maxZ = qMax(maxZ, it.zOrder); }
  items[index].zOrder = maxZ + 1;
  return true;
}

bool StitchDocument::sendBackward(int index) {
  if (index < 0 || index >= items.size()) { return false; }
  int minZ = items.at(index).zOrder;
  for (const auto& it : items) { minZ = qMin(minZ, it.zOrder); }
  items[index].zOrder = minZ - 1;
  return true;
}

QVector<QRectF> StitchDocument::computeLayout(QSize* canvasSizeOut) const {
  QVector<QRectF> rects(items.size());
  if (items.isEmpty()) {
    if (canvasSizeOut) { *canvasSizeOut = QSize(0, 0); }
    return rects;
  }
  const int pad = qBound(0, padding, 400);
  const int gap = qBound(0, spacing, 400);

  if (mode == StitchMode::Vertical) {
    double maxW   = 0;
    double totalH = pad * 2;
    for (int i = 0; i < items.size(); ++i) {
      const QSizeF sz = items.at(i).transformedSize();
      maxW            = qMax(maxW, sz.width());
      totalH += sz.height() + (i > 0 ? gap : 0);
    }
    const double canvasW = maxW + pad * 2;
    double       y       = pad;
    for (int i = 0; i < items.size(); ++i) {
      const QSizeF sz = items.at(i).transformedSize();
      double       x  = pad;
      if (align == StitchAlign::Center) {
        x = pad + (maxW - sz.width()) / 2.0;
      } else if (align == StitchAlign::End) {
        x = pad + (maxW - sz.width());
      }
      rects[i] = QRectF(x, y, sz.width(), sz.height());
      y += sz.height() + gap;
    }
    if (canvasSizeOut) {
      *canvasSizeOut = QSize(qMax(1, qCeil(canvasW)), qMax(1, qCeil(totalH)));
    }
    return rects;
  }

  if (mode == StitchMode::Horizontal) {
    double maxH   = 0;
    double totalW = pad * 2;
    for (int i = 0; i < items.size(); ++i) {
      const QSizeF sz = items.at(i).transformedSize();
      maxH            = qMax(maxH, sz.height());
      totalW += sz.width() + (i > 0 ? gap : 0);
    }
    const double canvasH = maxH + pad * 2;
    double       x       = pad;
    for (int i = 0; i < items.size(); ++i) {
      const QSizeF sz = items.at(i).transformedSize();
      double       y  = pad;
      if (align == StitchAlign::Center) {
        y = pad + (maxH - sz.height()) / 2.0;
      } else if (align == StitchAlign::End) {
        y = pad + (maxH - sz.height());
      }
      rects[i] = QRectF(x, y, sz.width(), sz.height());
      x += sz.width() + gap;
    }
    if (canvasSizeOut) {
      *canvasSizeOut = QSize(qMax(1, qCeil(totalW)), qMax(1, qCeil(canvasH)));
    }
    return rects;
  }

  // Freeform
  QRectF bounds;
  for (int i = 0; i < items.size(); ++i) {
    const QRectF r = items.at(i).boundingRect();
    rects[i]       = r;
    bounds         = bounds.isNull() ? r : bounds.united(r);
  }
  if (freeformCanvasSize.isValid() && !freeformCanvasSize.isEmpty()) {
    if (canvasSizeOut) { *canvasSizeOut = freeformCanvasSize; }
    return rects;
  }
  const QPointF shift(pad - bounds.left(), pad - bounds.top());
  for (auto& r : rects) { r.translate(shift); }
  if (canvasSizeOut) {
    *canvasSizeOut = QSize(qMax(1, qCeil(bounds.width()) + pad * 2),
                           qMax(1, qCeil(bounds.height()) + pad * 2));
  }
  return rects;
}

QImage StitchDocument::render() const {
  QSize                 canvasSize;
  const QVector<QRectF> rects = computeLayout(&canvasSize);
  if (canvasSize.isEmpty() || items.isEmpty()) { return {}; }
  // Guard against OOM from extreme canvas dimensions.
  if (canvasSize.width() > 32767 || canvasSize.height() > 32767) { return {}; }

  QImage out(canvasSize, QImage::Format_ARGB32_Premultiplied);
  if (out.isNull()) { return {}; }
  out.fill(background.isValid() ? background : Qt::transparent);

  QVector<int> order(items.size());
  for (int i = 0; i < items.size(); ++i) { order[i] = i; }
  if (mode == StitchMode::Freeform) {
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
      return items.at(a).zOrder < items.at(b).zOrder;
    });
  }

  QPainter p(&out);
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setRenderHint(QPainter::SmoothPixmapTransform, true);
  for (int idx : order) {
    const StitchItem& item = items.at(idx);
    const QRectF      box  = rects.at(idx);
    const double      s    = qBound(0.1, item.scale, 4.0);
    const QSizeF      drawSz(item.image.width() * s, item.image.height() * s);
    p.save();
    p.translate(box.center());
    if (!qFuzzyIsNull(item.rotationDeg)) { p.rotate(item.rotationDeg); }
    p.drawImage(QRectF(-drawSz.width() / 2.0,
                       -drawSz.height() / 2.0,
                       drawSz.width(),
                       drawSz.height()),
                item.image);
    p.restore();
  }
  return out;
}

QString StitchDocument::defaultDraftDir() {
  return QDir::homePath() + QStringLiteral("/.cache/pinpix/stitch-draft");
}

bool StitchDocument::hasDraft(const QString& draftDir) {
  const QString dir = draftDir.isEmpty() ? defaultDraftDir() : draftDir;
  return QFile::exists(QDir(dir).filePath(QStringLiteral("draft.json")));
}

bool StitchDocument::saveDraft(const QString& draftDir, QString* error) const {
  const QString dirPath = draftDir.isEmpty() ? defaultDraftDir() : draftDir;
  QDir          dir(dirPath);
  if (!dir.mkpath(QStringLiteral("."))) {
    if (error) {
      *error = i18n::tr("Failed to create collage draft directory");
    }
    return false;
  }
  QJsonArray arr;
  for (int i = 0; i < items.size(); ++i) {
    const auto&   it      = items.at(i);
    const QString imgName = QStringLiteral("item_%1.png").arg(i);
    if (!it.image.save(dir.filePath(imgName), "PNG")) {
      if (error) { *error = i18n::tr("Failed to save collage draft image"); }
      return false;
    }
    arr.append(QJsonObject{
        {QStringLiteral("id"), it.id},
        {QStringLiteral("label"), it.label},
        {QStringLiteral("file"), imgName},
        {QStringLiteral("x"), it.pos.x()},
        {QStringLiteral("y"), it.pos.y()},
        {QStringLiteral("scale"), it.scale},
        {QStringLiteral("rotation"), it.rotationDeg},
        {QStringLiteral("z"), it.zOrder},
    });
  }
  const QJsonObject root{
      {QStringLiteral("version"), 1},
      {QStringLiteral("mode"), int(mode)},
      {QStringLiteral("align"), int(align)},
      {QStringLiteral("spacing"), spacing},
      {QStringLiteral("padding"), padding},
      {QStringLiteral("background"), background.name(QColor::HexArgb)},
      {QStringLiteral("canvasW"), freeformCanvasSize.width()},
      {QStringLiteral("canvasH"), freeformCanvasSize.height()},
      {QStringLiteral("items"), arr},
  };
  QSaveFile f(dir.filePath(QStringLiteral("draft.json")));
  if (!f.open(QIODevice::WriteOnly | QIODevice::Text)
      || f.write(QJsonDocument(root).toJson(QJsonDocument::Compact)) < 0
      || !f.commit()) {
    if (error) { *error = i18n::tr("Failed to write collage draft index"); }
    return false;
  }
  return true;
}

bool StitchDocument::loadDraft(StitchDocument* out,
                               const QString&  draftDir,
                               QString*        error) {
  if (!out) { return false; }
  const QString dirPath = draftDir.isEmpty() ? defaultDraftDir() : draftDir;
  QDir          dir(dirPath);
  QFile         f(dir.filePath(QStringLiteral("draft.json")));
  if (!f.open(QIODevice::ReadOnly)) {
    if (error) { *error = i18n::tr("Collage draft not found"); }
    return false;
  }
  const QJsonObject root = QJsonDocument::fromJson(f.readAll()).object();
  if (root.isEmpty()) {
    if (error) { *error = i18n::tr("Collage draft is corrupted"); }
    return false;
  }
  StitchDocument doc;
  doc.mode
      = StitchMode(qBound(0, root.value(QStringLiteral("mode")).toInt(), 2));
  doc.align
      = StitchAlign(qBound(0, root.value(QStringLiteral("align")).toInt(), 2));
  doc.spacing = qBound(0, root.value(QStringLiteral("spacing")).toInt(12), 400);
  doc.padding = qBound(0, root.value(QStringLiteral("padding")).toInt(16), 400);
  const QColor bg(root.value(QStringLiteral("background")).toString());
  doc.background = bg.isValid() ? bg : Qt::white;
  const int cw   = root.value(QStringLiteral("canvasW")).toInt();
  const int ch   = root.value(QStringLiteral("canvasH")).toInt();
  if (cw > 0 && ch > 0) { doc.freeformCanvasSize = QSize(cw, ch); }
  for (const QJsonValue& v : root.value(QStringLiteral("items")).toArray()) {
    const QJsonObject o = v.toObject();
    QImage img(dir.filePath(o.value(QStringLiteral("file")).toString()));
    if (img.isNull()) { continue; }
    StitchItem item;
    item.id    = o.value(QStringLiteral("id")).toString();
    item.label = o.value(QStringLiteral("label")).toString();
    item.image = img;
    item.pos   = QPointF(o.value(QStringLiteral("x")).toDouble(),
                         o.value(QStringLiteral("y")).toDouble());
    item.scale
        = qBound(0.1, o.value(QStringLiteral("scale")).toDouble(1.0), 4.0);
    item.rotationDeg = o.value(QStringLiteral("rotation")).toDouble(0.0);
    item.zOrder      = o.value(QStringLiteral("z")).toInt();
    doc.items.append(std::move(item));
  }
  *out = std::move(doc);
  return !out->items.isEmpty();
}

void StitchDocument::clearDraft(const QString& draftDir) {
  const QString dirPath = draftDir.isEmpty() ? defaultDraftDir() : draftDir;
  QDir(dirPath).removeRecursively();
}

// ── StitchCanvasWidget ──────────────────────────────────────────
class StitchCanvasWidget final : public QWidget {
  Q_OBJECT

public:
  StitchCanvasWidget(StitchDocument* doc,
                     int*            selected,
                     QWidget*        parent = nullptr)
      : QWidget(parent), m_doc(doc), m_selected(selected) {
    setMinimumSize(460, 360);
    setMouseTracking(true);
  }

signals:
  void itemSelected(int index);
  void documentMutated();

protected:
  void paintEvent(QPaintEvent*) override {
    QPainter p(this);
    p.fillRect(rect(), palette().color(QPalette::Window).darker(108));
    if (!m_doc || m_doc->items.isEmpty()) {
      p.setPen(palette().color(QPalette::PlaceholderText));
      p.drawText(rect(),
                 Qt::AlignCenter,
                 i18n::tr("Drop images here, or click \"Add File / Clipboard / "
                          "Pin / History\" above to start a collage"));
      return;
    }
    const QImage composed = m_doc->render();
    if (composed.isNull()) { return; }
    m_canvasSize      = composed.size();
    const QRect avail = rect().adjusted(16, 16, -16, -16);
    m_viewScale
        = qMin(1.0,
               qMin(double(avail.width()) / double(composed.width()),
                    double(avail.height()) / double(composed.height())));
    const QSize disp(qMax(1, qRound(composed.width() * m_viewScale)),
                     qMax(1, qRound(composed.height() * m_viewScale)));
    m_displayRect = QRect(avail.center().x() - disp.width() / 2,
                          avail.center().y() - disp.height() / 2,
                          disp.width(),
                          disp.height());

    // Draw checkerboard backdrop for transparent backgrounds.
    if (m_doc->background.alpha() < 255) {
      for (int y = m_displayRect.top(); y <= m_displayRect.bottom(); y += 12) {
        for (int x = m_displayRect.left(); x <= m_displayRect.right();
             x += 12) {
          const int w = qMin(12, m_displayRect.right() - x + 1);
          const int h = qMin(12, m_displayRect.bottom() - y + 1);
          p.fillRect(x,
                     y,
                     w,
                     h,
                     ((x + y) / 12) % 2 ? QColor(210, 210, 210) : Qt::white);
        }
      }
    }
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    p.drawImage(m_displayRect, composed);
    p.setPen(QPen(QColor(0, 0, 0, 80), 1));
    p.drawRect(m_displayRect);

    // Selection highlight outline.
    if (m_selected && *m_selected >= 0 && *m_selected < m_doc->items.size()) {
      const auto   rects = m_doc->computeLayout();
      const QRectF r     = rects.at(*m_selected);
      const QRectF mapped(m_displayRect.left() + r.left() * m_viewScale,
                          m_displayRect.top() + r.top() * m_viewScale,
                          r.width() * m_viewScale,
                          r.height() * m_viewScale);
      p.setPen(QPen(QColor(0x3d, 0xae, 0xff), 2));
      p.setBrush(Qt::NoBrush);
      p.drawRect(mapped);
    }
  }

  void mousePressEvent(QMouseEvent* event) override {
    if (event->button() != Qt::LeftButton || !m_doc || m_doc->items.isEmpty()
        || m_viewScale <= 0) {
      return;
    }
    const QPointF canvasPt(
        (event->position().x() - m_displayRect.left()) / m_viewScale,
        (event->position().y() - m_displayRect.top()) / m_viewScale);
    const auto rects = m_doc->computeLayout();
    int        hit   = -1;
    for (int i = rects.size() - 1; i >= 0; --i) {
      if (rects.at(i).contains(canvasPt)) {
        hit = i;
        break;
      }
    }
    if (m_selected) { *m_selected = hit; }
    emit itemSelected(hit);
    if (hit >= 0 && m_doc->mode == StitchMode::Freeform) {
      m_dragging        = true;
      m_dragStartCanvas = canvasPt;
      m_dragItemOrigin  = m_doc->items.at(hit).pos;
    }
    update();
  }

  void mouseMoveEvent(QMouseEvent* event) override {
    if (!m_dragging || !m_doc || !m_selected || *m_selected < 0
        || *m_selected >= m_doc->items.size() || m_viewScale <= 0) {
      return;
    }
    const QPointF canvasPt(
        (event->position().x() - m_displayRect.left()) / m_viewScale,
        (event->position().y() - m_displayRect.top()) / m_viewScale);
    m_doc->items[*m_selected].pos
        = m_dragItemOrigin + (canvasPt - m_dragStartCanvas);
    update();
  }

  void mouseReleaseEvent(QMouseEvent*) override {
    if (m_dragging) {
      m_dragging = false;
      emit documentMutated();
    }
  }

private:
  StitchDocument* m_doc      = nullptr;
  int*            m_selected = nullptr;
  QSize           m_canvasSize;
  QRect           m_displayRect;
  double          m_viewScale = 1.0;
  bool            m_dragging  = false;
  QPointF         m_dragStartCanvas;
  QPointF         m_dragItemOrigin;
};

// ── StitchWindow ────────────────────────────────────────────────
StitchWindow::StitchWindow(QWidget* parent) : QWidget(parent) {
  setWindowTitle(i18n::tr("PinPix · Freeform Collage"));
  setWindowIcon(ui::appIcon());
  setAcceptDrops(true);
  resize(980, 640);
  buildUi();

  if (StitchDocument::hasDraft()) {
    StitchDocument recovered;
    if (StitchDocument::loadDraft(&recovered) && !recovered.items.isEmpty()) {
      m_doc      = std::move(recovered);
      m_selected = 0;
      {
        const QSignalBlocker b1(m_modeCombo);
        const QSignalBlocker b2(m_alignCombo);
        const QSignalBlocker b3(m_spacingSpin);
        const QSignalBlocker b4(m_paddingSpin);
        const int            modeIdx = m_modeCombo->findData(int(m_doc.mode));
        if (modeIdx >= 0) { m_modeCombo->setCurrentIndex(modeIdx); }
        const int alignIdx = m_alignCombo->findData(int(m_doc.align));
        if (alignIdx >= 0) { m_alignCombo->setCurrentIndex(alignIdx); }
        m_spacingSpin->setValue(m_doc.spacing);
        m_paddingSpin->setValue(m_doc.padding);
      }
      refreshAll(false);
    }
  }
}

void StitchWindow::buildUi() {
  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(12, 12, 12, 12);
  root->setSpacing(8);

  // Top import/export toolbar.
  auto* topBar     = new QHBoxLayout();
  auto* addFileBtn = new QPushButton(i18n::tr("Add Files…"), this);
  auto* addClipBtn = new QPushButton(i18n::tr("Import from Clipboard"), this);
  auto* addPinsBtn = new QPushButton(i18n::tr("Import Current Pins"), this);
  auto* addHistBtn
      = new QPushButton(i18n::tr("Import Screenshot History"), this);
  auto* clearBtn = new QPushButton(i18n::tr("Clear"), this);
  topBar->addWidget(addFileBtn);
  topBar->addWidget(addClipBtn);
  topBar->addWidget(addPinsBtn);
  topBar->addWidget(addHistBtn);
  topBar->addWidget(clearBtn);
  topBar->addStretch(1);

  auto* copyBtn = new QPushButton(i18n::tr("Copy Result"), this);
  copyBtn->setIcon(ui::iconCopy());
  auto* pinBtn  = new QPushButton(i18n::tr("Pin"), this);
  auto* editBtn = new QPushButton(i18n::tr("Open in Editor"), this);
  auto* saveBtn = new QPushButton(i18n::tr("Save…"), this);
  saveBtn->setIcon(ui::iconSave());
  topBar->addWidget(copyBtn);
  topBar->addWidget(pinBtn);
  topBar->addWidget(editBtn);
  topBar->addWidget(saveBtn);
  root->addLayout(topBar);

  auto* body = new QHBoxLayout();
  m_canvas   = new StitchCanvasWidget(&m_doc, &m_selected, this);
  body->addWidget(m_canvas, 3);

  auto* side  = new QVBoxLayout();
  auto* form  = new QFormLayout();
  m_modeCombo = new QComboBox(this);
  m_modeCombo->addItem(i18n::tr("Stitch Vertically"),
                       int(StitchMode::Vertical));
  m_modeCombo->addItem(i18n::tr("Horizontal Stitch"),
                       int(StitchMode::Horizontal));
  m_modeCombo->addItem(i18n::tr("Free Canvas (Draggable)"),
                       int(StitchMode::Freeform));
  form->addRow(i18n::tr("Stitch Mode"), m_modeCombo);

  m_alignCombo = new QComboBox(this);
  m_alignCombo->addItem(i18n::tr("Align Left/Top"), int(StitchAlign::Start));
  m_alignCombo->addItem(i18n::tr("Align Center"), int(StitchAlign::Center));
  m_alignCombo->addItem(i18n::tr("Align Right/Bottom"), int(StitchAlign::End));
  m_alignCombo->setCurrentIndex(1);
  form->addRow(i18n::tr("Alignment"), m_alignCombo);

  m_spacingSpin = new QSpinBox(this);
  m_spacingSpin->setRange(0, 200);
  m_spacingSpin->setValue(m_doc.spacing);
  m_spacingSpin->setSuffix(QStringLiteral(" px"));
  form->addRow(i18n::tr("Image Spacing"), m_spacingSpin);

  m_paddingSpin = new QSpinBox(this);
  m_paddingSpin->setRange(0, 200);
  m_paddingSpin->setValue(m_doc.padding);
  m_paddingSpin->setSuffix(QStringLiteral(" px"));
  form->addRow(i18n::tr("Canvas Margin"), m_paddingSpin);

  auto* bgRow   = new QHBoxLayout();
  auto* bgWhite = new QPushButton(i18n::tr("White Background"), this);
  auto* bgTrans = new QPushButton(i18n::tr("Transparent"), this);
  auto* bgPick  = new QPushButton(i18n::tr("Pick Color…"), this);
  bgRow->addWidget(bgWhite);
  bgRow->addWidget(bgTrans);
  bgRow->addWidget(bgPick);
  form->addRow(i18n::tr("Background Color"), bgRow);

  m_scaleSpin = new QDoubleSpinBox(this);
  m_scaleSpin->setRange(0.1, 4.0);
  m_scaleSpin->setSingleStep(0.1);
  m_scaleSpin->setValue(1.0);
  form->addRow(i18n::tr("Scale Selection"), m_scaleSpin);

  m_rotateSpin = new QDoubleSpinBox(this);
  m_rotateSpin->setRange(-180.0, 180.0);
  m_rotateSpin->setSingleStep(15.0);
  m_rotateSpin->setSuffix(QStringLiteral("°"));
  form->addRow(i18n::tr("Rotate Selection"), m_rotateSpin);
  side->addLayout(form);

  m_itemList = new QListWidget(this);
  side->addWidget(m_itemList, 1);

  auto* orderRow = new QHBoxLayout();
  auto* upBtn    = new QPushButton(i18n::tr("Move Up / Bring Forward"), this);
  auto* downBtn  = new QPushButton(i18n::tr("Move Down / Send Backward"), this);
  auto* delBtn   = new QPushButton(i18n::tr("Delete"), this);
  orderRow->addWidget(upBtn);
  orderRow->addWidget(downBtn);
  orderRow->addWidget(delBtn);
  side->addLayout(orderRow);

  m_infoLabel = new QLabel(i18n::tr("Canvas: 0 × 0 px"), this);
  side->addWidget(m_infoLabel);
  body->addLayout(side, 1);
  root->addLayout(body, 1);

  connect(addFileBtn, &QPushButton::clicked, this, &StitchWindow::importFiles);
  connect(addClipBtn,
          &QPushButton::clicked,
          this,
          &StitchWindow::importClipboard);
  connect(addPinsBtn, &QPushButton::clicked, this, [this]() {
    importFromSupplier(m_pinsSupplier, i18n::tr("No open pins"));
  });
  connect(addHistBtn, &QPushButton::clicked, this, [this]() {
    importFromSupplier(m_historySupplier,
                       i18n::tr("No screenshot history in this session"));
  });
  connect(clearBtn, &QPushButton::clicked, this, [this]() {
    m_doc.items.clear();
    m_selected = -1;
    StitchDocument::clearDraft();
    refreshAll(false);
  });
  connect(copyBtn, &QPushButton::clicked, this, [this]() {
    const QImage out = m_doc.render();
    if (!out.isNull()) { emit copyRequested(out); }
  });
  connect(saveBtn, &QPushButton::clicked, this, [this]() {
    const QImage out = m_doc.render();
    if (!out.isNull()) { emit saveRequested(out); }
  });
  connect(pinBtn, &QPushButton::clicked, this, [this]() {
    const QImage out = m_doc.render();
    if (!out.isNull()) { emit pinRequested(out); }
  });
  connect(editBtn, &QPushButton::clicked, this, [this]() {
    const QImage out = m_doc.render();
    if (!out.isNull()) { emit editRequested(out); }
  });

  connect(m_modeCombo, &QComboBox::currentIndexChanged, this, [this](int) {
    m_doc.mode = StitchMode(m_modeCombo->currentData().toInt());
    refreshAll();
  });
  connect(m_alignCombo, &QComboBox::currentIndexChanged, this, [this](int) {
    m_doc.align = StitchAlign(m_alignCombo->currentData().toInt());
    refreshAll();
  });
  connect(m_spacingSpin, &QSpinBox::valueChanged, this, [this](int v) {
    m_doc.spacing = v;
    refreshAll();
  });
  connect(m_paddingSpin, &QSpinBox::valueChanged, this, [this](int v) {
    m_doc.padding = v;
    refreshAll();
  });
  connect(bgWhite, &QPushButton::clicked, this, [this]() {
    m_doc.background = Qt::white;
    refreshAll();
  });
  connect(bgTrans, &QPushButton::clicked, this, [this]() {
    m_doc.background = Qt::transparent;
    refreshAll();
  });
  connect(bgPick, &QPushButton::clicked, this, [this]() {
    const QColor c = QColorDialog::getColor(m_doc.background,
                                            this,
                                            i18n::tr("Select Background Color"),
                                            QColorDialog::ShowAlphaChannel);
    if (c.isValid()) {
      m_doc.background = c;
      refreshAll();
    }
  });
  connect(m_scaleSpin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
    if (m_updatingControls || m_selected < 0
        || m_selected >= m_doc.items.size()) {
      return;
    }
    m_doc.items[m_selected].scale = v;
    refreshAll();
  });
  connect(m_rotateSpin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
    if (m_updatingControls || m_selected < 0
        || m_selected >= m_doc.items.size()) {
      return;
    }
    m_doc.items[m_selected].rotationDeg = v;
    refreshAll();
  });
  connect(m_itemList, &QListWidget::currentRowChanged, this, [this](int row) {
    m_selected = row;
    syncControlsFromSelection();
    m_canvas->update();
  });
  connect(m_canvas, &StitchCanvasWidget::itemSelected, this, [this](int idx) {
    m_selected = idx;
    if (idx >= 0 && idx < m_itemList->count()) {
      m_itemList->setCurrentRow(idx);
    }
    syncControlsFromSelection();
  });
  connect(m_canvas, &StitchCanvasWidget::documentMutated, this, [this]() {
    refreshAll();
  });
  connect(upBtn, &QPushButton::clicked, this, [this]() {
    if (m_selected < 0 || m_selected >= m_doc.items.size()) { return; }
    if (m_doc.mode == StitchMode::Freeform) {
      m_doc.bringForward(m_selected);
    } else if (m_selected > 0) {
      m_doc.moveOrder(m_selected, m_selected - 1);
      --m_selected;
    }
    refreshAll();
  });
  connect(downBtn, &QPushButton::clicked, this, [this]() {
    if (m_selected < 0 || m_selected >= m_doc.items.size()) { return; }
    if (m_doc.mode == StitchMode::Freeform) {
      m_doc.sendBackward(m_selected);
    } else if (m_selected + 1 < m_doc.items.size()) {
      m_doc.moveOrder(m_selected, m_selected + 1);
      ++m_selected;
    }
    refreshAll();
  });
  connect(delBtn, &QPushButton::clicked, this, [this]() {
    if (m_doc.removeAt(m_selected)) {
      m_selected = qMin(m_selected, int(m_doc.items.size()) - 1);
      refreshAll();
    }
  });
}

void StitchWindow::addImage(const QImage& image, const QString& label) {
  const int idx = m_doc.addImage(image, label);
  if (idx >= 0) {
    m_selected = idx;
    refreshAll();
  }
}

void StitchWindow::refreshAll(bool persistDraft) {
  m_itemList->blockSignals(true);
  m_itemList->clear();
  for (int i = 0; i < m_doc.items.size(); ++i) {
    const auto& it = m_doc.items.at(i);
    m_itemList->addItem(QStringLiteral("%1. %2 (%3×%4)")
                            .arg(i + 1)
                            .arg(it.label)
                            .arg(it.image.width())
                            .arg(it.image.height()));
  }
  if (m_selected >= 0 && m_selected < m_itemList->count()) {
    m_itemList->setCurrentRow(m_selected);
  }
  m_itemList->blockSignals(false);
  syncControlsFromSelection();

  QSize canvasSz;
  m_doc.computeLayout(&canvasSz);
  m_infoLabel->setText(i18n::tr("%1 images · Output %2 × %3 px")
                           .arg(m_doc.items.size())
                           .arg(canvasSz.width())
                           .arg(canvasSz.height()));
  m_canvas->update();
  if (persistDraft && !m_doc.items.isEmpty()) { m_doc.saveDraft(); }
}

void StitchWindow::syncControlsFromSelection() {
  m_updatingControls = true;
  const bool valid   = m_selected >= 0 && m_selected < m_doc.items.size();
  m_scaleSpin->setEnabled(valid);
  m_rotateSpin->setEnabled(valid);
  if (valid) {
    m_scaleSpin->setValue(m_doc.items.at(m_selected).scale);
    m_rotateSpin->setValue(m_doc.items.at(m_selected).rotationDeg);
  }
  m_updatingControls = false;
}

void StitchWindow::importFiles() {
  const QStringList paths = QFileDialog::getOpenFileNames(
      this,
      i18n::tr("Select Images to Stitch"),
      QDir::homePath(),
      i18n::tr("Image Files (*.png *.jpg *.jpeg *.webp *.bmp *.tif *.tiff)"));
  for (const QString& p : paths) {
    const QImage img(p);
    if (!img.isNull()) { m_doc.addImage(img, QFileInfo(p).fileName()); }
  }
  if (!paths.isEmpty()) {
    m_selected = int(m_doc.items.size()) - 1;
    refreshAll();
  }
}

void StitchWindow::importClipboard() {
  const QClipboard* cb = QGuiApplication::clipboard();
  if (!cb) { return; }
  const QImage img = cb->image();
  if (!img.isNull()) {
    addImage(img, i18n::tr("Clipboard"));
    return;
  }
  if (cb->mimeData() && cb->mimeData()->hasUrls()) {
    for (const QUrl& u : cb->mimeData()->urls()) {
      const QImage fImg(u.toLocalFile());
      if (!fImg.isNull()) {
        m_doc.addImage(fImg, QFileInfo(u.toLocalFile()).fileName());
      }
    }
    refreshAll();
  }
}

void StitchWindow::importFromSupplier(const ImagesSupplier& supplier,
                                      const QString&        emptyMsg) {
  if (!supplier) { return; }
  const auto list = supplier();
  if (list.isEmpty()) {
    QMessageBox::information(this, i18n::tr("Free Collage"), emptyMsg);
    return;
  }
  for (const auto& [name, img] : list) {
    if (!img.isNull()) { m_doc.addImage(img, name); }
  }
  m_selected = int(m_doc.items.size()) - 1;
  refreshAll();
}

void StitchWindow::dragEnterEvent(QDragEnterEvent* event) {
  if (event->mimeData()->hasUrls() || event->mimeData()->hasImage()) {
    event->acceptProposedAction();
  }
}

void StitchWindow::dropEvent(QDropEvent* event) {
  if (event->mimeData()->hasUrls()) {
    for (const QUrl& u : event->mimeData()->urls()) {
      const QImage img(u.toLocalFile());
      if (!img.isNull()) {
        m_doc.addImage(img, QFileInfo(u.toLocalFile()).fileName());
      }
    }
    refreshAll();
  } else if (event->mimeData()->hasImage()) {
    addImage(qvariant_cast<QImage>(event->mimeData()->imageData()),
             i18n::tr("Drop images here"));
  }
}

void StitchWindow::closeEvent(QCloseEvent* event) {
  if (!m_doc.items.isEmpty()) { m_doc.saveDraft(); }
  QWidget::closeEvent(event);
}

}  // namespace pinpix

#include "StitchWindow.moc"
