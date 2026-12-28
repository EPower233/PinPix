// Diagnostics, self-test, and automated acceptance entry points (isolated from
// normal runtime paths)
#include "app/DiagnosticsRunner.h"

#include "app/SelfTest.h"
#include "backend/CaptureBackend.h"
#include "config/Settings.h"
#include "editor/Annotation.h"
#include "editor/AnnotationDocument.h"
#include "editor/AnnotationRenderer.h"
#include "i18n/I18n.h"
#include "overlay/Overlay.h"
#include "pin/PinWindow.h"
#include "record/PipeWireFrameSource.h"
#include "record/PortalScreencast.h"
#include "scroll/ScrollCapturer.h"

#include <QApplication>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QProcess>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTextStream>
#include <QThread>
#include <QTimer>
#include <QWheelEvent>

#include <unistd.h>
#include <cmath>
#include <functional>
#include <memory>

namespace pinpix {

DiagnosticsRunner::DiagnosticsRunner(DiagnosticsHost host, QObject* parent)
    : QObject(parent), m_host(std::move(host)) {}

int DiagnosticsRunner::runSelfTest() {
  return SelfTest::run(m_host.backend,
                       m_host.choice,
                       m_host.settings,
                       m_host.choice.kind == BackendKind::X11);
}

int DiagnosticsRunner::runDoctor() {
  return SelfTest::runDoctor(m_host.choice);
}

int DiagnosticsRunner::runListWindows() {
  QTextStream out(stdout);
  if (!m_host.backend || !m_host.backendError.isEmpty()) {
    out << "ERROR " << m_host.backendError << "\n";
    return 2;
  }
  out << "BACKEND " << m_host.backend->name() << " (" << m_host.backendReason
      << ")\n";
  out << m_host.backend->diagnostics() << "\n";
  m_host.backend->refresh();
  const QVector<WindowInfo> windows = m_host.backend->windows();
  out << "WINDOWS " << windows.size() << "\n";
  for (const WindowInfo& w : windows) {
    out << QStringLiteral(
               "%1 appId=%2 pid=%3 active=%4 normal=%5 min=%6 visible=%7 "
               "stack=%8 "
               "frame=%9,%10 %11x%12 excluded=%13 title=%14\n")
               .arg(w.id, w.appId)
               .arg(w.pid)
               .arg(w.active ? 1 : 0)
               .arg(w.normal ? 1 : 0)
               .arg(w.minimized ? 1 : 0)
               .arg(w.visible ? 1 : 0)
               .arg(w.stackIndex)
               .arg(w.frameGeometry.x())
               .arg(w.frameGeometry.y())
               .arg(w.frameGeometry.width())
               .arg(w.frameGeometry.height())
               .arg(w.excludedFromCapture ? 1 : 0)
               .arg(w.title);
  }
  out.flush();
  return 0;
}

int DiagnosticsRunner::runPrintConfig() {
  QTextStream out(stdout);
  out << "CONFIG file=" << m_host.settings->configFilePath() << "\n";
  out << "CONFIG copyAfterCapture="
      << (m_host.settings->copyAfterCapture() ? 1 : 0) << "\n";
  out << "CONFIG openEditorAfterCapture="
      << (m_host.settings->openEditorAfterCapture() ? 1 : 0) << "\n";
  out << "CONFIG autoSaveAfterCapture="
      << (m_host.settings->autoSaveAfterCapture() ? 1 : 0) << "\n";
  out << "CONFIG keepShadowMargin="
      << (m_host.settings->keepShadowMargin() ? 1 : 0) << "\n";
  out << "CONFIG detectionMode=" << m_host.settings->detectionMode() << "\n"
      << "CONFIG detectionMargin=" << m_host.settings->detectionMargin() << "\n"
      << "CONFIG accessibleDetection=" << m_host.settings->accessibleDetection()
      << "\n"
      << "CONFIG pinZoomStep=" << m_host.settings->pinZoomStep() << "\n"
      << "CONFIG pinZoomAnchor=" << m_host.settings->pinZoomAnchor() << "\n"
      << "CONFIG pinDefaultOpacity=" << m_host.settings->pinDefaultOpacity()
      << "\n"
      << "CONFIG pinBorder=" << m_host.settings->pinBorder() << "\n"
      << "CONFIG pinRestoreSession=" << m_host.settings->pinRestoreSession()
      << "\n";
  out << "CONFIG saveDir=" << m_host.settings->saveDir() << "\n";
  out << "CONFIG filenameTemplate=" << m_host.settings->filenameTemplate()
      << "\n";
  out << "CONFIG hotkey="
      << (m_host.settings->hotkey().isEmpty() ? QStringLiteral("(none)")
                                              : m_host.settings->hotkey())
      << "\n";
  out << "CONFIG hotkeyActual="
      << (m_host.backend ? m_host.backend->hotkeyStatus() : QStringLiteral("-"))
      << "\n";
  out << "CONFIG gifFps=" << m_host.settings->gifFps() << "\n";
  out << "CONFIG toastAutoHideMs=" << m_host.settings->toastAutoHideMs()
      << "\n";
  out << "CONFIG trayPersistent=" << (m_host.settings->trayPersistent() ? 1 : 0)
      << "\n";
  out << "CONFIG backend="
      << (m_host.backend ? m_host.backend->name() : QStringLiteral("none"))
      << "\n";
  out.flush();
  return 0;
}

int DiagnosticsRunner::showOverlayAndHold() {
  if (!m_host.backend || !m_host.backendError.isEmpty()) { return 2; }
  m_host.startCapture();
  QTextStream(stdout) << "OVERLAY_SHOWN " << m_host.overlay->diagnostics()
                      << "\n";
  QTextStream(stdout) << "OVERLAY_WINDOWS " << m_host.backend->windows().size()
                      << "\n";
  QTextStream(stdout) << "OVERLAY_EXCLUDED "
                      << (m_host.backend->windows().isEmpty()
                              ? -1
                              : (m_host.selfExclusion ? 1 : 0))
                      << "\n";
  QTextStream(stdout).flush();
  QTimer::singleShot(m_host.options.overlayHoldMs,
                     qApp,
                     &QCoreApplication::quit);
  return QCoreApplication::exec();
}

int DiagnosticsRunner::runAnnotateDemo() {
  QTextStream  out(stdout);
  const QImage source(m_host.options.annotateIn);
  if (source.isNull()) {
    out << "ANNOTATE_ERROR failed to read " << m_host.options.annotateIn
        << "\n";
    return 2;
  }

  const double       w = source.width();
  const double       h = source.height();
  AnnotationDocument document;

  Annotation arrow;
  arrow.kind   = ToolKind::Arrow;
  arrow.color  = QColor(255, 64, 64);
  arrow.width  = 5;
  arrow.points = {QPointF(w * 0.15, h * 0.20), QPointF(w * 0.55, h * 0.45)};
  document.add(arrow);

  Annotation rectangle;
  rectangle.kind   = ToolKind::Rectangle;
  rectangle.color  = QColor(61, 174, 255);
  rectangle.width  = 4;
  rectangle.points = {QPointF(w * 0.60, h * 0.15), QPointF(w * 0.90, h * 0.40)};
  document.add(rectangle);

  Annotation ellipse;
  ellipse.kind   = ToolKind::Ellipse;
  ellipse.color  = QColor(120, 255, 120);
  ellipse.width  = 4;
  ellipse.points = {QPointF(w * 0.10, h * 0.55), QPointF(w * 0.40, h * 0.85)};
  document.add(ellipse);

  Annotation pen;
  pen.kind  = ToolKind::Pen;
  pen.color = QColor(255, 220, 80);
  pen.width = 3;
  for (int i = 0; i < 20; ++i) {
    pen.points.append(
        QPointF(w * (0.50 + 0.02 * i), h * (0.70 + 0.10 * std::sin(i / 3.0))));
  }
  document.add(pen);

  Annotation text;
  text.kind   = ToolKind::Text;
  text.color  = QColor(255, 255, 255);
  text.width  = 8;
  text.text   = i18n::tr("PinPix Editor");
  text.points = {QPointF(w * 0.15, h * 0.05)};
  document.add(text);

  const QImage rendered = renderAnnotations(source, document.items());
  if (rendered.width() != source.width()
      || rendered.height() != source.height()) {
    out << "ANNOTATE_ERROR exported size changed " << rendered.width() << "x"
        << rendered.height() << " (source " << source.width() << "x"
        << source.height() << ")\n";
    return 3;
  }
  QString error;
  if (!Settings::saveImage(m_host.options.annotateOut, rendered, &error)) {
    out << "ANNOTATE_ERROR " << error << "\n";
    return 4;
  }
  out << "ANNOTATED " << m_host.options.annotateOut
      << " size=" << rendered.width() << "x" << rendered.height()
      << " annotations=" << document.count() << "\n";
  out.flush();
  return 0;
}

int DiagnosticsRunner::runPinDemo(const QString& outPrefix) {
  Q_UNUSED(outPrefix)
  QTextStream out(stdout);
  if (!m_host.backend || !m_host.backendError.isEmpty()) {
    out << "PIN_DEMO_ERROR requires a working capture backend (to verify pin "
           "presence on screen): "
        << m_host.backendError << "\n";
    return 2;
  }

  QImage pin(240, 160, QImage::Format_RGB32);
  pin.fill(QColor(0xff, 0x2d, 0x55));
  {
    QPainter painter(&pin);
    painter.setPen(Qt::white);
    painter.drawRect(pin.rect().adjusted(0, 0, -1, -1));
    painter.drawText(pin.rect(), Qt::AlignCenter, QStringLiteral("PIN"));
  }

  const QRect  virtualRect = m_host.virtualGeometry();
  const QPoint start       = virtualRect.topLeft() + QPoint(300, 260);
  m_host.pinImage(pin, start);
  if (m_host.pins().isEmpty()) {
    out << "PIN_DEMO_ERROR failed to create pin window\n";
    return 2;
  }
  PinWindow*  first = m_host.pins().first();
  const QRect rect0 = first->pinRect();

  QTimer::singleShot(600, this, [this, first, start, rect0]() {
    QTextStream out(stdout);
    auto        send = [](QWidget*         widget,
                          QEvent::Type     type,
                          const QPointF&   pos,
                          Qt::MouseButton  button,
                          Qt::MouseButtons buttons) {
      QMouseEvent event(type,
                        pos,
                        widget->mapToGlobal(pos.toPoint()),
                        button,
                        buttons,
                        Qt::NoModifier);
      QCoreApplication::sendEvent(widget, &event);
    };

    const QPointF from(rect0.width() / 2.0, rect0.height() / 2.0);
    send(first, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
    send(first,
         QEvent::MouseMove,
         from + QPointF(70, 50),
         Qt::NoButton,
         Qt::LeftButton);
    send(first,
         QEvent::MouseButtonRelease,
         from + QPointF(70, 50),
         Qt::LeftButton,
         Qt::NoButton);
    const QRect rect1  = first->pinRect();
    const bool  dragOk = (rect1.topLeft() - rect0.topLeft()) == QPoint(70, 50);

    const double zoomBefore = first->zoom();
    QWheelEvent  wheel(QPointF(rect1.width() / 2.0, rect1.height() / 2.0),
                       first->mapToGlobal(rect1.center()),
                       QPoint(0, 0),
                       QPoint(0, 120),
                       Qt::NoButton,
                       Qt::NoModifier,
                       Qt::NoScrollPhase,
                       false);
    QCoreApplication::sendEvent(first, &wheel);
    const QRect rect2 = first->pinRect();
    const bool  zoomOk
        = first->zoom() > zoomBefore && rect2.width() > rect1.width();

    out << "PIN_DEMO drag=" << (dragOk ? 1 : 0) << " zoom=" << (zoomOk ? 1 : 0)
        << " zoomValue=" << first->zoom() << " rect=" << rect2.x() << ","
        << rect2.y() << " " << rect2.width() << "x" << rect2.height() << "\n";
    const QPointF menuPoint(rect2.width() * 0.4, rect2.height() * 0.4);
    send(first,
         QEvent::MouseButtonPress,
         menuPoint,
         Qt::RightButton,
         Qt::RightButton);
    send(first,
         QEvent::MouseButtonRelease,
         menuPoint,
         Qt::RightButton,
         Qt::NoButton);
    const bool          menuOpened = first->menuOpen();
    PinWindow::MenuItem copyItem   = PinWindow::MenuItem::None;
    QPoint              copyPoint;
    for (int y = 0; y < first->height(); ++y) {
      for (int x = 0; x < first->width(); x += 4) {
        if (first->menuItemAt(QPoint(x, y)) == PinWindow::MenuItem::Copy) {
          copyItem  = PinWindow::MenuItem::Copy;
          copyPoint = QPoint(x, y);
        }
      }
      if (copyItem != PinWindow::MenuItem::None) { break; }
    }
    bool copyOk = false;
    out << "PIN_DEMO menuProbe point=" << copyPoint.x() << "," << copyPoint.y()
        << " itemAtPoint=" << static_cast<int>(first->menuItemAt(copyPoint))
        << " menuOpenBefore=" << (first->menuOpen() ? 1 : 0) << "\n";
    out.flush();
    if (copyItem != PinWindow::MenuItem::None) {
      send(first,
           QEvent::MouseButtonPress,
           copyPoint,
           Qt::LeftButton,
           Qt::LeftButton);
      send(first,
           QEvent::MouseButtonRelease,
           copyPoint,
           Qt::LeftButton,
           Qt::NoButton);
      copyOk = !first->menuOpen();
    }

    bool saveOk = false;
    {
      send(first,
           QEvent::MouseButtonPress,
           menuPoint,
           Qt::RightButton,
           Qt::RightButton);
      send(first,
           QEvent::MouseButtonRelease,
           menuPoint,
           Qt::RightButton,
           Qt::NoButton);
      PinWindow::MenuItem saveItem = PinWindow::MenuItem::None;
      QPoint              savePoint;
      for (int y = 0;
           y < first->height() && saveItem == PinWindow::MenuItem::None;
           ++y) {
        for (int x = 0; x < first->width(); x += 4) {
          if (first->menuItemAt(QPoint(x, y)) == PinWindow::MenuItem::Save) {
            saveItem  = PinWindow::MenuItem::Save;
            savePoint = QPoint(x, y);
            break;
          }
        }
      }
      if (saveItem != PinWindow::MenuItem::None) {
        send(first,
             QEvent::MouseButtonPress,
             savePoint,
             Qt::LeftButton,
             Qt::LeftButton);
        send(first,
             QEvent::MouseButtonRelease,
             savePoint,
             Qt::LeftButton,
             Qt::NoButton);
        saveOk = !first->menuOpen();
      }
    }

    QImage second(160, 120, QImage::Format_RGB32);
    second.fill(QColor(0x2d, 0xff, 0x88));
    m_host.pinImage(second, start + QPoint(320, 40));
    const bool twoPins = m_host.pins().size() == 2;

    out << "PIN_DEMO menu=" << (menuOpened ? 1 : 0)
        << " copy=" << (copyOk ? 1 : 0)
        << " menuCopyPoint=" << (copyItem != PinWindow::MenuItem::None ? 1 : 0)
        << " saveItem=" << (saveOk ? 1 : 0) << " twoPins=" << (twoPins ? 1 : 0)
        << "\n";
    const bool ok
        = dragOk && zoomOk && menuOpened && copyOk && saveOk && twoPins;

    QStringList rectText;
    for (PinWindow* pin : std::as_const(m_host.pins())) {
      const QRect rect = pin->pinRect();
      rectText << QStringLiteral("%1,%2 %3x%4")
                      .arg(rect.x())
                      .arg(rect.y())
                      .arg(rect.width())
                      .arg(rect.height());
    }
    int holdMs = qEnvironmentVariableIntValue("PINPIX_PIN_DEMO_HOLD");
    if (holdMs <= 0) { holdMs = 2500; }
    out << "PIN_DEMO holding=" << holdMs
        << " pinRects=" << rectText.join(QLatin1Char(';')) << "\n";
    out.flush();

    QTimer::singleShot(holdMs, this, [this, first, ok]() {
      QTextStream out(stdout);
      first->closePin();
      const bool oneLeft = m_host.pins().size() == 1;
      while (!m_host.pins().isEmpty()) { m_host.pins().first()->closePin(); }
      QCoreApplication::processEvents();
      const bool noResidue = m_host.pins().isEmpty();
      out << "PIN_DEMO close oneLeft=" << (oneLeft ? 1 : 0)
          << " noResidue=" << (noResidue ? 1 : 0) << "\n";
      const bool allOk = ok && oneLeft && noResidue;
      out << (allOk ? "PIN_DEMO PASS" : "PIN_DEMO FAIL") << "\n";
      out.flush();
      QCoreApplication::exit(allOk ? 0 : 1);
    });
  });

  return QCoreApplication::exec();
}

int DiagnosticsRunner::runInplaceDemo(const QString& outPrefix) {
  QTextStream out(stdout);
  if (!m_host.backend || !m_host.backendError.isEmpty()) {
    out << "INPLACE_DEMO_ERROR in-place annotation demo requires a working "
           "capture backend: "
        << m_host.backendError << "\n";
    out.flush();
    return 2;
  }

  m_host.startCapture();

  auto dragTarget  = std::make_shared<QRectF>();
  auto triggerDrag = std::make_shared<std::function<void(int)>>();
  *triggerDrag     = [this, dragTarget, triggerDrag](int waitAttempt) {
    if ((!m_host.overlay->isVisible() || m_host.overlay->width() < 200
         || m_host.overlay->height() < 160)
        && waitAttempt < 20) {
      QTimer::singleShot(100, this, [triggerDrag, waitAttempt]() {
        (*triggerDrag)(waitAttempt + 1);
      });
      return;
    }
    const int ow = qMax(320, m_host.overlay->width());
    const int oh = qMax(240, m_host.overlay->height());
    // Adapt selection rectangle to actual logical canvas size (compatible with
    // 1920x1080@200% = 960x540 and 2560x1600@125% = 2048x1280)
    const QPointF from(qBound(48, qRound(ow * 0.16), ow - 180),
                       qBound(48, qRound(oh * 0.20), oh - 160));
    const QPointF to(qBound(int(from.x()) + 160, qRound(ow * 0.54), ow - 48),
                     qBound(int(from.y()) + 120, qRound(oh * 0.62), oh - 72));
    *dragTarget = QRectF(from, to).normalized();

    auto post = [this](QEvent::Type     type,
                       const QPointF&   pos,
                       Qt::MouseButton  button,
                       Qt::MouseButtons buttons) {
      QMouseEvent event(type,
                        pos,
                        m_host.overlay->mapToGlobal(pos.toPoint()),
                        button,
                        buttons,
                        Qt::NoModifier);
      QCoreApplication::sendEvent(m_host.overlay, &event);
    };
    post(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
    constexpr int kSteps = 8;
    for (int i = 1; i <= kSteps; ++i) {
      const double t = double(i) / kSteps;
      post(QEvent::MouseMove,
           from + (to - from) * t,
           Qt::NoButton,
           Qt::LeftButton);
    }
    post(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
    QTextStream(stdout) << "INPLACE_DEMO drag=" << from.x() << "," << from.y()
                        << " -> " << to.x() << "," << to.y() << "\n";
    QTextStream(stdout).flush();
  };
  QTimer::singleShot(500, this, [triggerDrag]() { (*triggerDrag)(0); });

  auto verification = std::make_shared<std::function<void(int)>>();
  *verification     = [this, outPrefix, dragTarget, verification](int attempt) {
    if (!m_host.overlay->isAnnotating() && attempt < 24) {
      QTimer::singleShot(250, this, [verification, attempt]() {
        (*verification)(attempt + 1);
      });
      return;
    }
    [this, outPrefix, dragTarget]() {
      QTextStream  out(stdout);
      const bool   annotating = m_host.overlay->isAnnotating();
      const QImage frozen     = m_host.overlay->frozenFrame().convertToFormat(
          QImage::Format_ARGB32);
      const QPixmap grabbed = m_host.overlay->grab();
      const QImage  shot
          = grabbed.toImage().convertToFormat(QImage::Format_ARGB32);
      const double dpr            = grabbed.devicePixelRatio();
      const QRectF localSelection = m_host.overlay->localSelectionRect();

      out << "INPLACE_DEMO " << m_host.overlay->annotationDiagnostics() << "\n";
      out << "INPLACE_DEMO grab=" << shot.width() << "x" << shot.height()
          << " dpr=" << dpr << "\n";
      {
        const QRectF got = m_host.overlay->localSelectionRect();
        const QRectF want
            = dragTarget->isEmpty() ? QRectF(220, 180, 540, 380) : *dragTarget;
        if ((got.topLeft() - want.topLeft()).manhattanLength() > 1
            || qAbs(got.width() - want.width()) > 1
            || qAbs(got.height() - want.height()) > 1) {
          out << "INPLACE_DEMO selectionMismatch got=" << qRound(got.x()) << ","
              << qRound(got.y()) << " " << qRound(got.width()) << "x"
              << qRound(got.height()) << " want=" << qRound(want.x()) << ","
              << qRound(want.y()) << " " << qRound(want.width()) << "x"
              << qRound(want.height()) << "\n";
        }
      }

      if (!outPrefix.isEmpty()) {
        shot.save(outPrefix + QStringLiteral("-overlay.png"));
        frozen.save(outPrefix + QStringLiteral("-frozen.png"));
        out << "INPLACE_DEMO saved=" << outPrefix << "-overlay.png,"
            << outPrefix << "-frozen.png\n";
      }

      QStringList           tops;
      const QList<QWidget*> allTops = QApplication::topLevelWidgets();
      for (QWidget* w : allTops) {
        if (w->isVisible()) { tops << w->windowTitle(); }
      }
      const bool onlyOverlay
          = tops.size() == 1 && tops.first() == QLatin1String("pinpix-overlay");
      out << "INPLACE_DEMO visibleTops="
          << (tops.isEmpty() ? QStringLiteral("(none)")
                             : tops.join(QLatin1Char(',')))
          << "\n";

      int         mismatched = -1;
      int         maxDiff    = -1;
      const QRect area       = localSelection.toAlignedRect()
                                   .adjusted(4, 4, -4, -4)
                                   .intersected(frozen.rect());
      const bool  isUnitDpr  = qFuzzyCompare(dpr, 1.0);
      const int   hiDprTol   = isUnitDpr ? 0 : 8;
      if (!frozen.isNull() && area.isValid() && !shot.isNull()) {
        mismatched = 0;
        maxDiff    = 0;
        for (int y = area.top(); y <= area.bottom(); ++y) {
          const int sy
              = isUnitDpr ? y : qBound(0, qRound(y * dpr), shot.height() - 1);
          const QRgb* a = reinterpret_cast<const QRgb*>(shot.constScanLine(sy));
          const QRgb* b
              = reinterpret_cast<const QRgb*>(frozen.constScanLine(y));
          for (int x = area.left(); x <= area.right(); ++x) {
            const int sx
                = isUnitDpr ? x : qBound(0, qRound(x * dpr), shot.width() - 1);
            const int d = qMax(qMax(qAbs(qRed(a[sx]) - qRed(b[x])),
                                    qAbs(qGreen(a[sx]) - qGreen(b[x]))),
                               qMax(qAbs(qBlue(a[sx]) - qBlue(b[x])),
                                    qAbs(qAlpha(a[sx]) - qAlpha(b[x]))));
            if (d > hiDprTol) { ++mismatched; }
            maxDiff = qMax(maxDiff, d);
          }
        }
      }

      int handleHits = 0;
      if (!frozen.isNull() && !shot.isNull()) {
        const QRectF           r = localSelection;
        const QVector<QPointF> handles{r.topLeft(),
                                       QPointF(r.center().x(), r.top()),
                                       r.topRight(),
                                       QPointF(r.left(), r.center().y()),
                                       QPointF(r.right(), r.center().y()),
                                       r.bottomLeft(),
                                       QPointF(r.center().x(), r.bottom()),
                                       r.bottomRight()};
        for (const QPointF& p : handles) {
          const QPoint c(qRound(p.x() * dpr), qRound(p.y() * dpr));
          if (!shot.rect().contains(c)) { continue; }
          const QColor color = shot.pixelColor(c);
          if (qAbs(color.red() - 0x3d) <= 16 && qAbs(color.green() - 0xae) <= 16
              && qAbs(color.blue() - 0xff) <= 16) {
            ++handleHits;
          }
        }
      }

      int dimChecked = 0;
      int dimBad     = 0;
      int dimSkipped = 0;
      if (!frozen.isNull() && !shot.isNull()) {
        const QRect           sel     = localSelection.toAlignedRect();
        const QRectF          barRect = m_host.overlay->toolbarRect();
        const QVector<QPoint> probes{
            QPoint(sel.center().x(), sel.top() - 30),
            QPoint(sel.center().x(), sel.bottom() + 30),
            QPoint(sel.left() - 30, sel.center().y()),
            QPoint(sel.right() + 30, sel.center().y())};
        constexpr double kKeep  = 1.0 - 120.0 / 255.0;
        const int        dimTol = isUnitDpr ? 3 : 8;
        for (const QPoint& p : probes) {
          const QPoint sp(qRound(p.x() * dpr), qRound(p.y() * dpr));
          if (!shot.rect().contains(sp) || !frozen.rect().contains(p)) {
            ++dimSkipped;
            continue;
          }
          if (barRect.contains(QPointF(p))) {
            ++dimSkipped;
            continue;
          }
          ++dimChecked;
          const QColor s = shot.pixelColor(sp);
          const QColor f = frozen.pixelColor(p);
          if (qAbs(s.red() - f.red() * kKeep) > dimTol
              || qAbs(s.green() - f.green() * kKeep) > dimTol
              || qAbs(s.blue() - f.blue() * kKeep) > dimTol) {
            ++dimBad;
          }
        }
      }

      const bool sizeMatches
          = !frozen.isNull()
            && qAbs(frozen.width() - m_host.overlay->width()) <= 1
            && qAbs(frozen.height() - m_host.overlay->height()) <= 1;
      const bool a1ok = annotating && onlyOverlay && sizeMatches
                        && mismatched == 0 && handleHits == 8 && dimChecked > 0
                        && dimBad == 0;
      out << "INPLACE_DEMO frozen=" << frozen.width() << "x" << frozen.height()
          << " surface=" << m_host.overlay->width() << "x"
          << m_host.overlay->height() << " exactMismatch=" << mismatched
          << " maxChannelDiff=" << maxDiff << " handles=" << handleHits
          << "/8 dimProbe=" << (dimChecked - dimBad) << "/" << dimChecked
          << " (skipped " << dimSkipped << ")\n";
      out << (a1ok ? "INPLACE_DEMO PASS" : "INPLACE_DEMO FAIL") << "\n";

      auto postMouse = [this](QEvent::Type     type,
                              const QPointF&   pos,
                              Qt::MouseButton  button,
                              Qt::MouseButtons buttons) {
        QMouseEvent event(type,
                          pos,
                          m_host.overlay->mapToGlobal(pos.toPoint()),
                          button,
                          buttons,
                          Qt::NoModifier);
        QCoreApplication::sendEvent(m_host.overlay, &event);
      };
      auto clickAt = [&postMouse](const QPointF& pos) {
        postMouse(QEvent::MouseMove, pos, Qt::NoButton, Qt::NoButton);
        postMouse(QEvent::MouseButtonPress,
                  pos,
                  Qt::LeftButton,
                  Qt::LeftButton);
        postMouse(QEvent::MouseButtonRelease,
                  pos,
                  Qt::LeftButton,
                  Qt::NoButton);
      };

      const QRectF                       bar = m_host.overlay->toolbarRect();
      const QVector<Overlay::ToolButton> toolButtons
          = m_host.overlay->toolButtons();
      const QVector<Overlay::ActionButton> actionButtons
          = m_host.overlay->actionButtons();
      const QRectF surface(0,
                           0,
                           m_host.overlay->width(),
                           m_host.overlay->height());

      QStringList toolNames;
      QStringList keyLabels;
      for (const Overlay::ToolButton& button : toolButtons) {
        toolNames << toolName(button.kind);
        keyLabels << (button.keyNumber > 0 ? QString::number(button.keyNumber)
                                           : QStringLiteral("-"));
      }
      out << "INPLACE_DEMO toolbar=" << qRound(bar.x()) << ","
          << qRound(bar.y()) << " " << qRound(bar.width()) << "x"
          << qRound(bar.height()) << " toolButtons=" << toolButtons.size()
          << " actionButtons=" << actionButtons.size() << "\n";
      out << "INPLACE_DEMO tools=" << toolNames.join(QLatin1Char('/'))
          << " keys=" << keyLabels.join(QLatin1Char('/')) << " "
          << Overlay::toolIconDiagnostics() << "\n";

      const bool barOutsideSelection = !bar.intersects(localSelection);
      const bool barInsideSurface    = surface.contains(bar);

      int         toolHits = 0;
      QStringList switched;
      for (const Overlay::ToolButton& button : toolButtons) {
        clickAt(button.rect.center());
        const ToolKind now = m_host.overlay->currentTool();
        switched << toolName(now);
        if (now == button.kind) { ++toolHits; }
      }
      out << "INPLACE_DEMO toolHits=" << toolHits << "/" << toolButtons.size()
          << " switched=" << switched.join(QLatin1Char('/')) << "\n";

      int keyHits = 0;
      for (int i = 0; i < toolButtons.size() && i < 9; ++i) {
        QKeyEvent key(QEvent::KeyPress, Qt::Key_1 + i, Qt::NoModifier);
        QCoreApplication::sendEvent(m_host.overlay, &key);
        if (m_host.overlay->currentTool() == toolButtons.at(i).kind) {
          ++keyHits;
        }
      }
      out << "INPLACE_DEMO keyHits=" << keyHits << "/"
          << qMin(9, toolButtons.size()) << "\n";

      const ToolKind beforeGap = m_host.overlay->currentTool();
      bool           gapQuiet  = false;
      if (toolButtons.size() >= 2) {
        const QPointF gap(toolButtons.at(0).rect.right() + 1.0,
                          toolButtons.at(0).rect.center().y());
        clickAt(gap);
        gapQuiet = (m_host.overlay->currentTool() == beforeGap);
      }

      int hoverCellIndex = -1;
      if (toolButtons.size() >= 4) {
        postMouse(QEvent::MouseMove,
                  toolButtons.at(3).rect.center(),
                  Qt::NoButton,
                  Qt::NoButton);
        hoverCellIndex = m_host.overlay->hoveredCellIndex();
        postMouse(QEvent::MouseMove, QPointF(2, 2), Qt::NoButton, Qt::NoButton);
      }
      const bool hoverWorks = (hoverCellIndex == 3);

      // Compute bottom/right-aligned selection using current logical output
      // coordinates to avoid drift on 2560x1600@125% (logical height 1280) or
      // 1920x1080@200% (logical width 960)
      const QPointF surfOrigin = m_host.pendingSelection().logicalRect.topLeft()
                                 - localSelection.topLeft();
      const double  surfW      = m_host.overlay->width();
      const double  surfH      = m_host.overlay->height();
      SelectionResult probeSelection;
      probeSelection.mode       = SelectionMode::Rect;
      const double bottomProbeH = qMin(160.0, qMax(80.0, surfH * 0.25));
      const double bottomProbeW = qMin(400.0, qMax(160.0, surfW * 0.35));
      probeSelection.logicalRect
          = QRectF(surfOrigin.x() + qMax(24.0, (surfW - bottomProbeW) * 0.5),
                   surfOrigin.y() + qMax(60.0, surfH - bottomProbeH - 16.0),
                   bottomProbeW,
                   bottomProbeH);
      m_host.overlay->beginAnnotating(probeSelection, frozen, 1.0);
      const QRectF aboveBar = m_host.overlay->toolbarRect();
      const bool   barGoesAbove
          = aboveBar.bottom()
            <= m_host.overlay->localSelectionRect().top() + 0.5;

      probeSelection.logicalRect
          = QRectF(surfOrigin.x() + qMax(16.0, surfW - 120.0),
                   surfOrigin.y() + 40.0,
                   110.0,
                   qMin(120.0, qMax(60.0, surfH * 0.2)));
      m_host.overlay->beginAnnotating(probeSelection, frozen, 1.0);
      const QRectF edgeBar = m_host.overlay->toolbarRect();
      const bool   barClamped
          = edgeBar.right() <= m_host.overlay->width() - 8 + 0.5
            && edgeBar.left() >= 8 - 0.5;

      m_host.overlay->beginAnnotating(m_host.pendingSelection(), frozen, 1.0);

      auto postKey = [this](int                   key,
                            const QString&        text,
                            Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
        QKeyEvent event(QEvent::KeyPress, key, modifiers, text);
        QCoreApplication::sendEvent(m_host.overlay, &event);
      };
      auto selectToolByButton = [&](ToolKind kind) {
        for (const Overlay::ToolButton& button :
             m_host.overlay->toolButtons()) {
          if (button.kind == kind) {
            clickAt(button.rect.center());
            return;
          }
        }
      };
      auto dragLocal = [&](const QPointF& fromPt, const QPointF& toPt) {
        postMouse(QEvent::MouseButtonPress,
                  fromPt,
                  Qt::LeftButton,
                  Qt::LeftButton);
        constexpr int kDragSteps = 6;
        for (int i = 1; i <= kDragSteps; ++i) {
          const double t = double(i) / kDragSteps;
          postMouse(QEvent::MouseMove,
                    fromPt + (toPt - fromPt) * t,
                    Qt::NoButton,
                    Qt::LeftButton);
        }
        postMouse(QEvent::MouseButtonRelease,
                  toPt,
                  Qt::LeftButton,
                  Qt::NoButton);
      };

      const QPointF origin = localSelection.topLeft();
      const double  sw     = localSelection.width();
      const double  sh     = localSelection.height();
      auto          selPt  = [&](double fx, double fy) {
        return origin + QPointF(sw * fx, sh * fy);
      };
      struct ShapeCase {
        ToolKind kind;
        QPointF  from;
        QPointF  to;
      };
      const QVector<ShapeCase> shapeCases{
          {ToolKind::Rectangle, selPt(0.06, 0.08), selPt(0.36, 0.32)},
          {ToolKind::Ellipse, selPt(0.46, 0.10), selPt(0.74, 0.36)},
          {ToolKind::Arrow, selPt(0.11, 0.42), selPt(0.44, 0.68)},
          {ToolKind::Highlight, selPt(0.54, 0.46), selPt(0.86, 0.56)},
          {ToolKind::Mosaic, selPt(0.48, 0.65), selPt(0.78, 0.88)},
          {ToolKind::Blur, selPt(0.11, 0.74), selPt(0.36, 0.92)},
      };
      int         shapeHits = 0;
      QStringList drawnKinds;
      for (const ShapeCase& shapeCase : shapeCases) {
        selectToolByButton(shapeCase.kind);
        const int before = m_host.overlay->document().count();
        dragLocal(shapeCase.from, shapeCase.to);
        const int after = m_host.overlay->document().count();
        if (after == before + 1
            && m_host.overlay->document().at(after - 1).kind
                   == shapeCase.kind) {
          ++shapeHits;
          drawnKinds << toolName(shapeCase.kind);
        }
      }
      out << "INPLACE_DEMO A3 shapes=" << shapeHits << "/" << shapeCases.size()
          << " drawn=" << drawnKinds.join(QLatin1Char('/')) << "\n";

      bool penOk = false;
      {
        selectToolByButton(ToolKind::Pen);
        const int     before = m_host.overlay->document().count();
        const QPointF start  = selPt(0.78, 0.16);
        postMouse(QEvent::MouseButtonPress,
                  start,
                  Qt::LeftButton,
                  Qt::LeftButton);
        for (int i = 1; i <= 8; ++i) {
          postMouse(QEvent::MouseMove,
                    selPt(0.78 + i * 0.018, 0.16 + (i % 2 ? 0.05 : 0.0)),
                    Qt::NoButton,
                    Qt::LeftButton);
        }
        postMouse(QEvent::MouseButtonRelease,
                  selPt(0.93, 0.21),
                  Qt::LeftButton,
                  Qt::NoButton);
        penOk = m_host.overlay->document().count() == before + 1
                && m_host.overlay->document().at(before).kind == ToolKind::Pen
                && m_host.overlay->document().at(before).points.size() >= 5;
      }

      bool numberOk = false;
      {
        selectToolByButton(ToolKind::Number);
        const int before = m_host.overlay->document().count();
        clickAt(selPt(0.90, 0.78));
        numberOk
            = m_host.overlay->document().count() == before + 1
              && m_host.overlay->document().at(before).kind == ToolKind::Number
              && m_host.overlay->document().at(before).text
                     == QLatin1String("1");
      }

      bool textOk = false;
      {
        selectToolByButton(ToolKind::Text);
        const int before = m_host.overlay->document().count();
        clickAt(selPt(0.82, 0.90));
        postKey(Qt::Key_H, QStringLiteral("H"));
        postKey(Qt::Key_I, QStringLiteral("i"));
        postKey(Qt::Key_Space, QStringLiteral(" "));
        postKey(Qt::Key_3, QStringLiteral("3"));
        postKey(Qt::Key_Return, QStringLiteral("\r"));
        textOk = m_host.overlay->document().count() == before + 1
                 && m_host.overlay->document().at(before).kind == ToolKind::Text
                 && m_host.overlay->document().at(before).text
                        == QLatin1String("Hi 3");
      }
      out << "INPLACE_DEMO A3 pen=" << (penOk ? 1 : 0)
          << " number=" << (numberOk ? 1 : 0) << " text=" << (textOk ? 1 : 0)
          << " textValue=\""
          << m_host.overlay->document()
                 .at(m_host.overlay->document().count() - 1)
                 .text
          << "\""
          << " total=" << m_host.overlay->document().count() << "\n";

      const int countBeforeUndo = m_host.overlay->document().count();
      postKey(Qt::Key_Z, QString(), Qt::ControlModifier);
      const int afterUndo = m_host.overlay->document().count();
      postKey(Qt::Key_Z, QString(), Qt::ControlModifier | Qt::ShiftModifier);
      const int  afterRedo = m_host.overlay->document().count();
      const bool undoOk
          = afterUndo == countBeforeUndo - 1 && afterRedo == countBeforeUndo;
      out << "INPLACE_DEMO A3 undo=" << (undoOk ? 1 : 0) << " count "
          << countBeforeUndo << "->" << afterUndo << "->" << afterRedo << "\n";

      bool   moveOk = false;
      QRectF movedBounds;
      {
        selectToolByButton(ToolKind::Select);
        const QRectF  beforeMove = m_host.overlay->document().at(0).bounds();
        const QPointF grip
            = origin + QPointF(beforeMove.center().x(), beforeMove.top());
        const QPointF shift(qMin(45.0, sw * 0.08), qMin(28.0, sh * 0.08));
        dragLocal(grip, grip + shift);
        movedBounds         = m_host.overlay->document().at(0).bounds();
        const QPointF delta = movedBounds.center() - beforeMove.center();
        moveOk              = qAbs(delta.x() - shift.x()) <= 2.0
                              && qAbs(delta.y() - shift.y()) <= 2.0
                              && m_host.overlay->selectedIndex() == 0;
      }
      out << "INPLACE_DEMO A3 move=" << (moveOk ? 1 : 0)
          << " bounds=" << qRound(movedBounds.x()) << ","
          << qRound(movedBounds.y()) << " " << qRound(movedBounds.width())
          << "x" << qRound(movedBounds.height()) << "\n";

      const int countBeforeDelete = m_host.overlay->document().count();
      postKey(Qt::Key_Delete, QString());
      const bool deleteOk
          = m_host.overlay->document().count() == countBeforeDelete - 1;
      out << "INPLACE_DEMO A3 delete=" << (deleteOk ? 1 : 0) << " count "
          << countBeforeDelete << "->" << m_host.overlay->document().count()
          << "\n";

      bool toolbarDragQuiet = false;
      {
        const int     before = m_host.overlay->document().count();
        const QPointF center = m_host.overlay->toolbarRect().center();
        dragLocal(center - QPointF(40, 0), center + QPointF(40, 0));
        toolbarDragQuiet = m_host.overlay->document().count() == before;
      }

      postMouse(QEvent::MouseMove, QPointF(2, 2), Qt::NoButton, Qt::NoButton);
      int    previewMismatch = -1;
      QImage onScreenImage;
      {
        const QImage onScreen
            = m_host.overlay->grab().toImage().convertToFormat(
                QImage::Format_ARGB32);
        onScreenImage = onScreen;
        const QImage exported
            = m_host.overlay->renderSelection(m_host.overlay->frozenSelection())
                  .convertToFormat(QImage::Format_ARGB32);
        const QRect selectionRect = localSelection.toAlignedRect();
        const QRect inner(6, 6, exported.width() - 12, exported.height() - 12);
        if (!exported.isNull() && inner.isValid() && !onScreen.isNull()) {
          previewMismatch = 0;
          int firstBadX   = -1;
          int firstBadY   = -1;
          if (isUnitDpr) {
            for (int ly = inner.top(); ly <= inner.bottom(); ++ly) {
              const int sy = ly + selectionRect.top();
              if (sy < 0 || sy >= onScreen.height()) { continue; }
              const QRgb* a
                  = reinterpret_cast<const QRgb*>(onScreen.constScanLine(sy));
              const QRgb* b
                  = reinterpret_cast<const QRgb*>(exported.constScanLine(ly));
              for (int lx = inner.left(); lx <= inner.right(); ++lx) {
                const int sx = lx + selectionRect.left();
                if (sx < 0 || sx >= onScreen.width()) { continue; }
                if (a[sx] != b[lx]) {
                  ++previewMismatch;
                  if (firstBadX < 0) {
                    firstBadX = sx;
                    firstBadY = sy;
                  }
                }
              }
            }
          } else {
            for (int ly = inner.top(); ly <= inner.bottom(); ly += 2) {
              const int   sy = qBound(0,
                                      qRound((ly + selectionRect.top()) * dpr),
                                      onScreen.height() - 1);
              const QRgb* a
                  = reinterpret_cast<const QRgb*>(onScreen.constScanLine(sy));
              const QRgb* b
                  = reinterpret_cast<const QRgb*>(exported.constScanLine(ly));
              for (int lx = inner.left(); lx <= inner.right(); lx += 2) {
                const int sx = qBound(0,
                                      qRound((lx + selectionRect.left()) * dpr),
                                      onScreen.width() - 1);
                const int d  = qMax(qMax(qAbs(qRed(a[sx]) - qRed(b[lx])),
                                         qAbs(qGreen(a[sx]) - qGreen(b[lx]))),
                                    qMax(qAbs(qBlue(a[sx]) - qBlue(b[lx])),
                                         qAbs(qAlpha(a[sx]) - qAlpha(b[lx]))));
                if (d > 16) { ++previewMismatch; }
              }
            }
          }
          if (previewMismatch > 0 && !outPrefix.isEmpty()) {
            onScreen.copy(selectionRect)
                .save(outPrefix + QStringLiteral("-preview.png"));
            exported.save(outPrefix + QStringLiteral("-export.png"));
            if (firstBadX >= 0 && firstBadY >= 0) {
              const QRgb sa = reinterpret_cast<const QRgb*>(
                  onScreen.constScanLine(firstBadY))[firstBadX];
              const QRgb sb
                  = reinterpret_cast<const QRgb*>(exported.constScanLine(
                      firstBadY
                      - selectionRect.top()))[firstBadX - selectionRect.left()];
              out << "INPLACE_DEMO A3 firstBad=" << firstBadX << ","
                  << firstBadY << " screen=#" << QString::number(sa, 16)
                  << " export=#" << QString::number(sb, 16) << "\n";
            }
          }
        }
      }
      out << "INPLACE_DEMO A3 previewMatchesExport="
          << (previewMismatch == 0 ? 1 : 0) << " mismatch=" << previewMismatch
          << " toolbarDragQuiet=" << (toolbarDragQuiet ? 1 : 0) << "\n";
      out << "INPLACE_DEMO A3 status " << m_host.overlay->annotationStatus()
          << "\n";
      if (!outPrefix.isEmpty() && !onScreenImage.isNull()) {
        onScreenImage.copy(localSelection.toAlignedRect())
            .save(outPrefix + QStringLiteral("-annotated.png"));
        onScreenImage.save(outPrefix
                           + QStringLiteral("-annotated-overlay.png"));
      }

      const bool a3ok = shapeHits == shapeCases.size() && penOk && numberOk
                        && textOk && undoOk && moveOk && deleteOk
                        && toolbarDragQuiet && previewMismatch == 0;
      out << (a3ok ? "INPLACE_DEMO A3 PASS" : "INPLACE_DEMO A3 FAIL") << "\n";

      const QRectF colorCell = m_host.overlay->colorButtonRect();
      const QRectF widthCell = m_host.overlay->widthButtonRect();
      const bool   cellsInBar
          = !colorCell.isEmpty() && !widthCell.isEmpty()
            && !colorCell.intersects(widthCell)
            && m_host.overlay->toolbarRect().contains(colorCell)
            && m_host.overlay->toolbarRect().contains(widthCell);

      clickAt(colorCell.center());
      const bool colorPanelOpened
          = m_host.overlay->openPanel() == Overlay::Panel::Color;
      const QRectF colorPanel          = m_host.overlay->panelRect();
      const bool panelOutsideSelection = !colorPanel.intersects(localSelection)
                                         && surface.contains(colorPanel);
      const QColor picked              = Overlay::palette().at(5);
      if (!outPrefix.isEmpty() && colorPanelOpened) {
        m_host.overlay->grab().save(outPrefix
                                    + QStringLiteral("-panel-color.png"));
      }
      clickAt(m_host.overlay->swatchRect(5).center());
      const bool swatchPicked
          = m_host.overlay->annotationColor() == picked
            && m_host.overlay->openPanel() == Overlay::Panel::None;

      selectToolByButton(ToolKind::Rectangle);
      const int beforeColorDraw = m_host.overlay->document().count();
      dragLocal(selPt(0.22, 0.62), selPt(0.42, 0.84));
      const bool drawnColor
          = m_host.overlay->document().count() == beforeColorDraw + 1
            && m_host.overlay->document().at(beforeColorDraw).color == picked;
      out << "INPLACE_DEMO A31 cells=" << (cellsInBar ? 1 : 0)
          << " colorPanel=" << (colorPanelOpened ? 1 : 0)
          << " outsideSelection=" << (panelOutsideSelection ? 1 : 0)
          << " swatchPick=" << (swatchPicked ? 1 : 0)
          << " color=" << m_host.overlay->annotationColor().name()
          << " drawnColor="
          << (drawnColor
                  ? m_host.overlay->document().at(beforeColorDraw).color.name()
                  : QStringLiteral("(none)"))
          << "\n";

      clickAt(widthCell.center());
      const bool widthPanelOpened
          = m_host.overlay->openPanel() == Overlay::Panel::Width;
      const QRectF  track = m_host.overlay->widthTrackRect();
      const QPointF sliderTarget(track.left() + track.width() * 0.7,
                                 track.center().y());
      const int expectedWidth = m_host.overlay->widthFromPosition(sliderTarget);
      if (!outPrefix.isEmpty() && widthPanelOpened) {
        m_host.overlay->grab().save(outPrefix
                                    + QStringLiteral("-panel-width.png"));
      }
      dragLocal(track.center(), sliderTarget);
      const bool sliderWorks
          = m_host.overlay->annotationWidth() == expectedWidth;
      selectToolByButton(ToolKind::Pen);
      const int beforeWidthDraw = m_host.overlay->document().count();
      dragLocal(selPt(0.55, 0.86), selPt(0.86, 0.92));
      const bool drawnWidth
          = m_host.overlay->document().count() == beforeWidthDraw + 1
            && m_host.overlay->document().at(beforeWidthDraw).width
                   == expectedWidth;
      out << "INPLACE_DEMO A31 widthPanel=" << (widthPanelOpened ? 1 : 0)
          << " slider=" << (sliderWorks ? 1 : 0) << " width=" << expectedWidth
          << " (actual " << m_host.overlay->annotationWidth() << ") drawnWidth="
          << m_host.overlay->document().at(beforeWidthDraw).width << "\n";

      const int beforeQuiet = m_host.overlay->document().count();
      clickAt(colorCell.center());
      const QPointF gapPoint = (m_host.overlay->swatchRect(0).bottomRight()
                                + m_host.overlay->swatchRect(1).topLeft())
                               / 2.0;
      postMouse(QEvent::MouseButtonPress,
                gapPoint,
                Qt::LeftButton,
                Qt::LeftButton);
      postMouse(QEvent::MouseButtonRelease,
                gapPoint,
                Qt::LeftButton,
                Qt::NoButton);
      const bool panelClickQuiet
          = m_host.overlay->document().count() == beforeQuiet;
      postKey(Qt::Key_Escape, QString());
      const bool escClosesPanel
          = m_host.overlay->openPanel() == Overlay::Panel::None
            && m_host.overlay->isAnnotating();
      clickAt(colorCell.center());
      const QRectF activePanel
          = m_host.overlay->panelRect().adjusted(-2, -2, 2, 2);
      const QRectF activeBar
          = m_host.overlay->toolbarRect().adjusted(-2, -2, 2, 2);
      const QVector<QPointF> outsideCandidates{
          QPointF(8.0, 8.0),
          QPointF(surface.right() - 8.0, 8.0),
          QPointF(8.0, surface.bottom() - 8.0),
          QPointF(surface.right() - 8.0, surface.bottom() - 8.0),
          localSelection.center(),
      };
      QPointF outsidePoint(8.0, 8.0);
      for (const QPointF& cand : outsideCandidates) {
        if (surface.contains(cand) && !activePanel.contains(cand)
            && !activeBar.contains(cand) && !localSelection.contains(cand)) {
          outsidePoint = cand;
          break;
        }
      }
      if (activePanel.contains(outsidePoint)
          || activeBar.contains(outsidePoint)) {
        for (const QPointF& cand : outsideCandidates) {
          if (surface.contains(cand) && !activePanel.contains(cand)
              && !activeBar.contains(cand)) {
            outsidePoint = cand;
            break;
          }
        }
      }
      clickAt(outsidePoint);
      const bool outsideQuiet
          = m_host.overlay->openPanel() == Overlay::Panel::None
            && m_host.overlay->document().count() == beforeQuiet;
      out << "INPLACE_DEMO A31 panelClickQuiet=" << (panelClickQuiet ? 1 : 0)
          << " escCloses=" << (escClosesPanel ? 1 : 0)
          << " outsideQuiet=" << (outsideQuiet ? 1 : 0) << "\n";

      const bool a31ok = cellsInBar && colorPanelOpened && panelOutsideSelection
                         && swatchPicked && drawnColor && widthPanelOpened
                         && sliderWorks && drawnWidth && panelClickQuiet
                         && escClosesPanel && outsideQuiet;
      out << (a31ok ? "INPLACE_DEMO A31 PASS" : "INPLACE_DEMO A31 FAIL")
          << "\n";

      const QRectF selBeforeB   = m_host.overlay->localSelectionRect();
      const int    countBeforeB = m_host.overlay->document().count();
      selectToolByButton(ToolKind::Rectangle);
      dragLocal(selBeforeB.topLeft() + QPointF(200, 150),
                selBeforeB.topLeft() + QPointF(320, 240));
      const int    markerIndex = m_host.overlay->document().count() - 1;
      const QRectF markerBefore
          = m_host.overlay->document().at(markerIndex).bounds();

      dragLocal(selBeforeB.topLeft(), selBeforeB.topLeft() + QPointF(-40, -30));
      const QRectF selGrown = m_host.overlay->localSelectionRect();
      const bool   gripCorner
          = qAbs(selGrown.left() - (selBeforeB.left() - 40)) <= 1.5
            && qAbs(selGrown.top() - (selBeforeB.top() - 30)) <= 1.5
            && qAbs(selGrown.right() - selBeforeB.right()) <= 1.5
            && qAbs(selGrown.bottom() - selBeforeB.bottom()) <= 1.5;

      const QRectF markerAfter
          = m_host.overlay->document().at(markerIndex).bounds();
      const QPointF screenBefore
          = selBeforeB.topLeft() + markerBefore.topLeft();
      const QPointF screenAfter = selGrown.topLeft() + markerAfter.topLeft();
      const bool    anchored
          = (screenBefore - screenAfter).manhattanLength() <= 2.0;
      const bool annotationsKept
          = m_host.overlay->document().count() == countBeforeB + 1;

      dragLocal(QPointF(selGrown.right(), selGrown.center().y()),
                QPointF(selGrown.left() + 4, selGrown.center().y()));
      const QRectF selMin = m_host.overlay->localSelectionRect();
      const bool   minWidth
          = qAbs(selMin.width() - 16.0) <= 1.5 && selMin.height() > 2;
      out << "INPLACE_DEMO B gripCorner=" << (gripCorner ? 1 : 0)
          << " minWidth=" << (minWidth ? 1 : 0)
          << " anchored=" << (anchored ? 1 : 0)
          << " annotationsKept=" << (annotationsKept ? 1 : 0) << " selection "
          << qRound(selBeforeB.x()) << "," << qRound(selBeforeB.y()) << " "
          << qRound(selBeforeB.width()) << "x" << qRound(selBeforeB.height())
          << " -> " << qRound(selGrown.x()) << "," << qRound(selGrown.y())
          << " " << qRound(selGrown.width()) << "x" << qRound(selGrown.height())
          << "\n";

      m_host.overlay->applySelectionLocal(selBeforeB);
      const QRectF nudgeBase = m_host.overlay->localSelectionRect();
      postKey(Qt::Key_Right, QString());
      postKey(Qt::Key_Right, QString());
      postKey(Qt::Key_Down, QString(), Qt::ShiftModifier);
      const QRectF nudged = m_host.overlay->localSelectionRect();
      const bool   arrowNudge
          = qAbs(nudged.left() - (nudgeBase.left() + 2)) <= 0.5
            && qAbs(nudged.top() - (nudgeBase.top() + 10)) <= 0.5
            && qAbs(nudged.width() - nudgeBase.width()) <= 0.5
            && qAbs(nudged.height() - nudgeBase.height()) <= 0.5;

      postKey(Qt::Key_A, QString(), Qt::ControlModifier);
      const bool selectAll = m_host.overlay->localSelectionRect() == surface;
      m_host.overlay->applySelectionLocal(selBeforeB);

      postMouse(QEvent::MouseMove, QPointF(2, 2), Qt::NoButton, Qt::NoButton);
      postKey(Qt::Key_Escape, QString());
      int bMismatch = -1;
      {
        const QImage onScreenB
            = m_host.overlay->grab().toImage().convertToFormat(
                QImage::Format_ARGB32);
        const QImage exportedB
            = m_host.overlay->renderSelection(m_host.overlay->frozenSelection())
                  .convertToFormat(QImage::Format_ARGB32);
        const QRect selRectB
            = m_host.overlay->localSelectionRect().toAlignedRect();
        const QRect innerB(6,
                           6,
                           exportedB.width() - 12,
                           exportedB.height() - 12);
        if (!exportedB.isNull() && innerB.isValid() && !onScreenB.isNull()) {
          bMismatch = 0;
          if (isUnitDpr) {
            for (int ly = innerB.top(); ly <= innerB.bottom(); ++ly) {
              const int sy = ly + selRectB.top();
              if (sy < 0 || sy >= onScreenB.height()) { continue; }
              const QRgb* a
                  = reinterpret_cast<const QRgb*>(onScreenB.constScanLine(sy));
              const QRgb* b
                  = reinterpret_cast<const QRgb*>(exportedB.constScanLine(ly));
              for (int lx = innerB.left(); lx <= innerB.right(); ++lx) {
                const int sx = lx + selRectB.left();
                if (sx >= 0 && sx < onScreenB.width() && a[sx] != b[lx]) {
                  ++bMismatch;
                }
              }
            }
          } else {
            for (int ly = innerB.top(); ly <= innerB.bottom(); ly += 2) {
              const int   sy = qBound(0,
                                      qRound((ly + selRectB.top()) * dpr),
                                      onScreenB.height() - 1);
              const QRgb* a
                  = reinterpret_cast<const QRgb*>(onScreenB.constScanLine(sy));
              const QRgb* b
                  = reinterpret_cast<const QRgb*>(exportedB.constScanLine(ly));
              for (int lx = innerB.left(); lx <= innerB.right(); lx += 2) {
                const int sx = qBound(0,
                                      qRound((lx + selRectB.left()) * dpr),
                                      onScreenB.width() - 1);
                const int d  = qMax(qMax(qAbs(qRed(a[sx]) - qRed(b[lx])),
                                         qAbs(qGreen(a[sx]) - qGreen(b[lx]))),
                                    qMax(qAbs(qBlue(a[sx]) - qBlue(b[lx])),
                                         qAbs(qAlpha(a[sx]) - qAlpha(b[lx]))));
                if (d > 16) { ++bMismatch; }
              }
            }
          }
        }
      }
      out << "INPLACE_DEMO B arrowNudge=" << (arrowNudge ? 1 : 0)
          << " selectAll=" << (selectAll ? 1 : 0)
          << " previewStillMatchesExport=" << (bMismatch == 0 ? 1 : 0)
          << " mismatch=" << bMismatch << "\n";

      const bool bok = gripCorner && minWidth && anchored && annotationsKept
                       && arrowNudge && selectAll && bMismatch == 0;
      out << (bok ? "INPLACE_DEMO B PASS" : "INPLACE_DEMO B FAIL") << "\n";

      const bool commitMode
          = qEnvironmentVariableIsSet("PINPIX_INPLACE_DEMO_COMMIT")
            || !qEnvironmentVariable("PINPIX_INPLACE_DEMO_ACTION").isEmpty();
      bool          exitWorks = false;
      const QString actionMode
          = qEnvironmentVariable("PINPIX_INPLACE_DEMO_ACTION");
      if (commitMode || !actionMode.isEmpty()) {
        if (actionMode == QLatin1String("copy")) {
          postKey(Qt::Key_C, QString(), Qt::ControlModifier);
        } else if (actionMode == QLatin1String("save")) {
          postKey(Qt::Key_S, QString(), Qt::ControlModifier);
        } else if (actionMode == QLatin1String("pin")) {
          postKey(Qt::Key_T, QString(), Qt::ControlModifier);
        } else if (actionMode == QLatin1String("scroll")) {
          postKey(Qt::Key_L, QString(), Qt::ControlModifier);
          QTimer::singleShot(4000, this, [this]() {
            if (m_host.scrollCapturer && m_host.scrollCapturer->isRunning()) {
              m_host.scrollCapturer->stop();
            }
          });
        } else if (actionMode == QLatin1String("ocr")) {
          postKey(Qt::Key_O, QString(), Qt::ControlModifier);
        } else {
          postKey(Qt::Key_Return, QStringLiteral("\r"));
        }
        exitWorks = !m_host.overlay->isAnnotating();
        out << "INPLACE_DEMO exit=Enter(commit) ok=" << (exitWorks ? 1 : 0)
            << "\n";
      } else if (actionButtons.size() == 2) {
        const Overlay::ActionButton& cancel = actionButtons.at(0).confirm
                                                  ? actionButtons.at(1)
                                                  : actionButtons.at(0);
        clickAt(cancel.rect.center());
        exitWorks = !m_host.overlay->isAnnotating();
      }
      const bool cancelWorks = exitWorks;

      out << "INPLACE_DEMO barOutsideSelection="
          << (barOutsideSelection ? 1 : 0)
          << " barInsideSurface=" << (barInsideSurface ? 1 : 0)
          << " gapQuiet=" << (gapQuiet ? 1 : 0)
          << " hover=" << (hoverWorks ? 1 : 0)
          << " hoverCell=" << hoverCellIndex
          << " cancelButton=" << (cancelWorks ? 1 : 0) << "\n";
      out << "INPLACE_DEMO barGoesAboveWhenNoRoom=" << (barGoesAbove ? 1 : 0)
          << " barClampedAtRightEdge=" << (barClamped ? 1 : 0)
          << " edgeBar=" << qRound(edgeBar.x()) << "," << qRound(edgeBar.y())
          << " " << qRound(edgeBar.width()) << "x" << qRound(edgeBar.height())
          << "\n";

      const bool a2ok = annotating && !toolButtons.isEmpty()
                        && barOutsideSelection && barInsideSurface
                        && toolHits == toolButtons.size() && keyHits == 9
                        && gapQuiet && hoverWorks && cancelWorks && barGoesAbove
                        && barClamped;
      out << (a2ok ? "INPLACE_DEMO A2 PASS" : "INPLACE_DEMO A2 FAIL") << "\n";
      const bool allOk = a1ok && a2ok && a3ok && a31ok && bok;
      out << (allOk ? "INPLACE_DEMO ALL PASS" : "INPLACE_DEMO ALL FAIL")
          << "\n";
      out.flush();
      if (commitMode) {
        const int waitMs = qEnvironmentVariable("PINPIX_INPLACE_DEMO_ACTION")
                                   == QLatin1String("scroll")
                               ? 9000
                               : 4000;
        QTimer::singleShot(waitMs, this, [allOk]() {
          QCoreApplication::exit(allOk ? 0 : 1);
        });
      } else {
        QCoreApplication::exit(allOk ? 0 : 1);
      }
    }();
  };
  (*verification)(0);

  return QCoreApplication::exec();
}

int DiagnosticsRunner::runBenchCapture(const QString& path) {
  if (!m_host.backend || !m_host.backendError.isEmpty()) {
    QTextStream(stderr) << "BENCH_CAPTURE_ERROR " << m_host.backendError
                        << "\n";
    return 2;
  }
  const qint64 frameAt = QDateTime::currentMSecsSinceEpoch();
  QEventLoop   loop;
  QTimer       timeout;
  timeout.setSingleShot(true);
  QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
  bool ok = false;
  m_host.backend->captureRect(QRectF(m_host.virtualGeometry()),
                              [&](const CaptureImage& frame) {
                                ok = frame.ok()
                                     && frame.image.save(path, "PNG");
                                loop.quit();
                              });
  timeout.start(20000);
  loop.exec();
  QTextStream out(stdout);
  out << "BENCH_CAPTURE t=" << frameAt << " path=" << path
      << " ok=" << (ok ? 1 : 0) << "\n";
  out.flush();
  return ok ? 0 : 1;
}

int DiagnosticsRunner::runPortalScreencastProbe(const QString& tokenFile) {
  QTextStream out(stdout);
  QString     token;
  if (!tokenFile.isEmpty()) {
    QFile file(tokenFile);
    if (file.exists() && file.open(QIODevice::ReadOnly)) {
      token = QString::fromUtf8(file.readAll()).trimmed();
    }
    out << "PORTAL_SCREENCAST_TOKEN_FILE " << tokenFile
        << " exists=" << (token.isEmpty() ? 0 : 1) << "\n";
  }

  PortalScreencast portal;
  QEventLoop       loop;
  m_host.setNestedEventLoop(&loop);
  PortalScreencast::Result result;
  portal.start(
      token,
      /*persistMode=*/2,
      [&](const PortalScreencast::Result& r) {
        result = r;
        loop.quit();
      },
      m_host.options.probePortalNoStart);
  QTimer::singleShot(180000, &loop, &QEventLoop::quit);
  loop.exec();
  m_host.setNestedEventLoop(nullptr);

  out << "PORTAL_SCREENCAST_RESULT " << result.describe() << "\n";
  const bool silent
      = result.startLatencyMs >= 0 && result.startLatencyMs < 1000;
  if (result.startLatencyMs >= 0) {
    out << "PORTAL_SCREENCAST_DIALOG_LIKELY " << (silent ? 0 : 1)
        << " (startLatencyMs=" << result.startLatencyMs << ")\n";
  }

  if (result.ok && !m_host.options.probePortalNoStart) {
    QString pipewireError;
    int     fd = portal.openPipeWireRemote(&pipewireError);
    out << "PORTAL_SCREENCAST_PIPEWIRE_FD ok=" << (fd >= 0 ? 1 : 0)
        << " fd=" << fd
        << (pipewireError.isEmpty()
                ? QString()
                : QStringLiteral(" error=%1").arg(pipewireError))
        << "\n";
    out.flush();
    if (fd >= 0 && m_host.options.probePipewireLib > 0) {
      runPipeWireLibProbe(
          fd,
          result.streams.isEmpty() ? 0 : result.streams.first().nodeId,
          m_host.options.probePipewireLib,
          m_host.options.probePipewireOut);
    }
    if (fd >= 0 && m_host.options.probePipewireFrames > 0) {
      uint nodeId = 0;
      if (!result.streams.isEmpty()) { nodeId = result.streams.first().nodeId; }
      out << "PIPEWIRE_PROBE_NODEID " << nodeId
          << " (from portal response streams)\n";
      out.flush();
      runPipeWireFrameProbe(fd,
                            m_host.options.probePipewireFrames,
                            m_host.options.probePipewireOut,
                            nodeId);
    }
    if (fd >= 0) { ::close(fd); }
  }

  if (!result.restoreToken.isEmpty() && !tokenFile.isEmpty()) {
    QDir().mkpath(QFileInfo(tokenFile).absolutePath());
    QSaveFile        file(tokenFile);
    const QByteArray bytes = result.restoreToken.toUtf8();
    if (file.open(QIODevice::WriteOnly)
        && file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner)
        && file.write(bytes) == bytes.size() && file.commit()) {
      out << "PORTAL_SCREENCAST_TOKEN_SAVED " << tokenFile << "\n";
    }
  }
  portal.closeSession();
  out.flush();
  return result.ok ? 0 : 1;
}

int DiagnosticsRunner::runPipeWireFrameProbe(int            fd,
                                             int            frameCount,
                                             const QString& outDir,
                                             uint           nodeId) {
  QTextStream   out(stdout);
  const QString program
      = QStandardPaths::findExecutable(QStringLiteral("gst-launch-1.0"));
  if (program.isEmpty()) {
    out << "PIPEWIRE_PROBE_NO_GSTREAMER gst-launch-1.0 not found in PATH; "
           "cannot verify frame capture\n";
    out.flush();
    return 4;
  }
  if (!QDir().mkpath(outDir)) {
    out << "PIPEWIRE_PROBE_ERROR failed to create " << outDir << "\n";
    out.flush();
    return 3;
  }
  for (const QString& old :
       QDir(outDir).entryList({QStringLiteral("frame-*")}, QDir::Files)) {
    QFile::remove(outDir + QLatin1Char('/') + old);
  }

  const int childFd = ::dup(fd);
  if (childFd < 0) {
    out << "PIPEWIRE_PROBE_ERROR dup(fd) failed\n";
    out.flush();
    return 5;
  }

  const QString rawPath = outDir + QStringLiteral("/frames.png");
  QString       target;
  {
    QProcess dump;
    dump.start(QStringLiteral("pw-dump"), {});
    if (!dump.waitForFinished(6000)) {
      dump.kill();
    } else {
      const QJsonDocument doc
          = QJsonDocument::fromJson(dump.readAllStandardOutput());
      for (const QJsonValue& entry : doc.array()) {
        const QJsonObject object = entry.toObject();
        if (object.value(QStringLiteral("type")).toString()
            != QLatin1String("PipeWire:Interface:Node")) {
          continue;
        }
        const QJsonObject props = object.value(QStringLiteral("info"))
                                      .toObject()
                                      .value(QStringLiteral("props"))
                                      .toObject();
        if (props.value(QStringLiteral("media.class")).toString()
            != QLatin1String("Video/Source")) {
          continue;
        }
        const int     id = object.value(QStringLiteral("id")).toInt();
        const QString name
            = props.value(QStringLiteral("node.name")).toString();
        out << "PIPEWIRE_PROBE_TARGET id=" << id << " name=" << name
            << " description="
            << props.value(QStringLiteral("node.description")).toString()
            << "\n";
        target = name.isEmpty() ? QString::number(id) : name;
        break;
      }
    }
  }
  if (target.isEmpty() && nodeId > 0) {
    target = QString::number(nodeId);
    out << "PIPEWIRE_PROBE_TARGET using portal node id=" << nodeId << "\n";
  }
  if (target.isEmpty()) {
    out << "PIPEWIRE_PROBE_TARGET (no available target)\n";
  }

  QStringList args{QStringLiteral("-q"),
                   QStringLiteral("pipewiresrc"),
                   QStringLiteral("fd=%1").arg(childFd),
                   QStringLiteral("num-buffers=%1").arg(frameCount),
                   QStringLiteral("!"),
                   QStringLiteral("videoconvert"),
                   QStringLiteral("!"),
                   QStringLiteral("avenc_png"),
                   QStringLiteral("!"),
                   QStringLiteral("filesink"),
                   QStringLiteral("location=%1").arg(rawPath)};
  if (!target.isEmpty()) {
    args.insert(3, QStringLiteral("path=%1").arg(target));
  }
  out << "PIPEWIRE_PROBE_CMD gst-launch-1.0 " << args.join(QLatin1Char(' '))
      << "\n";
  out.flush();

  QElapsedTimer timer;
  timer.start();
  QProcess proc;
  proc.setProcessChannelMode(QProcess::MergedChannels);
  proc.start(program, args);
  if (!proc.waitForStarted(5000)) {
    out << "PIPEWIRE_PROBE_ERROR failed to start gst-launch: "
        << proc.errorString() << "\n";
    out.flush();
    ::close(childFd);
    return 6;
  }

  qint64                  firstFrameMs = -1;
  QString                 firstFrameSize;
  static const QByteArray pngMagic("\x89PNG\r\n\x1a\n", 8);
  const auto              countFrames = [&]() -> int {
    QFile file(rawPath);
    if (!file.open(QIODevice::ReadOnly)) { return 0; }
    const QByteArray blob  = file.readAll();
    int              count = 0;
    for (int at = blob.indexOf(pngMagic); at >= 0;
         at     = blob.indexOf(pngMagic, at + 1)) {
      ++count;
    }
    return count;
  };

  while (proc.state() != QProcess::NotRunning) {
    proc.waitForFinished(100);
    if (firstFrameMs < 0 && countFrames() > 0) {
      firstFrameMs = timer.elapsed();
      const QImage first(rawPath);
      if (!first.isNull()) {
        firstFrameSize
            = QStringLiteral("%1x%2").arg(first.width()).arg(first.height());
      }
    }
    if (timer.elapsed() > 20000) {
      proc.kill();
      break;
    }
  }
  const QString gstOutput = QString::fromLocal8Bit(proc.readAll()).simplified();
  const int     frames    = countFrames();

  out << "PIPEWIRE_PROBE frames=" << frames << " firstFrameMs=" << firstFrameMs
      << " elapsedMs=" << timer.elapsed() << " exit=" << proc.exitCode()
      << " bytes=" << QFileInfo(rawPath).size() << "\n";
  if (frames > 0) {
    out << "PIPEWIRE_PROBE_FIRST " << rawPath << " size=" << firstFrameSize
        << "\n";
  } else {
    out << "PIPEWIRE_PROBE_GST_OUTPUT " << gstOutput.left(700) << "\n";
  }
  out.flush();
  ::close(childFd);
  return frames > 0 ? 0 : 1;
}

int DiagnosticsRunner::runPipeWireLibProbe(int            fd,
                                           uint           nodeId,
                                           int            frameCount,
                                           const QString& outDir) {
  QTextStream out(stdout);
  if (!PipeWireFrameSource::isAvailable()) {
    out << "PIPEWIRE_LIB_UNAVAILABLE built without libpipewire-0.3\n";
    out.flush();
    return 4;
  }
  QRectF monitor;
  if (m_host.backend) {
    const QVector<OutputInfo> outputs = m_host.backend->outputs();
    if (!outputs.isEmpty()) {
      monitor = QRectF(outputs.first().logicalGeometry);
    }
  }
  if (monitor.isEmpty()) {
    out << "PIPEWIRE_LIB_ERROR output geometry unavailable; cannot crop frame "
           "to selection\n";
    out.flush();
    return 5;
  }
  const QRectF region(monitor.x() + monitor.width() / 4,
                      monitor.y() + monitor.height() / 4,
                      monitor.width() / 2,
                      monitor.height() / 2);
  out << "PIPEWIRE_LIB_REGION monitor=" << monitor.width() << "x"
      << monitor.height() << " region=" << region.width() << "x"
      << region.height() << "\n";
  out.flush();

  PipeWireFrameSource source;
  source.setTargetFps(15);
  QString startError;
  if (!source.start(fd, nodeId, monitor, region, &startError)) {
    out << "PIPEWIRE_LIB_START_FAILED " << startError << "\n";
    out.flush();
    return 6;
  }

  QElapsedTimer timer;
  timer.start();
  qint64  firstFrameMs = -1;
  quint64 seen         = 0;
  while (timer.elapsed() < 15000) {
    const quint64 got = source.receivedFrames();
    if (got != seen) {
      seen = got;
      if (firstFrameMs < 0) { firstFrameMs = timer.elapsed(); }
      if (frameCount > 0 && int(got) >= frameCount) { break; }
    }
    if (!source.error().isEmpty()) { break; }
    QThread::msleep(5);
  }
  const QImage  frame       = source.latestFrame();
  const QString format      = source.negotiatedFormat();
  const QString streamError = source.error();
  source.stop();

  const double seconds = qMax(0.001, double(timer.elapsed()) / 1000.0);
  out << "PIPEWIRE_LIB frames=" << seen << " firstFrameMs=" << firstFrameMs
      << " elapsedMs=" << timer.elapsed()
      << " fps=" << QString::number(double(seen) / seconds, 'f', 2)
      << " format=\"" << format << "\" image=" << frame.width() << "x"
      << frame.height() << "\n";
  if (!streamError.isEmpty()) {
    out << "PIPEWIRE_LIB_STREAM_ERROR " << streamError << "\n";
  }
  if (!frame.isNull() && !outDir.isEmpty()) {
    QDir().mkpath(outDir);
    const QString path = outDir + QStringLiteral("/lib-last-frame.png");
    if (frame.save(path, "PNG")) {
      out << "PIPEWIRE_LIB_SAVED " << path << "\n";
    }
  }
  out.flush();
  return seen > 0 ? 0 : 1;
}

}  // namespace pinpix
