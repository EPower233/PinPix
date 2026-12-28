#include "ocr/Translator.h"

#include "i18n/I18n.h"
#include "util/Clipboard.h"

#include <QFontMetrics>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPainter>
#include <QProcess>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QUrl>

#include <algorithm>

namespace pinpix {
namespace {

const QHash<QString, QString>& enToZhDict() {
  static const QHash<QString, QString> d{
      {QStringLiteral("hello"), QStringLiteral("你好")},
      {QStringLiteral("world"), QStringLiteral("世界")},
      {QStringLiteral("hello world"), QStringLiteral("你好，世界")},
      {QStringLiteral("settings"), QStringLiteral("设置")},
      {QStringLiteral("screenshot"), QStringLiteral("截图")},
      {QStringLiteral("save"), QStringLiteral("保存")},
      {QStringLiteral("copy"), QStringLiteral("复制")},
      {QStringLiteral("cancel"), QStringLiteral("取消")},
      {QStringLiteral("confirm"), QStringLiteral("确认")},
      {QStringLiteral("close"), QStringLiteral("关闭")},
      {QStringLiteral("open"), QStringLiteral("打开")},
      {QStringLiteral("file"), QStringLiteral("文件")},
      {QStringLiteral("edit"), QStringLiteral("编辑")},
      {QStringLiteral("view"), QStringLiteral("视图")},
      {QStringLiteral("search"), QStringLiteral("搜索")},
      {QStringLiteral("error"), QStringLiteral("错误")},
      {QStringLiteral("warning"), QStringLiteral("警告")},
      {QStringLiteral("success"), QStringLiteral("成功")},
      {QStringLiteral("image"), QStringLiteral("图片")},
      {QStringLiteral("text"), QStringLiteral("文本")},
      {QStringLiteral("table"), QStringLiteral("表格")},
      {QStringLiteral("document"), QStringLiteral("文档")},
      {QStringLiteral("formula"), QStringLiteral("公式")},
      {QStringLiteral("translate"), QStringLiteral("翻译")},
      {QStringLiteral("record"), QStringLiteral("录制")},
      {QStringLiteral("pin"), QStringLiteral("贴图")},
  };
  return d;
}

const QHash<QString, QString>& zhToEnDict() {
  static const QHash<QString, QString> d{
      {QStringLiteral("你好"), QStringLiteral("Hello")},
      {QStringLiteral("世界"), QStringLiteral("World")},
      {QStringLiteral("你好世界"), QStringLiteral("Hello World")},
      {QStringLiteral("设置"), QStringLiteral("Settings")},
      {QStringLiteral("截图"), QStringLiteral("Screenshot")},
      {QStringLiteral("保存"), QStringLiteral("Save")},
      {QStringLiteral("复制"), QStringLiteral("Copy")},
      {QStringLiteral("取消"), QStringLiteral("Cancel")},
      {QStringLiteral("确认"), QStringLiteral("Confirm")},
      {QStringLiteral("关闭"), QStringLiteral("Close")},
      {QStringLiteral("打开"), QStringLiteral("Open")},
      {QStringLiteral("文件"), QStringLiteral("File")},
      {QStringLiteral("编辑"), QStringLiteral("Edit")},
      {QStringLiteral("错误"), QStringLiteral("Error")},
      {QStringLiteral("成功"), QStringLiteral("Success")},
      {QStringLiteral("图片"), QStringLiteral("Image")},
      {QStringLiteral("文本"), QStringLiteral("Text")},
      {QStringLiteral("表格"), QStringLiteral("Table")},
      {QStringLiteral("文档"), QStringLiteral("Document")},
      {QStringLiteral("公式"), QStringLiteral("Formula")},
      {QStringLiteral("翻译"), QStringLiteral("Translate")},
      {QStringLiteral("录制"), QStringLiteral("Record")},
      {QStringLiteral("贴图"), QStringLiteral("Pin")},
  };
  return d;
}

QColor samplePerimeterBackground(const QImage& img, const QRect& box) {
  QVector<int> rs, gs, bs;
  const QRect  outer = box.adjusted(-4, -4, 4, 4).intersected(img.rect());
  if (outer.isEmpty()) { return Qt::white; }
  auto push = [&](int x, int y) {
    const QRgb px = img.pixel(x, y);
    rs.append(qRed(px));
    gs.append(qGreen(px));
    bs.append(qBlue(px));
  };
  for (int x = outer.left(); x <= outer.right();
       x += qMax(1, outer.width() / 24)) {
    push(x, outer.top());
    push(x, outer.bottom());
  }
  for (int y = outer.top(); y <= outer.bottom();
       y += qMax(1, outer.height() / 12)) {
    push(outer.left(), y);
    push(outer.right(), y);
  }
  if (rs.isEmpty()) { return Qt::white; }
  std::sort(rs.begin(), rs.end());
  std::sort(gs.begin(), gs.end());
  std::sort(bs.begin(), bs.end());
  const int mid = rs.size() / 2;
  return QColor(rs.at(mid), gs.at(mid), bs.at(mid));
}

}  // namespace

Translator::Translator(QObject* parent)
    : QObject(parent), m_net(new QNetworkAccessManager(this)) {}

TranslationResult Translator::translateOffline(const QString& text,
                                               const QString& targetLang) {
  TranslationResult res;
  res.engineUsed        = QStringLiteral("offline");
  const QString trimmed = text.trimmed();
  if (trimmed.isEmpty()) {
    res.error = i18n::tr("Text to translate is empty");
    return res;
  }

  const bool toEn
      = targetLang.startsWith(QLatin1String("en"), Qt::CaseInsensitive);
  const auto&   dict  = toEn ? zhToEnDict() : enToZhDict();
  const QString lower = trimmed.toLower();
  if (dict.contains(lower)) {
    res.ok             = true;
    res.translatedText = dict.value(lower);
    return res;
  }

  // Replace matched dictionary entries line-by-line and word-by-word (preserve
  // unmatched source text)
  QStringList outLines;
  for (const QString& line : trimmed.split(u'\n')) {
    const QString lineLower = line.trimmed().toLower();
    if (dict.contains(lineLower)) {
      outLines << dict.value(lineLower);
      continue;
    }
    if (toEn) {
      QString replaced = line;
      for (auto it = dict.constBegin(); it != dict.constEnd(); ++it) {
        replaced.replace(it.key(), it.value());
      }
      outLines << replaced;
    } else {
      static const QRegularExpression wordRe(QStringLiteral(R"([A-Za-z]+)"));
      QString                         replaced;
      int                             lastPos = 0;
      auto                            it      = wordRe.globalMatch(line);
      while (it.hasNext()) {
        const auto m = it.next();
        replaced += line.mid(lastPos, m.capturedStart() - lastPos);
        const QString w = m.captured(0);
        replaced += dict.value(w.toLower(), w);
        lastPos = m.capturedEnd();
      }
      replaced += line.mid(lastPos);
      outLines << replaced;
    }
  }
  res.ok             = true;
  res.translatedText = outLines.join(u'\n');
  return res;
}

void Translator::translateAsync(
    const QString&                                text,
    const TranslationConfig&                      cfg,
    std::function<void(const TranslationResult&)> callback) {
  if (!callback) { return; }
  if (cfg.engine == QLatin1String("offline")
      || cfg.endpoint.trimmed().isEmpty()) {
    callback(translateOffline(text, cfg.targetLang));
    return;
  }

  if (cfg.engine == QLatin1String("libretranslate")) {
    QNetworkRequest req(QUrl(cfg.endpoint.trimmed()));
    req.setHeader(QNetworkRequest::ContentTypeHeader,
                  QStringLiteral("application/json"));
    QJsonObject body{
        {QStringLiteral("q"), text},
        {QStringLiteral("source"),
         cfg.sourceLang.isEmpty() ? QStringLiteral("auto") : cfg.sourceLang},
        {QStringLiteral("target"),
         cfg.targetLang.isEmpty() ? QStringLiteral("zh") : cfg.targetLang},
        {QStringLiteral("format"), QStringLiteral("text")},
    };
    if (!cfg.apiKey.isEmpty()) {
      body.insert(QStringLiteral("api_key"), cfg.apiKey);
    }
    QNetworkReply* reply
        = m_net->post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));
    connect(reply,
            &QNetworkReply::finished,
            this,
            [reply, text, target = cfg.targetLang, cb = std::move(callback)]() {
              reply->deleteLater();
              if (reply->error() != QNetworkReply::NoError) {
                auto fb  = translateOffline(text, target);
                fb.error = i18n::tr(
                               "Online engine unavailable; fell back to local "
                               "translation: %1")
                               .arg(reply->errorString());
                cb(fb);
                return;
              }
              const QJsonObject obj
                  = QJsonDocument::fromJson(reply->readAll()).object();
              const QString translated
                  = obj.value(QStringLiteral("translatedText")).toString();
              if (translated.isEmpty()) {
                cb({false,
                    {},
                    QStringLiteral("libretranslate"),
                    i18n::tr("Service returned no translation")});
              } else {
                cb({true, translated, QStringLiteral("libretranslate"), {}});
              }
            });
    return;
  }

  if (cfg.engine == QLatin1String("openai")) {
    QNetworkRequest req(QUrl(cfg.endpoint.trimmed()));
    req.setHeader(QNetworkRequest::ContentTypeHeader,
                  QStringLiteral("application/json"));
    if (!cfg.apiKey.isEmpty()) {
      req.setRawHeader("Authorization",
                       QByteArrayLiteral("Bearer ") + cfg.apiKey.toUtf8());
    }
    const QJsonObject body{
        {QStringLiteral("model"),
         cfg.model.isEmpty() ? QStringLiteral("gpt-4o-mini") : cfg.model},
        {QStringLiteral("messages"),
         QJsonArray{
             QJsonObject{{QStringLiteral("role"), QStringLiteral("system")},
                         {QStringLiteral("content"),
                          QStringLiteral("Translate user text accurately into "
                                         "%1. Output translation only.")
                              .arg(cfg.targetLang)}},
             QJsonObject{{QStringLiteral("role"), QStringLiteral("user")},
                         {QStringLiteral("content"), text}},
         }},
    };
    QNetworkReply* reply
        = m_net->post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));
    connect(
        reply,
        &QNetworkReply::finished,
        this,
        [reply, text, target = cfg.targetLang, cb = std::move(callback)]() {
          reply->deleteLater();
          if (reply->error() != QNetworkReply::NoError) {
            auto fb = translateOffline(text, target);
            fb.error
                = i18n::tr(
                      "API request failed; fell back to local translation: %1")
                      .arg(reply->errorString());
            cb(fb);
            return;
          }
          const QJsonObject obj
              = QJsonDocument::fromJson(reply->readAll()).object();
          const QString content = obj.value(QStringLiteral("choices"))
                                      .toArray()
                                      .first()
                                      .toObject()
                                      .value(QStringLiteral("message"))
                                      .toObject()
                                      .value(QStringLiteral("content"))
                                      .toString()
                                      .trimmed();
          if (content.isEmpty()) {
            cb({false,
                {},
                QStringLiteral("openai"),
                i18n::tr("API did not return a valid translation")});
          } else {
            cb({true, content, QStringLiteral("openai"), {}});
          }
        });
    return;
  }

  callback(translateOffline(text, cfg.targetLang));
}

QString Translator::availableTtsBackend() {
  for (const QString& bin : {QStringLiteral("spd-say"),
                             QStringLiteral("espeak-ng"),
                             QStringLiteral("espeak")}) {
    if (!QStandardPaths::findExecutable(bin).isEmpty()) { return bin; }
  }
  return {};
}

bool Translator::speak(const QString& text,
                       const QString& lang,
                       QString*       error) {
  if (text.trimmed().isEmpty()) { return false; }
  const QString bin = availableTtsBackend();
  if (bin.isEmpty()) {
    if (error) {
      *error = i18n::tr(
          "Text-to-speech component not installed (spd-say / espeak-ng / "
          "espeak)");
    }
    return false;
  }
  QStringList args;
  if (!lang.isEmpty()) {
    if (bin == QLatin1String("spd-say")) {
      args << QStringLiteral("-l") << lang;
    } else {
      args << QStringLiteral("-v") << lang;
    }
  }
  args << text.left(1000);
  return QProcess::startDetached(bin, args);
}

QImage Translator::renderTranslatedImage(const QImage&                 source,
                                         const QVector<TranslatedBox>& blocks) {
  if (source.isNull() || blocks.isEmpty()) { return source; }
  QImage   out = source.convertToFormat(QImage::Format_ARGB32);
  QPainter p(&out);
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setRenderHint(QPainter::TextAntialiasing, true);

  for (const auto& b : blocks) {
    const QRect box = b.box.intersected(out.rect());
    if (box.isEmpty() || b.translated.trimmed().isEmpty()) { continue; }
    const QColor bg = samplePerimeterBackground(source, box);
    const double luma
        = 0.299 * bg.red() + 0.587 * bg.green() + 0.114 * bg.blue();
    const QColor ink
        = luma > 135.0 ? QColor(20, 24, 30) : QColor(242, 246, 250);

    p.setPen(Qt::NoPen);
    p.setBrush(bg);
    p.drawRoundedRect(box.adjusted(-2, -2, 2, 2), 3, 3);

    // Auto-fit font size so translated text fits cleanly inside the original
    // word box
    QFont font = p.font();
    int   px   = qBound(10, qRound(box.height() * 0.72), 48);
    while (px > 9) {
      font.setPixelSize(px);
      const QFontMetrics fm(font);
      const QRect        needed
          = fm.boundingRect(box,
                            Qt::TextWordWrap | Qt::AlignLeft | Qt::AlignVCenter,
                            b.translated);
      if (needed.height() <= box.height() + 4
          && needed.width() <= box.width() + 4) {
        break;
      }
      --px;
    }
    font.setPixelSize(px);
    p.setFont(font);
    p.setPen(ink);
    p.drawText(box.adjusted(2, 0, -2, 0),
               Qt::AlignLeft | Qt::AlignVCenter | Qt::TextWordWrap,
               b.translated);
  }
  return out;
}

}  // namespace pinpix
