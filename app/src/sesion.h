#pragma once
// What is shared while two computers are connected. Lives between Red::abierta and Red::cerrada.
#include "aparatos.h"
#include "archivos.h"
#include "captura.h"
#include "destino.h"
#include "portapapeles.h"
#include "propio.h"
#include "red.h"
#include <QSet>
#include <QTimer>
#include <functional>
class Pantalla;

class Sesion : public QObject
{
    Q_OBJECT
public:
    // System pieces can be swapped out in tests
    struct Piezas {
        std::function<QList<Monitor>()> monitores = &Captura::monitores;
        std::function<std::unique_ptr<Captura>()> captura = &Captura::crear;
        std::function<std::unique_ptr<Destino>()> destino;
        // Whatever is missing isn't shared
        std::function<std::unique_ptr<Altavoces>()> altavoces;
        std::function<std::unique_ptr<Microfono>()> microfono;
        std::function<std::unique_ptr<Camara>()> camara;
        std::function<std::unique_ptr<SonidoVirtual>()> sonidoVirtual;
        std::function<std::unique_ptr<CamaraVirtual>()> camaraVirtual;
        std::function<std::unique_ptr<ManoPropia>()> manoPropia; // on the using side
        bool portapapeles = false;
        QString recibidos = Archivos::carpeta(); // where incoming files are placed
        std::function<void(const QString &titulo, const QString &texto)> avisar; // a system notification
        bool wifiRapido = false; // disable Wi-Fi power saving while active
        bool oculta = false; // keep windows off-screen
    };
    Sesion(Red *red, const Piezas &p, QObject *padre = nullptr);
    ~Sesion() override;
    Papel papel() const { return m_papel; }
    QByteArray con() const { return m_con; } // peer's fingerprint
    int cuantos() const { return int(m_papel == Papel::Prestar ? m_pantallas.size() : m_mons.size()); }
    Modo modo() const { return m_modo; }
    bool alla() const { return m_alla; } // lender's keyboard and mouse are routed to the peer
    void cambiar(bool alla) { if (m_captura) m_captura->cambiar(alla); }
    // Lender's mouse and keyboard reach the peer if both sides allow it
    void permitir(bool raton, bool teclado);
    bool raton() const { return m_raton; }
    bool teclado() const { return m_teclado; }
    bool ratonAlli() const { return m_alli & 1; } // what the peer allows
    bool tecladoAlli() const { return m_alli & 2; }
    void compartir(bool copias); // clipboard, in both directions
    bool copias() const { return m_compartir; }
    bool copiasAlli() const { return m_compartirAlli; }
    Archivos *archivos() const { return m_archivos.get(); } // null if no clipboard
    bool propio() const { return m_propio.isActive(); }          // using side touched its own input: its owner is in charge
    bool cuidaPropio() const { return bool(m_manoPropia); }
    static constexpr int Espera = 3000;                          // how long until control returns to the peer
    bool camaraEncendida() const { return m_camOn; }
    bool microAbierto() const { return m_micOn; }
    QList<Pantalla *> pantallas() const { return m_pantallas; }
Q_SIGNALS:
    void cambia();
    void fallo(const QString &porque); // already asked to close the connection
private:
    void prestar();
    void ensenar(const QList<Monitor> &suyos);
    void movido(int x, int y);
    void usar(const QList<Monitor> &l);
    void datos(char t, const QByteArray &d);
    bool pasa(char t, quint16 c = 0, bool si = true); // is this allowed through?
    bool dejaRaton() const { return m_raton && !propio(); }
    bool dejaTeclado() const { return m_teclado && !propio(); }
    void reglas(); // changed: release anything held and notify the peer
    void abrirCanales();
    void abrirCanal(const QString &tipo, int n);
    void tomarVideo(Canal *c);
    void tomarSonido(Canal *c);
    void tomarCamara(Canal *c);
    void tomarCopias(Canal *c);
    void tomarArchivos(Canal *c);
    static void wifi(bool rapido);
    void tomar(Canal *c);
    void fallar(const QString &porque);
    Red *m_red;
    QPointer<Enlace> m_enlace;
    Piezas m_piezas;
    Papel m_papel;
    QByteArray m_con;
    Modo m_modo;
    double m_restoX = 0, m_restoY = 0;
    QList<Monitor> m_mons;
    std::unique_ptr<Captura> m_captura;
    std::unique_ptr<Destino> m_destino;
    QList<Pantalla *> m_pantallas;
    QPointer<Canal> m_video[Monitor::Max], m_son, m_cam, m_copias, m_arch;
    std::unique_ptr<Altavoces> m_altavoces;
    std::unique_ptr<Microfono> m_microfono;
    std::unique_ptr<Camara> m_camara;
    std::unique_ptr<SonidoVirtual> m_sonidoVirtual;
    std::unique_ptr<CamaraVirtual> m_camaraVirtual;
    std::unique_ptr<Portapapeles> m_portapapeles;
    std::unique_ptr<Archivos> m_archivos;
    std::shared_ptr<void> m_despierto; // on Linux, keeps the screen awake while alive
    std::unique_ptr<ManoPropia> m_manoPropia;
    QTimer m_propio;
    QSet<quint16> m_teclas, m_botones; // what is held down on the other side
    bool m_raton = true, m_teclado = true, m_compartir = true, m_compartirAlli = true;
    int m_alli = 3;
    bool m_pausa[Monitor::Max] = {};
    bool m_alla = false, m_fin = false, m_camOn = false, m_micOn = false, m_camSalta = false;
    friend class Pruebas;
};
