#pragma once
#include <QCoreApplication>
#include <QLocale>
#include <QTranslator>

// Strings are in English in the code; Spanish lives in i18n/pontella_es.ts
namespace Language {
// Following the user's preferred order: first known language. English if none is known
inline bool isSpanish(const QStringList &preferred)
{
    for (const auto &l : preferred) {
        const auto lang = QLocale(l).language();
        if (lang == QLocale::Spanish) return true;
        if (lang == QLocale::English) return false;
    }
    return false;
}
inline void apply(const QString &forced = {})
{
    if (!isSpanish(forced.isEmpty() ? QLocale::system().uiLanguages() : QStringList(forced))) return;
    auto *t = new QTranslator(qApp);
    if (t->load(QStringLiteral(":/i18n/pontella_es.qm"))) QCoreApplication::installTranslator(t);
}
}
