#include "overlay/OverlayLoupe.h"

#include "i18n/I18n.h"
#include "overlay/OverlayStyle.h"
#include "util/Clipboard.h"

#include <QFontMetrics>
#include <QKeyEvent>
#include <QPainter>
#include <QRect>

#include <cmath>

namespace pinpix {

using namespace overlay_style;

void OverlayLoupe::reset() {
  m_samplePixel    = QPoint(-1, -1);
  m_magnifier      = false;
  m_keyboardSample = false;
  m_colorFormat    = m_colorFormatTemplate.isEmpty() ? ColorFormat::Hex
                                                     : ColorFormat::Custom;
}

void OverlayLoupe::hide() {
  m_magnifier      = false;
  m_keyboardSample = false;
}

void OverlayLoupe::setColorFormatTemplate(const QString& tpl) {
  m_colorFormatTemplate = tpl.trimmed();
  if (!m_colorFormatTemplate.isEmpty()) { m_colorFormat = ColorFormat::Custom; }
}

QString OverlayLoupe::formatColor(const QColor&  color,
                                  ColorFormat    format,
                                  const QString& customTemplate,
                                  const QPoint&  pixel) {
  if (!color.isValid()) { return {}; }
  const QString hex  = color.name().toUpper();
  int           hslH = 0, hslS = 0, l = 0;
  int           hsvH = 0, hsvS = 0, v = 0;
  int           c = 0, m = 0, y = 0, k = 0;
  color.getHsl(&hslH, &hslS, &l);
  color.getHsv(&hsvH, &hsvS, &v);
  color.getCmyk(&c, &m, &y, &k);
  const int sPct    = qRound(hslS * 100.0 / 255.0);
  const int lPct    = qRound(l * 100.0 / 255.0);
  const int hsvSPct = qRound(hsvS * 100.0 / 255.0);
  const int vPct    = qRound(v * 100.0 / 255.0);
  const int cPct    = qRound(c * 100.0 / 255.0);
  const int mPct    = qRound(m * 100.0 / 255.0);
  const int yPct    = qRound(y * 100.0 / 255.0);
  const int kPct    = qRound(k * 100.0 / 255.0);
  const int hue     = qMax(0, hslH);
  const int hsvHue  = qMax(0, hsvH);

  if (format == ColorFormat::Custom && !customTemplate.isEmpty()) {
    QString out = customTemplate;
    out.replace(QStringLiteral("%HEX%"), hex);
    out.replace(QStringLiteral("%hex%"), hex.toLower());
    out.replace(QStringLiteral("%R%"), QString::number(color.red()));
    out.replace(QStringLiteral("%G%"), QString::number(color.green()));
    out.replace(QStringLiteral("%B%"), QString::number(color.blue()));
    out.replace(QStringLiteral("%RR%"),
                QStringLiteral("%1")
                    .arg(color.red(), 2, 16, QLatin1Char('0'))
                    .toUpper());
    out.replace(QStringLiteral("%GG%"),
                QStringLiteral("%1")
                    .arg(color.green(), 2, 16, QLatin1Char('0'))
                    .toUpper());
    out.replace(QStringLiteral("%BB%"),
                QStringLiteral("%1")
                    .arg(color.blue(), 2, 16, QLatin1Char('0'))
                    .toUpper());
    out.replace(QStringLiteral("%H%"), QString::number(hue));
    out.replace(QStringLiteral("%S%"), QString::number(sPct));
    out.replace(QStringLiteral("%L%"), QString::number(lPct));
    out.replace(QStringLiteral("%V%"), QString::number(vPct));
    out.replace(QStringLiteral("%C%"), QString::number(cPct));
    out.replace(QStringLiteral("%M%"), QString::number(mPct));
    out.replace(QStringLiteral("%Y%"), QString::number(yPct));
    out.replace(QStringLiteral("%K%"), QString::number(kPct));
    out.replace(QStringLiteral("%X%"), QString::number(pixel.x()));
    out.replace(QStringLiteral("%YPOS%"), QString::number(pixel.y()));
    return out;
  }

  switch (format) {
    case ColorFormat::Rgb:
      return QStringLiteral("rgb(%1, %2, %3)")
          .arg(color.red())
          .arg(color.green())
          .arg(color.blue());
    case ColorFormat::Hsl:
      return QStringLiteral("hsl(%1, %2%, %3%)").arg(hue).arg(sPct).arg(lPct);
    case ColorFormat::Hsv:
      return QStringLiteral("hsv(%1, %2%, %3%)")
          .arg(hsvHue)
          .arg(hsvSPct)
          .arg(vPct);
    case ColorFormat::Cmyk:
      return QStringLiteral("cmyk(%1%, %2%, %3%, %4%)")
          .arg(cPct)
          .arg(mPct)
          .arg(yPct)
          .arg(kPct);
    case ColorFormat::Hex:
    case ColorFormat::Custom:
      return hex;
  }
  return hex;
}

QString OverlayLoupe::sampleText(const QImage& physicalFrame) const {
  const QColor color = physicalFrame.pixelColor(m_samplePixel);
  return formatColor(color,
                     m_colorFormat,
                     m_colorFormatTemplate,
                     m_samplePixel);
}

bool OverlayLoupe::track(const QPointF& local,
                         const QImage&  physicalFrame,
                         double         frozenScale) {
  if (physicalFrame.isNull()) { return false; }
  const QPoint pixel(qBound(0,
                            int(std::floor(local.x() * frozenScale)),
                            physicalFrame.width() - 1),
                     qBound(0,
                            int(std::floor(local.y() * frozenScale)),
                            physicalFrame.height() - 1));
  const bool   dirty
      = m_keyboardSample || (m_magnifier && pixel != m_samplePixel);
  m_keyboardSample = false;
  m_samplePixel    = pixel;
  return dirty;
}

OverlayLoupe::KeyResult OverlayLoupe::handleKey(QKeyEvent*    event,
                                                const QImage& physicalFrame,
                                                bool          busyDrag,
                                                bool          applyToTool) {
  if (!physicalFrame.valid(m_samplePixel)
      || (event->modifiers() & (Qt::ControlModifier | Qt::MetaModifier))) {
    return {};
  }
  const int key = event->key();
  if (key == Qt::Key_Alt) {
    if (busyDrag) { return {KeyOutcome::Consumed, {}, {}}; }
    m_magnifier = true;
    return {KeyOutcome::Updated, {}, {}};
  }
  if (key == Qt::Key_Shift && (m_magnifier || m_keyboardSample)) {
    if (!event->isAutoRepeat()) {
      const int maxIdx = m_colorFormatTemplate.isEmpty() ? 4 : 5;
      const int next   = (int(m_colorFormat) + 1) % (maxIdx + 1);
      m_colorFormat    = static_cast<ColorFormat>(next);
    }
    return {KeyOutcome::Updated, {}, {}};
  }
  if (event->modifiers() & (Qt::ShiftModifier | Qt::AltModifier)) { return {}; }

  if (key == Qt::Key_X && (m_magnifier || m_keyboardSample)) {
    const QString coordText = QStringLiteral("%1, %2")
                                  .arg(m_samplePixel.x())
                                  .arg(m_samplePixel.y());
    if (Clipboard::copyText(coordText)) {
      return {KeyOutcome::Updated,
              {},
              i18n::tr("Copied coordinates: %1").arg(coordText)};
    }
    return {KeyOutcome::Consumed, {}, {}};
  }

  if (key == Qt::Key_C) {
    if (applyToTool) {
      return {KeyOutcome::ApplyColor,
              physicalFrame.pixelColor(m_samplePixel),
              {}};
    }
    if (Clipboard::copyText(sampleText(physicalFrame))) {
      return {KeyOutcome::CopiedAndClose, {}, {}};
    }
    return {KeyOutcome::Consumed, {}, {}};
  }

  // Move the sampling point by one physical pixel directly without warping the
  // Wayland cursor.
  QPoint delta;
  switch (key) {
    case Qt::Key_W:
      delta = QPoint(0, -1);
      break;
    case Qt::Key_A:
      delta = QPoint(-1, 0);
      break;
    case Qt::Key_S:
      delta = QPoint(0, 1);
      break;
    case Qt::Key_D:
      delta = QPoint(1, 0);
      break;
    default:
      return {};
  }
  if (physicalFrame.valid(m_samplePixel + delta)) { m_samplePixel += delta; }
  m_keyboardSample = true;
  return {KeyOutcome::Updated, {}, {}};
}

bool OverlayLoupe::handleKeyRelease(QKeyEvent* event) {
  if (event->key() == Qt::Key_Alt && !event->isAutoRepeat()) {
    m_magnifier      = false;
    m_keyboardSample = false;
    return true;
  }
  return false;
}

void OverlayLoupe::draw(QPainter&     painter,
                        const QImage& physicalFrame,
                        double        frozenScale,
                        const QSize&  surfaceSize,
                        bool          applyToTool) const {
  if ((!m_magnifier && !m_keyboardSample)
      || !physicalFrame.valid(m_samplePixel)) {
    return;
  }

  constexpr int cell   = 11;
  constexpr int cols   = 17;
  constexpr int rows   = 9;
  constexpr int pad    = 8;
  constexpr int gap    = 22;
  const QPoint  anchor = (QPointF(m_samplePixel) / frozenScale).toPoint();
  const QString hint
      = applyToTool
            ? i18n::tr("C: apply color · X: copy coords · Shift: switch format")
            : i18n::tr("C: copy color · X: copy coords · Shift: switch format");
  const QString      coords = QStringLiteral("%1, %2 px")
                                  .arg(m_samplePixel.x())
                                  .arg(m_samplePixel.y());
  const QFontMetrics metrics(painter.font());
  const int          line = metrics.height() + 3;
  const int   w = qMax(cols * cell, metrics.horizontalAdvance(hint)) + 2 * pad;
  const int   h = rows * cell + 3 * line + 3 * pad;
  const int   left = anchor.x() + gap + w <= surfaceSize.width()
                         ? anchor.x() + gap
                         : anchor.x() - gap - w;
  const int   top  = anchor.y() + gap + h <= surfaceSize.height()
                         ? anchor.y() + gap
                         : anchor.y() - gap - h;
  const QRect box(qBound(0, left, qMax(0, surfaceSize.width() - w)),
                  qBound(0, top, qMax(0, surfaceSize.height() - h)),
                  w,
                  h);
  painter.save();
  painter.setPen(QPen(kBarBorder, 1));
  painter.setBrush(kBarBg);
  painter.drawRoundedRect(box, 8, 8);
  const QRect grid(box.x() + (w - cols * cell) / 2,
                   box.y() + pad,
                   cols * cell,
                   rows * cell);
  const QRect source(m_samplePixel - QPoint(cols / 2, rows / 2),
                     QSize(cols, rows));
  const QRect visible = source.intersected(physicalFrame.rect());
  const QRect target(
      grid.topLeft() + (visible.topLeft() - source.topLeft()) * cell,
      visible.size() * cell);
  painter.setRenderHint(QPainter::SmoothPixmapTransform, false);
  painter.drawImage(target, physicalFrame, visible);
  painter.setPen(QColor(0, 0, 0, 76));
  for (int x = grid.left(); x <= grid.right(); x += cell) {
    painter.drawLine(x, grid.top(), x, grid.bottom());
  }
  for (int y = grid.top(); y <= grid.bottom(); y += cell) {
    painter.drawLine(grid.left(), y, grid.right(), y);
  }
  const QRect focus(grid.topLeft() + QPoint(cols / 2, rows / 2) * cell,
                    QSize(cell, cell));
  painter.setBrush(Qt::NoBrush);
  painter.setPen(QPen(Qt::black, 3));
  painter.drawRect(focus);
  painter.setPen(QPen(Qt::white, 1));
  painter.drawRect(focus);

  QRect label(box.x() + pad, grid.bottom() + pad, w - 2 * pad, line);
  painter.fillRect(QRect(label.x(), label.center().y() - 7, 15, 15),
                   physicalFrame.pixelColor(m_samplePixel));
  painter.drawText(label.adjusted(22, 0, 0, 0),
                   Qt::AlignVCenter | Qt::AlignLeft,
                   sampleText(physicalFrame));
  painter.setPen(kSizeTextColor);
  painter.drawText(label.translated(0, line), Qt::AlignCenter, coords);
  painter.drawText(label.translated(0, line * 2), Qt::AlignCenter, hint);
  painter.restore();
}

}  // namespace pinpix
