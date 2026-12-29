#pragma once
// What the USING computer does: creates virtual displays (or mirrors its own), encodes them and moves its keyboard and mouse.
// One implementation per desktop: destino_kwin.cpp (KDE) and destino_gnome.cpp.
#include "monitor.h"
#include <QObject>
#include <memory>
class SistemaCopias;

class Destino : public QObject
{
    Q_OBJECT
public:
    using QObject::QObject;
    static bool hay();                          // can this computer do it?
    static std::unique_ptr<Destino> crear(const QString &carpeta);
    virtual bool permiso() = 0;                 // the desktop allows it
    // Named ones already exist and are mirrored: they go first. The rest are created
    virtual bool abrir(const QList<Monitor> &l, QString *error) = 0;
    virtual void cerrar() = 0;
    virtual void ver(int n) = 0;                // start fresh with a keyframe
    virtual void parar(int n) = 0;
    virtual void pausar(int n, bool si) = 0;    // the network can't keep up
    virtual void mover(int dx, int dy) = 0;
    virtual void boton(quint16 evdev, bool si) = 0;
    virtual void rueda(int v, int h) = 0;       // 120 per step, as on Windows; up and right are positive
    virtual void tecla(quint16 evdev, bool si) = 0;
    virtual void mando(bool aqui) = 0;          // the peer's keyboard and mouse are here
    virtual SistemaCopias *copias() { return nullptr; } // if the clipboard runs on its own; valid until cerrar()
Q_SIGNALS:
    void paquete(int n, bool completa, const QByteArray &h264);
    void perdido(const QString &porque);
};
