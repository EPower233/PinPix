#include "pin/PinCard.h"
#include "i18n/I18n.h"
#include "pin/PinContent.h"
#include "util/LatexRenderer.h"

#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QRegularExpression>
#include <QSet>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextFragment>
#include <QWheelEvent>
#include <QtMath>

namespace pinpix {
namespace {

constexpr int maxHtml      = 65536;
constexpr int maxText      = 16384;
constexpr int padding      = 16;
constexpr int header       = 44;
constexpr int footer       = 38;
constexpr int pageHeight   = 380;
constexpr int fileRow      = 48;
constexpr int filesPerPage = 6;
constexpr int swatch       = 105;
constexpr int colorRow     = 36;

QFont cardFont(int size, QFont::Weight weight = QFont::Normal) {
  QFont f = QApplication::font();
  f.setPixelSize(size);
  f.setWeight(weight);
  return f;
}

class CardDocument final : public QTextDocument {
public:
  CardDocument() {
    setUndoRedoEnabled(false);
    setDocumentMargin(0);
    setDefaultFont(cardFont(16));
    QTextOption option;
    option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    setDefaultTextOption(option);
  }

protected:
  QVariant loadResource(int, const QUrl&) override { return {}; }
};

// Never pass raw tags or attributes to Qt; rebuild only fixed tags with
// normalized color, weight, and decoration. Cap node count and nesting depth to
// reject pathological input; images, link targets, stylesheets, and scripts are
// stripped.
QString safeMarkup(const QString& input) {
  if (input.isEmpty() || input.size() > maxHtml) { return {}; }
  static const QStringList tags
      = {"p",   "b",   "i",   "u",  "s",  "em", "strong", "del",        "small",
         "sub", "sup", "pre", "ul", "ol", "li", "div",    "blockquote", "code",
         "h1",  "h2",  "h3",  "h4", "h5", "h6", "span",   "font"};
  static const QStringList        hidden = {"head",
                                            "script",
                                            "style",
                                            "title",
                                            "svg",
                                            "object",
                                            "iframe",
                                            "template",
                                            "noscript"};
  static const QRegularExpression color(QStringLiteral(
      R"((?:^|[\s;"'])color\s*[:=]\s*["']?(#[a-f0-9]{3,8}|[a-z]{1,24})\b)"));
  static const QRegularExpression bold(
      QStringLiteral(R"(font-weight\s*:\s*(?:bold|[6-9]00))"));
  static const QRegularExpression italic(
      QStringLiteral(R"(font-style\s*:\s*italic)"));
  QString     output;
  QStringList stack;
  int         count = 0;
  for (qsizetype i = 0; i < input.size();) {
    if (input.at(i) != '<') {
      output += input.at(i++);
      continue;
    }
    if (QStringView(input).mid(i, 4) == u"<!--") {
      const auto close = input.indexOf(QStringLiteral("-->"), i + 4);
      if (close < 0) { break; }
      i = close + 3;
      continue;
    }
    // '>' inside attribute values must not close the tag, otherwise URLs etc.
    // could be misparsed as visible text.
    auto  end = i + 1;
    QChar quote;
    for (; end < input.size(); ++end) {
      const QChar c = input.at(end);
      if (!quote.isNull()) {
        if (c == quote) { quote = {}; }
      } else if (c == '"' || c == '\'') {
        quote = c;
      } else if (c == '>') {
        break;
      }
    }
    if (end == input.size()) {
      output += input.mid(i).toHtmlEscaped();
      break;
    }
    if (++count > 4096) { return {}; }
    QString raw        = input.mid(i + 1, end - i - 1).trimmed().toLower();
    i                  = end + 1;
    const bool closing = raw.startsWith('/');
    if (closing) { raw.remove(0, 1); }
    int n = 0;
    while (n < raw.size() && raw.at(n).isLetterOrNumber()) { ++n; }
    QString tag = raw.left(n);
    if (hidden.contains(tag) && !closing && !raw.endsWith('/')) {
      const auto close
          = input.indexOf(QStringLiteral("</") + tag, i, Qt::CaseInsensitive);
      if (close < 0) { break; }
      i = close;
      continue;
    }
    if (tag == "br" || tag == "hr") {
      output += QStringLiteral("<br>");
      continue;
    }
    if (!tags.contains(tag)) { continue; }
    const bool preformatted = tag == "pre";
    if (preformatted) { tag = QStringLiteral("div"); }
    if (tag == "font") { tag = QStringLiteral("span"); }
    if (closing) {
      const auto depth = stack.lastIndexOf(tag);
      if (depth >= 0) {
        while (stack.size() > depth) {
          output += QStringLiteral("</") + stack.takeLast() + '>';
        }
      }
      continue;
    }
    if (stack.size() >= 64) { return {}; }
    QString style;
    if (preformatted || raw.contains(QStringLiteral("white-space:pre-wrap"))) {
      style += QStringLiteral("white-space:pre-wrap;");
    }
    const auto match = color.match(raw);
    if (match.hasMatch()) {
      const auto c = QColor::fromString(match.captured(1));
      if (c.isValid()) { style += QStringLiteral("color:") + c.name() + ';'; }
    }
    if (bold.match(raw).hasMatch()) {
      style += QStringLiteral("font-weight:bold;");
    }
    if (italic.match(raw).hasMatch()) {
      style += QStringLiteral("font-style:italic;");
    }
    if (raw.contains(QStringLiteral("underline"))) {
      style += QStringLiteral("text-decoration:underline;");
    }
    output += '<' + tag;
    if (!style.isEmpty()) {
      output += QStringLiteral(" style=\"") + style + '"';
    }
    output += '>';
    stack.append(tag);
  }
  while (!stack.isEmpty()) {
    output += QStringLiteral("</") + stack.takeLast() + '>';
  }
  return output;
}

// Output only actual text and limited inline styles on copy; never re-emit
// source HTML from the clipboard.
QString formattedRange(const QTextDocument& doc, int start, int end) {
  QString html  = QStringLiteral("<div style=\"white-space:pre-wrap\">");
  bool    first = true;
  for (auto block = doc.findBlock(start);
       block.isValid() && block.position() < end;
       block = block.next()) {
    if (!first) { html += QStringLiteral("<br>"); }
    first = false;
    for (auto it = block.begin(); !it.atEnd(); ++it) {
      const auto f = it.fragment();
      const int  a = qMax(start, f.position());
      const int  b = qMin(end, f.position() + f.length());
      if (a >= b) { continue; }
      QString    style;
      const auto format = f.charFormat();
      if (format.fontWeight() >= QFont::DemiBold) {
        style += QStringLiteral("font-weight:bold;");
      }
      if (format.fontItalic()) {
        style += QStringLiteral("font-style:italic;");
      }
      if (format.fontUnderline()) {
        style += QStringLiteral("text-decoration:underline;");
      }
      if (format.fontStrikeOut()) {
        style += QStringLiteral("text-decoration:line-through;");
      }
      if (format.foreground().style() == Qt::SolidPattern) {
        style += QStringLiteral("color:") + format.foreground().color().name()
                 + ';';
      }
      QString value = f.text().mid(a - f.position(), b - a).toHtmlEscaped();
      value.replace(QChar::LineSeparator, QStringLiteral("<br>"));
      html += style.isEmpty() ? value
                              : QStringLiteral("<span style=\"%1\">%2</span>")
                                    .arg(style, value);
    }
  }
  return html + QStringLiteral("</div>");
}

bool validFile(const QUrl& url) {
  const QString path = url.toLocalFile();
  return url.isValid() && url.isLocalFile() && url.authority().isEmpty()
         && !url.hasQuery() && !url.hasFragment() && path.startsWith('/')
         && !path.startsWith(QStringLiteral("//"))
         && !path.contains(QChar::Null);
}

QStringList colorValues(QColor c) {
  QString hex = c.name().toUpper();
  QString rgb
      = QStringLiteral("%1, %2, %3").arg(c.red()).arg(c.green()).arg(c.blue());
  QString hsl = QStringLiteral("%1, %2%, %3%")
                    .arg(qMax(0, c.hslHue()))
                    .arg(qRound(c.hslSaturationF() * 100))
                    .arg(qRound(c.lightnessF() * 100));
  QString hsv = QStringLiteral("%1, %2%, %3%")
                    .arg(qMax(0, c.hsvHue()))
                    .arg(qRound(c.hsvSaturationF() * 100))
                    .arg(qRound(c.valueF() * 100));
  if (c.alpha() != 255) {
    hex += c.name(QColor::HexArgb).mid(1, 2).toUpper();
    const QString alpha = QStringLiteral(", %1").arg(c.alphaF(), 0, 'f', 3);
    rgb += alpha;
    hsl += alpha;
    hsv += alpha;
  }
  return {hex, rgb, hsl, hsv};
}

enum Target {
  Blank     = -1,
  Select    = -2,
  Format    = -3,
  Copy      = -4,
  Paths     = -5,
  Prev      = -6,
  Next      = -7,
  Text      = -8,
  CopyImage = -9
};

}  // namespace

QString pinHtmlText(const QString& html) {
  const QString markup = safeMarkup(html);
  if (markup.isEmpty()) { return {}; }
  CardDocument doc;
  doc.setHtml(markup);
  const auto plain = doc.toPlainText();
  return plain.size() > maxText || plain.trimmed().isEmpty() ? QString()
                                                             : plain;
}

struct PinCard::Impl {
  enum Kind { TextCard, FileCard, ColorCard, FormulaCard } kind = TextCard;
  QSize        size;
  QList<QUrl>  files;
  QSet<int>    selected;
  int          anchor = -1;
  QColor       color;
  QStringList  values;
  QString      text;
  QString      latex;
  QImage       formulaImage;
  CardDocument plain, rich;
  bool         selectable = true;
  bool         hasRich    = false;
  bool         ignore     = false;
  QTextCursor  cursor;
  int          page      = 0;
  int          hover     = Blank;
  int          pressed   = Blank;
  bool         dragging  = false;
  bool         selecting = false;
  QPoint       origin;

  CardDocument& doc() { return hasRich && !ignore ? rich : plain; }
  int           pages() {
    if (kind == FileCard) {
      return qMax(1, (int(files.size()) + filesPerPage - 1) / filesPerPage);
    }
    return kind == TextCard ? doc().pageCount() : 1;
  }

  QPointF map(const QWidget* widget, QPointF pt) const {
    return {pt.x() * size.width() / qMax(1, widget->width()),
            pt.y() * size.height() / qMax(1, widget->height())};
  }

  QPointF docPoint(QPointF point) const {
    return point - QPointF(padding, header - page * pageHeight);
  }

  QRect button(int action) const {
    const int right = size.width() - 9;
    if (action == Prev || action == Next) {
      return {action == Prev ? 9 : right - 70,
              size.height() - footer + 3,
              70,
              30};
    }
    if (kind == FileCard) {
      return {right - (action == Paths ? 158 : 77), 6, 77, 31};
    }
    if (kind == FormulaCard) {
      return {right - (action == CopyImage ? 158 : 77), 6, 77, 31};
    }
    if (action == Copy) { return {right - 55, 6, 55, 31}; }
    return {right - (action == Select ? 202 : 129), 6, 69, 31};
  }

  int hit(QPointF point) {
    if (!QRectF(QPointF(), size).contains(point)) { return Blank; }
    const auto pt = point.toPoint();
    if (kind == ColorCard) {
      return point.y() < swatch ? Blank
                                : qMin(3, int(point.y() - swatch) / colorRow);
    }
    if (button(Copy).contains(pt)) { return Copy; }
    if (kind == FormulaCard) {
      return button(CopyImage).contains(pt) ? CopyImage : Blank;
    }
    if (page > 0 && button(Prev).contains(pt)) { return Prev; }
    if (page + 1 < pages() && button(Next).contains(pt)) { return Next; }
    if (kind == FileCard) {
      if (button(Paths).contains(pt)) { return Paths; }
      if (point.y() < header) { return Blank; }
      const int row   = int(point.y() - header) / fileRow;
      const int index = page * filesPerPage + row;
      return row < filesPerPage && index < files.size() ? index : Blank;
    }
    if (button(Select).contains(pt)) { return Select; }
    if (hasRich && button(Format).contains(pt)) { return Format; }
    if (!selectable || point.x() < padding || point.x() > size.width() - padding
        || point.y() < header || point.y() >= header + pageHeight) {
      return Blank;
    }
    const int pos
        = doc().documentLayout()->hitTest(docPoint(point), Qt::ExactHit);
    return pos >= 0 && !doc().characterAt(pos).isSpace() ? Text : Blank;
  }

  int position(QPointF pt) {
    const int pos = doc().documentLayout()->hitTest(docPoint(pt), Qt::FuzzyHit);
    return qBound(0, pos, doc().characterCount() - 1);
  }

  void selectFile(int row, Qt::KeyboardModifiers mods) {
    if (!(mods & Qt::ControlModifier)) { selected.clear(); }
    if ((mods & Qt::ShiftModifier) && anchor >= 0) {
      for (int i = qMin(anchor, row); i <= qMax(anchor, row); ++i) {
        selected.insert(i);
      }
    } else {
      if (selected.contains(row)) {
        selected.remove(row);
      } else {
        selected.insert(row);
      }
      anchor = row;
    }
  }
};

PinCard::PinCard(const PinPayload& payload, QWidget* parent)
    : QWidget(parent), d(std::make_unique<Impl>()) {
  setObjectName(QStringLiteral("pinCard"));
  setMouseTracking(true);
  setFocusPolicy(Qt::StrongFocus);
  if (!payload.files.isEmpty()) {
    d->kind = Impl::FileCard;
    for (const auto& url : payload.files) {
      if (validFile(url)) { d->files.append(url); }
      if (d->files.size() >= 64) { break; }
    }
    d->size
        = QSize(378,
                header + fileRow * qBound(1, int(d->files.size()), filesPerPage)
                    + (d->pages() > 1 ? footer : 8));
    setAccessibleName(i18n::tr("File pin, %1 item(s)").arg(d->files.size()));
    setAccessibleDescription(
        i18n::tr("Ctrl+C: copy file, Ctrl+Shift+C: copy path"));
  } else if (!payload.latex.isEmpty()) {
    d->kind  = Impl::FormulaCard;
    d->latex = payload.latex;
    d->text  = payload.text.isEmpty() ? payload.latex : payload.text;
    LatexRenderer::Style style;
    style.foreground = palette().text().color();
    style.background = Qt::transparent;
    d->formulaImage  = LatexRenderer::renderImage(d->latex, style);
    if (d->formulaImage.isNull()) { d->formulaImage = payload.preview; }
    const int bodyW = qBound(290, d->formulaImage.width() + padding * 2, 760);
    const int bodyH = qBound(64, d->formulaImage.height() + padding * 2, 420);
    d->size         = QSize(bodyW, header + bodyH + 30);
    setAccessibleName(i18n::tr("LaTeX Formula Pin"));
    setAccessibleDescription(d->latex);
  } else if (payload.color.isValid()) {
    d->kind   = Impl::ColorCard;
    d->color  = payload.color;
    d->values = colorValues(payload.color);
    d->text   = payload.text.trimmed().left(128);
    d->size   = QSize(304, swatch + colorRow * 4);
    setAccessibleName(i18n::tr("Color Pin %1").arg(d->values.first()));
    setAccessibleDescription(
        i18n::tr("Click a value to copy; Ctrl+C to copy hex color"));
  } else {
    d->text           = payload.text.left(maxText);
    const auto markup = safeMarkup(payload.html);
    if (!markup.isEmpty()) {
      d->rich.setHtml(markup);
      const auto richText = d->rich.toPlainText();
      if (d->text.isEmpty() && richText.size() <= maxText) {
        d->text = richText;
      }
      // If plain text and rich text diverge, prefer plain text so displayed
      // content matches copied content.
      d->hasRich = !richText.isEmpty() && richText.size() <= maxText
                   && richText.simplified() == d->text.simplified();
    }
    d->plain.setPlainText(d->text);
    d->plain.setTextWidth(608);
    qreal width = d->plain.idealWidth();
    if (d->hasRich) {
      d->rich.setTextWidth(608);
      width = qMax(width, d->rich.idealWidth());
    }
    const int    bodyWidth = qBound(268, qCeil(width) + 2, 608);
    const QSizeF page(bodyWidth, pageHeight);
    d->plain.setPageSize(page);
    qreal height = d->plain.size().height();
    if (d->hasRich) {
      d->rich.setPageSize(page);
      height = qMax(height, d->rich.size().height());
    }
    const bool paged
        = d->plain.pageCount() > 1 || (d->hasRich && d->rich.pageCount() > 1);
    d->size = QSize(
        bodyWidth + padding * 2,
        header
            + (paged ? pageHeight + footer
                     : qBound(28, qCeil(height), pageHeight) + padding));
    d->cursor = QTextCursor(&d->doc());
    setAccessibleName(i18n::tr("Text Pin"));
    setAccessibleDescription(d->text);
  }
  resize(d->size);
}

PinCard::~PinCard() = default;

QSize PinCard::preferredSize() const {
  return d->size;
}
bool PinCard::textSelectable() const {
  return d->kind == Impl::TextCard && d->selectable;
}
bool PinCard::ignoreFormatting() const {
  return d->ignore;
}
bool PinCard::isFileCard() const {
  return d->kind == Impl::FileCard;
}
bool PinCard::isFormulaCard() const {
  return d->kind == Impl::FormulaCard;
}

QUrl PinCard::currentFileUrl() const {
  if (d->kind != Impl::FileCard || d->files.isEmpty()) { return {}; }
  if (!d->selected.isEmpty()) {
    int idx = *d->selected.constBegin();
    for (int s : d->selected) { idx = qMin(idx, s); }
    if (idx >= 0 && idx < d->files.size()) { return d->files.at(idx); }
  }
  return d->files.first();
}

void PinCard::openSelectedFile() {
  const QUrl url = currentFileUrl();
  if (url.isValid()) { emit openFileRequested(url); }
}

void PinCard::openSelectedFolder() {
  const QUrl url = currentFileUrl();
  if (url.isValid()) { emit openFolderRequested(url); }
}

void PinCard::setTextSelectable(bool enabled) {
  if (d->kind != Impl::TextCard || enabled == d->selectable) { return; }
  d->selectable = enabled;
  d->selecting  = false;
  d->cursor.clearSelection();
  update();
  emit contentChanged();
}

void PinCard::setIgnoreFormatting(bool ignore) {
  if (d->kind != Impl::TextCard || d->ignore == ignore) { return; }
  d->ignore    = ignore;
  d->selecting = false;
  d->cursor    = QTextCursor(&d->doc());
  d->page      = qBound(0, d->page, d->pages() - 1);
  update();
  emit contentChanged();
}

void PinCard::setPage(int page) {
  page = qBound(0, page, d->pages() - 1);
  if (page == d->page) { return; }
  d->page  = page;
  d->hover = Blank;
  update();
  emit contentChanged();
}

void PinCard::copy(bool plainOnly, bool forceHtml) {
  if (d->kind == Impl::FormulaCard) {
    emit copyTextRequested(d->latex, {});
    return;
  }
  if (d->kind == Impl::ColorCard) {
    emit copyTextRequested(d->values.first(), {});
    return;
  }

  if (d->kind == Impl::FileCard) {
    QList<QUrl> files;
    QStringList paths;
    for (int i = 0; i < d->files.size(); ++i) {
      if (!d->selected.isEmpty() && !d->selected.contains(i)) { continue; }
      files.append(d->files.at(i));
      paths.append(d->files.at(i).toLocalFile());
    }
    if (files.isEmpty()) { return; }
    if (plainOnly) {
      emit copyTextRequested(paths.join('\n'), {});
    } else {
      emit copyFilesRequested(files);
    }
    return;
  }
  const auto& doc = d->doc();
  const bool  partial
      = d->cursor.hasSelection()
        && (d->cursor.selectionStart() != 0
            || d->cursor.selectionEnd() != doc.characterCount() - 1);
  const QString text = partial ? d->cursor.selectedText()
                                     .replace(QChar::ParagraphSeparator, '\n')
                                     .replace(QChar::LineSeparator, '\n')
                               : d->text;
  if (text.isEmpty()) { return; }
  QString html;
  if (!plainOnly && (forceHtml || (d->hasRich && !d->ignore))) {
    const bool useRich
        = d->hasRich
          && (!d->ignore || !partial
              || d->plain.toPlainText() == d->rich.toPlainText());
    const auto& source = useRich ? d->rich : doc;
    html               = formattedRange(
        source,
        partial ? d->cursor.selectionStart() : 0,
        partial ? d->cursor.selectionEnd() : source.characterCount() - 1);
  }
  emit copyTextRequested(text, html);
}

QImage PinCard::renderCard() const {
  QImage result(d->size, QImage::Format_ARGB32_Premultiplied);
  result.fill(Qt::transparent);
  QPainter painter(&result);
  draw(painter, false);
  return result;
}

void PinCard::paintEvent(QPaintEvent*) {
  QPainter painter(this);
  painter.scale(qreal(width()) / d->size.width(),
                qreal(height()) / d->size.height());
  draw(painter, true);
}

void PinCard::draw(QPainter& p, bool interactive) const {
  p.setRenderHint(QPainter::Antialiasing);
  p.setRenderHint(QPainter::TextAntialiasing);
  const int  width  = d->size.width();
  const int  height = d->size.height();
  const auto pal    = palette();
  const auto bg     = pal.base().color();
  const auto ink    = pal.text().color();
  const auto accent = pal.highlight().color();
  auto       hover  = accent;
  hover.setAlpha(38);
  const auto soft = pal.alternateBase().color();
  const auto subtle
      = QColor::fromRgbF(ink.redF(), ink.greenF(), ink.blueF(), 0.73);
  const auto label = [&](QRect         area,
                         QString       text,
                         QColor        color,
                         int           px,
                         QFont::Weight weight = QFont::Normal,
                         bool          center = false) {
    p.setPen(color);
    p.setFont(cardFont(px, weight));
    const auto elided
        = p.fontMetrics().elidedText(text, Qt::ElideMiddle, area.width());
    const auto align
        = Qt::AlignVCenter | (center ? Qt::AlignHCenter : Qt::AlignLeft);
    p.drawText(area, int(align) | int(Qt::TextSingleLine), elided);
  };
  const auto rounded = [&](QRect area, QColor color) {
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    p.drawRoundedRect(area, 6, 6);
  };
  const auto button = [&](int id, const QString& text, bool on = false) {
    const auto area = d->button(id);
    rounded(area, on ? accent : interactive && d->hover == id ? hover : soft);
    label(area.adjusted(3, 0, -3, 0),
          text,
          on ? pal.highlightedText().color() : ink,
          13,
          QFont::Medium,
          true);
  };
  p.fillRect(QRect(QPoint(), d->size), bg);

  if (d->kind == Impl::ColorCard) {
    if (d->color.alpha() < 255) {
      for (int y = 0; y < swatch; y += 12) {
        for (int x = 0; x < width; x += 12) {
          p.fillRect(
              x,
              y,
              12,
              qMin(12, swatch - y),
              (x + y) / 12 % 2 ? QColor(228, 228, 228) : QColor(Qt::white));
        }
      }
    }
    p.fillRect(0, 0, width, swatch, d->color);
    if (!d->text.isEmpty()) {
      const int w
          = qMin(width - 24,
                 QFontMetrics(cardFont(13)).horizontalAdvance(d->text) + 20);
      rounded({12, swatch - 37, w, 26}, QColor(0, 0, 0, 145));
      label({22, swatch - 37, w - 20, 26}, d->text, Qt::white, 13);
    }
    const QStringList names
        = {"HEX", d->color.alpha() == 255 ? "RGB" : "RGBA", "HSL", "HSV"};
    for (int i = 0; i < d->values.size(); ++i) {
      const int top = swatch + i * colorRow;
      if (interactive && d->hover == i) {
        rounded({5, top + 2, width - 10, colorRow - 4}, hover);
      }
      label({16, top, 55, colorRow}, names.at(i), subtle, 13, QFont::DemiBold);
      label({76, top, width - 88, colorRow},
            d->values.at(i),
            ink,
            i ? 15 : 18,
            i ? QFont::Medium : QFont::DemiBold);
    }
    return;
  }

  if (d->kind == Impl::FormulaCard) {
    label({padding, 0, width - 190, header},
          i18n::tr("LaTeX Formula"),
          ink,
          15,
          QFont::DemiBold);
    button(CopyImage, i18n::tr("Copy Image"));
    button(Copy, i18n::tr("Copy Formula"));
    const QRect body(padding,
                     header + 4,
                     width - padding * 2,
                     height - header - 36);
    if (!d->formulaImage.isNull()) {
      const QSize imgSize
          = d->formulaImage.size().scaled(body.size(), Qt::KeepAspectRatio);
      const QRect dst(body.center().x() - imgSize.width() / 2,
                      body.center().y() - imgSize.height() / 2,
                      imgSize.width(),
                      imgSize.height());
      p.setRenderHint(QPainter::SmoothPixmapTransform, true);
      p.drawImage(dst, d->formulaImage);
    }
    p.setPen(QPen(soft, 1));
    p.drawLine(padding, height - 30, width - padding, height - 30);
    label({padding, height - 28, width - padding * 2, 24},
          d->latex,
          subtle,
          12);
    return;
  }

  if (d->kind == Impl::FileCard) {
    label({padding, 0, width - 190, header},
          i18n::tr("Local file · %1").arg(d->files.size()),
          ink,
          15,
          QFont::DemiBold);
    button(Paths, i18n::tr("Copy Path"));
    button(Copy, i18n::tr("Copy File"));
    const int start = d->page * filesPerPage;
    for (int row = 0; row < filesPerPage && start + row < d->files.size();
         ++row) {
      const int  index  = start + row;
      const int  top    = header + row * fileRow;
      const bool chosen = interactive && d->selected.contains(index);
      const auto color  = chosen ? pal.highlightedText().color() : ink;
      if (chosen || (interactive && d->hover == index)) {
        rounded({7, top + 1, width - 14, fileRow - 2}, chosen ? accent : hover);
      }
      const auto path  = d->files.at(index).toLocalFile();
      const int  slash = path.lastIndexOf('/');
      const auto name  = path.mid(slash + 1);
      const int  dot   = name.lastIndexOf('.');
      const auto suffix
          = dot > 0 ? name.mid(dot + 1, 4).toUpper() : QStringLiteral("FILE");
      rounded({16, top + 8, 43, 32}, soft);
      label({17, top + 8, 41, 32}, suffix, ink, 11, QFont::DemiBold, true);
      label({70, top + 2, width - 88, 24},
            name.isEmpty() ? path : name,
            color,
            15,
            QFont::Medium);
      label({70, top + 24, width - 88, 20},
            path.left(slash + 1),
            chosen ? color : subtle,
            12);
    }
  } else {
    label({padding, 0, width - 232, header},
          i18n::tr("Text"),
          ink,
          15,
          QFont::DemiBold);
    button(Select, i18n::tr("Select E"), d->selectable);
    if (d->hasRich) { button(Format, i18n::tr("Text F"), d->ignore); }
    button(Copy, i18n::tr("Copy"));
    p.save();
    const int    offset = d->page * pageHeight;
    const QRectF clip(0,
                      offset,
                      width - 2 * padding,
                      qMin(pageHeight, height - header));
    p.translate(padding, header - offset);
    p.setClipRect(clip, Qt::IntersectClip);
    QAbstractTextDocumentLayout::PaintContext context;
    context.palette = pal;
    context.clip    = clip;
    // Page background is not copied with text; only adjust near-identical
    // foreground colors during rendering while preserving original color on
    // copy.
    auto& doc    = d->doc();
    auto* layout = doc.documentLayout();
    if (d->hasRich && !d->ignore) {
      const int first = qMax(0, layout->hitTest(clip.topLeft(), Qt::FuzzyHit));
      for (auto block = doc.findBlock(first); block.isValid();
           block      = block.next()) {
        if (layout->blockBoundingRect(block).top() > clip.bottom()) { break; }
        for (auto it = block.begin(); !it.atEnd(); ++it) {
          const auto fragment = it.fragment();
          const auto brush    = fragment.charFormat().foreground();
          if (brush.style() != Qt::SolidPattern
              || qAbs(qGray(brush.color().rgb()) - qGray(bg.rgb())) >= 72) {
            continue;
          }
          QAbstractTextDocumentLayout::Selection visible;
          visible.cursor = QTextCursor(&doc);
          visible.cursor.setPosition(fragment.position());
          visible.cursor.setPosition(fragment.position() + fragment.length(),
                                     QTextCursor::KeepAnchor);
          visible.format.setForeground(ink);
          context.selections.append(visible);
        }
      }
    }
    if (interactive && d->cursor.hasSelection()) {
      QAbstractTextDocumentLayout::Selection selection;
      selection.cursor = d->cursor;
      selection.format.setBackground(accent);
      selection.format.setForeground(pal.highlightedText());
      context.selections.append(selection);
    }
    layout->draw(&p, context);
    p.restore();
  }

  if (d->pages() > 1) {
    if (d->page > 0) { button(Prev, i18n::tr("Previous Page")); }
    if (d->page + 1 < d->pages()) { button(Next, i18n::tr("Next Page")); }
    label({84, height - footer, width - 168, footer},
          QStringLiteral("%1 / %2").arg(d->page + 1).arg(d->pages()),
          subtle,
          13,
          QFont::Medium,
          true);
  }
}

void PinCard::mousePressEvent(QMouseEvent* event) {
  const auto pt     = d->map(this, event->position());
  const int  target = d->hit(pt);
  const auto global = event->globalPosition().toPoint();
  if (event->button() == Qt::RightButton) {
    if (d->kind == Impl::FileCard && target >= 0
        && !d->selected.contains(target)) {
      d->selectFile(target, Qt::NoModifier);
      update();
    }
    emit menuRequested(global);
    event->accept();
    return;
  }
  if (event->button() != Qt::LeftButton) {
    event->ignore();
    return;
  }
  setFocus(Qt::MouseFocusReason);
  d->origin    = global;
  d->pressed   = target;
  d->dragging  = target == Blank;
  d->selecting = target == Text;
  if (d->selecting) {
    d->cursor.setPosition(d->position(pt),
                          event->modifiers() & Qt::ShiftModifier
                              ? QTextCursor::KeepAnchor
                              : QTextCursor::MoveAnchor);
    update();
  } else if (d->dragging) {
    emit dragStarted(global);
  }
  event->accept();
}

void PinCard::mouseDoubleClickEvent(QMouseEvent* event) {
  const auto point  = d->map(this, event->position());
  const int  target = d->hit(point);
  if (event->button() == Qt::LeftButton && target == Text) {
    d->selecting = false;
    d->cursor.setPosition(d->position(point));
    d->cursor.movePosition(QTextCursor::StartOfBlock);
    d->cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
    update();
    event->accept();
    return;
  }
  if (event->button() == Qt::LeftButton && d->kind == Impl::FileCard
      && target >= 0 && target < d->files.size()) {
    emit openFileRequested(d->files.at(target));
    event->accept();
    return;
  }
  mousePressEvent(event);
}

void PinCard::mouseMoveEvent(QMouseEvent* event) {
  const auto pt     = d->map(this, event->position());
  const auto global = event->globalPosition().toPoint();
  if (d->selecting) {
    d->cursor.setPosition(d->position(pt), QTextCursor::KeepAnchor);
    update();
  } else if (event->buttons() & Qt::LeftButton) {
    if (!d->dragging && d->pressed != Blank
        && (global - d->origin).manhattanLength()
               >= QApplication::startDragDistance()) {
      d->dragging = true;
      emit dragStarted(d->origin);
    }
    if (d->dragging) { emit dragged(global); }
  } else {
    const int target = d->hit(pt);
    if (target != d->hover) {
      d->hover = target;
      setCursor(target == Text    ? Qt::IBeamCursor
                : target == Blank ? Qt::OpenHandCursor
                                  : Qt::PointingHandCursor);
      update();
    }
  }
  event->accept();
}

void PinCard::mouseReleaseEvent(QMouseEvent* event) {
  if (event->button() != Qt::LeftButton) {
    event->ignore();
    return;
  }
  event->accept();
  const auto pt     = d->map(this, event->position());
  const int  target = d->pressed;
  d->pressed        = Blank;
  if (d->dragging) {
    d->dragging = false;
    emit dragFinished();
    return;
  }
  if (d->selecting) {
    d->selecting = false;
    d->cursor.setPosition(d->position(pt), QTextCursor::KeepAnchor);
    update();
    return;
  }
  if (target != d->hit(pt)) { return; }
  if (target == Copy || target == Paths) {
    copy(target == Paths);
  } else if (target == CopyImage && d->kind == Impl::FormulaCard) {
    emit copyImageRequested(renderCard());
  } else if (target == Select) {
    setTextSelectable(!textSelectable());
  } else if (target == Format) {
    setIgnoreFormatting(!ignoreFormatting());
  } else if (target == Prev || target == Next) {
    setPage(d->page + (target == Next ? 1 : -1));
  } else if (target >= 0 && d->kind == Impl::ColorCard) {
    emit copyTextRequested(d->values.at(target), {});
  } else if (target >= 0 && d->kind == Impl::FileCard) {
    d->selectFile(target, event->modifiers());
    update();
  }
}

void PinCard::leaveEvent(QEvent*) {
  d->hover = Blank;
  unsetCursor();
  update();
}

void PinCard::wheelEvent(QWheelEvent* event) {
  const double steps = event->angleDelta().y() ? event->angleDelta().y() / 120.0
                                               : event->pixelDelta().y() / 40.0;
  if (steps) {
    emit wheelRequested(event->globalPosition().toPoint(),
                        steps,
                        event->modifiers());
  }
  event->accept();
}

bool PinCard::handleKey(QKeyEvent* event) {
  const auto mods = event->modifiers();
  const int  key  = event->key();
  if (key == Qt::Key_C
      && (mods == Qt::ControlModifier
          || mods == (Qt::ControlModifier | Qt::ShiftModifier)
          || mods == (Qt::ControlModifier | Qt::AltModifier))) {
    copy(mods.testFlag(Qt::ShiftModifier), mods.testFlag(Qt::AltModifier));
  } else if (mods == Qt::ControlModifier && key == Qt::Key_A
             && d->kind != Impl::ColorCard) {
    if (textSelectable()) {
      d->cursor.select(QTextCursor::Document);
    } else if (d->kind == Impl::FileCard) {
      for (int i = 0; i < d->files.size(); ++i) { d->selected.insert(i); }
    }
    update();
  } else if (mods == Qt::ShiftModifier && key == Qt::Key_O
             && d->kind == Impl::FileCard) {
    if (!event->isAutoRepeat()) { openSelectedFolder(); }
  } else if (mods != Qt::NoModifier) {
    return false;
  } else if (key == Qt::Key_O && d->kind == Impl::FileCard) {
    if (!event->isAutoRepeat()) { openSelectedFile(); }
  } else if (key == Qt::Key_E && d->kind == Impl::TextCard) {
    if (!event->isAutoRepeat()) { setTextSelectable(!textSelectable()); }
  } else if (key == Qt::Key_F && d->kind == Impl::TextCard && d->hasRich) {
    if (!event->isAutoRepeat()) { setIgnoreFormatting(!ignoreFormatting()); }
  } else if ((key == Qt::Key_PageUp || key == Qt::Key_PageDown)
             && d->pages() > 1) {
    setPage(d->page + (key == Qt::Key_PageDown ? 1 : -1));
  } else if (key == Qt::Key_Escape
             && (d->cursor.hasSelection() || !d->selected.isEmpty())) {
    d->selected.clear();
    d->cursor.clearSelection();
    d->anchor = -1;
    update();
  } else {
    return false;
  }
  event->accept();
  return true;
}

void PinCard::keyPressEvent(QKeyEvent* event) {
  if (!handleKey(event)) { QWidget::keyPressEvent(event); }
}

}  // namespace pinpix
