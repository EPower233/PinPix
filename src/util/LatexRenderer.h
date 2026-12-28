// Native Qt LaTeX math typesetter and multi-format converter (QImage / SVG /
// MathML / OMML) Shared by pinned formula cards (P05) and formula OCR
// preview/export (M25), with zero network or browser dependencies.
#pragma once

#include <QColor>
#include <QImage>
#include <QString>

namespace pinpix {

class LatexRenderer {
public:
  struct Style {
    int    baseFontPx = 28;
    int    padding    = 20;
    QColor foreground = QColor(24, 28, 36);
    QColor background = QColor(255, 255, 255);
    double dpr        = 1.0;
  };

  /// Check whether text is clearly a LaTeX math formula (avoids false positives
  /// on plain text, colors, or currency)
  static bool isLatexExpression(const QString& text);

  /// Strip outer $...$ / $$...$$ / \[...\] / \(...\) delimiters and normalize
  /// whitespace
  static QString stripDelimiters(const QString& text);

  /// Render a LaTeX formula to a high-DPI raster image
  static QImage renderImage(const QString& latex) {
    return renderImage(latex, Style{});
  }
  static QImage renderImage(const QString& latex, const Style& style);

  /// Export scalable vector SVG markup
  static QString renderToSvg(const QString& latex) {
    return renderToSvg(latex, Style{});
  }
  static QString renderToSvg(const QString& latex, const Style& style);

  /// Convert to standard Presentation MathML (<math xmlns="...">...</math>)
  static QString toMathML(const QString& latex);

  /// Convert to Word OMML (<m:oMath xmlns:m="...">...</m:oMath>)
  static QString toOmml(const QString& latex);
};

}  // namespace pinpix
