#pragma once
// What the LENDING computer does: grabs its keyboard and mouse while working on the other one.
// One implementation per system: captura_win.cpp and captura_linux.cpp.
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
    static bool avisaDosCtrl(); // can both Ctrl keys also switch over, or only switch back?
    static std::unique_ptr<Captura> crear();
    static QList<Monitor> monitores();
    virtual bool empezar(const Monitor &principal) = 0;
    virtual void terminar() = 0;
    virtual void cambiar(bool alla) = 0; // to the other peer, or back
    virtual void esconderFlecha() {}
    virtual void ventanas(const QList<QWindow *> &) {}      // the windows covering the monitors
    virtual SistemaCopias *copias() { return nullptr; }     // if the clipboard runs on its own; valid until terminar()
Q_SIGNALS:
    void mover(int dx, int dy);
    void boton(quint16 evdev, bool si);
    void rueda(int v, int h);
    void tecla(quint16 evdev, bool si);
    void cambia(bool alla);
};

// For tests: switches peer, touches nothing
class CapturaNula : public Captura
{
public:
    bool empezar(const Monitor &) override { return true; }
    void terminar() override {}
    void cambiar(bool alla) override { if (std::exchange(m_alla, alla) != alla) Q_EMIT cambia(alla); }
private:
    bool m_alla = false;
};
