#include "i18n/I18n.h"
#include "pin/AnimatedPin.h"
#include "pin/LiveWindowFeed.h"
#include "pin/PinCard.h"
#include "pin/PinContent.h"
#include "pin/PinWindow.h"
#include "util/Clipboard.h"

#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QFileInfo>
#include <QGraphicsOpacityEffect>
#include <QGuiApplication>
#include <QHideEvent>
#include <QKeyEvent>
#include <QMimeData>
#include <QScreen>
#include <QShowEvent>

namespace pinpix {

void PinWindow::setPayload(std::shared_ptr<const PinPayload> payload) {
  if (!payload || payload->isNull() || specialContent() || isEditing()) {
    return;
  }
  m_payload = std::move(payload);
  if (!m_payload->animation.isEmpty()) {
    auto* player = new AnimatedPin(this);
    player->setVisible(isVisible());
    QString error;
    if (!player->open(m_payload->animation, &error)) {
      delete player;
      m_payload.reset();
      showFeedback(i18n::tr("Show First Frame · ") + error);
      return;
    }
    m_player = player;
    presentFrame(player->frame(), 1.);
    connect(player,
            &AnimatedPin::frameChanged,
            this,
            [this](const QImage& frame) {
              if (m_player) { presentFrame(frame, 1.); }
            });
    connect(player, &AnimatedPin::failed, this, [this](const QString& reason) {
      freezeFrame();
      showFeedback(reason);
    });
    updatePlayback();
    updateInputMask();
  } else if (!m_payload->files.isEmpty() || !m_payload->text.isEmpty()
             || !m_payload->html.isEmpty() || !m_payload->latex.isEmpty()
             || m_payload->color.isValid()) {
    attachCard();
  } else {
    m_payload.reset();
  }
}

void PinWindow::attachFeed(LiveWindowFeed* feed) {
  if (!feed || specialContent() || isEditing()) { return; }
  m_feed = feed;
  feed->setParent(this);
  connect(feed, &LiveWindowFeed::frameReady, this, &PinWindow::presentFrame);
  connect(feed, &LiveWindowFeed::stopped, this, [this](const QString& reason) {
    freezeFrame();
    showFeedback(i18n::tr("Frozen · ") + reason);
  });
  updatePlayback();
  updateInputMask();
  invalidateView();
}

void PinWindow::presentFrame(const QImage& image, double scale) {
  if (image.isNull() || m_closed || isEditing()) { return; }
  const double ratio = scale > 1 ? scale : devicePixelRatioF();
  const bool resized = image.size() != m_image.size() || ratio != m_pixelRatio;
  m_content          = LayeredImage::flat(image);
  m_content.scale    = scale;
  m_image            = image;
  m_pixelRatio       = ratio;
  if (resized) {
    m_thumbnail = m_savedThumb = {};
    clampOffset();
    updateInputMask();
  }
  invalidateView();
}

bool PinWindow::paused() const {
  return m_player ? m_player->paused() : m_livePaused;
}

void PinWindow::updatePlayback() {
  // Hidden, closed and menu-covered pins must not keep grabbing client
  // buffers or stepping an animation. Preserve the user's pause state.
  const bool active = !m_closed && isVisible() && !m_menuOpen;
  if (m_player) { m_player->setVisible(active); }
  if (m_feed) { m_feed->setPaused(!active || m_livePaused); }
}

void PinWindow::showEvent(QShowEvent* event) {
  QWidget::showEvent(event);
  syncAutoPixelRatio();
  updatePlayback();
  updateMediaGeometry();
  updateInputMask();
}

void PinWindow::hideEvent(QHideEvent* event) {
  QWidget::hideEvent(event);
  if (m_player) { m_player->setVisible(false); }
  if (m_feed) { m_feed->setPaused(true); }
}

void PinWindow::togglePlayback() {
  if (m_player) { m_player->setPaused(!m_player->paused()); }
  if (m_feed) { m_livePaused = !m_livePaused; }
  updatePlayback();
  updateInputMask();
  invalidateView();
}

QString PinWindow::mediaMessage() const {
  if (m_player) {
    return QStringLiteral("%1    %2 / %3    %4%")
        .arg(paused() ? i18n::tr("Pause") : i18n::tr("Animated"))
        .arg(m_player->frameIndex() + 1)
        .arg(m_player->frameCount())
        .arg(m_player->speed());
  }
  if (m_feed) {
    return paused() ? i18n::tr("Paused   Space to resume · Enter to freeze")
                    : i18n::tr("● Live   Space: pause · Enter: freeze");
  }
  return {};
}

void PinWindow::freezeFrame() {
  if (!specialContent()) { return; }
  if (m_player) {
    m_player->disconnect(this);
    m_player->stop();
    m_player->deleteLater();
    m_player = nullptr;
  }
  if (m_feed) {
    m_feed->disconnect(this);
    m_feed->stop();
    m_feed->deleteLater();
    m_feed = nullptr;
  }
  if (m_card) {
    m_card->disconnect(this);
    m_card->hide();
    m_card->deleteLater();
    m_card = nullptr;
  }
  m_payload.reset();
  m_livePaused = false;
  setMenuOpen(false);
  resetTextLayer();
  showFeedback(i18n::tr("Frozen · Space to annotate"));
}

void PinWindow::copyAnimation() {
  if (!m_player || !m_payload) { return; }
  // Prefer persistent clipboard handoff (wl-copy / xclip) so animated MIME
  // bytes survive after PinPix exits on X11/Wayland without a clipboard
  // manager. Fall back to QClipboard when no persistent tool is available.
  QString err;
  if (QGuiApplication::platformName() != QLatin1String("offscreen")
      && Clipboard::copyData(m_payload->animation,
                             m_payload->animationMime,
                             &err)) {
    showFeedback(i18n::tr("Copied animation"));
    return;
  }
  auto* clipboard = QGuiApplication::clipboard();
  if (!clipboard) { return; }
  auto* data = new QMimeData;
  data->setData(m_payload->animationMime, m_payload->animation);
  data->setImageData(m_image);
  clipboard->setMimeData(data);
  showFeedback(
      (!err.isEmpty() && !Clipboard::isWaylandSession())
          ? i18n::tr("Copied animation (session only; install xclip to persist "
                     "after exit)")
          : i18n::tr("Copied animation and current frame"));
}

bool PinWindow::mediaKey(QKeyEvent* event) {
  if (m_menuOpen) { return false; }
  const auto mods = event->modifiers() & ~Qt::KeypadModifier;
  const int  key  = event->key();
  if (m_card && m_card->handleKey(event)) { return true; }
  if (mods == Qt::NoModifier) {
    if (key == Qt::Key_Return || key == Qt::Key_Enter) {
      if (!event->isAutoRepeat()) { freezeFrame(); }
      return true;
    }
    if (key == Qt::Key_Space && !m_card) {
      if (!event->isAutoRepeat()) { togglePlayback(); }
      return true;
    }
    if (m_player) {
      if (key == Qt::Key_Left || key == Qt::Key_Right) {
        m_player->step(key == Qt::Key_Right ? 1 : -1);
        invalidateView();
        return true;
      }
      if (key == Qt::Key_Up || key == Qt::Key_Down || key == Qt::Key_R) {
        m_player->setSpeed(
            key == Qt::Key_R ? 100
                             : qRound(m_player->speed()
                                      * (key == Qt::Key_Up ? 1.5 : 1. / 1.5)));
        invalidateView();
        return true;
      }
    }
  }
  if (mods == (Qt::ControlModifier | Qt::ShiftModifier) && m_player) {
    if (key == Qt::Key_C) {
      activate(MenuItem::CopyFrame);
    } else if (key == Qt::Key_S) {
      activate(MenuItem::SaveAnimation);
    } else {
      return false;
    }
    return true;
  }
  return false;
}

void PinWindow::attachCard() {
  m_card = new PinCard(*m_payload, this);
  connect(m_card, &PinCard::contentChanged, this, &PinWindow::updateCard);
  connect(m_card,
          &PinCard::copyTextRequested,
          this,
          [this](const QString& text, const QString& html) {
            if (html.isEmpty()) {
              QString err;
              if (Clipboard::copyText(text, &err)) {
                showFeedback(i18n::tr("Copied"));
              } else {
                showFeedback(i18n::tr("Copy failed: %1").arg(err));
              }
              return;
            }
            auto* data = new QMimeData;
            data->setText(text);
            data->setHtml(html);
            QGuiApplication::clipboard()->setMimeData(data);
            showFeedback(i18n::tr("Copied"));
          });
  connect(m_card,
          &PinCard::copyFilesRequested,
          this,
          [this](const QList<QUrl>& files) {
            if (files.isEmpty()) { return; }
            QString err;
            if (QGuiApplication::platformName() != QLatin1String("offscreen")
                && Clipboard::copyFileUrls(files, &err)) {
              showFeedback(i18n::tr("Copied %1 file(s)").arg(files.size()));
              return;
            }
            auto* data = new QMimeData;
            data->setUrls(files);
            QGuiApplication::clipboard()->setMimeData(data);
            showFeedback(
                (!err.isEmpty() && !Clipboard::isWaylandSession())
                    ? i18n::tr("Copied %1 file(s) (session only; install xclip "
                               "to persist after exit)")
                          .arg(files.size())
                    : i18n::tr("Copied %1 file(s)").arg(files.size()));
          });
  connect(m_card,
          &PinCard::copyImageRequested,
          this,
          [this](const QImage& img) {
            emit copyRequested(img);
            showFeedback(i18n::tr("Copied as image"));
          });
  connect(m_card, &PinCard::openFileRequested, this, [this](const QUrl& url) {
    const QFileInfo fi(url.toLocalFile());
    if (!fi.exists()) {
      showFeedback(i18n::tr("File does not exist"));
      return;
    }
    if (QDesktopServices::openUrl(url)) {
      showFeedback(i18n::tr("File opened"));
    } else {
      showFeedback(i18n::tr("Failed to open file"));
    }
  });
  connect(m_card, &PinCard::openFolderRequested, this, [this](const QUrl& url) {
    const QFileInfo fi(url.toLocalFile());
    const QString   dirPath = fi.absolutePath();
    if (dirPath.isEmpty() || !QFileInfo::exists(dirPath)) {
      showFeedback(i18n::tr("Directory does not exist"));
      return;
    }
    if (QDesktopServices::openUrl(QUrl::fromLocalFile(dirPath))) {
      showFeedback(i18n::tr("Opened containing folder"));
    } else {
      showFeedback(i18n::tr("Failed to open folder"));
    }
  });
  connect(m_card, &PinCard::dragStarted, this, [this](QPoint global) {
    if (m_locked) {
      showFeedback(i18n::tr("Locked, press L to unlock"));
      return;
    }
    m_dragging     = true;
    m_dragOrigin   = m_offset;
    m_dragStartPos = global;
  });
  connect(m_card, &PinCard::dragged, this, [this](QPoint global) {
    if (!m_dragging) { return; }
    m_offset = m_dragOrigin + (global - m_dragStartPos);
    clampOffsetForDrag();
    updateInputMask();
    invalidateView();
  });
  connect(m_card, &PinCard::dragFinished, this, [this] {
    if (!m_dragging) { return; }
    m_dragging = false;
    finishCrossMonitorDrag(pinRectLocal().center());
  });
  connect(m_card, &PinCard::menuRequested, this, [this](QPoint global) {
    m_menuAnchor = mapFromGlobal(global);
    setFocus(Qt::MouseFocusReason);
    setMenuOpen(true);
  });
  connect(m_card,
          &PinCard::wheelRequested,
          this,
          [this](QPoint pos, double steps, Qt::KeyboardModifiers mods) {
            scrollView(mapFromGlobal(pos), steps, mods);
          });
  updateCard();
  placeInitially();
  updateMediaGeometry();
}

void PinWindow::updateCard() {
  m_image      = m_card->renderCard();
  m_content    = LayeredImage::flat(m_image);
  m_pixelRatio = 1.;
  clampOffset();
  updateInputMask();
  invalidateView();
}

void PinWindow::updateMediaGeometry() {
  if (!m_card) { return; }
  const bool active = !m_menuOpen && !m_through;
  if (active) {
    m_card->setGeometry(pinRectLocal());
    auto* effect
        = qobject_cast<QGraphicsOpacityEffect*>(m_card->graphicsEffect());
    if (m_opacity < 1.) {
      if (!effect) {
        effect = new QGraphicsOpacityEffect(m_card);
        m_card->setGraphicsEffect(effect);
      }
      effect->setOpacity(m_opacity);
    } else if (effect) {
      m_card->setGraphicsEffect(nullptr);
    }
  }
  if (m_card->isHidden() == active) { m_card->setVisible(active); }
}

}  // namespace pinpix
