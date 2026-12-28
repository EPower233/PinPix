#include "ui/SaveExportDialog.h"

#include "i18n/I18n.h"
#include "ui/Theme.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QImage>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QShowEvent>
#include <QSlider>
#include <QSpinBox>
#include <QTabWidget>
#include <QTextStream>
#include <QTimer>
#include <QVBoxLayout>

#include <functional>

namespace pinpix {

/// Post-recording visual preview canvas: supports mouse drag crop selection
/// (right-click to clear crop)
class RecordingPreviewWidget : public QWidget {
public:
  explicit RecordingPreviewWidget(QWidget* parent = nullptr) : QWidget(parent) {
    setMinimumHeight(160);
    setMouseTracking(true);
    setCursor(Qt::CrossCursor);
    setToolTip(i18n::tr(
        "Drag on canvas to select crop region; right-click to cancel crop"));
  }

  void setFrame(const QImage& frame, const QSize& sourceSize) {
    m_frame = frame;
    if (sourceSize.isValid()) {
      m_sourceSize = sourceSize;
    } else if (!frame.isNull()) {
      m_sourceSize = frame.size();
    }
    update();
  }

  void clearFrame(const QString& placeholder) {
    m_frame       = QImage();
    m_sourceSize  = QSize();
    m_cropEnabled = false;
    m_cropRect    = QRect();
    m_dragging    = false;
    m_placeholder = placeholder;
    update();
  }

  void setCropRect(bool enabled, const QRect& rect) {
    m_cropEnabled = enabled;
    m_cropRect    = rect;
    update();
  }

  std::function<void(const QRect&)> onCropChanged;
  std::function<void()>             onCropCleared;

protected:
  void paintEvent(QPaintEvent*) override {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.fillRect(rect(), QColor(24, 27, 32));
    p.setPen(QColor(255, 255, 255, 34));
    p.drawRect(rect().adjusted(0, 0, -1, -1));

    if (m_frame.isNull()) {
      p.setPen(QColor(180, 186, 196));
      p.drawText(rect().adjusted(12, 8, -12, -8),
                 Qt::AlignCenter | Qt::TextWordWrap,
                 m_placeholder);
      return;
    }

    const QRectF imgRect = imageDisplayRect();
    p.drawImage(imgRect, m_frame);

    if (m_cropEnabled && m_cropRect.isValid() && m_sourceSize.isValid()) {
      const QRectF visCrop = sourceToWidget(m_cropRect, imgRect);
      // Dim area outside crop
      const QColor dim(0, 0, 0, 128);
      p.fillRect(QRectF(imgRect.left(),
                        imgRect.top(),
                        imgRect.width(),
                        qMax(0.0, visCrop.top() - imgRect.top())),
                 dim);
      p.fillRect(QRectF(imgRect.left(),
                        visCrop.bottom(),
                        imgRect.width(),
                        qMax(0.0, imgRect.bottom() - visCrop.bottom())),
                 dim);
      p.fillRect(QRectF(imgRect.left(),
                        visCrop.top(),
                        qMax(0.0, visCrop.left() - imgRect.left()),
                        visCrop.height()),
                 dim);
      p.fillRect(QRectF(visCrop.right(),
                        visCrop.top(),
                        qMax(0.0, imgRect.right() - visCrop.right()),
                        visCrop.height()),
                 dim);

      p.setPen(QPen(QColor(0x3d, 0xae, 0xff), 2.0));
      p.setBrush(Qt::NoBrush);
      p.drawRect(visCrop);

      // Dimension badge
      const QString      tag = i18n::tr("Crop %1×%2")
                                   .arg(m_cropRect.width())
                                   .arg(m_cropRect.height());
      const QFontMetrics fm(font());
      const QRectF       badge(visCrop.left() + 4,
                               qMax(imgRect.top() + 4, visCrop.top() + 4),
                               fm.horizontalAdvance(tag) + 12,
                               fm.height() + 4);
      p.setPen(Qt::NoPen);
      p.setBrush(QColor(20, 24, 30, 210));
      p.drawRoundedRect(badge, 4, 4);
      p.setPen(Qt::white);
      p.drawText(badge, Qt::AlignCenter, tag);
    }
  }

  void mousePressEvent(QMouseEvent* event) override {
    if (m_frame.isNull() || !m_sourceSize.isValid()) { return; }
    if (event->button() == Qt::RightButton) {
      m_dragging    = false;
      m_cropEnabled = false;
      update();
      if (onCropCleared) { onCropCleared(); }
      return;
    }
    if (event->button() != Qt::LeftButton) { return; }
    const QRectF imgRect = imageDisplayRect();
    if (!imgRect.contains(event->position())) { return; }
    m_dragging    = true;
    m_dragStart   = clampToRect(event->position(), imgRect);
    m_dragCurrent = m_dragStart;
  }

  void mouseMoveEvent(QMouseEvent* event) override {
    if (!m_dragging || m_frame.isNull() || !m_sourceSize.isValid()) { return; }
    const QRectF imgRect = imageDisplayRect();
    m_dragCurrent        = clampToRect(event->position(), imgRect);
    updateCropFromDrag(imgRect);
  }

  void mouseReleaseEvent(QMouseEvent* event) override {
    if (!m_dragging || event->button() != Qt::LeftButton) { return; }
    m_dragging           = false;
    const QRectF imgRect = imageDisplayRect();
    m_dragCurrent        = clampToRect(event->position(), imgRect);
    updateCropFromDrag(imgRect);
  }

private:
  static QPointF clampToRect(const QPointF& pt, const QRectF& r) {
    return QPointF(qBound(r.left(), pt.x(), r.right()),
                   qBound(r.top(), pt.y(), r.bottom()));
  }

  QRectF imageDisplayRect() const {
    if (m_frame.isNull() || width() <= 8 || height() <= 8) { return QRectF(); }
    const QRectF avail = QRectF(rect()).adjusted(4, 4, -4, -4);
    const QSizeF scaled
        = QSizeF(m_frame.size()).scaled(avail.size(), Qt::KeepAspectRatio);
    return QRectF(avail.center().x() - scaled.width() * 0.5,
                  avail.center().y() - scaled.height() * 0.5,
                  scaled.width(),
                  scaled.height());
  }

  QRectF sourceToWidget(const QRect& src, const QRectF& imgRect) const {
    const double sx = imgRect.width() / qMax(1, m_sourceSize.width());
    const double sy = imgRect.height() / qMax(1, m_sourceSize.height());
    return QRectF(imgRect.left() + src.x() * sx,
                  imgRect.top() + src.y() * sy,
                  src.width() * sx,
                  src.height() * sy)
        .intersected(imgRect);
  }

  void updateCropFromDrag(const QRectF& imgRect) {
    const QRectF sel = QRectF(m_dragStart, m_dragCurrent).normalized();
    if (sel.width() < 6.0 || sel.height() < 6.0) { return; }
    const double invX = m_sourceSize.width() / qMax(1.0, imgRect.width());
    const double invY = m_sourceSize.height() / qMax(1.0, imgRect.height());
    int          x    = qBound(0,
                               qRound((sel.left() - imgRect.left()) * invX),
                               qMax(0, m_sourceSize.width() - 2));
    int          y    = qBound(0,
                               qRound((sel.top() - imgRect.top()) * invY),
                               qMax(0, m_sourceSize.height() - 2));
    int w = qBound(2, qRound(sel.width() * invX), m_sourceSize.width() - x);
    int h = qBound(2, qRound(sel.height() * invY), m_sourceSize.height() - y);
    // Even-align dimensions for H.264 / AV1 encoding
    if (w > 2 && (w & 1)) { --w; }
    if (h > 2 && (h & 1)) { --h; }
    m_cropEnabled = true;
    m_cropRect    = QRect(x, y, w, h);
    update();
    if (onCropChanged) { onCropChanged(m_cropRect); }
  }

  QImage  m_frame;
  QSize   m_sourceSize;
  QString m_placeholder{i18n::tr(
      "Recording Preview (drag timeline to seek, drag on canvas to crop)")};
  bool    m_cropEnabled = false;
  QRect   m_cropRect;
  bool    m_dragging = false;
  QPointF m_dragStart;
  QPointF m_dragCurrent;
};

QImage scaleImageForExport(const QImage&              source,
                           const ExportResizeOptions& options) {
  if (source.isNull() || options.mode == ExportResizeOptions::Mode::Original) {
    return source;
  }
  QSize target = source.size();
  if (options.mode == ExportResizeOptions::Mode::Percent) {
    const double factor = qBound(1, options.percent, 800) / 100.0;
    target              = QSize(qMax(1, qRound(source.width() * factor)),
                                qMax(1, qRound(source.height() * factor)));
  } else if (options.mode == ExportResizeOptions::Mode::Pixels) {
    const int w = qBound(1, options.width, 200000);
    const int h = qBound(1, options.height, 200000);
    target      = QSize(w, h);
  }
  if (target == source.size()) { return source; }
  return source.scaled(
      target,
      options.keepAspect ? Qt::KeepAspectRatio : Qt::IgnoreAspectRatio,
      Qt::SmoothTransformation);
}

SaveExportDialog::SaveExportDialog(QWidget* parent) : QDialog(parent) {
  setWindowTitle(i18n::tr("PinPix · Save / Export"));
  setWindowIcon(ui::appIcon());
  resize(640, 460);

  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(ui::spec::cardPadding,
                             ui::spec::cardPadding,
                             ui::spec::cardPadding,
                             ui::spec::cardPadding);
  layout->setSpacing(ui::spec::gap);

  m_tabs = new QTabWidget(this);
  layout->addWidget(m_tabs, 1);

  // ── Page 1: Screenshot ─────────────────────────────────────
  auto* shotPage   = new QWidget(m_tabs);
  auto* shotLayout = new QVBoxLayout(shotPage);
  shotLayout->setSpacing(ui::spec::gap);
  m_shotPreview = new QLabel(shotPage);
  m_shotPreview->setAlignment(Qt::AlignCenter);
  m_shotPreview->setMinimumHeight(220);
  m_shotPreview->setFrameShape(QFrame::StyledPanel);
  shotLayout->addWidget(m_shotPreview, 1);
  m_shotInfo = new QLabel(shotPage);
  m_shotInfo->setWordWrap(true);
  m_shotInfo->setTextInteractionFlags(Qt::TextSelectableByMouse);
  shotLayout->addWidget(m_shotInfo);

  // Export format, quality, and scaling controls (S44 / S45)
  auto* exportOpts = new QHBoxLayout();
  exportOpts->setSpacing(6);
  m_formatCombo = new QComboBox(shotPage);
  m_formatCombo->setObjectName(QStringLiteral("exportFormat"));
  m_formatCombo->addItem(QStringLiteral("PNG"), QStringLiteral("png"));
  m_formatCombo->addItem(QStringLiteral("JPEG"), QStringLiteral("jpg"));
  m_formatCombo->addItem(QStringLiteral("WebP"), QStringLiteral("webp"));
  m_formatCombo->addItem(QStringLiteral("BMP"), QStringLiteral("bmp"));
  m_formatCombo->addItem(QStringLiteral("TIFF"), QStringLiteral("tiff"));
  m_formatCombo->addItem(QStringLiteral("AVIF"), QStringLiteral("avif"));
  m_qualitySpin = new QSpinBox(shotPage);
  m_qualitySpin->setObjectName(QStringLiteral("exportQuality"));
  m_qualitySpin->setRange(1, 100);
  m_qualitySpin->setValue(92);
  m_qualitySpin->setSuffix(QStringLiteral("%"));
  m_resizeMode = new QComboBox(shotPage);
  m_resizeMode->setObjectName(QStringLiteral("exportResizeMode"));
  m_resizeMode->addItems({i18n::tr("Original Size"),
                          i18n::tr("By Pixels"),
                          i18n::tr("By Percentage")});
  m_widthSpin = new QSpinBox(shotPage);
  m_widthSpin->setObjectName(QStringLiteral("exportWidth"));
  m_widthSpin->setRange(1, 200000);
  m_widthSpin->setVisible(false);
  m_heightSpin = new QSpinBox(shotPage);
  m_heightSpin->setObjectName(QStringLiteral("exportHeight"));
  m_heightSpin->setRange(1, 200000);
  m_heightSpin->setVisible(false);
  m_percentSpin = new QSpinBox(shotPage);
  m_percentSpin->setObjectName(QStringLiteral("exportPercent"));
  m_percentSpin->setRange(1, 800);
  m_percentSpin->setValue(100);
  m_percentSpin->setSuffix(QStringLiteral("%"));
  m_percentSpin->setVisible(false);
  m_keepAspectCheck = new QCheckBox(i18n::tr("Lock Ratio"), shotPage);
  m_keepAspectCheck->setObjectName(QStringLiteral("exportKeepAspect"));
  m_keepAspectCheck->setChecked(true);
  m_keepAspectCheck->setVisible(false);
  exportOpts->addWidget(new QLabel(i18n::tr("Format"), shotPage));
  exportOpts->addWidget(m_formatCombo);
  exportOpts->addWidget(new QLabel(i18n::tr("Quality"), shotPage));
  exportOpts->addWidget(m_qualitySpin);
  exportOpts->addWidget(m_resizeMode);
  exportOpts->addWidget(m_widthSpin);
  exportOpts->addWidget(m_heightSpin);
  exportOpts->addWidget(m_percentSpin);
  exportOpts->addWidget(m_keepAspectCheck);
  exportOpts->addStretch(1);
  shotLayout->addLayout(exportOpts);

  auto* shotButtons = new QHBoxLayout();
  shotButtons->setSpacing(ui::spec::gap);
  m_shotCopy = new QPushButton(i18n::tr("Copy"), shotPage);
  m_shotCopy->setIcon(ui::iconCopy());
  m_shotSave = new QPushButton(i18n::tr("Save to Default Directory"), shotPage);
  m_shotSave->setIcon(ui::iconSave());
  m_shotSaveAs = new QPushButton(i18n::tr("Save As…"), shotPage);
  m_shotSaveAs->setIcon(ui::iconSaveAs());
  m_shotExportConfigured
      = new QPushButton(i18n::tr("Export with Settings…"), shotPage);
  m_shotExportConfigured->setObjectName(QStringLiteral("exportConfigured"));
  m_shotEdit = new QPushButton(i18n::tr("Open in Editor…"), shotPage);
  m_shotEdit->setIcon(ui::iconEdit());
  shotButtons->addWidget(m_shotCopy);
  shotButtons->addWidget(m_shotSave);
  shotButtons->addWidget(m_shotSaveAs);
  shotButtons->addWidget(m_shotExportConfigured);
  shotButtons->addWidget(m_shotEdit);
  shotButtons->addStretch(1);
  shotLayout->addLayout(shotButtons);
  m_tabs->addTab(shotPage, i18n::tr("Screenshot"));

  connect(m_resizeMode, &QComboBox::currentIndexChanged, this, [this](int idx) {
    m_widthSpin->setVisible(idx == 1);
    m_heightSpin->setVisible(idx == 1);
    m_keepAspectCheck->setVisible(idx == 1);
    m_percentSpin->setVisible(idx == 2);
  });
  connect(m_widthSpin, &QSpinBox::valueChanged, this, [this](int w) {
    if (m_syncingSize || !m_keepAspectCheck->isChecked()
        || m_sourceImage.isNull() || m_sourceImage.width() <= 0) {
      return;
    }
    m_syncingSize = true;
    m_heightSpin->setValue(qMax(
        1,
        qRound(double(w) * m_sourceImage.height() / m_sourceImage.width())));
    m_syncingSize = false;
  });
  connect(m_heightSpin, &QSpinBox::valueChanged, this, [this](int h) {
    if (m_syncingSize || !m_keepAspectCheck->isChecked()
        || m_sourceImage.isNull() || m_sourceImage.height() <= 0) {
      return;
    }
    m_syncingSize = true;
    m_widthSpin->setValue(qMax(
        1,
        qRound(double(h) * m_sourceImage.width() / m_sourceImage.height())));
    m_syncingSize = false;
  });

  // ── Page 2: Recording & Post-Recording Editor (M34–M40) ────
  auto* recPage   = new QWidget(m_tabs);
  auto* recLayout = new QVBoxLayout(recPage);
  recLayout->setSpacing(ui::spec::gap);

  m_recPreview = new RecordingPreviewWidget(recPage);
  m_recPreview->setObjectName(QStringLiteral("recPreviewCanvas"));
  recLayout->addWidget(m_recPreview, 1);

  auto* scrubRow = new QHBoxLayout();
  scrubRow->setSpacing(6);
  m_recPlayBtn = new QPushButton(i18n::tr("▶ Play"), recPage);
  m_recPlayBtn->setObjectName(QStringLiteral("recPlayToggle"));
  m_recPlayBtn->setFixedWidth(72);
  m_recScrubSlider = new QSlider(Qt::Horizontal, recPage);
  m_recScrubSlider->setObjectName(QStringLiteral("recScrubSlider"));
  m_recScrubSlider->setRange(0, 0);
  m_recTimeLabel = new QLabel(QStringLiteral("0.0s"), recPage);
  m_recTimeLabel->setMinimumWidth(46);
  m_setTrimStartBtn = new QPushButton(i18n::tr("Set as Start"), recPage);
  m_setTrimStartBtn->setObjectName(QStringLiteral("recSetTrimStart"));
  m_setTrimEndBtn = new QPushButton(i18n::tr("Set as End"), recPage);
  m_setTrimEndBtn->setObjectName(QStringLiteral("recSetTrimEnd"));
  scrubRow->addWidget(m_recPlayBtn);
  scrubRow->addWidget(m_recScrubSlider, 1);
  scrubRow->addWidget(m_recTimeLabel);
  scrubRow->addWidget(m_setTrimStartBtn);
  scrubRow->addWidget(m_setTrimEndBtn);
  recLayout->addLayout(scrubRow);

  m_recPlayTimer = new QTimer(this);
  m_recPlayTimer->setInterval(200);
  connect(m_recPlayTimer, &QTimer::timeout, this, [this]() {
    if (m_recIntermediatePath.isEmpty() || m_recDurationMs <= 0) {
      stopPreviewPlayback();
      return;
    }
    const double speed
        = m_speedCombo ? qMax(0.25, m_speedCombo->currentData().toDouble())
                       : 1.0;
    const int startMs
        = m_trimStartSpin ? qRound(m_trimStartSpin->value() * 1000.0) : 0;
    const int endMs = (m_trimEndSpin && m_trimEndSpin->value() > 0.0)
                          ? qMin<int>(int(m_recDurationMs),
                                      qRound(m_trimEndSpin->value() * 1000.0))
                          : int(m_recDurationMs);
    const int lo    = qBound(0, startMs, qMax(0, endMs));
    const int hi    = qMax(lo, endMs);
    int nextMs = m_recScrubSlider->value() + qMax(50, qRound(200.0 * speed));
    if (nextMs > hi) { nextMs = lo; }
    m_recScrubSlider->setValue(nextMs);
    loadPreviewFrameAt(nextMs);
  });
  connect(m_recPlayBtn, &QPushButton::clicked, this, [this]() {
    if (m_recPlayTimer->isActive()) {
      stopPreviewPlayback();
    } else if (!m_recIntermediatePath.isEmpty() && m_recDurationMs > 0) {
      m_recPlayBtn->setText(i18n::tr("⏸ Pause"));
      m_recPlayTimer->start();
    }
  });
  connect(m_setTrimStartBtn, &QPushButton::clicked, this, [this]() {
    const double cur = m_recScrubSlider->value() / 1000.0;
    m_trimStartSpin->setValue(cur);
    if (m_trimEndSpin->value() > 0.0 && m_trimEndSpin->value() < cur) {
      m_trimEndSpin->setValue(0.0);
    }
  });
  connect(m_setTrimEndBtn, &QPushButton::clicked, this, [this]() {
    const double cur = m_recScrubSlider->value() / 1000.0;
    if (cur > m_trimStartSpin->value()) { m_trimEndSpin->setValue(cur); }
  });

  auto* trimRow = new QHBoxLayout();
  trimRow->setSpacing(6);
  m_trimStartSpin = new QDoubleSpinBox(recPage);
  m_trimStartSpin->setObjectName(QStringLiteral("recTrimStart"));
  m_trimStartSpin->setDecimals(1);
  m_trimStartSpin->setSingleStep(0.1);
  m_trimStartSpin->setSuffix(QStringLiteral("s"));
  m_trimStartSpin->setRange(0.0, 3600.0);
  m_trimEndSpin = new QDoubleSpinBox(recPage);
  m_trimEndSpin->setObjectName(QStringLiteral("recTrimEnd"));
  m_trimEndSpin->setDecimals(1);
  m_trimEndSpin->setSingleStep(0.1);
  m_trimEndSpin->setSuffix(QStringLiteral("s"));
  m_trimEndSpin->setSpecialValueText(i18n::tr("Tail"));
  m_trimEndSpin->setRange(0.0, 3600.0);
  m_speedCombo = new QComboBox(recPage);
  m_speedCombo->setObjectName(QStringLiteral("recSpeed"));
  for (const double sp : {0.25, 0.5, 1.0, 1.5, 2.0, 4.0}) {
    m_speedCombo->addItem(QStringLiteral("%1x").arg(sp, 0, 'g', 3), sp);
  }
  m_speedCombo->setCurrentIndex(2);
  m_recQualityCombo = new QComboBox(recPage);
  m_recQualityCombo->setObjectName(QStringLiteral("recQuality"));
  m_recQualityCombo->addItem(i18n::tr("Compact"), 0);
  m_recQualityCombo->addItem(i18n::tr("Balanced"), 1);
  m_recQualityCombo->addItem(i18n::tr("High Quality"), 2);
  m_recQualityCombo->addItem(i18n::tr("Ultra / Lossless"), 3);
  m_recQualityCombo->setCurrentIndex(2);
  trimRow->addWidget(new QLabel(i18n::tr("Start"), recPage));
  trimRow->addWidget(m_trimStartSpin);
  trimRow->addWidget(new QLabel(i18n::tr("End"), recPage));
  trimRow->addWidget(m_trimEndSpin);
  trimRow->addWidget(new QLabel(i18n::tr("Speed"), recPage));
  trimRow->addWidget(m_speedCombo);
  trimRow->addWidget(new QLabel(i18n::tr("Quality"), recPage));
  trimRow->addWidget(m_recQualityCombo);
  trimRow->addStretch(1);
  recLayout->addLayout(trimRow);

  auto* cropRow = new QHBoxLayout();
  cropRow->setSpacing(6);
  m_cropEnableBox = new QCheckBox(i18n::tr("Crop Frame"), recPage);
  m_cropEnableBox->setObjectName(QStringLiteral("recCropEnable"));
  m_cropXSpin = new QSpinBox(recPage);
  m_cropXSpin->setPrefix(QStringLiteral("X:"));
  m_cropXSpin->setRange(0, 16384);
  m_cropYSpin = new QSpinBox(recPage);
  m_cropYSpin->setPrefix(QStringLiteral("Y:"));
  m_cropYSpin->setRange(0, 16384);
  m_cropWSpin = new QSpinBox(recPage);
  m_cropWSpin->setPrefix(QStringLiteral("W:"));
  m_cropWSpin->setRange(2, 16384);
  m_cropHSpin = new QSpinBox(recPage);
  m_cropHSpin->setPrefix(QStringLiteral("H:"));
  m_cropHSpin->setRange(2, 16384);
  for (QSpinBox* s : {m_cropXSpin, m_cropYSpin, m_cropWSpin, m_cropHSpin}) {
    s->setEnabled(false);
  }
  connect(m_cropEnableBox, &QCheckBox::toggled, this, [this](bool on) {
    m_cropXSpin->setEnabled(on);
    m_cropYSpin->setEnabled(on);
    m_cropWSpin->setEnabled(on);
    m_cropHSpin->setEnabled(on);
    syncPreviewCropFromSpins();
  });
  for (QSpinBox* s : {m_cropXSpin, m_cropYSpin, m_cropWSpin, m_cropHSpin}) {
    connect(s, &QSpinBox::valueChanged, this, [this](int) {
      if (!m_syncingCrop) { syncPreviewCropFromSpins(); }
    });
  }
  m_recPreview->onCropChanged = [this](const QRect& r) {
    m_syncingCrop = true;
    m_cropEnableBox->setChecked(true);
    m_cropXSpin->setValue(r.x());
    m_cropYSpin->setValue(r.y());
    m_cropWSpin->setValue(r.width());
    m_cropHSpin->setValue(r.height());
    m_syncingCrop = false;
  };
  m_recPreview->onCropCleared = [this]() {
    m_syncingCrop = true;
    m_cropEnableBox->setChecked(false);
    m_syncingCrop = false;
  };
  cropRow->addWidget(m_cropEnableBox);
  cropRow->addWidget(m_cropXSpin);
  cropRow->addWidget(m_cropYSpin);
  cropRow->addWidget(m_cropWSpin);
  cropRow->addWidget(m_cropHSpin);
  cropRow->addStretch(1);
  recLayout->addLayout(cropRow);

  connect(m_recScrubSlider, &QSlider::valueChanged, this, [this](int ms) {
    m_recTimeLabel->setText(QStringLiteral("%1s").arg(ms / 1000.0, 0, 'f', 1));
  });
  connect(m_recScrubSlider, &QSlider::sliderPressed, this, [this]() {
    stopPreviewPlayback();
  });
  connect(m_recScrubSlider, &QSlider::sliderReleased, this, [this]() {
    loadPreviewFrameAt(m_recScrubSlider->value());
  });

  m_recInfo = new QLabel(recPage);
  m_recInfo->setTextFormat(Qt::PlainText);
  m_recInfo->setWordWrap(true);
  m_recInfo->setTextInteractionFlags(Qt::TextSelectableByMouse);
  recLayout->addWidget(m_recInfo);

  auto* recButtons = new QHBoxLayout();
  recButtons->setSpacing(ui::spec::gap);
  m_gif  = new QPushButton(i18n::tr("Export GIF…"), recPage);
  m_webp = new QPushButton(i18n::tr("Export Animated WebP…"), recPage);
  m_webp->setToolTip(
      i18n::tr("Lossless encoding with looping; ideal for preserving sharp "
               "text and gradients."));
  m_mp4 = new QPushButton(i18n::tr("Export MP4…"), recPage);
  m_mp4->setToolTip(
      i18n::tr("Prefer H.264; fall back to AV1 if libx264 is unavailable."));
  m_copyGif = new QPushButton(i18n::tr("Copy GIF"), recPage);
  m_copyGif->setIcon(ui::iconCopy());
  m_copyMp4 = new QPushButton(i18n::tr("Copy MP4"), recPage);
  m_copyMp4->setObjectName(QStringLiteral("copyMp4"));
  m_copyMp4->setIcon(ui::iconCopy());
  recButtons->addWidget(m_gif);
  recButtons->addWidget(m_webp);
  recButtons->addWidget(m_mp4);
  recButtons->addWidget(m_copyGif);
  recButtons->addWidget(m_copyMp4);
  recButtons->addStretch(1);
  recLayout->addLayout(recButtons);

  auto* recAuxRow = new QHBoxLayout();
  recAuxRow->setSpacing(ui::spec::gap);
  m_rerecord = new QPushButton(i18n::tr("Re-record Same Region"), recPage);
  m_rerecord->setObjectName(QStringLiteral("rerecordRegion"));
  m_rerecord->setEnabled(false);
  m_recoverRecording
      = new QPushButton(i18n::tr("Recover Interrupted Recording"), recPage);
  m_recoverRecording->setObjectName(QStringLiteral("recoverRecording"));
  m_recoverRecording->setVisible(false);
  m_discardRecording
      = new QPushButton(i18n::tr("Discard Unexported Recording"), recPage);
  m_discardRecording->setAutoDefault(false);
  recAuxRow->addWidget(m_rerecord);
  recAuxRow->addWidget(m_recoverRecording);
  recAuxRow->addWidget(m_discardRecording);
  recAuxRow->addStretch(1);
  recLayout->addLayout(recAuxRow);
  m_tabs->addTab(recPage, i18n::tr("Record"));

  auto* closeRow = new QHBoxLayout();
  closeRow->addStretch(1);
  auto* close = new QPushButton(i18n::tr("Close"), this);
  close->setIcon(ui::iconClose());
  closeRow->addWidget(close);
  layout->addLayout(closeRow);

  connect(close, &QPushButton::clicked, this, &QDialog::close);
  connect(m_shotCopy,
          &QPushButton::clicked,
          this,
          &SaveExportDialog::copyScreenshotRequested);
  connect(m_shotSave,
          &QPushButton::clicked,
          this,
          &SaveExportDialog::saveScreenshotRequested);
  connect(m_shotSaveAs,
          &QPushButton::clicked,
          this,
          &SaveExportDialog::saveScreenshotAsRequested);
  connect(m_shotExportConfigured, &QPushButton::clicked, this, [this]() {
    emit exportConfiguredRequested(selectedFormat(),
                                   selectedQuality(),
                                   preparedScreenshot());
  });
  connect(m_shotEdit,
          &QPushButton::clicked,
          this,
          &SaveExportDialog::editScreenshotRequested);
  connect(m_gif,
          &QPushButton::clicked,
          this,
          &SaveExportDialog::exportGifRequested);
  connect(m_webp,
          &QPushButton::clicked,
          this,
          &SaveExportDialog::exportWebpRequested);
  connect(m_mp4,
          &QPushButton::clicked,
          this,
          &SaveExportDialog::exportMp4Requested);
  connect(m_copyGif,
          &QPushButton::clicked,
          this,
          &SaveExportDialog::copyGifRequested);
  connect(m_copyMp4,
          &QPushButton::clicked,
          this,
          &SaveExportDialog::copyMp4Requested);
  connect(m_rerecord,
          &QPushButton::clicked,
          this,
          &SaveExportDialog::rerecordRequested);
  connect(m_recoverRecording,
          &QPushButton::clicked,
          this,
          &SaveExportDialog::recoverRecordingRequested);
  connect(m_discardRecording,
          &QPushButton::clicked,
          this,
          &SaveExportDialog::discardRecordingRequested);

  setScreenshot(QImage(), QString());
  setRecording(0, 0, QString(), false);
}

void SaveExportDialog::setScreenshot(const QImage&  image,
                                     const QString& savedPath) {
  m_sourceImage  = image;
  const bool has = !image.isNull();
  m_shotCopy->setEnabled(has);
  m_shotSave->setEnabled(has);
  m_shotSaveAs->setEnabled(has);
  m_shotExportConfigured->setEnabled(has);
  m_shotEdit->setEnabled(has);
  if (!has) {
    m_shotPreview->setPixmap(QPixmap());
    m_shotPreview->setText(
        i18n::tr("No screenshots yet (press shortcut to capture)"));
    m_shotInfo->clear();
    return;
  }
  m_syncingSize = true;
  m_widthSpin->setValue(image.width());
  m_heightSpin->setValue(image.height());
  m_syncingSize     = false;
  const int maxSide = 480;
  QImage    preview = image;
  if (preview.width() > maxSide || preview.height() > maxSide) {
    preview = preview.scaled(maxSide,
                             maxSide,
                             Qt::KeepAspectRatio,
                             Qt::SmoothTransformation);
  }
  m_shotPreview->setPixmap(QPixmap::fromImage(preview));
  m_shotInfo->setText(
      i18n::tr("Size: %1 × %2 px%3")
          .arg(image.width())
          .arg(image.height())
          .arg(savedPath.isEmpty()
                   ? QString()
                   : i18n::tr("  Saved: %1")
                         .arg(QFileInfo(savedPath).fileName())));
}

void SaveExportDialog::setRecording(int            frames,
                                    qint64         elapsedMs,
                                    const QString& note,
                                    bool           available) {
  m_gif->setEnabled(available);
  m_webp->setEnabled(available);
  m_mp4->setEnabled(available);
  m_copyGif->setEnabled(available);
  m_copyMp4->setEnabled(available);
  m_discardRecording->setEnabled(available);
  m_recPlayBtn->setEnabled(available);
  m_setTrimStartBtn->setEnabled(available);
  m_setTrimEndBtn->setEnabled(available);
  m_recScrubSlider->setEnabled(available);
  m_trimStartSpin->setEnabled(available);
  m_trimEndSpin->setEnabled(available);
  m_speedCombo->setEnabled(available);
  m_recQualityCombo->setEnabled(available);
  m_cropEnableBox->setEnabled(available);
  if (!available) {
    stopPreviewPlayback();
    m_recPreview->clearFrame(i18n::tr("No recordings pending export"));
    m_recIntermediatePath.clear();
    m_recInfo->setText(
        note.isEmpty()
            ? i18n::tr("No recordings pending export.\nThis page opens "
                       "automatically when recording finishes.")
            : note);
    return;
  }
  m_recInfo->setText(
      i18n::tr("Previous recording: %1 frames · ~%2 s\n%3\nSet start/end time, "
               "crop, speed, and quality as needed before exporting; cache is "
               "cleared automatically after export.")
          .arg(frames)
          .arg(elapsedMs / 1000.0, 0, 'f', 1)
          .arg(note));
}

void SaveExportDialog::setRecordingMedia(const QString& intermediatePath,
                                         const QSize&   frameSize,
                                         qint64         durationMs,
                                         const QImage&  initialPreview) {
  stopPreviewPlayback();
  m_recIntermediatePath = intermediatePath;
  m_recFrameSize        = frameSize;
  m_recDurationMs       = qMax<qint64>(0, durationMs);
  m_recScrubSlider->setRange(0, int(qMin<qint64>(m_recDurationMs, 3600000)));
  m_recScrubSlider->setValue(0);
  m_recTimeLabel->setText(QStringLiteral("0.0s"));
  const double secs = m_recDurationMs / 1000.0;
  m_trimStartSpin->setRange(0.0, qMax(0.1, secs));
  m_trimStartSpin->setValue(0.0);
  m_trimEndSpin->setRange(0.0, qMax(0.1, secs));
  m_trimEndSpin->setValue(0.0);
  m_syncingCrop = true;
  m_cropEnableBox->setChecked(false);
  if (frameSize.isValid()) {
    m_cropXSpin->setRange(0, qMax(0, frameSize.width() - 2));
    m_cropYSpin->setRange(0, qMax(0, frameSize.height() - 2));
    m_cropWSpin->setRange(2, qMax(2, frameSize.width()));
    m_cropHSpin->setRange(2, qMax(2, frameSize.height()));
    m_cropXSpin->setValue(0);
    m_cropYSpin->setValue(0);
    m_cropWSpin->setValue(frameSize.width());
    m_cropHSpin->setValue(frameSize.height());
  }
  m_syncingCrop = false;
  m_recPreview->setCropRect(false, QRect());
  QImage preview = initialPreview;
  if (preview.isNull() && !intermediatePath.isEmpty()) {
    preview
        = GifEncoder::extractPreviewFrame(intermediatePath, 0, QSize(480, 240));
  }
  if (!preview.isNull()) {
    m_recPreview->setFrame(preview, frameSize);
  } else {
    m_recPreview->clearFrame(i18n::tr(
        "Recording Preview (drag timeline to seek, drag on canvas to crop)"));
  }
}

void SaveExportDialog::stopPreviewPlayback() {
  if (m_recPlayTimer && m_recPlayTimer->isActive()) { m_recPlayTimer->stop(); }
  if (m_recPlayBtn) { m_recPlayBtn->setText(i18n::tr("▶ Play")); }
}

void SaveExportDialog::loadPreviewFrameAt(int ms) {
  if (m_recIntermediatePath.isEmpty()) { return; }
  const QImage frame = GifEncoder::extractPreviewFrame(m_recIntermediatePath,
                                                       ms,
                                                       QSize(480, 240));
  if (!frame.isNull()) { m_recPreview->setFrame(frame, m_recFrameSize); }
}

void SaveExportDialog::syncPreviewCropFromSpins() {
  if (!m_recPreview) { return; }
  m_recPreview->setCropRect(m_cropEnableBox && m_cropEnableBox->isChecked(),
                            QRect(m_cropXSpin->value(),
                                  m_cropYSpin->value(),
                                  m_cropWSpin->value(),
                                  m_cropHSpin->value()));
}

void SaveExportDialog::setRecoverableCount(int count) {
  if (!m_recoverRecording) { return; }
  m_recoverRecording->setVisible(count > 0);
  if (count > 0) {
    m_recoverRecording->setText(
        i18n::tr("Recover Interrupted Recording (%1)").arg(count));
  }
}

void SaveExportDialog::setCanRerecord(bool canRerecord) {
  if (m_rerecord) { m_rerecord->setEnabled(canRerecord); }
}

RecordingExportOptions SaveExportDialog::recordingExportOptions() const {
  RecordingExportOptions opts;
  if (m_trimStartSpin) {
    opts.startMs = qRound(m_trimStartSpin->value() * 1000.0);
  }
  if (m_trimEndSpin && m_trimEndSpin->value() > 0.0) {
    opts.endMs = qRound(m_trimEndSpin->value() * 1000.0);
  }
  if (m_cropEnableBox && m_cropEnableBox->isChecked()) {
    opts.cropRect = QRect(m_cropXSpin->value(),
                          m_cropYSpin->value(),
                          m_cropWSpin->value(),
                          m_cropHSpin->value());
  }
  if (m_speedCombo) { opts.speed = m_speedCombo->currentData().toDouble(); }
  if (m_recQualityCombo) {
    opts.quality = m_recQualityCombo->currentData().toInt();
  }
  return opts;
}

void SaveExportDialog::showPage(Page page) {
  m_tabs->setCurrentIndex(page == Page::Recording ? 1 : 0);
}

QString SaveExportDialog::selectedFormat() const {
  return m_formatCombo ? m_formatCombo->currentData().toString()
                       : QStringLiteral("png");
}

int SaveExportDialog::selectedQuality() const {
  return m_qualitySpin ? m_qualitySpin->value() : 92;
}

ExportResizeOptions SaveExportDialog::resizeOptions() const {
  ExportResizeOptions opts;
  if (!m_resizeMode) { return opts; }
  const int idx   = m_resizeMode->currentIndex();
  opts.mode       = idx == 1   ? ExportResizeOptions::Mode::Pixels
                    : idx == 2 ? ExportResizeOptions::Mode::Percent
                               : ExportResizeOptions::Mode::Original;
  opts.width      = m_widthSpin->value();
  opts.height     = m_heightSpin->value();
  opts.percent    = m_percentSpin->value();
  opts.keepAspect = m_keepAspectCheck->isChecked();
  return opts;
}

QImage SaveExportDialog::preparedScreenshot() const {
  return scaleImageForExport(m_sourceImage, resizeOptions());
}

void SaveExportDialog::showEvent(QShowEvent* event) {
  QDialog::showEvent(event);
  if (event->spontaneous()) { return; }
  applyAutoClick();
}

void SaveExportDialog::hideEvent(QHideEvent* event) {
  stopPreviewPlayback();
  QDialog::hideEvent(event);
}

void SaveExportDialog::applyAutoClick() {
  // Diagnostics/evidence: PINPIX_EXPORT_DIALOG_GRAB=/tmp/x.png -> grab window
  // image and exit (matches editor switch)
  const QString grabPath = qEnvironmentVariable("PINPIX_EXPORT_DIALOG_GRAB");
  if (!grabPath.isEmpty() && !m_autoClickDone) {
    m_autoClickDone = true;
    QTimer::singleShot(500, this, [this, grabPath]() {
      const bool ok = grab().save(grabPath);
      QTextStream(stdout) << "EXPORT_DIALOG_GRAB " << grabPath
                          << " ok=" << (ok ? 1 : 0) << " size=" << width()
                          << "x" << height() << "\n";
      QTextStream(stdout).flush();
      QCoreApplication::quit();
    });
    return;
  }
  // Acceptance: PINPIX_EXPORT_AUTOCLICK=gif|webp|mp4|copygif|copy|saveas|edit
  // Triggers the exact same path as clicking the button.
  if (m_autoClickDone) { return; }
  const QString name
      = qEnvironmentVariable("PINPIX_EXPORT_AUTOCLICK").toLower();
  if (name.isEmpty()) { return; }
  m_autoClickDone     = true;
  QPushButton* target = nullptr;
  if (name == QLatin1String("gif")) {
    target = m_gif;
  } else if (name == QLatin1String("webp")) {
    target = m_webp;
  } else if (name == QLatin1String("mp4")) {
    target = m_mp4;
  } else if (name == QLatin1String("copygif")) {
    target = m_copyGif;
  } else if (name == QLatin1String("copy")) {
    target = m_shotCopy;
  } else if (name == QLatin1String("saveas")) {
    target = m_shotSaveAs;
  } else if (name == QLatin1String("edit")) {
    target = m_shotEdit;
  }
  if (!target || !target->isEnabled()) { return; }
  QTextStream(stdout) << "EXPORT_DIALOG_AUTOCLICK " << name << "\n";
  QTextStream(stdout).flush();
  QTimer::singleShot(400, target, &QPushButton::click);
}

}  // namespace pinpix
