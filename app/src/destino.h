#pragma once
// Lo que hace el equipo que USA los monitores del otro: crear pantallas virtuales (o copiar las suyas), comprimirlas y mover su teclado y ratón.
// Una versión por escritorio: destino_kwin.cpp (KDE) y destino_gnome.cpp.
#include "monitor.h"
#include <QObject>
#include <memory>
class SistemaCopias;

class Destino : public QObject
{
    Q_OBJECT
public:
    using QObject::QObject;
    static bool hay();                          // ¿sabe hacerlo este equipo?
    static std::unique_ptr<Destino> crear(const QString &carpeta);
    virtual bool permiso() = 0;                 // el escritorio le deja
    // Los que llevan nombre ya existen y se replican: van los primeros. Los demás se crean
    virtual bool abrir(const QList<Monitor> &l, QString *error) = 0;
    virtual void cerrar() = 0;
    virtual void ver(int n) = 0;                // empieza de nuevo con una imagen completa
    virtual void parar(int n) = 0;
    virtual void pausar(int n, bool si) = 0;    // la red no da abasto
    virtual void mover(int dx, int dy) = 0;
    virtual void boton(quint16 evdev, bool si) = 0;
    virtual void rueda(int v, int h) = 0;       // 120 por paso, como en Windows; arriba y derecha, positivo
    virtual void tecla(quint16 evdev, bool si) = 0;
    virtual void mando(bool aqui) = 0;          // el teclado y el ratón del otro están aquí
    virtual SistemaCopias *copias() { return nullptr; } // si el portapapeles va por su cuenta; vale hasta cerrar()
Q_SIGNALS:
    void paquete(int n, bool completa, const QByteArray &h264);
    void perdido(const QString &porque);
};
