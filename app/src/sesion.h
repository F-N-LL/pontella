#pragma once
// Lo que se comparte mientras dos equipos están conectados. Vive entre Red::abierta y Red::cerrada.
#include "captura.h"
#include "destino.h"
#include "red.h"
#include <functional>
class Pantalla;

class Sesion : public QObject
{
    Q_OBJECT
public:
    // Las piezas del sistema se pueden cambiar en las pruebas
    struct Piezas {
        std::function<QList<Monitor>()> monitores = &Captura::monitores;
        std::function<std::unique_ptr<Captura>()> captura = &Captura::crear;
        std::function<std::unique_ptr<Destino>()> destino;
        bool oculta = false; // las ventanas, fuera de la vista
    };
    Sesion(Red *red, const Piezas &p, QObject *padre = nullptr);
    ~Sesion() override;
    Papel papel() const { return m_papel; }
    int cuantos() const { return int(m_mons.size()); }
    bool alla() const { return m_alla; } // el teclado y el ratón de quien presta están en el otro
    void cambiar(bool alla) { if (m_captura) m_captura->cambiar(alla); }
    QList<Pantalla *> pantallas() const { return m_pantallas; }
Q_SIGNALS:
    void cambia();
    void fallo(const QString &porque); // ya ha pedido cerrar la conexión
private:
    void prestar();
    void usar(const QList<Monitor> &l);
    void datos(char t, const QByteArray &d);
    void abrirCanal(int n);
    void tomar(Canal *c);
    void fallar(const QString &porque);
    Red *m_red;
    QPointer<Enlace> m_enlace;
    Piezas m_piezas;
    Papel m_papel;
    QList<Monitor> m_mons;
    std::unique_ptr<Captura> m_captura;
    std::unique_ptr<Destino> m_destino;
    QList<Pantalla *> m_pantallas;
    QPointer<Canal> m_video[Monitor::Max];
    bool m_pausa[Monitor::Max] = {};
    bool m_alla = false, m_fin = false;
};
