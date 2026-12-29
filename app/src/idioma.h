#pragma once
#include <QCoreApplication>
#include <QLocale>
#include <QTranslator>

// Strings are in Spanish in the code; English lives in idiomas/pontella_en.ts
namespace Idioma {
// Following the user's preferred order: first known language. English if none is known
inline bool ingles(const QStringList &prefiere)
{
    for (const auto &l : prefiere) {
        const auto cual = QLocale(l).language();
        if (cual == QLocale::Spanish) return false;
        if (cual == QLocale::English) return true;
    }
    return true;
}
inline void poner(const QString &forzado = {})
{
    if (!ingles(forzado.isEmpty() ? QLocale::system().uiLanguages() : QStringList(forzado))) return;
    auto *t = new QTranslator(qApp);
    if (t->load(QStringLiteral(":/idiomas/pontella_en.qm"))) QCoreApplication::installTranslator(t);
}
}
