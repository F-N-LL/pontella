#pragma once
// Lo común de los escritorios de Linux
#include "destino.h"
#include "sitios.h"
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusReply>
#include <QDBusUnixFileDescriptor>

#ifdef PONTELLA_KDE
bool hayKwin();
std::unique_ptr<Destino> destinoKwin(const QString &carpeta);
#endif
bool hayGnome();
std::unique_ptr<Destino> destinoGnome(const QString &carpeta);
std::unique_ptr<SistemaCopias> copiasGnome(); // para quien presta; nulo si no se puede
QString principalGnome(); // el nombre de su monitor principal

// Mientras se conserve lo que devuelve, el equipo no se suspende
inline QDBusUnixFileDescriptor noDormir()
{
    QDBusInterface lg("org.freedesktop.login1", "/org/freedesktop/login1", "org.freedesktop.login1.Manager", QDBusConnection::systemBus());
    const QDBusReply<QDBusUnixFileDescriptor> r = lg.call("Inhibit", "sleep:idle", "Pontella", Destino::tr("Se están usando los monitores de otro equipo"), "block");
    return r.isValid() ? r.value() : QDBusUnixFileDescriptor();
}

// Quien presta: que tampoco se apague la pantalla ni se bloquee
struct Despierto {
    QDBusUnixFileDescriptor f = noDormir();
    uint n = 0;
    Despierto()
    {
        const QDBusReply<uint> r = pantalla().call("Inhibit", "Pontella", Destino::tr("Se están prestando los monitores"));
        if (r.isValid()) n = r.value();
    }
    ~Despierto() { if (n) pantalla().call(QDBus::NoBlock, "UnInhibit", n); }
    static std::shared_ptr<void> mantener() { return std::make_shared<Despierto>(); }
    static QDBusInterface &pantalla() { static QDBusInterface i("org.freedesktop.ScreenSaver", "/org/freedesktop/ScreenSaver", "org.freedesktop.ScreenSaver"); return i; }
};
