#include <QPainter>
#include <QScreen>
#include <QWindow>
#include <cmath>
#include "i18n/I18n.h"
#include "pin/PinWindow.h"

namespace pinpix {

QImage applyPinImageFilter(const QImage& src, const PinImageFilter& filter) {
  if (src.isNull() || filter.isIdentity()) { return src; }
  QImage img = (src.format() == QImage::Format_ARGB32
                || src.format() == QImage::Format_RGB32)
                   ? src.copy()
                   : src.convertToFormat(QImage::Format_ARGB32);
  img.setDevicePixelRatio(src.devicePixelRatio());

  // Precompute 256-entry color LUT (combining invert, contrast, and brightness
  // for zero float ops in pixel hot loop)
  const double contrastParam = qBound(-100, filter.contrast, 100) * 2.55;
  const double contrastFactor
      = (259.0 * (contrastParam + 255.0)) / (255.0 * (259.0 - contrastParam));
  const double brightDelta = qBound(-100, filter.brightness, 100) * 2.55;
  quint8       lut[256];
  for (int i = 0; i < 256; ++i) {
    int v = filter.invert ? (255 - i) : i;
    if (filter.contrast != 0) {
      v = qBound(0, qRound(contrastFactor * (v - 128) + 128), 255);
    }
    if (filter.brightness != 0) { v = qBound(0, qRound(v + brightDelta), 255); }
    lut[i] = quint8(v);
  }

  const int  w        = img.width();
  const int  h        = img.height();
  const bool grayMode = filter.grayscale;
  for (int y = 0; y < h; ++y) {
    auto* row = reinterpret_cast<QRgb*>(img.scanLine(y));
    if (grayMode) {
      for (int x = 0; x < w; ++x) {
        const QRgb px = row[x];
        const int  g
            = (77 * qRed(px) + 150 * qGreen(px) + 29 * qBlue(px) + 128) >> 8;
        const quint8 out = lut[g];
        row[x] = (px & 0xff000000u) | (quint32(out) << 16) | (quint32(out) << 8)
                 | out;
      }
    } else {
      for (int x = 0; x < w; ++x) {
        const QRgb px = row[x];
        row[x]        = (px & 0xff000000u) | (quint32(lut[qRed(px)]) << 16)
                        | (quint32(lut[qGreen(px)]) << 8) | lut[qBlue(px)];
      }
    }
  }
  return img;
}

void PinWindow::setLayeredImage(const LayeredImage& content) {
  if (content.isNull()) { return; }
  const QImage composed = content.render();
  if (composed.isNull()) { return; }
  finishEditing(false);
  const auto oldSize = m_image.size();
  m_content          = content;
  m_image            = composed;
  m_showAnnotations  = true;
  m_unmarked         = {};
  rebuildFilteredCache();
  if (oldSize != composed.size()) { m_thumbnail = m_savedThumb = {}; }
  m_pixelRatio = content.scale > 1                ? content.scale
                 : m_image.devicePixelRatio() > 1 ? m_image.devicePixelRatio()
                                                  : devicePixelRatioF();
  resetTextLayer();
  clampOffset();
  updateInputMask();
  invalidateView();
}

void PinWindow::setPreferences(const PinPreferences& preferences,
                               bool                  initial) {
  m_preferences            = preferences;
  m_preferences.zoomStep   = qBound(1, preferences.zoomStep, 50);
  m_preferences.zoomAnchor = qBound(0, preferences.zoomAnchor, 2);
  if (initial) {
    m_opacity = qBound(10, preferences.defaultOpacity, 100) / 100.;
    m_border  = preferences.border;
    invalidateView();
  }
}

PinState PinWindow::snapshot() const {
  PinState state;
  state.content = m_content;
  state.payload = m_payload;
  state.topLeft
      = surfaceGeometry().topLeft() + (isEditing() ? m_editOffset : m_offset);
  state.outputName  = !m_hostScreenName.isEmpty()
                          ? m_hostScreenName
                          : (screen() ? screen()->name() : QString());
  state.zoom        = m_zoom;
  state.opacity     = m_opacity;
  state.locked      = m_locked;
  state.border      = m_border;
  state.hidden      = !isVisible();
  state.thumbnail   = isEditing() ? m_editThumbnail : m_thumbnail;
  state.topmost     = m_topmost;
  state.group       = m_group;
  state.filter      = m_filter;
  state.createdAtMs = m_createdAtMs;
  return state;
}

void PinWindow::restoreState(const PinState& state) {
  if (state.content.isNull() || m_closed) { return; }
  finishEditing(false);
  setMenuOpen(false);
  // The constructor normally already rendered the identical snapshot.
  if (state.content.base.cacheKey() != m_content.base.cacheKey()
      || state.content.orientation != m_content.orientation
      || state.content.scale != m_content.scale
      || state.content.layers.items() != m_content.layers.items()) {
    setLayeredImage(state.content);
  } else {
    m_content = state.content;
  }
  m_through         = false;
  m_showAnnotations = true;
  m_unmarked        = {};
  m_thumbnail
      = !state.thumbnail.isEmpty() && m_image.rect().contains(state.thumbnail)
            ? state.thumbnail
            : QRect();
  m_savedThumb = m_thumbnail;
  m_zoom
      = std::isfinite(state.zoom) ? qBound(0.000001, state.zoom, kMaxZoom) : 1.;
  m_opacity = std::isfinite(state.opacity)
                  ? qBound(kMinOpacity, state.opacity, 1.)
                  : 1.;
  m_locked  = state.locked;
  m_border  = state.border;
  m_topmost = state.topmost;
  if (!state.group.isEmpty()) { m_group = state.group; }
  m_filter = state.filter;
  if (state.createdAtMs > 0) { m_createdAtMs = state.createdAtMs; }
  rebuildFilteredCache();
  m_offset = state.topLeft - surfaceGeometry().topLeft();
  clampOffset();
  resetTextLayer();
  updateInputMask();
  invalidateView();
}

void PinWindow::setSelected(bool selected) {
  if (m_selected == selected) { return; }
  m_selected = selected;
  emit selectionToggled(m_selected);
  invalidateView();
}

void PinWindow::setGroupName(const QString& group) {
  m_group
      = group.trimmed().isEmpty() ? QStringLiteral("Default") : group.trimmed();
}

void PinWindow::setImageFilter(const PinImageFilter& filter) {
  if (m_filter == filter) { return; }
  m_filter = filter;
  rebuildFilteredCache();
  invalidateView();
}

void PinWindow::rebuildFilteredCache() {
  const QImage& base = m_showAnnotations ? m_image : m_unmarked;
  if (m_filter.isIdentity() || base.isNull()) {
    m_filteredImage = {};
  } else {
    m_filteredImage = applyPinImageFilter(base, m_filter);
  }
}

const QImage& PinWindow::displayImage() const {
  if (!m_filter.isIdentity() && !m_filteredImage.isNull()) {
    return m_filteredImage;
  }
  return m_showAnnotations ? m_image : m_unmarked;
}

QImage PinWindow::renderEffectImage() const {
  const QImage& src = displayImage();
  if (src.isNull()) { return {}; }
  const QRect crop       = sourceRect();
  const QSize targetSize = pinSize();
  const int   pad        = m_border ? 4 : 0;
  QImage      out(targetSize + QSize(pad * 2, pad * 2),
                  QImage::Format_ARGB32_Premultiplied);
  out.fill(Qt::transparent);
  QPainter painter(&out);
  painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
  painter.setOpacity(m_opacity);
  painter.drawImage(QRect(QPoint(pad, pad), targetSize), src, crop);
  if (m_border) {
    painter.setOpacity(1.0);
    painter.setPen(QPen(QColor(0, 0, 0, 160), 2));
    painter.drawRect(QRect(1, 1, out.width() - 2, out.height() - 2));
    painter.setPen(QPen(QColor(255, 255, 255, 180), 1));
    painter.drawRect(QRect(2, 2, out.width() - 4, out.height() - 4));
  }
  return out;
}

QRect PinWindow::sourceRect() const {
  return m_thumbnail.isEmpty() ? m_image.rect() : m_thumbnail;
}

void PinWindow::setThumbnail(const QRect& pixels) {
  if (!pixels.isEmpty() && !m_image.rect().contains(pixels)) { return; }
  const QRect old = sourceRect();
  if (m_textMode) { toggleTextMode(); }
  m_thumbnail = pixels == m_image.rect() ? QRect() : pixels;
  if (!m_thumbnail.isEmpty()) { m_savedThumb = m_thumbnail; }
  m_offset += (QPointF(sourceRect().topLeft() - old.topLeft())
               * (m_zoom / m_pixelRatio))
                  .toPoint();
  clampOffset();
  updateInputMask();
  invalidateView();
}

void PinWindow::toggleThumbnail() {
  if (m_locked) {
    showFeedback(i18n::tr("Locked, press L to unlock"));
    return;
  }
  if (!m_thumbnail.isEmpty()) {
    setThumbnail({});
    return;
  }
  if (m_savedThumb.isEmpty()) {
    auto box = m_image.rect();
    box.setSize(QSize(qBound(1, qRound(box.width() * .5), box.width()),
                      qBound(1, qRound(box.height() * .5), box.height())));
    box.moveCenter(m_image.rect().center());
    m_savedThumb = box;
  }
  setThumbnail(m_savedThumb);
  showFeedback(i18n::tr("Shift+Drag: pan detail · M: fit image"));
}

void PinWindow::applyCrop(const QPoint& position) {
  const auto   target   = pinRectLocal();
  const QRectF selected = QRectF(QPointF(m_cropStart), QPointF(position))
                              .normalized()
                              .intersected(QRectF(target));
  if (m_locked || selected.width() < 5 || selected.height() < 5) {
    invalidateView();
    return;
  }
  const auto   source = sourceRect();
  const auto   scaleX = double(source.width()) / target.width();
  const auto   scaleY = double(source.height()) / target.height();
  const QRectF crop(source.x() + (selected.x() - target.x()) * scaleX,
                    source.y() + (selected.y() - target.y()) * scaleY,
                    selected.width() * scaleX,
                    selected.height() * scaleY);
  const auto   pixels = crop.toAlignedRect().intersected(source);
  if (!pixels.isEmpty()) { setThumbnail(pixels); }
  showFeedback(i18n::tr("Shift+Drag: pan detail · M: fit image"));
}

void PinWindow::moveThumbnail(const QPoint& position) {
  const auto size  = pinSize();
  const auto delta = m_dragStartPos - position;
  const auto corner
      = m_panStart.topLeft()
        + QPoint(
            qRound(double(delta.x()) * m_panStart.width() / size.width()),
            qRound(double(delta.y()) * m_panStart.height() / size.height()));
  m_thumbnail.moveTopLeft(
      {qBound(0, corner.x(), m_image.width() - m_panStart.width()),
       qBound(0, corner.y(), m_image.height() - m_panStart.height())});
  m_savedThumb = m_thumbnail;
  invalidateView();
}

QRect PinWindow::recoveryRect() const {
  const int w = qMin(
      width(),
      qMax(110,
           fontMetrics().horizontalAdvance(i18n::tr("⠿  Exit Click-through"))
               + 28));
  const int  h   = qMin(height(), qMax(30, fontMetrics().height() + 12));
  const auto pin = pinRectLocal().intersected(rect());
  const int  x   = qBound(0, pin.center().x() - w / 2, qMax(0, width() - w));
  const int  y   = pin.top() >= h + 6                 ? pin.top() - h - 6
                   : pin.bottom() + 7 + h <= height() ? pin.bottom() + 7
                                                      : 0;
  return QRect(x, y, w, h);
}

void PinWindow::setClickThrough(bool enabled) {
  if (enabled == m_through || isEditing() || m_closed) { return; }
  setMenuOpen(false);
  if (m_textMode) { toggleTextMode(); }
  m_feedbackTimer.stop();
  m_through = enabled;
  if (enabled) {
    m_showAnnotations = true;
    m_unmarked        = {};
  }
  refreshCursor();
  updateInputMask();
  invalidateView();
}

void PinWindow::cancelPointerAction() {
  m_dragging = m_selecting = m_cropping = m_panning = m_recoveryPressed = false;
}

QRegion PinWindow::viewDamage() const {
  const auto pin = pinRectLocal();
  QRegion    area(pin.adjusted(-6, -6, 6, 6).intersected(rect()));
  if (m_menuOpen) { area += menuRectLocal().adjusted(-2, -2, 2, 2); }
  if (m_through) { area += recoveryRect().adjusted(-2, -2, 2, 2); }
  const QRect textBar = textActionBarRect();
  if (!textBar.isEmpty()) { area += textBar.adjusted(-2, -2, 2, 2); }
  const QRect badge = feedbackBadgeRect();
  if (!badge.isEmpty()) { area += badge.adjusted(-2, -2, 2, 2); }
  if (isAnimated() || isLive() || m_feedbackTimer.isActive()
      || (m_textMode && (m_recognizing || !m_textError.isEmpty()))) {
    const int   h       = fontMetrics().height() + 28;
    const QRect visible = pin.intersected(rect());
    area += QRect(0, visible.top() - h, width(), h + 4);
    area += QRect(0, visible.bottom() - h, width(), 2 * h + 4);
  }
  return area.intersected(rect());
}

void PinWindow::invalidateView() {
  updateMediaGeometry();
  const auto next = viewDamage();
  update(m_lastDamage | next);
  m_lastDamage = next;
}

}  // namespace pinpix
