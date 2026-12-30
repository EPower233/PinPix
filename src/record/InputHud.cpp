#ifdef _WIN32
#include "record/InputHud.h"

namespace pinpix {

InputHudOverlay::InputHudOverlay(QObject* parent) : QObject(parent) {}
InputHudOverlay::~InputHudOverlay() = default;
void InputHudOverlay::setRegion(const QRectF&, double) {}
void InputHudOverlay::setEnabled(bool) { m_enabled = false; }
void InputHudOverlay::start() {}
void InputHudOverlay::stop() {}
void InputHudOverlay::clear() {}
void InputHudOverlay::recordClick(const QPointF&, Qt::MouseButton, qint64) {}
void InputHudOverlay::recordKey(const QString&, qint64) {}
void InputHudOverlay::compositeOnto(QImage&, qint64) const {}
QString InputHudOverlay::formatKeyEvent(int, Qt::KeyboardModifiers,
                                        const QString&) { return {}; }
bool InputHudOverlay::evdevAvailable() { return false; }
QString InputHudOverlay::evdevKeyName(unsigned short) { return {}; }
bool InputHudOverlay::eventFilter(QObject*, QEvent*) { return false; }

}  // namespace pinpix

#else
#include "record/InputHud.h"

#include "util/Log.h"

#include <QCoreApplication>
#include <QCursor>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFontMetricsF>
#include <QKeyEvent>
#include <QKeySequence>
#include <QMouseEvent>
#include <QPainter>

#include <fcntl.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <unistd.h>

namespace pinpix {

namespace {
constexpr qint64 kClickDurationMs = 550;
constexpr qint64 kKeyDurationMs   = 1500;
}  // namespace

InputHudOverlay::InputHudOverlay(QObject* parent) : QObject(parent) {}

InputHudOverlay::~InputHudOverlay() {
  stop();
}

void InputHudOverlay::setRegion(const QRectF& logicalRegion, double scale) {
  QMutexLocker lock(&m_mutex);
  m_region = logicalRegion;
  m_scale  = scale > 0.0 ? scale : 1.0;
}

void InputHudOverlay::setEnabled(bool enabled) {
  m_enabled = enabled;
  if (!enabled) { stop(); }
}

void InputHudOverlay::start() {
  if (!m_enabled || m_active) { return; }
  clear();
  m_active = true;
  startEvdev();
  if (!m_evdevActive && QCoreApplication::instance()) {
    QCoreApplication::instance()->installEventFilter(this);
  }
}

void InputHudOverlay::stop() {
  if (!m_active) { return; }
  m_active = false;
  stopEvdev();
  if (QCoreApplication::instance()) {
    QCoreApplication::instance()->removeEventFilter(this);
  }
}

bool InputHudOverlay::evdevAvailable() {
  const QDir        dir(QStringLiteral("/dev/input"));
  const QStringList entries
      = dir.entryList({QStringLiteral("event*")}, QDir::System | QDir::Files);
  for (const QString& name : entries) {
    const QString path = QStringLiteral("/dev/input/") + name;
    const int     fd
        = ::open(QFile::encodeName(path).constData(), O_RDONLY | O_NONBLOCK);
    if (fd >= 0) {
      ::close(fd);
      return true;
    }
  }
  return false;
}

QString InputHudOverlay::evdevKeyName(unsigned short code) {
  switch (code) {
    case KEY_ESC:
      return QStringLiteral("Esc");
    case KEY_1:
      return QStringLiteral("1");
    case KEY_2:
      return QStringLiteral("2");
    case KEY_3:
      return QStringLiteral("3");
    case KEY_4:
      return QStringLiteral("4");
    case KEY_5:
      return QStringLiteral("5");
    case KEY_6:
      return QStringLiteral("6");
    case KEY_7:
      return QStringLiteral("7");
    case KEY_8:
      return QStringLiteral("8");
    case KEY_9:
      return QStringLiteral("9");
    case KEY_0:
      return QStringLiteral("0");
    case KEY_MINUS:
      return QStringLiteral("-");
    case KEY_EQUAL:
      return QStringLiteral("=");
    case KEY_BACKSPACE:
      return QStringLiteral("Backspace");
    case KEY_TAB:
      return QStringLiteral("Tab");
    case KEY_Q:
      return QStringLiteral("Q");
    case KEY_W:
      return QStringLiteral("W");
    case KEY_E:
      return QStringLiteral("E");
    case KEY_R:
      return QStringLiteral("R");
    case KEY_T:
      return QStringLiteral("T");
    case KEY_Y:
      return QStringLiteral("Y");
    case KEY_U:
      return QStringLiteral("U");
    case KEY_I:
      return QStringLiteral("I");
    case KEY_O:
      return QStringLiteral("O");
    case KEY_P:
      return QStringLiteral("P");
    case KEY_LEFTBRACE:
      return QStringLiteral("[");
    case KEY_RIGHTBRACE:
      return QStringLiteral("]");
    case KEY_ENTER:
    case KEY_KPENTER:
      return QStringLiteral("Enter");
    case KEY_A:
      return QStringLiteral("A");
    case KEY_S:
      return QStringLiteral("S");
    case KEY_D:
      return QStringLiteral("D");
    case KEY_F:
      return QStringLiteral("F");
    case KEY_G:
      return QStringLiteral("G");
    case KEY_H:
      return QStringLiteral("H");
    case KEY_J:
      return QStringLiteral("J");
    case KEY_K:
      return QStringLiteral("K");
    case KEY_L:
      return QStringLiteral("L");
    case KEY_SEMICOLON:
      return QStringLiteral(";");
    case KEY_Z:
      return QStringLiteral("Z");
    case KEY_X:
      return QStringLiteral("X");
    case KEY_C:
      return QStringLiteral("C");
    case KEY_V:
      return QStringLiteral("V");
    case KEY_B:
      return QStringLiteral("B");
    case KEY_N:
      return QStringLiteral("N");
    case KEY_M:
      return QStringLiteral("M");
    case KEY_COMMA:
      return QStringLiteral(",");
    case KEY_DOT:
      return QStringLiteral(".");
    case KEY_SLASH:
      return QStringLiteral("/");
    case KEY_SPACE:
      return QStringLiteral("Space");
    case KEY_F1:
      return QStringLiteral("F1");
    case KEY_F2:
      return QStringLiteral("F2");
    case KEY_F3:
      return QStringLiteral("F3");
    case KEY_F4:
      return QStringLiteral("F4");
    case KEY_F5:
      return QStringLiteral("F5");
    case KEY_F6:
      return QStringLiteral("F6");
    case KEY_F7:
      return QStringLiteral("F7");
    case KEY_F8:
      return QStringLiteral("F8");
    case KEY_F9:
      return QStringLiteral("F9");
    case KEY_F10:
      return QStringLiteral("F10");
    case KEY_F11:
      return QStringLiteral("F11");
    case KEY_F12:
      return QStringLiteral("F12");
    case KEY_UP:
      return QStringLiteral("↑");
    case KEY_DOWN:
      return QStringLiteral("↓");
    case KEY_LEFT:
      return QStringLiteral("←");
    case KEY_RIGHT:
      return QStringLiteral("→");
    case KEY_DELETE:
      return QStringLiteral("Del");
    case KEY_HOME:
      return QStringLiteral("Home");
    case KEY_END:
      return QStringLiteral("End");
    case KEY_PAGEUP:
      return QStringLiteral("PgUp");
    case KEY_PAGEDOWN:
      return QStringLiteral("PgDn");
    default:
      return {};
  }
}

void InputHudOverlay::startEvdev() {
  stopEvdev();
  const QDir        dir(QStringLiteral("/dev/input"));
  const QStringList entries
      = dir.entryList({QStringLiteral("event*")}, QDir::System | QDir::Files);
  for (const QString& name : entries) {
    const QString path = QStringLiteral("/dev/input/") + name;
    const int     fd   = ::open(QFile::encodeName(path).constData(),
                                O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) { continue; }
    unsigned long evBits[(EV_MAX + 63) / 64] = {};
    if (::ioctl(fd, EVIOCGBIT(0, sizeof(evBits)), evBits) < 0
        || !(evBits[0] & (1UL << EV_KEY))) {
      ::close(fd);
      continue;
    }
    auto notifier
        = std::make_unique<QSocketNotifier>(fd, QSocketNotifier::Read, this);
    connect(notifier.get(), &QSocketNotifier::activated, this, [this, fd]() {
      onEvdevReadable(fd);
    });
    m_evdevHandles.push_back({fd, std::move(notifier)});
  }
  m_evdevActive = !m_evdevHandles.empty();
  if (m_evdevActive) {
    SS_INFO() << "[hud] Linux evdev global input listener enabled (devices="
              << m_evdevHandles.size() << ")";
  }
}

void InputHudOverlay::stopEvdev() {
  for (auto& h : m_evdevHandles) {
    if (h.notifier) { h.notifier->setEnabled(false); }
    if (h.fd >= 0) { ::close(h.fd); }
  }
  m_evdevHandles.clear();
  m_evdevActive = false;
  m_ctrlDown = m_shiftDown = m_altDown = m_metaDown = false;
}

void InputHudOverlay::onEvdevReadable(int fd) {
  struct input_event ev{};
  while (::read(fd, &ev, sizeof(ev)) == ssize_t(sizeof(ev))) {
    if (ev.type != EV_KEY) { continue; }
    const bool down = (ev.value == 1);
    const bool up   = (ev.value == 0);
    if (ev.code == KEY_LEFTCTRL || ev.code == KEY_RIGHTCTRL) {
      if (down || up) { m_ctrlDown = down; }
      continue;
    }
    if (ev.code == KEY_LEFTSHIFT || ev.code == KEY_RIGHTSHIFT) {
      if (down || up) { m_shiftDown = down; }
      continue;
    }
    if (ev.code == KEY_LEFTALT || ev.code == KEY_RIGHTALT) {
      if (down || up) { m_altDown = down; }
      continue;
    }
    if (ev.code == KEY_LEFTMETA || ev.code == KEY_RIGHTMETA) {
      if (down || up) { m_metaDown = down; }
      continue;
    }
    if (!down) { continue; }

    qint64 elapsed = 0;
    QRectF region;
    double scale = 1.0;
    {
      QMutexLocker lock(&m_mutex);
      elapsed = m_lastElapsedMs;
      region  = m_region;
      scale   = m_scale;
    }
    if (ev.code == BTN_LEFT || ev.code == BTN_RIGHT || ev.code == BTN_MIDDLE) {
      const QPointF globalPos = QCursor::pos();
      if (region.contains(globalPos)) {
        const Qt::MouseButton btn = ev.code == BTN_RIGHT    ? Qt::RightButton
                                    : ev.code == BTN_MIDDLE ? Qt::MiddleButton
                                                            : Qt::LeftButton;
        recordClick((globalPos - region.topLeft()) * scale, btn, elapsed);
      }
      continue;
    }
    const QString key = evdevKeyName(ev.code);
    if (key.isEmpty()) { continue; }
    QStringList parts;
    if (m_ctrlDown) { parts << QStringLiteral("Ctrl"); }
    if (m_shiftDown) { parts << QStringLiteral("Shift"); }
    if (m_altDown) { parts << QStringLiteral("Alt"); }
    if (m_metaDown) { parts << QStringLiteral("Super"); }
    parts << key;
    recordKey(parts.join(QStringLiteral(" + ")), elapsed);
  }
}

void InputHudOverlay::clear() {
  QMutexLocker lock(&m_mutex);
  m_events.clear();
  m_lastElapsedMs = 0;
}

void InputHudOverlay::recordClick(const QPointF&  localPos,
                                  Qt::MouseButton button,
                                  qint64          elapsedMs) {
  QMutexLocker lock(&m_mutex);
  m_events.append(
      {InputHudEvent::Kind::MouseClick, elapsedMs, localPos, button, {}});
  if (m_events.size() > 64) { m_events.remove(0, m_events.size() - 64); }
}

void InputHudOverlay::recordKey(const QString& keyLabel, qint64 elapsedMs) {
  if (keyLabel.trimmed().isEmpty()) { return; }
  QMutexLocker lock(&m_mutex);
  m_events.append({InputHudEvent::Kind::KeyPress,
                   elapsedMs,
                   {},
                   Qt::NoButton,
                   keyLabel.trimmed()});
  if (m_events.size() > 64) { m_events.remove(0, m_events.size() - 64); }
}

QString InputHudOverlay::formatKeyEvent(int                   key,
                                        Qt::KeyboardModifiers mods,
                                        const QString&        text) {
  if (key == Qt::Key_Control || key == Qt::Key_Shift || key == Qt::Key_Alt
      || key == Qt::Key_Meta || key == Qt::Key_unknown) {
    return {};
  }
  QStringList parts;
  if (mods & Qt::ControlModifier) { parts << QStringLiteral("Ctrl"); }
  if (mods & Qt::ShiftModifier) { parts << QStringLiteral("Shift"); }
  if (mods & Qt::AltModifier) { parts << QStringLiteral("Alt"); }
  if (mods & Qt::MetaModifier) { parts << QStringLiteral("Super"); }

  QString mainKey;
  switch (key) {
    case Qt::Key_Return:
    case Qt::Key_Enter:
      mainKey = QStringLiteral("Enter");
      break;
    case Qt::Key_Escape:
      mainKey = QStringLiteral("Esc");
      break;
    case Qt::Key_Space:
      mainKey = QStringLiteral("Space");
      break;
    case Qt::Key_Backspace:
      mainKey = QStringLiteral("Backspace");
      break;
    case Qt::Key_Tab:
      mainKey = QStringLiteral("Tab");
      break;
    default:
      mainKey = QKeySequence(key).toString(QKeySequence::PortableText);
      if (mainKey.isEmpty() && !text.isEmpty() && text.at(0).isPrint()) {
        mainKey = text.toUpper();
      }
      break;
  }
  if (mainKey.isEmpty()) { return {}; }
  parts << mainKey;
  return parts.join(QStringLiteral(" + "));
}

bool InputHudOverlay::eventFilter(QObject* watched, QEvent* event) {
  Q_UNUSED(watched);
  if (!m_active || !m_enabled) { return false; }
  if (event->type() == QEvent::MouseButtonPress) {
    const auto*   me        = static_cast<QMouseEvent*>(event);
    const QPointF globalPos = me->globalPosition();
    if (m_region.contains(globalPos)) {
      recordClick((globalPos - m_region.topLeft()) * m_scale,
                  me->button(),
                  m_lastElapsedMs);
    }
  } else if (event->type() == QEvent::KeyPress) {
    const auto* ke = static_cast<QKeyEvent*>(event);
    if (!ke->isAutoRepeat()) {
      const QString label
          = formatKeyEvent(ke->key(), ke->modifiers(), ke->text());
      if (!label.isEmpty()) { recordKey(label, m_lastElapsedMs); }
    }
  }
  return false;
}

void InputHudOverlay::compositeOnto(QImage& frame, qint64 elapsedMs) const {
  if (!m_enabled || frame.isNull()) { return; }

  QVector<InputHudEvent> snapshot;
  QRectF                 region;
  double                 scale = 1.0;
  {
    QMutexLocker lock(&m_mutex);
    const_cast<InputHudOverlay*>(this)->m_lastElapsedMs = elapsedMs;
    snapshot                                            = m_events;
    region                                              = m_region;
    scale                                               = m_scale;
  }

  QPainter painter(&frame);
  painter.setRenderHint(QPainter::Antialiasing, true);

  // 1. Optional cursor highlight ring
  if (m_highlightCursor && !region.isEmpty()) {
    const QPointF cursorGlobal = QCursor::pos();
    if (region.contains(cursorGlobal)) {
      const QPointF pt = (cursorGlobal - region.topLeft()) * scale;
      painter.setPen(QPen(QColor(255, 214, 10, 190), 2.0));
      painter.setBrush(QColor(255, 214, 10, 48));
      painter.drawEllipse(pt, 14.0 * scale, 14.0 * scale);
    }
  }

  // 2. Mouse click ripples + collect recent keystrokes
  QStringList recentKeys;
  for (const auto& ev : snapshot) {
    const qint64 age = elapsedMs - ev.timestampMs;
    if (age < 0) { continue; }
    if (ev.kind == InputHudEvent::Kind::MouseClick && age <= kClickDurationMs) {
      const double t      = double(age) / double(kClickDurationMs);
      const int    alpha  = qRound(220.0 * (1.0 - t));
      const double radius = (10.0 + 26.0 * t) * scale;
      QColor ring = ev.button == Qt::RightButton ? QColor(59, 130, 246, alpha)
                    : ev.button == Qt::MiddleButton
                        ? QColor(16, 185, 129, alpha)
                        : QColor(239, 68, 68, alpha);
      painter.setPen(QPen(ring, 3.0 * scale));
      QColor fill = ring;
      fill.setAlpha(alpha / 4);
      painter.setBrush(fill);
      painter.drawEllipse(ev.localPos, radius, radius);
    } else if (ev.kind == InputHudEvent::Kind::KeyPress
               && age <= kKeyDurationMs) {
      recentKeys.append(ev.keyLabel);
    }
  }

  // 3. Bottom-centered key HUD pill (up to 4 most recent keys)
  if (!recentKeys.isEmpty()) {
    while (recentKeys.size() > 4) { recentKeys.removeFirst(); }
    const QString text = recentKeys.join(QStringLiteral("   "));
    QFont         font = painter.font();
    font.setPointSizeF(qMax(11.0, 13.0 * scale));
    font.setBold(true);
    painter.setFont(font);
    const QFontMetricsF fm(font);
    const double        padX = 16.0 * scale;
    const double        padY = 8.0 * scale;
    const double        w    = qMin(double(frame.width()) - 24.0,
                                    fm.horizontalAdvance(text) + padX * 2);
    const double        h    = fm.height() + padY * 2;
    const QRectF        pill((frame.width() - w) * 0.5,
                             frame.height() - h - 18.0 * scale,
                             w,
                             h);
    painter.setPen(QPen(QColor(255, 255, 255, 70), 1.2));
    painter.setBrush(QColor(18, 22, 28, 210));
    painter.drawRoundedRect(pill, h * 0.45, h * 0.45);
    painter.setPen(QColor(248, 250, 252));
    painter.drawText(pill, Qt::AlignCenter, text);
  }
}

}  // namespace pinpix
#endif  // _WIN32
