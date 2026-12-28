#include "ui/Theme.h"

#include <QApplication>
#include <QFont>
#include <QPainter>
#include <QStyle>
#include <QtMath>

namespace pinpix::ui {

QIcon icon(const QStringList& names) {
  for (const QString& name : names) {
    const QIcon candidate = QIcon::fromTheme(name);
    if (!candidate.isNull() && !candidate.availableSizes().isEmpty()) {
      return candidate;
    }
    if (!candidate.isNull() && candidate.name().isEmpty() == false) {
      return candidate;
    }
  }
  return {};
}

QIcon icon(const QString& name) {
  return icon(QStringList{name});
}

QPixmap tintedIcon(const QIcon&  icon,
                   const QSize&  size,
                   qreal         dpr,
                   const QColor& color) {
  if (icon.isNull() || size.isEmpty() || !qIsFinite(dpr) || dpr <= 0) {
    return QPixmap();
  }
  // QIcon uses logical sizes. Allocate the backing pixels once and paint into
  // a fixed logical box; never multiply an icon request by DPR a second time.
  QPixmap pixmap(QSize(qCeil(size.width() * dpr), qCeil(size.height() * dpr)));
  pixmap.setDevicePixelRatio(dpr);
  pixmap.fill(Qt::transparent);
  QPainter    painter(&pixmap);
  const QRect box(QPoint(), size);
  painter.setClipRect(box);
  icon.paint(&painter, box, Qt::AlignCenter, QIcon::Normal, QIcon::Off);
  painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
  painter.fillRect(box, color);
  painter.end();
  return pixmap;
}

CardColors cardColors(const QPalette& palette) {
  CardColors colors;
  colors.card     = palette.color(QPalette::Window);
  colors.cardText = palette.color(QPalette::WindowText);
  colors.bar      = palette.color(QPalette::Window);
  colors.bar.setAlpha(235);
  colors.button      = palette.color(QPalette::Button);
  colors.buttonText  = palette.color(QPalette::ButtonText);
  colors.primary     = palette.color(QPalette::Highlight);
  colors.primaryText = palette.color(QPalette::HighlightedText);
  colors.border      = palette.color(QPalette::Mid);
  colors.frameOuter  = QColor(0, 0, 0);
  colors.frameOuter.setAlpha(spec::frameOuterAlpha);
  colors.frameInner = palette.color(QPalette::Highlight);
  colors.frameInner.setAlpha(spec::frameInnerAlpha);
  return colors;
}

void applyAppearance(const QString& themeMode,
                     const QString& fontFamily,
                     int            fontSizePt) {
  auto* app = qobject_cast<QApplication*>(QCoreApplication::instance());
  if (!app) { return; }

  if (themeMode == QLatin1String("dark")) {
    QPalette dark;
    dark.setColor(QPalette::Window, QColor(34, 37, 43));
    dark.setColor(QPalette::WindowText, QColor(235, 239, 244));
    dark.setColor(QPalette::Base, QColor(26, 28, 33));
    dark.setColor(QPalette::AlternateBase, QColor(42, 46, 54));
    dark.setColor(QPalette::ToolTipBase, QColor(28, 30, 36));
    dark.setColor(QPalette::ToolTipText, QColor(235, 239, 244));
    dark.setColor(QPalette::Text, QColor(235, 239, 244));
    dark.setColor(QPalette::Button, QColor(46, 50, 58));
    dark.setColor(QPalette::ButtonText, QColor(235, 239, 244));
    dark.setColor(QPalette::Highlight, QColor(0x3d, 0xae, 0xff));
    dark.setColor(QPalette::HighlightedText, QColor(18, 22, 28));
    dark.setColor(QPalette::Mid, QColor(72, 78, 88));
    dark.setColor(QPalette::PlaceholderText, QColor(154, 164, 178));
    app->setPalette(dark);
  } else if (themeMode == QLatin1String("light")) {
    QPalette light;
    light.setColor(QPalette::Window, QColor(246, 247, 249));
    light.setColor(QPalette::WindowText, QColor(28, 32, 38));
    light.setColor(QPalette::Base, QColor(255, 255, 255));
    light.setColor(QPalette::AlternateBase, QColor(236, 240, 245));
    light.setColor(QPalette::ToolTipBase, QColor(255, 255, 255));
    light.setColor(QPalette::ToolTipText, QColor(28, 32, 38));
    light.setColor(QPalette::Text, QColor(28, 32, 38));
    light.setColor(QPalette::Button, QColor(238, 241, 246));
    light.setColor(QPalette::ButtonText, QColor(28, 32, 38));
    light.setColor(QPalette::Highlight, QColor(0x1f, 0x88, 0xe5));
    light.setColor(QPalette::HighlightedText, QColor(255, 255, 255));
    light.setColor(QPalette::Mid, QColor(196, 204, 214));
    light.setColor(QPalette::PlaceholderText, QColor(108, 118, 130));
    app->setPalette(light);
  } else if (app->style()) {
    app->setPalette(app->style()->standardPalette());
  }

  if (!fontFamily.isEmpty() || fontSizePt > 0) {
    QFont f = app->font();
    if (!fontFamily.isEmpty()) { f.setFamily(fontFamily); }
    if (fontSizePt > 0) { f.setPointSize(qBound(8, fontSizePt, 24)); }
    app->setFont(f);
  }
}

QPixmap appIconPixmap(int size) {
  if (size <= 0) { return {}; }
  return appIcon().pixmap(size, size);
}

QIcon appIcon() {
  // Keep the full-resolution RGBA source for windows, tray and previews.
  static const QIcon bundledIcon(
      QStringLiteral(":/pinpix/resources/icons/pinpix.png"));
  return bundledIcon.isNull() ? iconCapture() : bundledIcon;
}

QIcon iconEdit() {
  return icon({QStringLiteral("document-edit"),
               QStringLiteral("edit-entry"),
               QStringLiteral("edit")});
}

QIcon iconSaveAs() {
  return icon(
      {QStringLiteral("document-save-as"), QStringLiteral("document-save")});
}

QIcon iconCopy() {
  return icon({QStringLiteral("edit-copy"), QStringLiteral("edit-duplicate")});
}

QIcon iconClose() {
  return icon({QStringLiteral("window-close"), QStringLiteral("dialog-close")});
}

QIcon iconRecord() {
  return icon({QStringLiteral("media-record"), QStringLiteral("camera-video")});
}

QIcon iconStop() {
  return icon(
      {QStringLiteral("media-playback-stop"), QStringLiteral("process-stop")});
}

QIcon iconCapture() {
  return icon({QStringLiteral("camera-photo"), QStringLiteral("camera")});
}

QIcon iconSettings() {
  return icon({QStringLiteral("settings-configure"),
               QStringLiteral("preferences-system")});
}

QIcon iconUndo() {
  return icon(
      {QStringLiteral("edit-undo"), QStringLiteral("edit-undo-history")});
}

QIcon iconRedo() {
  return icon(
      {QStringLiteral("edit-redo"), QStringLiteral("edit-redo-history")});
}

QIcon iconDelete() {
  return icon(
      {QStringLiteral("edit-delete"), QStringLiteral("edit-delete-remove")});
}

QIcon iconSave() {
  return icon({QStringLiteral("document-save")});
}

QIcon iconRefresh() {
  return icon({QStringLiteral("view-refresh")});
}

QIcon iconToolSelect() {
  return icon(
      {QStringLiteral("transform-move"), QStringLiteral("edit-select")});
}

QIcon iconToolArrow() {
  return icon({QStringLiteral("draw-arrow"), QStringLiteral("draw-line")});
}

QIcon iconToolRectangle() {
  return icon(
      {QStringLiteral("draw-rectangle"), QStringLiteral("draw-highlight")});
}

QIcon iconToolEllipse() {
  return icon({QStringLiteral("draw-circle"), QStringLiteral("draw-ellipse")});
}

QIcon iconToolPen() {
  return icon({QStringLiteral("draw-freehand"), QStringLiteral("draw-line")});
}

QIcon iconToolHighlight() {
  // Breeze provides draw-highlight (verified locally); the remaining names are
  // fallbacks for other themes
  return icon({QStringLiteral("draw-highlight"),
               QStringLiteral("draw-marker"),
               QStringLiteral("marker")});
}

QIcon iconToolBlur() {
  return icon({QStringLiteral("blur"),
               QStringLiteral("edit-blur"),
               QStringLiteral("image-filter")});
}

QIcon iconToolMosaic() {
  return icon({QStringLiteral("pixelate"),
               QStringLiteral("edit-pixelize"),
               QStringLiteral("mosaic")});
}

QIcon iconToolNumber() {
  return icon({QStringLiteral("draw-number"),
               QStringLiteral("format-number"),
               QStringLiteral("draw-text")});
}

QIcon iconToolText() {
  return icon({QStringLiteral("draw-text"), QStringLiteral("insert-text")});
}

}  // namespace pinpix::ui
