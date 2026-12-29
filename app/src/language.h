#pragma once
#include <QCoreApplication>
#include <QLocale>
#include <QTranslator>

// Strings are in Spanish in the code; English lives in i18n/pontella_en.ts
namespace Language {
// Following the user's preferred order: first known language. English if none is known
inline bool isEnglish(const QStringList &preferred)
{
    for (const auto &l : preferred) {
        const auto lang = QLocale(l).language();
        if (lang == QLocale::Spanish) return false;
        if (lang == QLocale::English) return true;
    }
    return true;
}
inline void apply(const QString &forced = {})
{
    if (!isEnglish(forced.isEmpty() ? QLocale::system().uiLanguages() : QStringList(forced))) return;
    auto *t = new QTranslator(qApp);
    if (t->load(QStringLiteral(":/i18n/pontella_en.qm"))) QCoreApplication::installTranslator(t);
}
}
