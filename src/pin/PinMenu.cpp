// Custom-painted pin context menu: structure, layout hit-testing, rendering,
// and action dispatch
#include "pin/PinWindow.h"

#include "i18n/I18n.h"
#include "pin/AnimatedPin.h"
#include "pin/PinCard.h"
#include "pin/PinContent.h"

#include <QPainter>

#include <array>
#include <span>

namespace pinpix {

namespace {
using Item = PinWindow::MenuItem;

constexpr std::array kMenuOrder{Item::Copy,
                                Item::Save,
                                Item::Edit,
                                Item::FullEditor,
                                Item::Ocr,
                                Item::Qr,
                                Item::ToggleText,
                                Item::ToggleLock,
                                Item::Through,
                                Item::Thumbnail,
                                Item::TransformMenu,
                                Item::FilterMenu,
                                Item::ViewMenu,
                                Item::GroupMenu,
                                Item::Duplicate,
                                Item::SourceMenu,
                                Item::Close};
constexpr std::array kTransforms{Item::Back,
                                 Item::RotateLeft,
                                 Item::RotateRight,
                                 Item::FlipHorizontal,
                                 Item::FlipVertical,
                                 Item::ResetOrientation};
constexpr std::array kFilters{Item::Back,
                              Item::FilterGrayscale,
                              Item::FilterInvert,
                              Item::FilterBrighter,
                              Item::FilterDarker,
                              Item::FilterHigherContrast,
                              Item::FilterLowerContrast,
                              Item::FilterReset};
constexpr std::array kGroup{Item::Back,
                            Item::HideThis,
                            Item::HideOthers,
                            Item::HideSelected,
                            Item::MoveToGroup};
constexpr std::array kView{Item::Back,
                           Item::ToggleTopmost,
                           Item::ActualSize,
                           Item::Fit,
                           Item::ZoomIn,
                           Item::ZoomOut,
                           Item::MoreOpaque,
                           Item::LessOpaque,
                           Item::ToggleBorder,
                           Item::ToggleAnnotations};
constexpr std::array kSource{Item::Back,
                             Item::CopyEffect,
                             Item::SaveEffect,
                             Item::CopySource,
                             Item::SaveSource};
constexpr std::array kMoving{Item::Pause,
                             Item::PreviousFrame,
                             Item::NextFrame,
                             Item::Freeze,
                             Item::Copy,
                             Item::CopyFrame,
                             Item::SaveAnimation,
                             Item::Save,
                             Item::ToggleLock,
                             Item::Through,
                             Item::Thumbnail,
                             Item::ViewMenu,
                             Item::GroupMenu,
                             Item::Duplicate,
                             Item::Close};
constexpr std::array kLive{Item::Pause,
                           Item::Freeze,
                           Item::Copy,
                           Item::Save,
                           Item::ToggleLock,
                           Item::Through,
                           Item::Thumbnail,
                           Item::ViewMenu,
                           Item::GroupMenu,
                           Item::Close};
constexpr std::array kCards{Item::Copy,
                            Item::CopyFrame,
                            Item::SelectCardText,
                            Item::ToggleFormat,
                            Item::Freeze,
                            Item::Save,
                            Item::ToggleLock,
                            Item::Through,
                            Item::ViewMenu,
                            Item::GroupMenu,
                            Item::Duplicate,
                            Item::Close};
constexpr std::array kFileCard{Item::OpenPinFile,
                               Item::OpenPinFolder,
                               Item::Copy,
                               Item::CopyFrame,
                               Item::Freeze,
                               Item::Save,
                               Item::ToggleLock,
                               Item::Through,
                               Item::ViewMenu,
                               Item::GroupMenu,
                               Item::Duplicate,
                               Item::Close};
constexpr std::array kPlainCard{Item::Copy,
                                Item::CopyFrame,
                                Item::Freeze,
                                Item::Save,
                                Item::ToggleLock,
                                Item::Through,
                                Item::ViewMenu,
                                Item::GroupMenu,
                                Item::Duplicate,
                                Item::Close};
constexpr std::array kMediaView{Item::Back,
                                Item::ToggleTopmost,
                                Item::ActualSize,
                                Item::Fit,
                                Item::ZoomIn,
                                Item::ZoomOut,
                                Item::MoreOpaque,
                                Item::LessOpaque,
                                Item::ToggleBorder};

std::span<const Item> menuOrder(const PinWindow& pin,
                                Item             page,
                                bool             isText,
                                bool             isFile) {
  if (page == Item::GroupMenu) { return kGroup; }
  if (pin.specialContent() && page == Item::ViewMenu) { return kMediaView; }
  if (pin.isAnimated()) { return kMoving; }
  if (pin.isLive()) { return kLive; }
  if (pin.hasCard()) {
    if (isFile) { return kFileCard; }
    if (isText) { return kCards; }
    return kPlainCard;
  }
  if (page == Item::TransformMenu) { return kTransforms; }
  if (page == Item::FilterMenu) { return kFilters; }
  if (page == Item::ViewMenu) { return kView; }
  if (page == Item::SourceMenu) { return kSource; }
  return kMenuOrder;
}

constexpr int kMenuWidth     = 268;
constexpr int kMenuRowHeight = 32;
constexpr int kMenuPad       = 6;
const QColor  kMenuBg(26, 28, 33, 242);
const QColor  kMenuBorder(255, 255, 255, 34);
const QColor  kMenuHover(0x3d, 0xae, 0xff, 90);
const QColor  kMenuText(232, 236, 242);
}  // namespace

QRect PinWindow::menuRectLocal() const {
  if (!m_menuOpen) { return QRect(); }
  QRect       rect(m_menuAnchor, m_menuSize.boundedTo(size() - QSize(8, 8)));
  const QRect surface(0, 0, width(), height());
  if (rect.right() > surface.right() - 4) {
    rect.moveRight(surface.right() - 4);
  }
  if (rect.bottom() > surface.bottom() - 4) {
    rect.moveBottom(surface.bottom() - 4);
  }
  if (rect.left() < 4) { rect.moveLeft(4); }
  if (rect.top() < 4) { rect.moveTop(4); }
  return rect;
}

QVector<QPair<PinWindow::MenuItem, QRect>> PinWindow::menuItems() const {
  QVector<QPair<MenuItem, QRect>> items;
  const QRect                     menu = menuRectLocal();
  if (menu.isEmpty()) { return items; }
  const bool isFile    = m_card && m_card->isFileCard();
  const bool isText    = m_card && !isFile && !m_card->isFormulaCard()
                         && !m_payload->color.isValid()
                         && m_payload->files.isEmpty();
  const auto order     = menuOrder(*this, m_menuPage, isText, isFile);
  const int  rowHeight = (menu.height() - 2 * kMenuPad) / int(order.size());
  for (int i = 0; i < int(order.size()); ++i) {
    items.append({order[i],
                  QRect(menu.left() + kMenuPad,
                        menu.top() + kMenuPad + i * rowHeight,
                        menu.width() - 2 * kMenuPad,
                        rowHeight)});
  }
  return items;
}

PinWindow::MenuItem PinWindow::menuItemAt(const QPoint& localPos) const {
  if (!menuRectLocal().contains(localPos)) { return MenuItem::None; }
  for (const auto& item : menuItems()) {
    if (item.second.contains(localPos)) { return item.first; }
  }
  return MenuItem::None;
}

void PinWindow::setMenuOpen(bool open, MenuItem page) {
  m_menuOpen = open;
  m_menuPage = open ? page : MenuItem::None;
  updatePlayback();
  if (open) {
    const int rowHeight = qMax(kMenuRowHeight, fontMetrics().height() + 8);
    const int wideRow
        = qMax(fontMetrics().horizontalAdvance(
                   i18n::tr("Decrease Opacity  Ctrl+Wheel Down")),
               fontMetrics().horizontalAdvance(
                   i18n::tr("Image Filters (Grayscale/Invert/Brightness)  ›")));
    const bool isFile = m_card && m_card->isFileCard();
    const bool isText = m_card && !isFile && !m_card->isFormulaCard()
                        && !m_payload->color.isValid()
                        && m_payload->files.isEmpty();
    m_menuSize        = QSize(
        qMax(kMenuWidth, wideRow + 48),
        kMenuPad * 2
            + rowHeight * int(menuOrder(*this, page, isText, isFile).size()));
  }
  cancelPointerAction();
  m_hoverItem   = MenuItem::None;
  m_pressedItem = MenuItem::None;
  m_feedbackTimer.stop();
  refreshCursor();
  updateInputMask();
  invalidateView();
}

void PinWindow::paintMenu(QPainter& painter) const {
  const QRect menu = menuRectLocal();
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setPen(QPen(kMenuBorder, 1.0));
  painter.setBrush(kMenuBg);
  painter.drawRoundedRect(menu, 8, 8);

  const QVector<QPair<MenuItem, QRect>> items = menuItems();
  for (const auto& item : items) {
    if (item.first == m_hoverItem || item.first == m_pressedItem) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(m_pressedItem == item.first ? QColor(0x2f, 0x92, 0xdb)
                                                   : kMenuHover);
      painter.drawRoundedRect(item.second, 5, 5);
    }
    QString label;
    QString shortcut;
    switch (item.first) {
      case MenuItem::Copy:
        label    = m_textMode     ? i18n::tr("Copy Selected Text")
                   : m_card       ? i18n::tr("Copy Content")
                   : isAnimated() ? i18n::tr("Copy Animation & Current Frame")
                                  : i18n::tr("Copy Pin");
        shortcut = QStringLiteral("Ctrl+C");
        break;
      case MenuItem::Pause:
        label    = paused() ? i18n::tr("Continue") : i18n::tr("Pause");
        shortcut = i18n::tr("Space");
        break;
      case MenuItem::PreviousFrame:
      case MenuItem::NextFrame:
        label    = item.first == MenuItem::PreviousFrame
                       ? i18n::tr("Previous Frame")
                       : i18n::tr("Next Frame");
        shortcut = item.first == MenuItem::PreviousFrame ? QStringLiteral("←")
                                                         : QStringLiteral("→");
        break;
      case MenuItem::Freeze:
        label    = m_card ? i18n::tr("Convert to Static Image")
                          : i18n::tr("Freeze as Static Image");
        shortcut = i18n::tr("Enter");
        break;
      case MenuItem::CopyFrame:
        label = m_card ? i18n::tr("Copy as Image")
                       : i18n::tr("Copy Current Frame");
        if (!m_card) { shortcut = QStringLiteral("Ctrl+Shift+C"); }
        break;
      case MenuItem::SaveAnimation:
        label    = i18n::tr("Save Original Animation");
        shortcut = QStringLiteral("Ctrl+Shift+S");
        break;
      case MenuItem::SelectCardText:
        label    = m_card && m_card->textSelectable()
                       ? i18n::tr("Disable Text Selection")
                       : i18n::tr("Enable Text Selection");
        shortcut = QStringLiteral("E");
        break;
      case MenuItem::ToggleFormat:
        label    = m_card && m_card->ignoreFormatting()
                       ? i18n::tr("Restore Text Formatting")
                       : i18n::tr("Ignore Text Formatting");
        shortcut = QStringLiteral("F");
        break;
      case MenuItem::Save:
        label    = isAnimated() || isLive()
                       ? i18n::tr("Save Current Frame")
                       : i18n::tr("Save to Default Directory");
        shortcut = QStringLiteral("Ctrl+S");
        break;
      case MenuItem::Edit:
        label    = i18n::tr("In-Place Annotation");
        shortcut = i18n::tr("Space");
        break;
      case MenuItem::Qr:
        label    = i18n::tr("Scan QR Code");
        shortcut = QStringLiteral("Q");
        break;
      case MenuItem::Ocr:
        label    = i18n::tr("OCR Text");
        shortcut = QStringLiteral("O");
        break;
      case MenuItem::ToggleText:
        label    = m_textMode ? i18n::tr("Exit Text Selection")
                              : i18n::tr("Select Pin Text");
        shortcut = QStringLiteral("T");
        break;
      case MenuItem::ToggleLock:
        label    = m_locked ? i18n::tr("Unlock")
                            : i18n::tr("Lock position, size, and orientation");
        shortcut = QStringLiteral("L");
        break;
      case MenuItem::TransformMenu:
        label    = i18n::tr("Rotate & Flip");
        shortcut = QStringLiteral("›");
        break;
      case MenuItem::Back:
        label    = i18n::tr("‹ Back");
        shortcut = QStringLiteral("Esc");
        break;
      case MenuItem::RotateLeft:
        label    = i18n::tr("Rotate 90° Left");
        shortcut = QStringLiteral("Shift+R");
        break;
      case MenuItem::RotateRight:
        label    = i18n::tr("Rotate 90° Right");
        shortcut = QStringLiteral("R");
        break;
      case MenuItem::FlipHorizontal:
        label    = i18n::tr("Flip Horizontal");
        shortcut = QStringLiteral("H");
        break;
      case MenuItem::FlipVertical:
        label    = i18n::tr("Flip Vertically");
        shortcut = QStringLiteral("V");
        break;
      case MenuItem::ResetOrientation:
        label    = i18n::tr("Reset Rotation & Flip");
        shortcut = QStringLiteral("0");
        break;
      case MenuItem::ActualSize:
        label    = i18n::tr("Original Size (1:1)");
        shortcut = QStringLiteral("1 / Ctrl+0");
        break;
      case MenuItem::Fit:
        label    = i18n::tr("Fit to Screen");
        shortcut = QStringLiteral("F");
        break;
      case MenuItem::ZoomIn:
        label    = i18n::tr("Zoom In");
        shortcut = i18n::tr("Wheel Up");
        break;
      case MenuItem::ZoomOut:
        label    = i18n::tr("Zoom Out");
        shortcut = i18n::tr("Wheel Down");
        break;
      case MenuItem::MoreOpaque:
        label    = i18n::tr("Increase Opacity");
        shortcut = i18n::tr("Ctrl+Wheel Up");
        break;
      case MenuItem::LessOpaque:
        label    = i18n::tr("Decrease Opacity");
        shortcut = i18n::tr("Ctrl+Wheel Down");
        break;
      case MenuItem::Through:
        label    = i18n::tr("Click-through");
        shortcut = QStringLiteral("P");
        break;
      case MenuItem::Thumbnail:
        label    = m_thumbnail.isEmpty() ? i18n::tr("Thumbnail")
                                         : i18n::tr("Restore Full Pin");
        shortcut = i18n::tr("M / Right-Drag");
        break;
      case MenuItem::ViewMenu:
        label    = i18n::tr("Size, Opacity & Always on Top");
        shortcut = QStringLiteral("›");
        break;
      case MenuItem::ToggleTopmost:
        label    = m_topmost ? i18n::tr("Disable Always on Top")
                             : i18n::tr("Always on Top");
        shortcut = QStringLiteral("Ctrl+T");
        break;
      case MenuItem::FilterMenu:
        label    = i18n::tr("Image Filters (Gray/Invert/Tone)");
        shortcut = QStringLiteral("›");
        break;
      case MenuItem::FilterGrayscale:
        label = m_filter.grayscale ? i18n::tr("Disable Grayscale")
                                   : i18n::tr("Grayscale");
        break;
      case MenuItem::FilterInvert:
        label = m_filter.invert ? i18n::tr("Disable Invert")
                                : i18n::tr("Invert Colors");
        break;
      case MenuItem::FilterBrighter:
        label = i18n::tr("Increase Brightness (%1)").arg(m_filter.brightness);
        break;
      case MenuItem::FilterDarker:
        label = i18n::tr("Decrease Brightness (%1)").arg(m_filter.brightness);
        break;
      case MenuItem::FilterHigherContrast:
        label = i18n::tr("Increase Contrast (%1)").arg(m_filter.contrast);
        break;
      case MenuItem::FilterLowerContrast:
        label = i18n::tr("Decrease Contrast (%1)").arg(m_filter.contrast);
        break;
      case MenuItem::FilterReset:
        label = i18n::tr("Reset All Filters");
        break;
      case MenuItem::GroupMenu: {
        const QString grp = (m_group == QStringLiteral("Default"))
                                ? i18n::tr("Default")
                                : m_group;
        label             = i18n::tr("Groups & Multi-Select (%1)").arg(grp);
        shortcut          = QStringLiteral("›");
        break;
      }
      case MenuItem::HideThis:
        label = i18n::tr("Hide Current Pin");
        break;
      case MenuItem::HideOthers:
        label = i18n::tr("Show Only This Pin (Hide Others)");
        break;
      case MenuItem::HideSelected:
        label = i18n::tr("Hide Selected Pins");
        break;
      case MenuItem::MoveToGroup:
        label = i18n::tr("Move to Group…");
        break;
      case MenuItem::OpenPinFile:
        label    = i18n::tr("Open File");
        shortcut = i18n::tr("O / Double-click");
        break;
      case MenuItem::OpenPinFolder:
        label    = i18n::tr("Open Containing Folder");
        shortcut = QStringLiteral("Shift+O");
        break;
      case MenuItem::SourceMenu:
        label    = i18n::tr("Original & Pin Effects");
        shortcut = QStringLiteral("›");
        break;
      case MenuItem::CopyEffect:
        label = i18n::tr("Copy Pin Effect (with scale/filters)");
        break;
      case MenuItem::SaveEffect:
        label = i18n::tr("Save Pin with Effects (Scale/Filters)");
        break;
      case MenuItem::CopySource:
        label = i18n::tr("Copy Unredacted Original");
        break;
      case MenuItem::SaveSource:
        label = i18n::tr("Save Unredacted Original");
        break;
      case MenuItem::ToggleAnnotations:
        label = m_showAnnotations ? i18n::tr("View Unredacted Original")
                                  : i18n::tr("Restore Annotations");
        break;
      case MenuItem::ToggleBorder:
        label = m_border ? i18n::tr("Hide Border") : i18n::tr("Show Border");
        break;
      case MenuItem::Duplicate:
        label    = i18n::tr("Duplicate Pin");
        shortcut = QStringLiteral("Ctrl+D");
        break;
      case MenuItem::FullEditor:
        label    = i18n::tr("Layer Editor");
        shortcut = QStringLiteral("Ctrl+E");
        break;
      case MenuItem::Close:
        label = i18n::tr("Close Pin");
        if (!m_textMode) { shortcut = i18n::tr("Double-click / Esc"); }
        break;
      case MenuItem::None:
        break;
    }
    const QRect row = item.second.adjusted(10, 0, -10, 0);
    const int   space
        = qMax(0, row.width() - fontMetrics().horizontalAdvance(shortcut) - 10);
    painter.setPen(kMenuText);
    painter.drawText(row,
                     Qt::AlignVCenter | Qt::AlignLeft,
                     fontMetrics().elidedText(label, Qt::ElideRight, space));
    painter.setPen(QColor(188, 201, 218));
    painter.drawText(row, Qt::AlignVCenter | Qt::AlignRight, shortcut);
  }
}

void PinWindow::activate(MenuItem item) {
  const bool submenu
      = item == MenuItem::TransformMenu || item == MenuItem::SourceMenu
        || item == MenuItem::ViewMenu || item == MenuItem::FilterMenu
        || item == MenuItem::GroupMenu;
  setMenuOpen(submenu || item == MenuItem::Back,
              submenu ? item : MenuItem::None);
  const QPoint center = pinRectLocal().intersected(rect()).center();
  if (specialContent()
      && (item == MenuItem::RotateLeft || item == MenuItem::RotateRight
          || item == MenuItem::FlipHorizontal || item == MenuItem::FlipVertical
          || item == MenuItem::ResetOrientation || item == MenuItem::ToggleText
          || (item == MenuItem::Thumbnail && m_card))) {
    showFeedback(i18n::tr("Press Enter first to convert to static image"));
    return;
  }
  switch (item) {
    case MenuItem::TransformMenu:
    case MenuItem::FilterMenu:
    case MenuItem::GroupMenu:
    case MenuItem::ViewMenu:
    case MenuItem::SourceMenu:
    case MenuItem::Back:
      break;
    case MenuItem::ToggleTopmost:
      setTopmost(!m_topmost);
      break;
    case MenuItem::FilterGrayscale: {
      PinImageFilter f = m_filter;
      f.grayscale      = !f.grayscale;
      setImageFilter(f);
      showFeedback(f.grayscale ? i18n::tr("Grayscale filter enabled")
                               : i18n::tr("Grayscale filter disabled"));
      break;
    }
    case MenuItem::FilterInvert: {
      PinImageFilter f = m_filter;
      f.invert         = !f.invert;
      setImageFilter(f);
      showFeedback(f.invert ? i18n::tr("Color inversion enabled")
                            : i18n::tr("Color inversion disabled"));
      break;
    }
    case MenuItem::FilterBrighter:
    case MenuItem::FilterDarker: {
      PinImageFilter f = m_filter;
      f.brightness
          = qBound(-100,
                   f.brightness + (item == MenuItem::FilterBrighter ? 15 : -15),
                   100);
      setImageFilter(f);
      showFeedback(i18n::tr("Brightness %1").arg(f.brightness));
      break;
    }
    case MenuItem::FilterHigherContrast:
    case MenuItem::FilterLowerContrast: {
      PinImageFilter f = m_filter;
      f.contrast       = qBound(
          -100,
          f.contrast + (item == MenuItem::FilterHigherContrast ? 15 : -15),
          100);
      setImageFilter(f);
      showFeedback(i18n::tr("Contrast %1").arg(f.contrast));
      break;
    }
    case MenuItem::FilterReset:
      setImageFilter({});
      showFeedback(i18n::tr("All filters reset"));
      break;
    case MenuItem::HideThis:
      hide();
      break;
    case MenuItem::HideOthers:
      emit hideOthersRequested();
      break;
    case MenuItem::HideSelected:
      emit hideSelectedRequested();
      break;
    case MenuItem::MoveToGroup:
      emit moveToGroupRequested();
      break;
    case MenuItem::OpenPinFile:
      if (m_card) { m_card->openSelectedFile(); }
      break;
    case MenuItem::OpenPinFolder:
      if (m_card) { m_card->openSelectedFolder(); }
      break;
    case MenuItem::RotateLeft:
    case MenuItem::RotateRight:
    case MenuItem::FlipHorizontal:
    case MenuItem::FlipVertical:
    case MenuItem::ResetOrientation:
      transformImage(item);
      break;
    case MenuItem::Pause:
      togglePlayback();
      break;
    case MenuItem::Freeze:
      freezeFrame();
      break;
    case MenuItem::PreviousFrame:
    case MenuItem::NextFrame:
      if (m_player) {
        m_player->step(item == MenuItem::PreviousFrame ? -1 : 1);
      }
      break;
    case MenuItem::CopyFrame:
      emit copyRequested(m_image);
      break;
    case MenuItem::SaveAnimation:
      if (m_player && m_payload) {
        emit saveAnimationRequested(m_payload->animation,
                                    m_payload->animationMime);
      }
      break;
    case MenuItem::SelectCardText:
      if (m_card) { m_card->setTextSelectable(!m_card->textSelectable()); }
      break;
    case MenuItem::ToggleFormat:
      if (m_card) { m_card->setIgnoreFormatting(!m_card->ignoreFormatting()); }
      break;
    case MenuItem::Copy:
      if (m_card) {
        m_card->copy();
      } else if (m_player) {
        copyAnimation();
      } else if (m_textMode) {
        copySelectedText();
      } else {
        emit copyRequested(m_image);
      }
      break;
    case MenuItem::Save:
      emit saveRequested(m_image);
      break;
    case MenuItem::Edit:
      beginEditing();
      break;
    case MenuItem::FullEditor:
      openFullEditor();
      break;
    case MenuItem::Through:
      setClickThrough(!m_through);
      break;
    case MenuItem::Thumbnail:
      toggleThumbnail();
      break;
    case MenuItem::ToggleBorder:
      m_border = !m_border;
      invalidateView();
      break;
    case MenuItem::ToggleAnnotations:
      if (m_textMode) { toggleTextMode(); }
      m_showAnnotations = !m_showAnnotations;
      m_unmarked        = m_showAnnotations ? QImage() : m_content.renderBase();
      rebuildFilteredCache();
      showFeedback(m_showAnnotations
                       ? i18n::tr("Annotations shown")
                       : i18n::tr("Previewing unredacted original · Default "
                                  "copy still includes annotations"));
      break;
    case MenuItem::CopyEffect:
      emit copyRequested(renderEffectImage());
      showFeedback(i18n::tr("Copied pin effect"));
      break;
    case MenuItem::SaveEffect:
      emit saveRequested(renderEffectImage());
      break;
    case MenuItem::CopySource:
      emit copyRequested(m_content.base);
      break;
    case MenuItem::SaveSource:
      emit saveRequested(m_content.base);
      break;
    case MenuItem::Duplicate:
      emit duplicateRequested();
      break;
    case MenuItem::Qr:
      emit qrRequested(m_image);
      break;
    case MenuItem::Ocr:
      emit ocrRequested(m_image);
      break;
    case MenuItem::ToggleText:
      toggleTextMode();
      break;
    case MenuItem::ToggleLock:
      m_locked = !m_locked;
      refreshCursor();
      showFeedback(m_locked ? i18n::tr("Locked, press L to unlock")
                            : i18n::tr("Unlocked"));
      break;
    case MenuItem::ZoomIn:
      setZoomAnchored(m_zoom * zoomStep(), center);
      break;
    case MenuItem::ZoomOut:
      setZoomAnchored(m_zoom / zoomStep(), center);
      break;
    case MenuItem::ActualSize:
      setZoomAnchored(1.0, center);
      break;
    case MenuItem::Fit:
      setZoomAnchored(fitZoom(), center);
      if (!m_locked) {
        m_offset = QPoint((width() - pinSize().width()) / 2,
                          (height() - pinSize().height()) / 2);
        updateInputMask();
        invalidateView();
      }
      break;
    case MenuItem::MoreOpaque:
      changeOpacity(1);
      break;
    case MenuItem::LessOpaque:
      changeOpacity(-1);
      break;
    case MenuItem::Close:
      closePin();
      break;
    case MenuItem::None:
      break;
  }
}

}  // namespace pinpix
