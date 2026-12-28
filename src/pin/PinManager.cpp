#include "pin/PinManager.h"

#include "backend/CaptureBackend.h"
#include "config/Settings.h"
#include "i18n/I18n.h"
#include "pin/LiveWindowFeed.h"
#include "pin/PinContent.h"
#include "pin/PinSession.h"
#include "util/Clipboard.h"
#include "util/Log.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QCursor>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QInputDialog>
#include <QSaveFile>
#include <QScreen>
#include <QTextStream>

#include <algorithm>

namespace pinpix {

namespace {

QString payloadSignature(const PinPayload& p) {
  QCryptographicHash hash(QCryptographicHash::Sha256);
  if (!p.text.isEmpty()) {
    hash.addData(QByteArrayLiteral("T:") + p.text.toUtf8());
  }
  if (!p.latex.isEmpty()) {
    hash.addData(QByteArrayLiteral("L:") + p.latex.toUtf8());
  }
  if (p.color.isValid()) {
    hash.addData(QByteArrayLiteral("C:")
                 + p.color.name(QColor::HexArgb).toUtf8());
  }
  for (const auto& u : p.files) {
    hash.addData(QByteArrayLiteral("F:") + u.toEncoded());
  }
  if (!p.animation.isEmpty()) {
    hash.addData(QByteArrayLiteral("A:") + p.animation.left(65536));
  } else if (!p.preview.isNull()) {
    hash.addData(QByteArray::number(p.preview.width()));
    hash.addData(QByteArray::number(p.preview.height()));
    const QImage sample = p.preview
                              .scaled(qMin(32, p.preview.width()),
                                      qMin(32, p.preview.height()),
                                      Qt::IgnoreAspectRatio,
                                      Qt::FastTransformation)
                              .convertToFormat(QImage::Format_ARGB32);
    hash.addData(
        QByteArrayView(reinterpret_cast<const char*>(sample.constBits()),
                       sample.sizeInBytes()));
  }
  return QString::fromLatin1(hash.result().toHex());
}

qsizetype stateBytes(const PinState& state) {
  auto bytes = state.content.estimatedBytes();
  if (state.payload) {
    const auto& payload = *state.payload;
    bytes += payload.animation.size()
             + (payload.text.size() + payload.html.size()) * 2;
    if (payload.preview.cacheKey() != state.content.base.cacheKey()) {
      bytes += payload.preview.sizeInBytes();
    }
    for (const auto& url : payload.files) { bytes += url.toEncoded().size(); }
  }
  return bytes;
}

}  // namespace

PinManager::PinManager(PinHost host, QObject* parent)
    : QObject(parent), m_host(std::move(host)) {
  if (m_host.settings) {
    m_sessionEnabled = m_host.settings->pinRestoreSession();
  }
}

PinManager::~PinManager() {
  destroyAllWindows();
}

void PinManager::onPinExternalEditFinished(PinWindow* origin) {
  if (origin && m_pins.contains(origin)) {
    origin->setProperty("editingExternally", false);
    if (!m_pinsHidden) { origin->showPin(); }
  }
}

void PinManager::prepareForQuit() {
  PinWindow::setApplicationExiting(true);
  for (const auto& pin : std::as_const(m_pins)) {
    if (pin) { pin->markClosingForQuit(); }
  }
}

void PinManager::destroyAllWindows() {
  const auto pins = m_pins;
  m_pins.clear();
  for (const auto& pin : pins) {
    if (pin) { pin->markClosingForQuit(); }
    delete pin.data();
  }
}

QPoint PinManager::pinAnchor() const {
  const QRect    interactive = m_host.interactiveGeometry();
  const QScreen* s           = QGuiApplication::screenAt(interactive.center());
  const QRect    a     = s ? s->availableGeometry() : m_host.virtualGeometry();
  const QString policy = m_host.settings ? m_host.settings->pinPlacementPolicy()
                                         : QStringLiteral("cascade");
  if (policy == QLatin1String("cursor")) { return QCursor::pos(); }
  if (policy == QLatin1String("center")) {
    return a.center() - QPoint(120, 80);
  }
  if (policy == QLatin1String("remember") && m_hasLastPinPos) {
    return m_lastPinPos;
  }
  const int offset = 24 * (m_pins.size() % 6);
  return a.topLeft() + QPoint(a.width() / 8 + offset, a.height() / 8 + offset);
}

void PinManager::pinClipboard() {
  QString    error;
  const auto payload = std::make_shared<PinPayload>(readPinPayload(&error));
  if (payload->isNull()) {
    emit errorOccurred(error);
    return;
  }
  const QString sig       = payloadSignature(*payload);
  const QString dupPolicy = m_host.settings
                                ? m_host.settings->pinDuplicatePolicy()
                                : QStringLiteral("allow");
  if (dupPolicy != QLatin1String("allow")) {
    for (const auto& existing : std::as_const(m_pins)) {
      if (existing && existing->property("clipboardSig").toString() == sig) {
        if (dupPolicy == QLatin1String("focus")) {
          existing->showPin();
          existing->raise();
          existing->activateWindow();
          return;
        }
        if (dupPolicy == QLatin1String("replace")) {
          existing->closePin();
          break;
        }
      }
    }
  }
  if (auto* pin = pinLayered(LayeredImage::flat(payload->preview),
                             pinAnchor(),
                             nullptr,
                             payload)) {
    pin->setProperty("clipboardSig", sig);
  }
}

void PinManager::pinImage(const QImage& image, const QPoint& anchorGlobal) {
  pinLayered(LayeredImage::flat(image), anchorGlobal);
}

PinWindow* PinManager::pinLayered(const LayeredImage& content,
                                  const QPoint&       anchorGlobal,
                                  const PinState*     state,
                                  std::shared_ptr<const PinPayload> payload) {
  if (content.isNull()) { return nullptr; }
  auto* pin = new PinWindow(content, anchorGlobal);
  if (pin->image().isNull()) {
    delete pin;
    emit errorOccurred(i18n::tr("Failed to composite pin"));
    return nullptr;
  }
  if (m_host.backend) {
    CaptureBackend* backend = m_host.backend;
    pin->setOutputScaleResolver([backend](const QScreen* screen) -> double {
      if (!backend || !screen) { return 0.0; }
      backend->refresh();
      const QVector<OutputInfo> outputs = backend->outputs();
      for (const OutputInfo& out : outputs) {
        if ((!screen->name().isEmpty() && out.name == screen->name())
            || out.logicalGeometry == screen->geometry()) {
          if (out.scale > 0.0) { return out.scale; }
        }
      }
      return screen->devicePixelRatio();
    });
    const auto outputs = backend->outputs();
    for (const OutputInfo& out : outputs) {
      if (out.logicalGeometry.contains(anchorGlobal) && out.scale > 0.0) {
        pin->setDisplayScaleOverride(out.scale);
        break;
      }
    }
  }
  pin->setPreferences(pinPreferences(), true);
  if (payload || (state && state->payload)) {
    pin->setPayload(payload ? payload : state->payload);
  }
  if (state) {
    pin->restoreState(*state);
  } else if (!m_activePinGroup.isEmpty()) {
    pin->setGroupName(m_activePinGroup);
  }
  if (!m_pinGroups.contains(pin->groupName())) {
    m_pinGroups.append(pin->groupName());
    emit groupsChanged(m_pinGroups, m_activePinGroup);
  }
  m_pinsHidden         = false;
  m_sessionSavedOnQuit = false;
  m_pins.append(pin);
  m_lastPinPos    = pin->pinRect().topLeft();
  m_hasLastPinPos = true;

  connect(pin, &PinWindow::editRequested, this, [this, pin](const QImage&) {
    emit editPinRequested(pin->layeredImage(), pin);
  });
  connect(pin, &PinWindow::duplicateRequested, this, [this, pin] {
    auto next = pin->snapshot();
    next.topLeft += QPoint(24, 24);
    next.locked = false;
    restorePinState(next);
  });
  connect(pin, &PinWindow::qrRequested, this, &PinManager::qrRequested);
  connect(pin, &PinWindow::ocrRequested, this, &PinManager::ocrRequested);
  connect(pin,
          &PinWindow::translateRequested,
          this,
          &PinManager::translateRequested);
  connect(pin, &PinWindow::hideOthersRequested, this, [this, pin]() {
    hideOtherPins(pin);
  });
  connect(pin,
          &PinWindow::hideSelectedRequested,
          this,
          &PinManager::hideSelectedPins);
  connect(pin, &PinWindow::moveToGroupRequested, this, [this, pin]() {
    bool        ok    = false;
    QStringList items = m_pinGroups;
    items << i18n::tr("New Group…");
    const QString chosen
        = QInputDialog::getItem(nullptr,
                                i18n::tr("Move Pin to Group"),
                                i18n::tr("Select target group:"),
                                items,
                                qMax(0, m_pinGroups.indexOf(pin->groupName())),
                                false,
                                &ok);
    if (!ok || chosen.isEmpty()) { return; }
    QString target = chosen;
    if (chosen == i18n::tr("New Group…")) {
      target = QInputDialog::getText(nullptr,
                                     i18n::tr("New Pin Group"),
                                     i18n::tr("Enter new group name:"),
                                     QLineEdit::Normal,
                                     QString(),
                                     &ok)
                   .trimmed();
      if (!ok || target.isEmpty()) { return; }
      createPinGroup(target);
    }
    movePinToGroup(pin, target);
  });
  connect(pin, &PinWindow::copyRequested, this, [](const QImage& img) {
    QTextStream out(stdout);
    QString     error;
    const bool  ok = Clipboard::copyImage(img, &error);
    out << (ok ? "PIN_COPY ok mime=image/png\n"
               : QStringLiteral("PIN_COPY_ERROR %1\n").arg(error));
    out.flush();
  });
  connect(pin, &PinWindow::saveRequested, this, [this](const QImage& img) {
    QTextStream   out(stdout);
    const QString path = m_host.settings->defaultSavePath();
    QString       error;
    const bool    ok = Settings::saveImage(path, img, &error);
    out << (ok ? QStringLiteral("PIN_SAVE ok path=%1\n").arg(path)
               : QStringLiteral("PIN_SAVE_ERROR %1\n").arg(error));
    out.flush();
  });
  connect(pin,
          &PinWindow::saveAnimationRequested,
          this,
          [this](const QByteArray& bytes, const QString& mime) {
            const auto suffix = mime == QStringLiteral("image/gif")
                                    ? QStringLiteral("gif")
                                : mime == QStringLiteral("image/webp")
                                    ? QStringLiteral("webp")
                                    : QStringLiteral("png");
            const auto path   = m_host.settings->defaultSavePath(suffix);
            QSaveFile  file(path);
            if (bytes.isEmpty()
                || !QDir().mkpath(QFileInfo(path).absolutePath())
                || !file.open(QIODevice::WriteOnly)
                || file.write(bytes) != bytes.size() || !file.commit()) {
              emit errorOccurred(i18n::tr("Failed to save animated image.")
                                 + file.errorString());
            } else {
              emit notificationRequested(
                  i18n::tr("Animated image saved to %1").arg(path));
            }
          });
  connect(pin, &PinWindow::closed, this, [this, pin]() {
    m_lastPinPos            = pin->pinRect().topLeft();
    m_hasLastPinPos         = true;
    PinState closedSnapshot = pin->snapshot();
    closedSnapshot.hidden   = false;
    rememberPin(std::move(closedSnapshot));
    m_pins.removeAll(pin);
    pin->deleteLater();
    QTextStream out(stdout);
    out << "PIN_CLOSED remaining=" << m_pins.size() << "\n";
    out.flush();
    if (m_pins.isEmpty()) { emit pinsEmptied(); }
  });

  if (state && state->hidden) {
    pin->hide();
  } else {
    pin->showPin();
  }
  QTextStream out(stdout);
  out << "PIN_CREATED " << pin->diagnostics() << " total=" << m_pins.size()
      << "\n";
  out.flush();
  return pin;
}

PinPreferences PinManager::pinPreferences() const {
  return {m_host.settings->pinZoomStep(),
          m_host.settings->pinZoomAnchor(),
          m_host.settings->pinDefaultOpacity(),
          m_host.settings->pinBorder(),
          m_host.settings->pinAutoOcr(),
          m_host.settings->pinLeftDblClickAction(),
          m_host.settings->pinMiddleClickAction(),
          m_host.settings->pinWheelAction(),
          m_host.settings->pinCtrlWheelAction()};
}

void PinManager::applySettings() {
  const auto preferences = pinPreferences();
  for (const auto& pin : std::as_const(m_pins)) {
    if (pin) { pin->setPreferences(preferences); }
  }
  const bool enabled = m_host.settings->pinRestoreSession();
  if (m_sessionEnabled && !enabled) {
    QString error;
    m_sessionReadFailed = false;
    if (!PinSession().clear(&error)) {
      emit errorOccurred(i18n::tr("Auto-saved pin cache was not cleared.")
                         + error);
    }
  }
  m_sessionEnabled = enabled;
}

void PinManager::startLivePin(const WindowInfo& target, const QRectF& region) {
  auto* feed = new LiveWindowFeed(m_host.backend, this);
  connect(feed,
          &LiveWindowFeed::stopped,
          this,
          [this, feed](const QString& reason) {
            feed->deleteLater();
            emit errorOccurred(i18n::tr("Live pin is not running.") + reason);
            if (m_host.isOneShot()) { emit livePinFailedInOneShot(); }
          });
  connect(feed,
          &LiveWindowFeed::frameReady,
          this,
          [this, feed, region](const QImage& frame, double scale) {
            feed->disconnect(this);
            auto content  = LayeredImage::flat(frame);
            content.scale = scale;
            auto* pin     = pinLayered(content, region.topLeft().toPoint());
            if (!pin) {
              feed->stop();
              feed->deleteLater();
              if (m_host.isOneShot()) { emit livePinFailedInOneShot(); }
              return;
            }
            if (m_host.isOneShot()) { m_quitWhenPinsClosed = true; }
            pin->attachFeed(feed);
          });
  feed->start(target, region);
}

void PinManager::rememberPin(PinState state) {
  static constexpr qsizetype budget = 256 * 1024 * 1024;
  const auto                 bytes  = stateBytes(state);
  if (state.content.isNull() || bytes > budget) {
    emit notificationRequested(
        i18n::tr("This pin exceeds the in-memory history limit and cannot be "
                 "restored once closed."));
    return;
  }
  state.closedAtMs = QDateTime::currentMSecsSinceEpoch();
  if (state.createdAtMs <= 0) { state.createdAtMs = state.closedAtMs; }
  m_closedPins.append(std::move(state));
  const int maxCount
      = m_host.settings ? m_host.settings->pinHistoryMaxCount() : 16;
  qsizetype used = 0;
  for (qsizetype i = m_closedPins.size(); i > 0; --i) {
    const auto current = stateBytes(m_closedPins.at(i - 1));
    if (m_closedPins.size() - i >= maxCount || current > budget - used) {
      m_closedPins.remove(0, i);
      break;
    }
    used += current;
  }
}

void PinManager::clearPinHistory() {
  m_closedPins.clear();
  emit notificationRequested(i18n::tr("Cleared closed-pin history"));
}

void PinManager::restorePinState(PinState state) {
  auto*    screen = QGuiApplication::screenAt(state.topLeft);
  QScreen* named  = nullptr;
  for (auto* out : QGuiApplication::screens()) {
    if (!state.outputName.isEmpty() && out->name() == state.outputName) {
      named = out;
      break;
    }
  }
  QPoint anchor = state.topLeft;
  if (named && named != screen) {
    anchor         = named->geometry().center();
    const auto box = named->geometry().adjusted(-24, -24, 24, 24);
    if (!box.contains(state.topLeft)) {
      state.topLeft = named->availableGeometry().topLeft() + QPoint(32, 32);
    }
  } else if (!screen && !named) {
    anchor = state.topLeft = pinAnchor();
    state.outputName.clear();
  }
  pinLayered(state.content, anchor, &state);
}

void PinManager::restorePin() {
  if (m_closedPins.isEmpty()) {
    emit errorOccurred(i18n::tr("No recoverable pins in this session."));
    return;
  }
  const QString order = m_host.settings ? m_host.settings->pinHistorySortOrder()
                                        : QStringLiteral("closed");
  if (order == QLatin1String("created")) {
    int bestIdx = m_closedPins.size() - 1;
    for (int i = 0; i < m_closedPins.size(); ++i) {
      if (m_closedPins.at(i).createdAtMs
          > m_closedPins.at(bestIdx).createdAtMs) {
        bestIdx = i;
      }
    }
    restorePinState(m_closedPins.takeAt(bestIdx));
  } else {
    restorePinState(m_closedPins.takeLast());
  }
}

void PinManager::createPinGroup(const QString& name) {
  const QString clean = name.trimmed();
  if (clean.isEmpty() || m_pinGroups.contains(clean)) { return; }
  m_pinGroups.append(clean);
  emit groupsChanged(m_pinGroups, m_activePinGroup);
}

void PinManager::switchPinGroup(const QString& name) {
  m_activePinGroup = name.trimmed();
  if (!m_activePinGroup.isEmpty() && !m_pinGroups.contains(m_activePinGroup)) {
    m_pinGroups.append(m_activePinGroup);
  }
  m_pinsHidden = false;
  for (const auto& pin : std::as_const(m_pins)) {
    if (!pin || pin->property("editingExternally").toBool()) { continue; }
    const bool show
        = m_activePinGroup.isEmpty() || pin->groupName() == m_activePinGroup;
    if (show) {
      pin->showPin();
    } else {
      pin->hide();
    }
  }
  emit groupsChanged(m_pinGroups, m_activePinGroup);
}

void PinManager::cycleOrSwitchPinGroup(const QString& group) {
  if (group.isEmpty() && m_pinGroups.size() > 1) {
    const int     idx = m_pinGroups.indexOf(m_activePinGroup);
    const QString next
        = idx < 0 ? m_pinGroups.first()
                  : (idx + 1 < m_pinGroups.size() ? m_pinGroups.at(idx + 1)
                                                  : QString());
    switchPinGroup(next);
  } else {
    switchPinGroup(group);
  }
}

void PinManager::movePinToGroup(PinWindow* pin, const QString& group) {
  if (!pin) { return; }
  const QString clean
      = group.trimmed().isEmpty() ? QStringLiteral("Default") : group.trimmed();
  createPinGroup(clean);
  pin->setGroupName(clean);
  if (!m_activePinGroup.isEmpty() && m_activePinGroup != clean) { pin->hide(); }
}

void PinManager::hideOtherPins(PinWindow* keep) {
  for (const auto& pin : std::as_const(m_pins)) {
    if (!pin || pin == keep || pin->property("editingExternally").toBool()) {
      continue;
    }
    pin->hide();
  }
  if (keep && !keep->isVisible()) { keep->showPin(); }
}

void PinManager::hideSelectedPins() {
  bool any = false;
  for (const auto& pin : std::as_const(m_pins)) {
    if (pin && pin->isSelected()) {
      pin->hide();
      pin->setSelected(false);
      any = true;
    }
  }
  if (!any) {
    emit notificationRequested(
        i18n::tr("No pins selected (Ctrl+Left-click pins to multi-select)"));
  }
}

void PinManager::toggleMousePenetration() {
  bool anyThrough = false;
  for (const auto& pin : std::as_const(m_pins)) {
    if (pin && pin->isClickThrough()) { anyThrough = true; }
  }
  for (const auto& pin : std::as_const(m_pins)) {
    if (pin) { pin->setClickThrough(!anyThrough); }
  }
}

int PinManager::saveAllPinImagesTo(const QString& dirPath) const {
  int  saved = 0;
  QDir dir(dirPath);
  if (!dir.mkpath(QStringLiteral("."))) { return 0; }
  for (int i = 0; i < m_pins.size(); ++i) {
    if (!m_pins.at(i)) { continue; }
    const QString path = dir.filePath(QStringLiteral("pin_%1.png").arg(i + 1));
    QString       err;
    if (Settings::saveImage(path, m_pins.at(i)->image(), &err)) { ++saved; }
  }
  return saved;
}

void PinManager::togglePins() {
  m_pinsHidden
      = std::any_of(m_pins.cbegin(), m_pins.cend(), [](const auto& pin) {
          return pin && pin->isVisible();
        });
  for (const auto& pin : std::as_const(m_pins)) {
    if (!pin || pin->property("editingExternally").toBool()) { continue; }
    if (m_pinsHidden) {
      pin->hide();
    } else {
      pin->showPin();
    }
  }
}

void PinManager::recoverPins() {
  m_pinsHidden = false;
  for (const auto& pin : std::as_const(m_pins)) {
    if (!pin || pin->property("editingExternally").toBool()) { continue; }
    pin->setClickThrough(false);
    if (!pin->isVisible()) { pin->showPin(); }
  }
}

void PinManager::closeAllPins() {
  const auto pins = m_pins;
  for (const auto& pin : pins) {
    if (pin) { pin->closePin(); }
  }
}

void PinManager::restoreSession() {
  if (!m_resident || !m_sessionEnabled) { return; }
  PinSession session;
  QString    error;
  const auto states = session.load(&error);
  if (!error.isEmpty()) {
    m_sessionReadFailed = true;
    emit errorOccurred(
        i18n::tr("Pin session was not restored; keeping original file.")
        + error);
    return;
  }
  for (const auto& state : states) { restorePinState(state); }
  QString visibleGroup;
  bool    multipleVisibleGroups = false;
  bool    hasHidden             = false;
  for (const auto& pin : std::as_const(m_pins)) {
    if (!pin) { continue; }
    if (!pin->isVisible()) {
      hasHidden = true;
      continue;
    }
    if (visibleGroup.isEmpty()) {
      visibleGroup = pin->groupName();
    } else if (visibleGroup != pin->groupName()) {
      multipleVisibleGroups = true;
    }
  }
  if (hasHidden && !visibleGroup.isEmpty() && !multipleVisibleGroups) {
    m_activePinGroup = visibleGroup;
    emit groupsChanged(m_pinGroups, m_activePinGroup);
  }
  if (!states.isEmpty() && !session.clear(&error)) {
    emit errorOccurred(
        i18n::tr("Pins restored, though the previous cache was kept.") + error);
  }
}

void PinManager::saveSession() {
  if (!m_resident || !m_sessionEnabled || m_sessionReadFailed
      || m_sessionSavedOnQuit || !m_host.settings->pinRestoreSession()) {
    return;
  }
  QVector<PinState> states;
  quint64           remaining = 64ull * 1024 * 1024;
  int               skipped   = 0;
  for (auto it = m_pins.crbegin(); it != m_pins.crend(); ++it) {
    if (!*it || (*it)->specialContent()) { continue; }
    const auto    state  = (*it)->snapshot();
    const auto    size   = state.content.base.size();
    const quint64 pixels = quint64(size.width()) * size.height();
    if (states.size() == 16 || pixels > remaining) {
      ++skipped;
      continue;
    }
    remaining -= pixels;
    states.prepend(state);
  }
  QString error;
  if (!PinSession().save(states, &error)) {
    SS_WARN() << "[pin] Failed to save pin session:" << error;
    emit notificationRequested(error);
  } else if (skipped) {
    const auto info
        = i18n::tr("%1 pins exceeded session capacity and were not saved.")
              .arg(skipped);
    SS_WARN() << info;
    emit notificationRequested(info);
  }
}

int PinManager::runPinFile(const QString& path) {
  QTextStream                 out(stdout);
  QString                     error;
  std::shared_ptr<PinPayload> payload;
  LayeredImage                image;
  const QString               suffix = QFileInfo(path).suffix();
  if (suffix.compare(QStringLiteral("pinpix"), Qt::CaseInsensitive) == 0
      || suffix.compare(QStringLiteral("pinkde"), Qt::CaseInsensitive) == 0) {
    image = m_host.loadEditableFile(path);
  } else {
    payload = std::make_shared<PinPayload>(
        localPinPayload(QFileInfo(path).absoluteFilePath(), &error));
    image = LayeredImage::flat(payload->preview);
  }
  if (image.isNull()) {
    out << "PIN_ERROR failed to read " << path << "\n";
    return 2;
  }
  const QRect virtualRect = m_host.virtualGeometry();
  m_quitWhenPinsClosed    = true;
  pinLayered(image, virtualRect.topLeft() + QPoint(120, 120), nullptr, payload);
  return QCoreApplication::exec();
}

}  // namespace pinpix
