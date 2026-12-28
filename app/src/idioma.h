#pragma once
#include <QCoreApplication>
#include <QLocale>
#include <QTranslator>

// Los textos están en español en el código; el inglés va en idiomas/pontella_en.ts
namespace Idioma {
// Con lo que prefiere el usuario, por orden: el primero que se sepa. Si no se sabe ninguno, inglés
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
