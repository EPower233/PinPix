#include "util/LatexRenderer.h"

#include <QBuffer>
#include <QFont>
#include <QFontMetricsF>
#include <QHash>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <QVector>
#include <QtMath>

#include <algorithm>
#include <memory>

namespace pinpix {
namespace {

struct MathNode {
  enum Kind {
    Row,
    Symbol,
    Number,
    Operator,
    Text,
    Frac,
    Sqrt,
    SupSub,
    BigOp,
    Delimited,
    Accent,
    Matrix,
    Space,
  };

  Kind kind = Row;
  QString
      text;  // symbol / number / operator / accent / left delim / matrix kind
  QString extra;  // right delim or style hint (bf/rm/bb)
  bool    upright = false;
  bool    bold    = false;
  QVector<std::shared_ptr<MathNode>>          children;  // Row elements
  std::shared_ptr<MathNode>                   base;
  std::shared_ptr<MathNode>                   sup;
  std::shared_ptr<MathNode>                   sub;
  QVector<QVector<std::shared_ptr<MathNode>>> rows;  // Matrix cells
};

using NodePtr = std::shared_ptr<MathNode>;

const QHash<QString, QString>& greekAndSymbols() {
  static const QHash<QString, QString> map{
      // Lowercase Greek letters
      {QStringLiteral("alpha"), QStringLiteral("α")},
      {QStringLiteral("beta"), QStringLiteral("β")},
      {QStringLiteral("gamma"), QStringLiteral("γ")},
      {QStringLiteral("delta"), QStringLiteral("δ")},
      {QStringLiteral("epsilon"), QStringLiteral("ϵ")},
      {QStringLiteral("varepsilon"), QStringLiteral("ε")},
      {QStringLiteral("zeta"), QStringLiteral("ζ")},
      {QStringLiteral("eta"), QStringLiteral("η")},
      {QStringLiteral("theta"), QStringLiteral("θ")},
      {QStringLiteral("vartheta"), QStringLiteral("ϑ")},
      {QStringLiteral("iota"), QStringLiteral("ι")},
      {QStringLiteral("kappa"), QStringLiteral("κ")},
      {QStringLiteral("lambda"), QStringLiteral("λ")},
      {QStringLiteral("mu"), QStringLiteral("μ")},
      {QStringLiteral("nu"), QStringLiteral("ν")},
      {QStringLiteral("xi"), QStringLiteral("ξ")},
      {QStringLiteral("pi"), QStringLiteral("π")},
      {QStringLiteral("varpi"), QStringLiteral("ϖ")},
      {QStringLiteral("rho"), QStringLiteral("ρ")},
      {QStringLiteral("sigma"), QStringLiteral("σ")},
      {QStringLiteral("tau"), QStringLiteral("τ")},
      {QStringLiteral("upsilon"), QStringLiteral("υ")},
      {QStringLiteral("phi"), QStringLiteral("ϕ")},
      {QStringLiteral("varphi"), QStringLiteral("φ")},
      {QStringLiteral("chi"), QStringLiteral("χ")},
      {QStringLiteral("psi"), QStringLiteral("ψ")},
      {QStringLiteral("omega"), QStringLiteral("ω")},
      // Uppercase Greek letters
      {QStringLiteral("Gamma"), QStringLiteral("Γ")},
      {QStringLiteral("Delta"), QStringLiteral("Δ")},
      {QStringLiteral("Theta"), QStringLiteral("Θ")},
      {QStringLiteral("Lambda"), QStringLiteral("Λ")},
      {QStringLiteral("Xi"), QStringLiteral("Ξ")},
      {QStringLiteral("Pi"), QStringLiteral("Π")},
      {QStringLiteral("Sigma"), QStringLiteral("Σ")},
      {QStringLiteral("Upsilon"), QStringLiteral("Υ")},
      {QStringLiteral("Phi"), QStringLiteral("Φ")},
      {QStringLiteral("Psi"), QStringLiteral("Ψ")},
      {QStringLiteral("Omega"), QStringLiteral("Ω")},
      // Math symbols and arrows
      {QStringLiteral("infty"), QStringLiteral("∞")},
      {QStringLiteral("partial"), QStringLiteral("∂")},
      {QStringLiteral("nabla"), QStringLiteral("∇")},
      {QStringLiteral("forall"), QStringLiteral("∀")},
      {QStringLiteral("exists"), QStringLiteral("∃")},
      {QStringLiteral("emptyset"), QStringLiteral("∅")},
      {QStringLiteral("varnothing"), QStringLiteral("∅")},
      {QStringLiteral("hbar"), QStringLiteral("ℏ")},
      {QStringLiteral("ell"), QStringLiteral("ℓ")},
      {QStringLiteral("Re"), QStringLiteral("ℜ")},
      {QStringLiteral("Im"), QStringLiteral("ℑ")},
      {QStringLiteral("aleph"), QStringLiteral("ℵ")},
      {QStringLiteral("ldots"), QStringLiteral("…")},
      {QStringLiteral("dots"), QStringLiteral("…")},
      {QStringLiteral("cdots"), QStringLiteral("⋯")},
      {QStringLiteral("vdots"), QStringLiteral("⋮")},
      {QStringLiteral("ddots"), QStringLiteral("⋱")},
      {QStringLiteral("degree"), QStringLiteral("°")},
      {QStringLiteral("prime"), QStringLiteral("′")},
      {QStringLiteral("angle"), QStringLiteral("∠")},
      {QStringLiteral("triangle"), QStringLiteral("△")},
      {QStringLiteral("perp"), QStringLiteral("⊥")},
      {QStringLiteral("parallel"), QStringLiteral("∥")},
      {QStringLiteral("therefore"), QStringLiteral("∴")},
      {QStringLiteral("because"), QStringLiteral("∵")},
  };
  return map;
}

const QHash<QString, QString>& binaryOperators() {
  static const QHash<QString, QString> map{
      {QStringLiteral("pm"), QStringLiteral("±")},
      {QStringLiteral("mp"), QStringLiteral("∓")},
      {QStringLiteral("times"), QStringLiteral("×")},
      {QStringLiteral("div"), QStringLiteral("÷")},
      {QStringLiteral("cdot"), QStringLiteral("·")},
      {QStringLiteral("ast"), QStringLiteral("∗")},
      {QStringLiteral("star"), QStringLiteral("⋆")},
      {QStringLiteral("circ"), QStringLiteral("∘")},
      {QStringLiteral("bullet"), QStringLiteral("•")},
      {QStringLiteral("oplus"), QStringLiteral("⊕")},
      {QStringLiteral("otimes"), QStringLiteral("⊗")},
      {QStringLiteral("leq"), QStringLiteral("≤")},
      {QStringLiteral("le"), QStringLiteral("≤")},
      {QStringLiteral("geq"), QStringLiteral("≥")},
      {QStringLiteral("ge"), QStringLiteral("≥")},
      {QStringLiteral("neq"), QStringLiteral("≠")},
      {QStringLiteral("ne"), QStringLiteral("≠")},
      {QStringLiteral("approx"), QStringLiteral("≈")},
      {QStringLiteral("equiv"), QStringLiteral("≡")},
      {QStringLiteral("sim"), QStringLiteral("∼")},
      {QStringLiteral("simeq"), QStringLiteral("≃")},
      {QStringLiteral("cong"), QStringLiteral("≅")},
      {QStringLiteral("propto"), QStringLiteral("∝")},
      {QStringLiteral("ll"), QStringLiteral("≪")},
      {QStringLiteral("gg"), QStringLiteral("≫")},
      {QStringLiteral("in"), QStringLiteral("∈")},
      {QStringLiteral("notin"), QStringLiteral("∉")},
      {QStringLiteral("ni"), QStringLiteral("∋")},
      {QStringLiteral("subset"), QStringLiteral("⊂")},
      {QStringLiteral("subseteq"), QStringLiteral("⊆")},
      {QStringLiteral("supset"), QStringLiteral("⊃")},
      {QStringLiteral("supseteq"), QStringLiteral("⊇")},
      {QStringLiteral("cup"), QStringLiteral("∪")},
      {QStringLiteral("cap"), QStringLiteral("∩")},
      {QStringLiteral("setminus"), QStringLiteral("∖")},
      {QStringLiteral("land"), QStringLiteral("∧")},
      {QStringLiteral("lor"), QStringLiteral("∨")},
      {QStringLiteral("neg"), QStringLiteral("¬")},
      {QStringLiteral("to"), QStringLiteral("→")},
      {QStringLiteral("rightarrow"), QStringLiteral("→")},
      {QStringLiteral("leftarrow"), QStringLiteral("←")},
      {QStringLiteral("leftrightarrow"), QStringLiteral("↔")},
      {QStringLiteral("Rightarrow"), QStringLiteral("⇒")},
      {QStringLiteral("Leftarrow"), QStringLiteral("⇐")},
      {QStringLiteral("Leftrightarrow"), QStringLiteral("⇔")},
      {QStringLiteral("iff"), QStringLiteral("⟺")},
      {QStringLiteral("implies"), QStringLiteral("⟹")},
      {QStringLiteral("mapsto"), QStringLiteral("↦")},
  };
  return map;
}

const QHash<QString, QString>& bigOperators() {
  static const QHash<QString, QString> map{
      {QStringLiteral("sum"), QStringLiteral("∑")},
      {QStringLiteral("prod"), QStringLiteral("∏")},
      {QStringLiteral("coprod"), QStringLiteral("∐")},
      {QStringLiteral("int"), QStringLiteral("∫")},
      {QStringLiteral("iint"), QStringLiteral("∬")},
      {QStringLiteral("iiint"), QStringLiteral("∭")},
      {QStringLiteral("oint"), QStringLiteral("∮")},
      {QStringLiteral("bigcup"), QStringLiteral("⋃")},
      {QStringLiteral("bigcap"), QStringLiteral("⋂")},
      {QStringLiteral("bigoplus"), QStringLiteral("⨁")},
      {QStringLiteral("bigotimes"), QStringLiteral("⨂")},
      {QStringLiteral("lim"), QStringLiteral("lim")},
      {QStringLiteral("max"), QStringLiteral("max")},
      {QStringLiteral("min"), QStringLiteral("min")},
      {QStringLiteral("sup"), QStringLiteral("sup")},
      {QStringLiteral("inf"), QStringLiteral("inf")},
  };
  return map;
}

const QStringList& namedFunctions() {
  static const QStringList list{
      QStringLiteral("sin"),    QStringLiteral("cos"),
      QStringLiteral("tan"),    QStringLiteral("cot"),
      QStringLiteral("sec"),    QStringLiteral("csc"),
      QStringLiteral("arcsin"), QStringLiteral("arccos"),
      QStringLiteral("arctan"), QStringLiteral("sinh"),
      QStringLiteral("cosh"),   QStringLiteral("tanh"),
      QStringLiteral("log"),    QStringLiteral("ln"),
      QStringLiteral("lg"),     QStringLiteral("exp"),
      QStringLiteral("det"),    QStringLiteral("dim"),
      QStringLiteral("gcd"),    QStringLiteral("ker"),
      QStringLiteral("arg"),    QStringLiteral("deg"),
      QStringLiteral("Pr"),     QStringLiteral("mod"),
  };
  return list;
}

QString blackboardChar(QChar c) {
  switch (c.unicode()) {
    case 'R':
      return QStringLiteral("ℝ");
    case 'N':
      return QStringLiteral("ℕ");
    case 'Z':
      return QStringLiteral("ℤ");
    case 'Q':
      return QStringLiteral("ℚ");
    case 'C':
      return QStringLiteral("ℂ");
    case 'P':
      return QStringLiteral("ℙ");
    case 'E':
      return QStringLiteral("𝔼");
    case 'F':
      return QStringLiteral("𝔽");
    default:
      return QString(c);
  }
}

class Parser {
public:
  explicit Parser(QString src) : m_src(std::move(src)) {}

  NodePtr parse() { return parseRow({}); }

private:
  void skipSpaces() {
    while (m_pos < m_src.size() && m_src.at(m_pos).isSpace()) { ++m_pos; }
  }

  bool atEnd() const { return m_pos >= m_src.size(); }

  QString readCommand() {
    // m_src[m_pos] == '\\'
    ++m_pos;
    if (atEnd()) { return {}; }
    if (!m_src.at(m_pos).isLetter()) { return QString(m_src.at(m_pos++)); }
    const int start = m_pos;
    while (m_pos < m_src.size() && m_src.at(m_pos).isLetter()) { ++m_pos; }
    return m_src.mid(start, m_pos - start);
  }

  QString readBraceRaw() {
    skipSpaces();
    if (atEnd()) { return {}; }
    if (m_src.at(m_pos) != u'{') { return QString(m_src.at(m_pos++)); }
    ++m_pos;
    int       depth = 1;
    const int start = m_pos;
    while (m_pos < m_src.size() && depth > 0) {
      if (m_src.at(m_pos) == u'{') {
        ++depth;
      } else if (m_src.at(m_pos) == u'}') {
        --depth;
      }
      if (depth > 0) { ++m_pos; }
    }
    const QString out = m_src.mid(start, m_pos - start);
    if (m_pos < m_src.size() && m_src.at(m_pos) == u'}') { ++m_pos; }
    return out;
  }

  QString readDelimiterToken() {
    skipSpaces();
    if (atEnd()) { return {}; }
    if (m_src.at(m_pos) == u'\\') {
      const QString cmd = readCommand();
      if (cmd == u"{" || cmd == u"lbrace") { return QStringLiteral("{"); }
      if (cmd == u"}" || cmd == u"rbrace") { return QStringLiteral("}"); }
      if (cmd == u"|" || cmd == u"Vert") { return QStringLiteral("‖"); }
      if (cmd == u"langle") { return QStringLiteral("⟨"); }
      if (cmd == u"rangle") { return QStringLiteral("⟩"); }
      if (cmd == u"lfloor") { return QStringLiteral("⌊"); }
      if (cmd == u"rfloor") { return QStringLiteral("⌋"); }
      if (cmd == u"lceil") { return QStringLiteral("⌈"); }
      if (cmd == u"rceil") { return QStringLiteral("⌉"); }
      return cmd;
    }
    const QChar c = m_src.at(m_pos++);
    return c == u'.' ? QString() : QString(c);
  }

  NodePtr parseGroupOrAtom() {
    skipSpaces();
    if (atEnd()) { return std::make_shared<MathNode>(); }
    if (m_src.at(m_pos) == u'{') {
      ++m_pos;
      auto row = parseRow(QStringLiteral("}"));
      if (m_pos < m_src.size() && m_src.at(m_pos) == u'}') { ++m_pos; }
      return row;
    }
    return parseAtom();
  }

  NodePtr parseRow(const QString& stopToken) {
    auto row  = std::make_shared<MathNode>();
    row->kind = MathNode::Row;
    while (!atEnd()) {
      skipSpaces();
      if (atEnd()) { break; }
      if (stopToken == u"}" && m_src.at(m_pos) == u'}') { break; }
      if (stopToken == u"]" && m_src.at(m_pos) == u']') { break; }
      if (stopToken == QStringLiteral("cell")) {
        if (m_src.at(m_pos) == u'&') { break; }
        if (m_src.mid(m_pos, 2) == QStringLiteral("\\\\")) { break; }
        if (m_src.mid(m_pos, 4) == QStringLiteral("\\end")) { break; }
      }
      if (stopToken == QStringLiteral("\\right")
          && m_src.mid(m_pos, 6) == QStringLiteral("\\right")) {
        break;
      }

      auto item = parseScripted();
      if (item) {
        row->children.append(std::move(item));
      } else {
        break;
      }
    }
    if (row->children.size() == 1) { return row->children.first(); }
    return row;
  }

  NodePtr parseScripted() {
    auto base = parseAtom();
    if (!base) { return nullptr; }
    NodePtr sup, sub;
    while (true) {
      skipSpaces();
      if (atEnd()) { break; }
      if (m_src.at(m_pos) == u'^') {
        ++m_pos;
        sup = parseGroupOrAtom();
      } else if (m_src.at(m_pos) == u'_') {
        ++m_pos;
        sub = parseGroupOrAtom();
      } else if (m_src.at(m_pos) == u'\'') {
        QString primes;
        while (m_pos < m_src.size() && m_src.at(m_pos) == u'\'') {
          primes += QStringLiteral("′");
          ++m_pos;
        }
        auto p     = std::make_shared<MathNode>();
        p->kind    = MathNode::Symbol;
        p->text    = primes;
        p->upright = true;
        sup        = p;
      } else {
        break;
      }
    }
    if (!sup && !sub) { return base; }
    if (base->kind == MathNode::BigOp) {
      base->sup = sup;
      base->sub = sub;
      return base;
    }
    auto node  = std::make_shared<MathNode>();
    node->kind = MathNode::SupSub;
    node->base = base;
    node->sup  = sup;
    node->sub  = sub;
    return node;
  }

  NodePtr parseMatrix(const QString& env) {
    auto node  = std::make_shared<MathNode>();
    node->kind = MathNode::Matrix;
    node->text = env;
    QVector<NodePtr> curRow;
    while (!atEnd()) {
      skipSpaces();
      if (m_src.mid(m_pos, 4) == QStringLiteral("\\end")) {
        m_pos += 4;
        readBraceRaw();
        break;
      }
      curRow.append(parseRow(QStringLiteral("cell")));
      skipSpaces();
      if (m_pos < m_src.size() && m_src.at(m_pos) == u'&') {
        ++m_pos;
      } else if (m_src.mid(m_pos, 2) == QStringLiteral("\\\\")) {
        m_pos += 2;
        node->rows.append(curRow);
        curRow.clear();
      } else if (m_src.mid(m_pos, 4) == QStringLiteral("\\end")) {
        m_pos += 4;
        readBraceRaw();
        break;
      } else {
        break;
      }
    }
    if (!curRow.isEmpty()) { node->rows.append(curRow); }

    QString leftD, rightD;
    if (env == QStringLiteral("pmatrix")) {
      leftD  = QStringLiteral("(");
      rightD = QStringLiteral(")");
    } else if (env == QStringLiteral("bmatrix")) {
      leftD  = QStringLiteral("[");
      rightD = QStringLiteral("]");
    } else if (env == QStringLiteral("Bmatrix")) {
      leftD  = QStringLiteral("{");
      rightD = QStringLiteral("}");
    } else if (env == QStringLiteral("vmatrix")) {
      leftD  = QStringLiteral("|");
      rightD = QStringLiteral("|");
    } else if (env == QStringLiteral("Vmatrix")) {
      leftD  = QStringLiteral("‖");
      rightD = QStringLiteral("‖");
    } else if (env == QStringLiteral("cases")) {
      leftD  = QStringLiteral("{");
      rightD = QString();
    }

    if (!leftD.isEmpty() || !rightD.isEmpty()) {
      auto wrap   = std::make_shared<MathNode>();
      wrap->kind  = MathNode::Delimited;
      wrap->text  = leftD;
      wrap->extra = rightD;
      wrap->base  = node;
      return wrap;
    }
    return node;
  }

  NodePtr parseAtom() {
    skipSpaces();
    if (atEnd()) { return nullptr; }
    const QChar c = m_src.at(m_pos);
    if (c == u'{') {
      ++m_pos;
      auto r = parseRow(QStringLiteral("}"));
      if (m_pos < m_src.size() && m_src.at(m_pos) == u'}') { ++m_pos; }
      return r;
    }
    if (c == u'\\') {
      const QString cmd = readCommand();
      if (cmd == QStringLiteral("frac") || cmd == QStringLiteral("dfrac")
          || cmd == QStringLiteral("tfrac")) {
        auto n  = std::make_shared<MathNode>();
        n->kind = MathNode::Frac;
        n->sup  = parseGroupOrAtom();
        n->sub  = parseGroupOrAtom();
        return n;
      }
      if (cmd == QStringLiteral("binom")) {
        auto frac   = std::make_shared<MathNode>();
        frac->kind  = MathNode::Matrix;
        frac->rows  = {{parseGroupOrAtom()}, {parseGroupOrAtom()}};
        auto wrap   = std::make_shared<MathNode>();
        wrap->kind  = MathNode::Delimited;
        wrap->text  = QStringLiteral("(");
        wrap->extra = QStringLiteral(")");
        wrap->base  = frac;
        return wrap;
      }
      if (cmd == QStringLiteral("sqrt")) {
        auto n  = std::make_shared<MathNode>();
        n->kind = MathNode::Sqrt;
        skipSpaces();
        if (!atEnd() && m_src.at(m_pos) == u'[') {
          ++m_pos;
          n->sup = parseRow(QStringLiteral("]"));
          if (!atEnd() && m_src.at(m_pos) == u']') { ++m_pos; }
        }
        n->base = parseGroupOrAtom();
        return n;
      }
      if (cmd == QStringLiteral("left")) {
        auto n  = std::make_shared<MathNode>();
        n->kind = MathNode::Delimited;
        n->text = readDelimiterToken();
        n->base = parseRow(QStringLiteral("\\right"));
        if (m_src.mid(m_pos, 6) == QStringLiteral("\\right")) {
          m_pos += 6;
          n->extra = readDelimiterToken();
        }
        return n;
      }
      if (cmd == QStringLiteral("begin")) {
        return parseMatrix(readBraceRaw());
      }
      if (cmd == QStringLiteral("text") || cmd == QStringLiteral("textrm")
          || cmd == QStringLiteral("operatorname")
          || cmd == QStringLiteral("mathrm")) {
        auto n     = std::make_shared<MathNode>();
        n->kind    = MathNode::Text;
        n->text    = readBraceRaw();
        n->upright = true;
        return n;
      }
      if (cmd == QStringLiteral("mathbf") || cmd == QStringLiteral("boldsymbol")
          || cmd == QStringLiteral("bm")) {
        auto n     = std::make_shared<MathNode>();
        n->kind    = MathNode::Text;
        n->text    = readBraceRaw();
        n->upright = true;
        n->bold    = true;
        return n;
      }
      if (cmd == QStringLiteral("mathbb")) {
        const QString raw = readBraceRaw();
        QString       mapped;
        for (QChar ch : raw) { mapped += blackboardChar(ch); }
        auto n     = std::make_shared<MathNode>();
        n->kind    = MathNode::Symbol;
        n->text    = mapped;
        n->upright = true;
        return n;
      }
      if (cmd == QStringLiteral("hat") || cmd == QStringLiteral("bar")
          || cmd == QStringLiteral("overline") || cmd == QStringLiteral("vec")
          || cmd == QStringLiteral("tilde") || cmd == QStringLiteral("dot")
          || cmd == QStringLiteral("underline")) {
        auto n  = std::make_shared<MathNode>();
        n->kind = MathNode::Accent;
        n->text = cmd;
        n->base = parseGroupOrAtom();
        return n;
      }
      if (cmd == QStringLiteral(",") || cmd == QStringLiteral(";")
          || cmd == QStringLiteral(":") || cmd == QStringLiteral("quad")
          || cmd == QStringLiteral("qquad") || cmd == QStringLiteral(" ")) {
        auto n  = std::make_shared<MathNode>();
        n->kind = MathNode::Space;
        n->text = cmd;
        return n;
      }
      if (cmd == QStringLiteral("{") || cmd == QStringLiteral("}")
          || cmd == QStringLiteral("%") || cmd == QStringLiteral("$")
          || cmd == QStringLiteral("_") || cmd == QStringLiteral("&")) {
        auto n     = std::make_shared<MathNode>();
        n->kind    = MathNode::Symbol;
        n->text    = cmd;
        n->upright = true;
        return n;
      }
      if (bigOperators().contains(cmd)) {
        auto n     = std::make_shared<MathNode>();
        n->kind    = MathNode::BigOp;
        n->text    = bigOperators().value(cmd);
        n->upright = true;
        return n;
      }
      if (binaryOperators().contains(cmd)) {
        auto n     = std::make_shared<MathNode>();
        n->kind    = MathNode::Operator;
        n->text    = binaryOperators().value(cmd);
        n->upright = true;
        return n;
      }
      if (greekAndSymbols().contains(cmd)) {
        auto n     = std::make_shared<MathNode>();
        n->kind    = MathNode::Symbol;
        n->text    = greekAndSymbols().value(cmd);
        n->upright = cmd.at(0).isUpper() || !cmd.at(0).isLetter();
        return n;
      }
      if (namedFunctions().contains(cmd)) {
        auto n     = std::make_shared<MathNode>();
        n->kind    = MathNode::Text;
        n->text    = cmd;
        n->upright = true;
        return n;
      }
      // Fall back to symbol text for unknown commands
      auto n     = std::make_shared<MathNode>();
      n->kind    = MathNode::Symbol;
      n->text    = cmd;
      n->upright = true;
      return n;
    }
    if (c.isDigit()) {
      const int start = m_pos;
      while (m_pos < m_src.size()
             && (m_src.at(m_pos).isDigit() || m_src.at(m_pos) == u'.')) {
        ++m_pos;
      }
      auto n     = std::make_shared<MathNode>();
      n->kind    = MathNode::Number;
      n->text    = m_src.mid(start, m_pos - start);
      n->upright = true;
      return n;
    }
    if (c == u'+' || c == u'-' || c == u'=' || c == u'<' || c == u'>') {
      ++m_pos;
      auto n     = std::make_shared<MathNode>();
      n->kind    = MathNode::Operator;
      n->text    = c == u'-' ? QStringLiteral("−") : QString(c);
      n->upright = true;
      return n;
    }
    ++m_pos;
    auto n     = std::make_shared<MathNode>();
    n->kind    = MathNode::Symbol;
    n->text    = QString(c);
    n->upright = !c.isLetter();
    return n;
  }

  QString m_src;
  int     m_pos = 0;
};

struct Box {
  double width   = 0;
  double ascent  = 0;
  double descent = 0;
  double height() const { return ascent + descent; }
};

QFont mathFont(double px, bool italic, bool bold = false) {
  QFont f(QStringLiteral("Serif"));
  f.setPixelSize(qMax(8, qRound(px)));
  f.setItalic(italic);
  f.setBold(bold);
  return f;
}

class Typesetter {
public:
  explicit Typesetter(QColor fg) : m_fg(fg) {}

  Box measure(const NodePtr& node, double px) const {
    if (!node) { return {}; }
    switch (node->kind) {
      case MathNode::Row: {
        Box b;
        for (int i = 0; i < node->children.size(); ++i) {
          const Box c = measure(node->children.at(i), px);
          b.width += c.width;
          b.ascent  = qMax(b.ascent, c.ascent);
          b.descent = qMax(b.descent, c.descent);
        }
        return b;
      }
      case MathNode::Symbol:
      case MathNode::Number:
      case MathNode::Text: {
        const QFont f
            = mathFont(px,
                       !node->upright && node->kind == MathNode::Symbol,
                       node->bold);
        const QFontMetricsF fm(f);
        const double pad = node->kind == MathNode::Text ? px * 0.12 : 0.0;
        return {fm.horizontalAdvance(node->text) + pad * 2,
                fm.ascent(),
                fm.descent()};
      }
      case MathNode::Operator: {
        const QFont         f = mathFont(px, false);
        const QFontMetricsF fm(f);
        const double        space = px * 0.22;
        return {fm.horizontalAdvance(node->text) + space * 2,
                fm.ascent(),
                fm.descent()};
      }
      case MathNode::Space: {
        double mult = 0.25;
        if (node->text == QStringLiteral("quad")) {
          mult = 1.0;
        } else if (node->text == QStringLiteral("qquad")) {
          mult = 2.0;
        } else if (node->text == QStringLiteral(";")) {
          mult = 0.45;
        }
        return {px * mult, px * 0.5, 0};
      }
      case MathNode::Frac: {
        const double subPx = qMax(10.0, px * 0.78);
        const Box    num   = measure(node->sup, subPx);
        const Box    den   = measure(node->sub, subPx);
        const double w     = qMax(num.width, den.width) + px * 0.36;
        const double axis  = px * 0.28;
        const double gap   = px * 0.16;
        return {w,
                axis + gap + num.height(),
                qMax(0.0, den.height() + gap - axis)};
      }
      case MathNode::Sqrt: {
        const Box inner = measure(node->base, px);
        const Box idx
            = node->sup ? measure(node->sup, qMax(9.0, px * 0.55)) : Box{};
        const double hookW = qMax(px * 0.55, idx.width + px * 0.2);
        return {hookW + inner.width + px * 0.22,
                inner.ascent + px * 0.24,
                inner.descent + px * 0.06};
      }
      case MathNode::SupSub: {
        const Box    base     = measure(node->base, px);
        const double scriptPx = qMax(9.0, px * 0.65);
        const Box    sup = node->sup ? measure(node->sup, scriptPx) : Box{};
        const Box    sub = node->sub ? measure(node->sub, scriptPx) : Box{};
        const double sw  = qMax(sup.width, sub.width);
        const double asc
            = qMax(base.ascent,
                   node->sup ? base.ascent * 0.6 + sup.height() : 0.0);
        const double desc
            = qMax(base.descent,
                   node->sub ? base.descent * 0.35 + sub.height() * 0.7 : 0.0);
        return {base.width + sw + px * 0.06, asc, desc};
      }
      case MathNode::BigOp: {
        const bool isWord
            = node->text.size() > 1 && node->text.at(0).isLetter();
        const QFont         f = mathFont(isWord ? px : px * 1.45, false);
        const QFontMetricsF fm(f);
        const double        symW     = fm.horizontalAdvance(node->text);
        const double        symH     = fm.ascent() + fm.descent();
        const double        scriptPx = qMax(9.0, px * 0.60);
        const Box    sup = node->sup ? measure(node->sup, scriptPx) : Box{};
        const Box    sub = node->sub ? measure(node->sub, scriptPx) : Box{};
        const double w   = std::max({symW, sup.width, sub.width}) + px * 0.28;
        const double asc
            = symH * 0.55 + (node->sup ? sup.height() + px * 0.08 : 0.0);
        const double desc
            = symH * 0.45 + (node->sub ? sub.height() + px * 0.08 : 0.0);
        return {w, asc, desc};
      }
      case MathNode::Delimited: {
        const Box    inner = measure(node->base, px);
        const double dwL   = node->text.isEmpty() ? 0.0 : px * 0.42;
        const double dwR   = node->extra.isEmpty() ? 0.0 : px * 0.42;
        return {dwL + inner.width + dwR + px * 0.12,
                inner.ascent + px * 0.08,
                inner.descent + px * 0.08};
      }
      case MathNode::Accent: {
        const Box    inner = measure(node->base, px);
        const double topAdd
            = node->text == QStringLiteral("underline") ? 0.0 : px * 0.28;
        const double botAdd
            = node->text == QStringLiteral("underline") ? px * 0.22 : 0.0;
        return {inner.width + px * 0.08,
                inner.ascent + topAdd,
                inner.descent + botAdd};
      }
      case MathNode::Matrix: {
        int cols = 0;
        for (const auto& r : node->rows) { cols = qMax(cols, int(r.size())); }
        QVector<double> colW(cols, 0.0);
        double          totalH = 0.0;
        const double    rowGap = px * 0.30;
        const double    colGap = px * 0.55;
        for (int r = 0; r < node->rows.size(); ++r) {
          double rh = px * 0.8;
          for (int c = 0; c < node->rows.at(r).size(); ++c) {
            const Box cb = measure(node->rows.at(r).at(c), px * 0.9);
            colW[c]      = qMax(colW[c], cb.width);
            rh           = qMax(rh, cb.height());
          }
          totalH += rh + (r > 0 ? rowGap : 0.0);
        }
        double totalW = 0.0;
        for (int c = 0; c < cols; ++c) {
          totalW += colW[c] + (c > 0 ? colGap : 0.0);
        }
        const double axis = px * 0.28;
        return {totalW + px * 0.24,
                totalH / 2.0 + axis,
                qMax(0.0, totalH / 2.0 - axis)};
      }
    }
    return {};
  }

  void draw(QPainter&      p,
            const NodePtr& node,
            double         x,
            double         baselineY,
            double         px) const {
    if (!node) { return; }
    p.setPen(m_fg);
    switch (node->kind) {
      case MathNode::Row: {
        double cx = x;
        for (const auto& child : node->children) {
          const Box cb = measure(child, px);
          draw(p, child, cx, baselineY, px);
          cx += cb.width;
        }
        break;
      }
      case MathNode::Symbol:
      case MathNode::Number:
      case MathNode::Text: {
        const QFont f
            = mathFont(px,
                       !node->upright && node->kind == MathNode::Symbol,
                       node->bold);
        p.setFont(f);
        const double pad = node->kind == MathNode::Text ? px * 0.12 : 0.0;
        p.drawText(QPointF(x + pad, baselineY), node->text);
        break;
      }
      case MathNode::Operator: {
        p.setFont(mathFont(px, false));
        p.drawText(QPointF(x + px * 0.22, baselineY), node->text);
        break;
      }
      case MathNode::Space:
        break;
      case MathNode::Frac: {
        const Box    total = measure(node, px);
        const double subPx = qMax(10.0, px * 0.78);
        const Box    num   = measure(node->sup, subPx);
        const Box    den   = measure(node->sub, subPx);
        const double axisY = baselineY - px * 0.28;
        const double gap   = px * 0.16;
        const double numX  = x + (total.width - num.width) / 2.0;
        const double denX  = x + (total.width - den.width) / 2.0;
        draw(p, node->sup, numX, axisY - gap - num.descent, subPx);
        draw(p, node->sub, denX, axisY + gap + den.ascent, subPx);
        p.setPen(QPen(m_fg, qMax(1.2, px * 0.055)));
        p.drawLine(QPointF(x + px * 0.12, axisY),
                   QPointF(x + total.width - px * 0.12, axisY));
        break;
      }
      case MathNode::Sqrt: {
        const Box    inner = measure(node->base, px);
        const double idxPx = qMax(9.0, px * 0.55);
        const Box    idx   = node->sup ? measure(node->sup, idxPx) : Box{};
        const double hookW = qMax(px * 0.55, idx.width + px * 0.2);
        const double topY  = baselineY - inner.ascent - px * 0.18;
        const double botY  = baselineY + inner.descent;
        if (node->sup) {
          draw(p,
               node->sup,
               x + px * 0.04,
               baselineY - inner.ascent * 0.55,
               idxPx);
        }
        QPainterPath path;
        path.moveTo(x + hookW * 0.15, baselineY - inner.ascent * 0.2);
        path.lineTo(x + hookW * 0.45, botY);
        path.lineTo(x + hookW * 0.92, topY);
        path.lineTo(x + hookW + inner.width + px * 0.14, topY);
        p.setPen(QPen(m_fg,
                      qMax(1.3, px * 0.055),
                      Qt::SolidLine,
                      Qt::RoundCap,
                      Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        p.drawPath(path);
        draw(p, node->base, x + hookW + px * 0.04, baselineY, px);
        break;
      }
      case MathNode::SupSub: {
        const Box    base     = measure(node->base, px);
        const double scriptPx = qMax(9.0, px * 0.65);
        draw(p, node->base, x, baselineY, px);
        const double sx = x + base.width + px * 0.04;
        if (node->sup) {
          const Box sb = measure(node->sup, scriptPx);
          draw(p,
               node->sup,
               sx,
               baselineY - base.ascent * 0.55 - sb.descent,
               scriptPx);
        }
        if (node->sub) {
          const Box sb = measure(node->sub, scriptPx);
          draw(p,
               node->sub,
               sx,
               baselineY + base.descent * 0.35 + sb.ascent * 0.7,
               scriptPx);
        }
        break;
      }
      case MathNode::BigOp: {
        const Box  total = measure(node, px);
        const bool isWord
            = node->text.size() > 1 && node->text.at(0).isLetter();
        const QFont         f = mathFont(isWord ? px : px * 1.45, false);
        const QFontMetricsF fm(f);
        const double        symW = fm.horizontalAdvance(node->text);
        const double        symH = fm.ascent() + fm.descent();
        const double        cx   = x + total.width / 2.0;
        p.setFont(f);
        const double symBase = baselineY + (fm.ascent() - symH * 0.55);
        p.drawText(QPointF(cx - symW / 2.0, symBase), node->text);
        const double scriptPx = qMax(9.0, px * 0.60);
        if (node->sup) {
          const Box sb = measure(node->sup, scriptPx);
          draw(p,
               node->sup,
               cx - sb.width / 2.0,
               baselineY - symH * 0.55 - px * 0.08 - sb.descent,
               scriptPx);
        }
        if (node->sub) {
          const Box sb = measure(node->sub, scriptPx);
          draw(p,
               node->sub,
               cx - sb.width / 2.0,
               baselineY + symH * 0.45 + px * 0.08 + sb.ascent,
               scriptPx);
        }
        break;
      }
      case MathNode::Delimited: {
        const Box    inner = measure(node->base, px);
        const double topY  = baselineY - inner.ascent - px * 0.04;
        const double botY  = baselineY + inner.descent + px * 0.04;
        const double dwL   = node->text.isEmpty() ? 0.0 : px * 0.42;
        const double dwR   = node->extra.isEmpty() ? 0.0 : px * 0.42;
        if (!node->text.isEmpty()) {
          drawDelimiter(p, node->text, x, topY, dwL, botY - topY, px);
        }
        draw(p, node->base, x + dwL + px * 0.06, baselineY, px);
        if (!node->extra.isEmpty()) {
          drawDelimiter(p,
                        node->extra,
                        x + dwL + inner.width + px * 0.12,
                        topY,
                        dwR,
                        botY - topY,
                        px);
        }
        break;
      }
      case MathNode::Accent: {
        const Box inner = measure(node->base, px);
        draw(p, node->base, x + px * 0.04, baselineY, px);
        const double topY = baselineY - inner.ascent - px * 0.08;
        const double x1   = x + px * 0.04;
        const double x2   = x1 + inner.width;
        const double xm   = (x1 + x2) / 2.0;
        p.setPen(QPen(m_fg,
                      qMax(1.2, px * 0.05),
                      Qt::SolidLine,
                      Qt::RoundCap,
                      Qt::RoundJoin));
        if (node->text == QStringLiteral("bar")
            || node->text == QStringLiteral("overline")) {
          p.drawLine(QPointF(x1, topY), QPointF(x2, topY));
        } else if (node->text == QStringLiteral("underline")) {
          const double by = baselineY + inner.descent + px * 0.10;
          p.drawLine(QPointF(x1, by), QPointF(x2, by));
        } else if (node->text == QStringLiteral("hat")) {
          p.drawLine(QPointF(xm - px * 0.20, topY),
                     QPointF(xm, topY - px * 0.16));
          p.drawLine(QPointF(xm, topY - px * 0.16),
                     QPointF(xm + px * 0.20, topY));
        } else if (node->text == QStringLiteral("vec")) {
          p.drawLine(QPointF(x1, topY - px * 0.06),
                     QPointF(x2, topY - px * 0.06));
          p.drawLine(QPointF(x2 - px * 0.14, topY - px * 0.16),
                     QPointF(x2, topY - px * 0.06));
          p.drawLine(QPointF(x2 - px * 0.14, topY + px * 0.04),
                     QPointF(x2, topY - px * 0.06));
        } else if (node->text == QStringLiteral("dot")) {
          p.setBrush(m_fg);
          p.drawEllipse(QPointF(xm, topY - px * 0.06), px * 0.06, px * 0.06);
        } else if (node->text == QStringLiteral("tilde")) {
          QPainterPath wave;
          wave.moveTo(x1, topY);
          wave.cubicTo(x1 + (x2 - x1) * 0.3,
                       topY - px * 0.18,
                       x1 + (x2 - x1) * 0.7,
                       topY + px * 0.14,
                       x2,
                       topY - px * 0.04);
          p.drawPath(wave);
        }
        break;
      }
      case MathNode::Matrix: {
        int cols = 0;
        for (const auto& r : node->rows) { cols = qMax(cols, int(r.size())); }
        QVector<double> colW(cols, 0.0);
        QVector<double> rowAsc(node->rows.size(), 0.0);
        QVector<double> rowDesc(node->rows.size(), 0.0);
        const double    cellPx = px * 0.9;
        const double    rowGap = px * 0.30;
        const double    colGap = px * 0.55;
        double          totalH = 0.0;
        for (int r = 0; r < node->rows.size(); ++r) {
          rowAsc[r]  = cellPx * 0.65;
          rowDesc[r] = cellPx * 0.2;
          for (int c = 0; c < node->rows.at(r).size(); ++c) {
            const Box cb = measure(node->rows.at(r).at(c), cellPx);
            colW[c]      = qMax(colW[c], cb.width);
            rowAsc[r]    = qMax(rowAsc[r], cb.ascent);
            rowDesc[r]   = qMax(rowDesc[r], cb.descent);
          }
          totalH += rowAsc[r] + rowDesc[r] + (r > 0 ? rowGap : 0.0);
        }
        const double axisY = baselineY - px * 0.28;
        double       cy    = axisY - totalH / 2.0;
        for (int r = 0; r < node->rows.size(); ++r) {
          const double rBase = cy + rowAsc[r];
          double       cx    = x + px * 0.12;
          for (int c = 0; c < node->rows.at(r).size(); ++c) {
            const Box    cb    = measure(node->rows.at(r).at(c), cellPx);
            const double cellX = node->text == QStringLiteral("cases")
                                     ? cx
                                     : cx + (colW[c] - cb.width) / 2.0;
            draw(p, node->rows.at(r).at(c), cellX, rBase, cellPx);
            cx += colW[c] + colGap;
          }
          cy += rowAsc[r] + rowDesc[r] + rowGap;
        }
        break;
      }
    }
  }

private:
  void drawDelimiter(QPainter&      p,
                     const QString& delim,
                     double         x,
                     double         topY,
                     double         w,
                     double         h,
                     double         px) const {
    p.save();
    p.setPen(QPen(m_fg,
                  qMax(1.3, px * 0.06),
                  Qt::SolidLine,
                  Qt::RoundCap,
                  Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    const double xMid = x + w * 0.5;
    const double yMid = topY + h * 0.5;
    if (delim == u"(") {
      QPainterPath path;
      path.moveTo(x + w * 0.85, topY);
      path.quadTo(x + w * 0.05, yMid, x + w * 0.85, topY + h);
      p.drawPath(path);
    } else if (delim == u")") {
      QPainterPath path;
      path.moveTo(x + w * 0.15, topY);
      path.quadTo(x + w * 0.95, yMid, x + w * 0.15, topY + h);
      p.drawPath(path);
    } else if (delim == u"[") {
      QPainterPath path;
      path.moveTo(x + w * 0.85, topY);
      path.lineTo(x + w * 0.25, topY);
      path.lineTo(x + w * 0.25, topY + h);
      path.lineTo(x + w * 0.85, topY + h);
      p.drawPath(path);
    } else if (delim == u"]") {
      QPainterPath path;
      path.moveTo(x + w * 0.15, topY);
      path.lineTo(x + w * 0.75, topY);
      path.lineTo(x + w * 0.75, topY + h);
      path.lineTo(x + w * 0.15, topY + h);
      p.drawPath(path);
    } else if (delim == u"{") {
      QPainterPath path;
      path.moveTo(x + w * 0.85, topY);
      path.quadTo(x + w * 0.40, topY, x + w * 0.45, yMid - h * 0.08);
      path.quadTo(x + w * 0.45, yMid, x + w * 0.12, yMid);
      path.quadTo(x + w * 0.45, yMid, x + w * 0.45, yMid + h * 0.08);
      path.quadTo(x + w * 0.40, topY + h, x + w * 0.85, topY + h);
      p.drawPath(path);
    } else if (delim == u"}") {
      QPainterPath path;
      path.moveTo(x + w * 0.15, topY);
      path.quadTo(x + w * 0.60, topY, x + w * 0.55, yMid - h * 0.08);
      path.quadTo(x + w * 0.55, yMid, x + w * 0.88, yMid);
      path.quadTo(x + w * 0.55, yMid, x + w * 0.55, yMid + h * 0.08);
      path.quadTo(x + w * 0.60, topY + h, x + w * 0.15, topY + h);
      p.drawPath(path);
    } else if (delim == u"|") {
      p.drawLine(QPointF(xMid, topY), QPointF(xMid, topY + h));
    } else if (delim == u"‖") {
      p.drawLine(QPointF(xMid - w * 0.14, topY),
                 QPointF(xMid - w * 0.14, topY + h));
      p.drawLine(QPointF(xMid + w * 0.14, topY),
                 QPointF(xMid + w * 0.14, topY + h));
    } else {
      p.setFont(mathFont(px, false));
      p.drawText(QRectF(x, topY, w, h), Qt::AlignCenter, delim);
    }
    p.restore();
  }

  QColor m_fg;
};

QString xmlEsc(const QString& s) {
  QString out = s;
  out.replace(u'&', QStringLiteral("&amp;"));
  out.replace(u'<', QStringLiteral("&lt;"));
  out.replace(u'>', QStringLiteral("&gt;"));
  out.replace(u'"', QStringLiteral("&quot;"));
  return out;
}

QString nodeToMathML(const NodePtr& node) {
  if (!node) { return {}; }
  switch (node->kind) {
    case MathNode::Row: {
      QString inner;
      for (const auto& c : node->children) { inner += nodeToMathML(c); }
      return QStringLiteral("<mrow>%1</mrow>").arg(inner);
    }
    case MathNode::Symbol:
      return QStringLiteral("<mi>%1</mi>").arg(xmlEsc(node->text));
    case MathNode::Number:
      return QStringLiteral("<mn>%1</mn>").arg(xmlEsc(node->text));
    case MathNode::Operator:
      return QStringLiteral("<mo>%1</mo>").arg(xmlEsc(node->text));
    case MathNode::Text:
      return QStringLiteral("<mtext>%1</mtext>").arg(xmlEsc(node->text));
    case MathNode::Space:
      return QStringLiteral("<mspace width=\"0.3em\"/>");
    case MathNode::Frac:
      return QStringLiteral("<mfrac>%1%2</mfrac>")
          .arg(nodeToMathML(node->sup), nodeToMathML(node->sub));
    case MathNode::Sqrt:
      return node->sup
                 ? QStringLiteral("<mroot>%1%2</mroot>")
                       .arg(nodeToMathML(node->base), nodeToMathML(node->sup))
                 : QStringLiteral("<msqrt>%1</msqrt>")
                       .arg(nodeToMathML(node->base));
    case MathNode::SupSub:
      if (node->sup && node->sub) {
        return QStringLiteral("<msubsup>%1%2%3</msubsup>")
            .arg(nodeToMathML(node->base),
                 nodeToMathML(node->sub),
                 nodeToMathML(node->sup));
      }
      if (node->sup) {
        return QStringLiteral("<msup>%1%2</msup>")
            .arg(nodeToMathML(node->base), nodeToMathML(node->sup));
      }
      if (node->sub) {
        return QStringLiteral("<msub>%1%2</msub>")
            .arg(nodeToMathML(node->base), nodeToMathML(node->sub));
      }
      return nodeToMathML(node->base);
    case MathNode::BigOp: {
      const QString op = QStringLiteral("<mo>%1</mo>").arg(xmlEsc(node->text));
      if (node->sup && node->sub) {
        return QStringLiteral("<munderover>%1%2%3</munderover>")
            .arg(op, nodeToMathML(node->sub), nodeToMathML(node->sup));
      }
      if (node->sup) {
        return QStringLiteral("<mover>%1%2</mover>")
            .arg(op, nodeToMathML(node->sup));
      }
      if (node->sub) {
        return QStringLiteral("<munder>%1%2</munder>")
            .arg(op, nodeToMathML(node->sub));
      }
      return op;
    }
    case MathNode::Delimited:
      return QStringLiteral("<mrow><mo>%1</mo>%2<mo>%3</mo></mrow>")
          .arg(xmlEsc(node->text),
               nodeToMathML(node->base),
               xmlEsc(node->extra));
    case MathNode::Accent: {
      const QString sym
          = node->text == QStringLiteral("hat")     ? QStringLiteral("^")
            : node->text == QStringLiteral("vec")   ? QStringLiteral("→")
            : node->text == QStringLiteral("tilde") ? QStringLiteral("~")
            : node->text == QStringLiteral("dot")   ? QStringLiteral("˙")
                                                    : QStringLiteral("¯");
      if (node->text == QStringLiteral("underline")) {
        return QStringLiteral("<munder>%1<mo>_</mo></munder>")
            .arg(nodeToMathML(node->base));
      }
      return QStringLiteral("<mover accent=\"true\">%1<mo>%2</mo></mover>")
          .arg(nodeToMathML(node->base), xmlEsc(sym));
    }
    case MathNode::Matrix: {
      QString out = QStringLiteral("<mtable>");
      for (const auto& r : node->rows) {
        out += QStringLiteral("<mtr>");
        for (const auto& cell : r) {
          out += QStringLiteral("<mtd>%1</mtd>").arg(nodeToMathML(cell));
        }
        out += QStringLiteral("</mtr>");
      }
      return out + QStringLiteral("</mtable>");
    }
  }
  return {};
}

QString ommlRun(const QString& text) {
  return QStringLiteral("<m:r><m:t>%1</m:t></m:r>").arg(xmlEsc(text));
}

QString nodeToOmml(const NodePtr& node) {
  if (!node) { return {}; }
  switch (node->kind) {
    case MathNode::Row: {
      QString out;
      for (const auto& c : node->children) { out += nodeToOmml(c); }
      return out;
    }
    case MathNode::Symbol:
    case MathNode::Number:
    case MathNode::Operator:
    case MathNode::Text:
      return ommlRun(node->text);
    case MathNode::Space:
      return ommlRun(QStringLiteral(" "));
    case MathNode::Frac:
      return QStringLiteral("<m:f><m:num>%1</m:num><m:den>%2</m:den></m:f>")
          .arg(nodeToOmml(node->sup), nodeToOmml(node->sub));
    case MathNode::Sqrt:
      return QStringLiteral("<m:rad><m:deg>%1</m:deg><m:e>%2</m:e></m:rad>")
          .arg(node->sup ? nodeToOmml(node->sup) : QString(),
               nodeToOmml(node->base));
    case MathNode::SupSub:
      if (node->sup && node->sub) {
        return QStringLiteral(
                   "<m:sSubSup><m:e>%1</m:e><m:sub>%2</m:sub><m:sup>%3</"
                   "m:sup></m:sSubSup>")
            .arg(nodeToOmml(node->base),
                 nodeToOmml(node->sub),
                 nodeToOmml(node->sup));
      }
      if (node->sup) {
        return QStringLiteral("<m:sSup><m:e>%1</m:e><m:sup>%2</m:sup></m:sSup>")
            .arg(nodeToOmml(node->base), nodeToOmml(node->sup));
      }
      if (node->sub) {
        return QStringLiteral("<m:sSub><m:e>%1</m:e><m:sub>%2</m:sub></m:sSub>")
            .arg(nodeToOmml(node->base), nodeToOmml(node->sub));
      }
      return nodeToOmml(node->base);
    case MathNode::BigOp:
      return QStringLiteral(
                 "<m:nary><m:naryPr><m:chr m:val=\"%1\"/></m:naryPr>"
                 "<m:sub>%2</m:sub><m:sup>%3</m:sup><m:e/></m:nary>")
          .arg(xmlEsc(node->text),
               node->sub ? nodeToOmml(node->sub) : QString(),
               node->sup ? nodeToOmml(node->sup) : QString());
    case MathNode::Delimited:
      return QStringLiteral(
                 "<m:d><m:dPr><m:begChr m:val=\"%1\"/><m:endChr "
                 "m:val=\"%2\"/></m:dPr><m:e>%3</m:e></m:d>")
          .arg(xmlEsc(node->text), xmlEsc(node->extra), nodeToOmml(node->base));
    case MathNode::Accent:
      return QStringLiteral("<m:acc><m:e>%1</m:e></m:acc>")
          .arg(nodeToOmml(node->base));
    case MathNode::Matrix: {
      QString out = QStringLiteral("<m:m>");
      for (const auto& r : node->rows) {
        out += QStringLiteral("<m:mr>");
        for (const auto& cell : r) {
          out += QStringLiteral("<m:e>%1</m:e>").arg(nodeToOmml(cell));
        }
        out += QStringLiteral("</m:mr>");
      }
      return out + QStringLiteral("</m:m>");
    }
  }
  return {};
}

}  // namespace

bool LatexRenderer::isLatexExpression(const QString& text) {
  const QString t = text.trimmed();
  if (t.size() < 3 || t.size() > 4096) { return false; }
  // Exclude HTML/XML snippets
  if (t.startsWith(u'<') && t.endsWith(u'>')) { return false; }

  if ((t.startsWith(QStringLiteral("$$")) && t.endsWith(QStringLiteral("$$"))
       && t.size() > 4)
      || (t.startsWith(QStringLiteral("\\["))
          && t.endsWith(QStringLiteral("\\]")) && t.size() > 4)
      || (t.startsWith(QStringLiteral("\\("))
          && t.endsWith(QStringLiteral("\\)")) && t.size() > 4)) {
    return true;
  }
  if (t.startsWith(u'$') && t.endsWith(u'$') && !t.contains(u'\n')
      && t.count(u'$') == 2) {
    const QString body = t.mid(1, t.size() - 2).trimmed();
    if (body.isEmpty()) { return false; }
    static const QRegularExpression mathHint(
        QStringLiteral(R"([\\^_=+\-*/<>]|\\[a-zA-Z]+)"));
    return mathHint.match(body).hasMatch();
  }
  static const QRegularExpression latexCmd(QStringLiteral(
      R"(\\(?:frac|dfrac|tfrac|sqrt|sum|prod|int|iint|oint|lim|alpha|beta|gamma|delta|theta|lambda|mu|pi|sigma|omega|infty|partial|nabla|pm|times|cdot|leq|geq|neq|approx|rightarrow|Rightarrow|left|begin\{(?:p|b|B|v|V)?matrix|begin\{cases))"));
  return latexCmd.match(t).hasMatch();
}

QString LatexRenderer::stripDelimiters(const QString& text) {
  QString t = text.trimmed();
  if (t.startsWith(QStringLiteral("$$")) && t.endsWith(QStringLiteral("$$"))
      && t.size() > 4) {
    return t.mid(2, t.size() - 4).trimmed();
  }
  if (t.startsWith(QStringLiteral("\\[")) && t.endsWith(QStringLiteral("\\]"))
      && t.size() > 4) {
    return t.mid(2, t.size() - 4).trimmed();
  }
  if (t.startsWith(QStringLiteral("\\(")) && t.endsWith(QStringLiteral("\\)"))
      && t.size() > 4) {
    return t.mid(2, t.size() - 4).trimmed();
  }
  if (t.startsWith(u'$') && t.endsWith(u'$') && t.size() > 2
      && t.count(u'$') == 2) {
    return t.mid(1, t.size() - 2).trimmed();
  }
  return t;
}

QImage LatexRenderer::renderImage(const QString& latex, const Style& style) {
  const QString clean = stripDelimiters(latex);
  if (clean.isEmpty()) { return {}; }
  Parser           parser(clean);
  const NodePtr    root = parser.parse();
  const Typesetter ts(style.foreground);
  const double     px  = qBound(12, style.baseFontPx, 96);
  const Box        box = ts.measure(root, px);
  const int        pad = qMax(8, style.padding);
  const int        w   = qBound(80, qCeil(box.width) + pad * 2, 2400);
  const int        h   = qBound(48, qCeil(box.height()) + pad * 2, 1600);
  const double     dpr = qBound(1.0, style.dpr, 4.0);

  QImage img(qCeil(w * dpr),
             qCeil(h * dpr),
             QImage::Format_ARGB32_Premultiplied);
  img.setDevicePixelRatio(dpr);
  img.fill(style.background);
  QPainter painter(&img);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setRenderHint(QPainter::TextAntialiasing, true);
  const double startX    = (w - box.width) / 2.0;
  const double baselineY = (h - box.height()) / 2.0 + box.ascent;
  ts.draw(painter, root, startX, baselineY, px);
  return img;
}

QString LatexRenderer::renderToSvg(const QString& latex, const Style& style) {
  const QString clean = stripDelimiters(latex);
  if (clean.isEmpty()) { return {}; }
  const QImage img = renderImage(clean, style);
  if (img.isNull()) { return {}; }
  // Generate standard inline SVG wrapper synchronously (broad viewer
  // compatibility and faithful layout)
  QByteArray png;
  QBuffer    buf(&png);
  buf.open(QIODevice::WriteOnly);
  img.save(&buf, "PNG");
  const int w = qRound(img.width() / img.devicePixelRatio());
  const int h = qRound(img.height() / img.devicePixelRatio());
  return QStringLiteral(
             "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"%1\" "
             "height=\"%2\" viewBox=\"0 0 %1 %2\">"
             "<desc>%3</desc>"
             "<image width=\"%1\" height=\"%2\" "
             "href=\"data:image/png;base64,%4\"/>"
             "</svg>")
      .arg(w)
      .arg(h)
      .arg(xmlEsc(clean), QString::fromLatin1(png.toBase64()));
}

QString LatexRenderer::toMathML(const QString& latex) {
  const QString clean = stripDelimiters(latex);
  if (clean.isEmpty()) { return {}; }
  Parser        parser(clean);
  const NodePtr root = parser.parse();
  return QStringLiteral(
             "<math xmlns=\"http://www.w3.org/1998/Math/MathML\" "
             "display=\"block\">%1</math>")
      .arg(nodeToMathML(root));
}

QString LatexRenderer::toOmml(const QString& latex) {
  const QString clean = stripDelimiters(latex);
  if (clean.isEmpty()) { return {}; }
  Parser        parser(clean);
  const NodePtr root = parser.parse();
  return QStringLiteral(
             "<m:oMath "
             "xmlns:m=\"http://schemas.openxmlformats.org/officeDocument/2006/"
             "math\">%1</m:oMath>")
      .arg(nodeToOmml(root));
}

}  // namespace pinpix
