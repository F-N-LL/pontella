#pragma once
// Lo que hace el equipo que PRESTA: quedarse con su teclado y su ratón mientras se trabaja en el otro.
// Una versión por sistema: captura_win.cpp y captura_linux.cpp.
#include "monitor.h"
#include <QObject>
#include <memory>
#include <utility>
class QWindow;
class SistemaCopias;

class Captura : public QObject
{
    Q_OBJECT
public:
    using QObject::QObject;
    static bool hay();
    static bool avisaDosCtrl(); // ¿los dos Ctrl sirven también para ir, o solo para volver?
    static std::unique_ptr<Captura> crear();
    static QList<Monitor> monitores();
    virtual bool empezar(const Monitor &principal) = 0;
    virtual void terminar() = 0;
    virtual void cambiar(bool alla) = 0; // al otro equipo, o de vuelta
    virtual void esconderFlecha() {}
    virtual void ventanas(const QList<QWindow *> &) {}      // las que tapan los monitores
    virtual SistemaCopias *copias() { return nullptr; }     // si el portapapeles va por su cuenta; vale hasta terminar()
Q_SIGNALS:
    void mover(int dx, int dy);
    void boton(quint16 evdev, bool si);
    void rueda(int v, int h);
    void tecla(quint16 evdev, bool si);
    void cambia(bool alla);
};

// Para las pruebas: cambia de equipo, pero no toca nada
class CapturaNula : public Captura
{
public:
    bool empezar(const Monitor &) override { return true; }
    void terminar() override {}
    void cambiar(bool alla) override { if (std::exchange(m_alla, alla) != alla) Q_EMIT cambia(alla); }
private:
    bool m_alla = false;
};
