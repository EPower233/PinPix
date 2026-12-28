// Multi-engine text translation, TTS read-aloud, and in-place image translation
// (M26 / M27)
#pragma once

#include "ocr/OcrEngine.h"

#include <QImage>
#include <QObject>
#include <QRect>
#include <QString>
#include <QVector>

#include <functional>

class QNetworkAccessManager;

namespace pinpix {

struct TranslationConfig {
  QString engine
      = QStringLiteral("offline");  ///< offline | libretranslate | openai
  QString endpoint;
  QString apiKey;
  QString sourceLang = QStringLiteral("auto");
  QString targetLang = QStringLiteral("zh");
  QString model      = QStringLiteral("gpt-4o-mini");
};

struct TranslationResult {
  bool    ok = false;
  QString translatedText;
  QString engineUsed;
  QString error;
};

struct TranslatedBox {
  QRect   box;
  QString original;
  QString translated;
};

class Translator : public QObject {
  Q_OBJECT

public:
  explicit Translator(QObject* parent = nullptr);

  /// Offline deterministic translator (no network required; built-in glossary
  /// and EN<->ZH phrase table, also acts as fallback)
  static TranslationResult translateOffline(const QString& text,
                                            const QString& targetLang);

  /// Async translation (supports offline / LibreTranslate HTTP /
  /// OpenAI-compatible HTTP)
  void translateAsync(const QString&                                text,
                      const TranslationConfig&                      cfg,
                      std::function<void(const TranslationResult&)> callback);

  /// TTS read-aloud (auto-detects spd-say / espeak-ng / espeak)
  static QString availableTtsBackend();
  static bool    speak(const QString& text,
                       const QString& lang  = {},
                       QString*       error = nullptr);

  /// M27: In-place image translation (samples surrounding background per text
  /// block to cover source text, then draws auto-fitted translation)
  static QImage renderTranslatedImage(const QImage&                 source,
                                      const QVector<TranslatedBox>& blocks);

private:
  QNetworkAccessManager* m_net = nullptr;
};

}  // namespace pinpix
