// Internationalization support: wraps Qt translation lookup with a
// zero-dependency Qt Linguist .ts XML loader and standard .qm catalog support.
#pragma once

#include <QCoreApplication>
#include <QString>
#include <QStringList>

namespace pinpix::i18n {

// Translate user-visible text (native source language is English; context is
// "PinPix").
inline QString tr(const char* sourceText,
                  const char* disambiguation = nullptr,
                  int         n              = -1) {
  return QCoreApplication::translate("PinPix", sourceText, disambiguation, n);
}

// Resolve a language preference ("system" | "en" | "zh_CN" | custom code) to an
// active code.
QString resolveLanguage(const QString& preference);

// Return the currently active language code ("en" | "zh_CN" | ...).
QString currentLanguage();

// Install or switch the active UI language; returns true when the target
// catalog is active.
bool installLanguage(const QString& preference);

// CLI --lang override (takes precedence over settings until cleared in the
// Settings UI).
void setCliLanguageOverride(const QString& preference);
void clearCliLanguageOverride();

// Uninstall active translators and restore the native English source language
// (for tests).
void resetLanguage();

// Built-in language preference codes.
QStringList availableLanguages();

}  // namespace pinpix::i18n
