#pragma once
// Lo que se comparte mientras dos equipos están conectados. Vive entre Red::abierta y Red::cerrada.
#include "aparatos.h"
#include "captura.h"
#include "destino.h"
#include "portapapeles.h"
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
        // Lo que falte, no se comparte
        std::function<std::unique_ptr<Altavoces>()> altavoces;
        std::function<std::unique_ptr<Microfono>()> microfono;
        std::function<std::unique_ptr<Camara>()> camara;
        std::function<std::unique_ptr<SonidoVirtual>()> sonidoVirtual;
        std::function<std::unique_ptr<CamaraVirtual>()> camaraVirtual;
        bool portapapeles = false;
        bool wifiRapido = false; // quitar el ahorro del wifi mientras dure
        bool oculta = false; // las ventanas, fuera de la vista
    };
    Sesion(Red *red, const Piezas &p, QObject *padre = nullptr);
    ~Sesion() override;
    Papel papel() const { return m_papel; }
    int cuantos() const { return int(m_papel == Papel::Prestar ? m_pantallas.size() : m_mons.size()); }
    Modo modo() const { return m_modo; }
    bool alla() const { return m_alla; } // el teclado y el ratón de quien presta están en el otro
    void cambiar(bool alla) { if (m_captura) m_captura->cambiar(alla); }
    bool camaraEncendida() const { return m_camOn; }
    bool microAbierto() const { return m_micOn; }
    QList<Pantalla *> pantallas() const { return m_pantallas; }
Q_SIGNALS:
    void cambia();
    void fallo(const QString &porque); // ya ha pedido cerrar la conexión
private:
    void prestar();
    void ensenar(const QList<Monitor> &suyos);
    void movido(int x, int y);
    void usar(const QList<Monitor> &l);
    void datos(char t, const QByteArray &d);
    void abrirCanales();
    void abrirCanal(const QString &tipo, int n);
    void tomarVideo(Canal *c);
    void tomarSonido(Canal *c);
    void tomarCamara(Canal *c);
    void tomarCopias(Canal *c);
    static void wifi(bool rapido);
    void tomar(Canal *c);
    void fallar(const QString &porque);
    Red *m_red;
    QPointer<Enlace> m_enlace;
    Piezas m_piezas;
    Papel m_papel;
    Modo m_modo;
    double m_restoX = 0, m_restoY = 0;
    QList<Monitor> m_mons;
    std::unique_ptr<Captura> m_captura;
    std::unique_ptr<Destino> m_destino;
    QList<Pantalla *> m_pantallas;
    QPointer<Canal> m_video[Monitor::Max], m_son, m_cam, m_copias;
    std::unique_ptr<Altavoces> m_altavoces;
    std::unique_ptr<Microfono> m_microfono;
    std::unique_ptr<Camara> m_camara;
    std::unique_ptr<SonidoVirtual> m_sonidoVirtual;
    std::unique_ptr<CamaraVirtual> m_camaraVirtual;
    std::unique_ptr<Portapapeles> m_portapapeles;
    std::shared_ptr<void> m_despierto; // en Linux, mientras exista no se apaga la pantalla
    bool m_pausa[Monitor::Max] = {};
    bool m_alla = false, m_fin = false, m_camOn = false, m_micOn = false, m_camSalta = false;
};
