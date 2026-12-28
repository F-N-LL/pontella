#pragma once
// Lo común de los escritorios de Linux
#include "destino.h"
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusReply>
#include <QDBusUnixFileDescriptor>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

#ifdef PUENTE_KDE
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
    const QDBusReply<QDBusUnixFileDescriptor> r = lg.call("Inhibit", "sleep:idle", "Puente", Destino::tr("Se están usando los monitores de otro equipo"), "block");
    return r.isValid() ? r.value() : QDBusUnixFileDescriptor();
}

// Quien presta: que tampoco se apague la pantalla ni se bloquee
struct Despierto {
    QDBusUnixFileDescriptor f = noDormir();
    uint n = 0;
    Despierto()
    {
        const QDBusReply<uint> r = pantalla().call("Inhibit", "Puente", Destino::tr("Se están prestando los monitores"));
        if (r.isValid()) n = r.value();
    }
    ~Despierto() { if (n) pantalla().call(QDBus::NoBlock, "UnInhibit", n); }
    static std::shared_ptr<void> mantener() { return std::make_shared<Despierto>(); }
    static QDBusInterface &pantalla() { static QDBusInterface i("org.freedesktop.ScreenSaver", "/org/freedesktop/ScreenSaver", "org.freedesktop.ScreenSaver"); return i; }
};

// Dónde puso el usuario cada pantalla, para cada juego de monitores del otro equipo
class Sitios
{
public:
    explicit Sitios(const QString &carpeta) : m_f(carpeta + "/sitio.json") {}
    static QString firma(const QList<Monitor> &l) { QString f; for (const auto &m : l) f += QStringLiteral("%1x%2,%3,%4;").arg(m.w).arg(m.h).arg(m.x).arg(m.y); return f; }
    QJsonObject de(const QString &firma) const { return todos()[firma].toObject(); }
    void guardar(const QString &firma, const QJsonObject &o) const
    {
        auto t = todos();
        t[firma] = o;
        QSaveFile w(m_f);
        if (w.open(QIODevice::WriteOnly)) { w.write(QJsonDocument(t).toJson()); w.commit(); }
    }
private:
    QJsonObject todos() const { QFile f(m_f); return f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object() : QJsonObject(); }
    const QString m_f;
};
