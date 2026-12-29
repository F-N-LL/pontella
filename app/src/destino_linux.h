#pragma once
// Common code for Linux desktops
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
std::unique_ptr<SistemaCopias> copiasGnome(); // for the lending side; null if unavailable
QString principalGnome(); // name of its primary monitor

// While the returned object is held, the computer won't suspend
inline QDBusUnixFileDescriptor noDormir()
{
    QDBusInterface lg("org.freedesktop.login1", "/org/freedesktop/login1", "org.freedesktop.login1.Manager", QDBusConnection::systemBus());
    const QDBusReply<QDBusUnixFileDescriptor> r = lg.call("Inhibit", "sleep:idle", "Pontella", Destino::tr("Se están usando los monitores de otro equipo"), "block");
    return r.isValid() ? r.value() : QDBusUnixFileDescriptor();
}

// Lending side: also prevent screen blanking and locking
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
