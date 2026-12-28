// Pixel magnifier loupe and multi-format color picker composed into Overlay.
#pragma once

#include <QColor>
#include <QImage>
#include <QPoint>
#include <QPointF>
#include <QSize>
#include <QString>

class QKeyEvent;
class QPainter;

namespace pinpix {

class OverlayLoupe {
public:
  enum class ColorFormat { Hex, Rgb, Hsl, Hsv, Cmyk, Custom };

  enum class KeyOutcome {
    Ignored,
    Consumed,
    Updated,
    ApplyColor,
    CopiedAndClose
  };

  struct KeyResult {
    KeyOutcome outcome = KeyOutcome::Ignored;
    QColor     pickedColor;
    QString    notice;
  };

  void   reset();
  void   hide();
  void   setMagnifier(bool enabled) { m_magnifier = enabled; }
  bool   isActive() const { return m_magnifier || m_keyboardSample; }
  QPoint samplePixel() const { return m_samplePixel; }

  void           setColorFormatTemplate(const QString& tpl);
  const QString& colorFormatTemplate() const { return m_colorFormatTemplate; }
  ColorFormat    colorFormat() const { return m_colorFormat; }

  static QString formatColor(const QColor&  color,
                             ColorFormat    format,
                             const QString& customTemplate = {},
                             const QPoint&  pixel          = {});

  QString sampleText(const QImage& physicalFrame) const;

  /// Updates the sampled physical pixel from overlay-local coordinates.
  /// Returns true when the overlay should repaint.
  bool track(const QPointF& local,
             const QImage&  physicalFrame,
             double         frozenScale);

  /// Handles Alt (magnify), Shift (cycle format), X (copy coords), C (pick or
  /// copy color), and WASD (1-pixel nudge).
  KeyResult handleKey(QKeyEvent*    event,
                      const QImage& physicalFrame,
                      bool          busyDrag,
                      bool          applyToTool);

  /// Dismisses Alt-held magnifier on key release; returns true if consumed.
  bool handleKeyRelease(QKeyEvent* event);

  void draw(QPainter&     painter,
            const QImage& physicalFrame,
            double        frozenScale,
            const QSize&  surfaceSize,
            bool          applyToTool) const;

private:
  QPoint      m_samplePixel{-1, -1};
  bool        m_magnifier      = false;
  bool        m_keyboardSample = false;
  ColorFormat m_colorFormat    = ColorFormat::Hex;
  QString     m_colorFormatTemplate;
};

}  // namespace pinpix
