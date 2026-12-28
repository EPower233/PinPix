#include "i18n/I18n.h"

#include <QDir>
#include <QFile>
#include <QHash>
#include <QLocale>
#include <QStandardPaths>
#include <QTranslator>
#include <QXmlStreamReader>

#include <memory>

namespace pinpix::i18n {

namespace {

// Lightweight Qt Linguist .ts catalog loader using Qt6::Core's QXmlStreamReader
// so builds require no external lrelease tool.
class TsTranslator final : public QTranslator {
public:
  explicit TsTranslator(QObject* parent = nullptr) : QTranslator(parent) {}

  bool loadTs(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) { return false; }

    m_exact.clear();
    m_fallback.clear();

    QXmlStreamReader xml(&file);
    QByteArray       currentContext;
    QByteArray       currentSource;
    QString          currentTranslation;
    bool             inMessage  = false;
    bool             unfinished = false;

    while (!xml.atEnd()) {
      const auto token = xml.readNext();
      if (token == QXmlStreamReader::StartElement) {
        const QStringView name = xml.name();
        if (name == QLatin1String("context")) {
          currentContext.clear();
        } else if (name == QLatin1String("name") && !inMessage) {
          currentContext = xml.readElementText().toUtf8();
        } else if (name == QLatin1String("message")) {
          inMessage  = true;
          unfinished = false;
          currentSource.clear();
          currentTranslation.clear();
        } else if (inMessage && name == QLatin1String("source")) {
          currentSource = xml.readElementText().toUtf8();
        } else if (inMessage && name == QLatin1String("translation")) {
          const auto typeAttr = xml.attributes().value(QLatin1String("type"));
          unfinished          = (typeAttr == QLatin1String("unfinished")
                                 || typeAttr == QLatin1String("vanished")
                                 || typeAttr == QLatin1String("obsolete"));
          currentTranslation  = xml.readElementText();
        }
      } else if (token == QXmlStreamReader::EndElement
                 && xml.name() == QLatin1String("message")) {
        if (!unfinished && !currentSource.isEmpty()
            && !currentTranslation.isEmpty()) {
          if (!currentContext.isEmpty()) {
            m_exact.insert(currentContext + '\x01' + currentSource,
                           currentTranslation);
          }
          if (!m_fallback.contains(currentSource)) {
            m_fallback.insert(currentSource, currentTranslation);
          }
        }
        inMessage = false;
      }
    }
    return !xml.hasError() && (!m_exact.isEmpty() || !m_fallback.isEmpty());
  }

  bool isEmpty() const override {
    return m_exact.isEmpty() && m_fallback.isEmpty();
  }

  QString translate(const char* context,
                    const char* sourceText,
                    const char* disambiguation = nullptr,
                    int         n              = -1) const override {
    Q_UNUSED(disambiguation)
    Q_UNUSED(n)
    if (!sourceText || !*sourceText) { return {}; }
    const QByteArray src(sourceText);
    if (context && *context) {
      const auto it = m_exact.constFind(QByteArray(context) + '\x01' + src);
      if (it != m_exact.constEnd()) { return it.value(); }
    }
    const auto fb = m_fallback.constFind(src);
    if (fb != m_fallback.constEnd()) { return fb.value(); }
    return {};
  }

private:
  QHash<QByteArray, QString> m_exact;
  QHash<QByteArray, QString> m_fallback;
};

std::unique_ptr<QTranslator> g_activeTranslator;
QString                      g_currentLang = QStringLiteral("en");
QString                      g_cliOverride;

QString normalizeCode(const QString& raw) {
  const QString low = raw.trimmed().toLower();
  if (low.isEmpty() || low == QLatin1String("system")
      || low == QLatin1String("auto")) {
    return QStringLiteral("system");
  }
  if (low == QLatin1String("zh") || low.startsWith(QLatin1String("zh_"))
      || low.startsWith(QLatin1String("zh-"))) {
    return QStringLiteral("zh_CN");
  }
  if (low == QLatin1String("en") || low.startsWith(QLatin1String("en_"))
      || low.startsWith(QLatin1String("en-"))) {
    return QStringLiteral("en");
  }
  return raw.trimmed();
}

std::unique_ptr<QTranslator> loadCatalogFor(const QString& lang) {
  const QString genericData
      = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
  const QString appData
      = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
  // Prefer $XDG_DATA_HOME/pinpix/i18n (documented in README) before Qt's
  // <org>/<app> AppDataLocation fallback and system share paths.
  const QStringList searchDirs{
      genericData.isEmpty()
          ? QString()
          : QDir(genericData).filePath(QStringLiteral("pinpix/i18n")),
      appData.isEmpty() ? QString()
                        : QDir(appData).filePath(QStringLiteral("i18n")),
      QStringLiteral("/usr/share/pinpix/i18n"),
      QStringLiteral("/usr/local/share/pinpix/i18n"),
  };

  // 1) Prefer external .qm / .ts catalogs so users and packagers can add
  // locales at runtime.
  for (const QString& dir : searchDirs) {
    if (dir.isEmpty()) { continue; }
    const QString qmPath
        = QDir(dir).filePath(QStringLiteral("pinpix_%1.qm").arg(lang));
    if (QFile::exists(qmPath)) {
      auto tr = std::make_unique<QTranslator>();
      if (tr->load(qmPath)) { return tr; }
    }
    const QString tsPath
        = QDir(dir).filePath(QStringLiteral("pinpix_%1.ts").arg(lang));
    if (QFile::exists(tsPath)) {
      auto tr = std::make_unique<TsTranslator>();
      if (tr->loadTs(tsPath)) { return tr; }
    }
  }

  // 2) Fall back to embedded Qt Linguist .ts resources for exact locale match.
  const QString res
      = QStringLiteral(":/pinpix/resources/i18n/pinpix_%1.ts").arg(lang);
  auto tr = std::make_unique<TsTranslator>();
  if (tr->loadTs(res)) { return tr; }
  return nullptr;
}

}  // namespace

QString resolveLanguage(const QString& preference) {
  if (!g_cliOverride.isEmpty()) {
    const QString norm = normalizeCode(g_cliOverride);
    return (norm == QLatin1String("system")) ? QStringLiteral("en") : norm;
  }

  QString norm = normalizeCode(preference);
  if (norm == QLatin1String("system")) {
    const QString env = qEnvironmentVariable("PINPIX_LANG").trimmed();
    if (!env.isEmpty()) { norm = normalizeCode(env); }
  }
  if (norm != QLatin1String("system")) { return norm; }

  const QLocale sys = QLocale::system();
  if (sys.language() == QLocale::Chinese) { return QStringLiteral("zh_CN"); }
  if (sys.language() == QLocale::English || sys.language() == QLocale::C) {
    return QStringLiteral("en");
  }
  return sys.name();
}

QString currentLanguage() {
  return g_currentLang;
}

void setCliLanguageOverride(const QString& preference) {
  const QString norm = normalizeCode(preference);
  g_cliOverride      = (norm == QLatin1String("system")) ? QString() : norm;
}

void clearCliLanguageOverride() {
  g_cliOverride.clear();
}

void resetLanguage() {
  g_cliOverride.clear();
  if (g_activeTranslator && QCoreApplication::instance()) {
    QCoreApplication::removeTranslator(g_activeTranslator.get());
  }
  g_activeTranslator.reset();
  g_currentLang = QStringLiteral("en");
}

bool installLanguage(const QString& preference) {
  const QString target = resolveLanguage(preference);
  if (g_activeTranslator && QCoreApplication::instance()) {
    QCoreApplication::removeTranslator(g_activeTranslator.get());
  }
  g_activeTranslator.reset();

  if (target == QLatin1String("en")) {
    g_currentLang = QStringLiteral("en");
    return true;
  }

  auto translator = loadCatalogFor(target);
  if (!translator) {
    g_currentLang = QStringLiteral("en");
    return false;
  }
  if (QCoreApplication::instance()) {
    QCoreApplication::installTranslator(translator.get());
  }
  g_activeTranslator = std::move(translator);
  g_currentLang      = target;
  return true;
}

QStringList availableLanguages() {
  return {QStringLiteral("system"),
          QStringLiteral("en"),
          QStringLiteral("zh_CN")};
}

}  // namespace pinpix::i18n
