#pragma once
// Finds other computers on the local network and manages the connection to one of them.
#include "canal.h"
#include "enlace.h"
#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QHash>
#include <QSslServer>
#include <QUdpSocket>

struct Visto { // announced on the network: unverified, only tells us where to connect
    QString id, nombre, sistema, direccion;
    quint16 puerto = 0;
    qint64 hora = 0;
};

// Anything outside the local network is dropped before speaking
class Servidor : public QSslServer
{
protected:
    void incomingConnection(qintptr s) override;
};

class Red : public QObject
{
    Q_OBJECT
public:
    static constexpr quint16 Puerto = 47810;
    explicit Red(Identidad *yo, QObject *padre = nullptr);
    ~Red() override;
    bool escuchar(quint16 puerto = Puerto, bool soloAqui = false); // soloAqui: tests, loopback only
    quint16 puerto() const { return m_server.serverPort(); }
    void anunciarse(bool si);
    QList<Visto> vistos() const { return m_vistos.values(); }
    const Visto *visto(const QByteArray &huella) const;
    static bool cercana(const QHostAddress &a); // from a private network or one of this computer's own
    static QString idDe(const QByteArray &huella) { return QString::fromLatin1(huella.left(8).toHex()); }

    void emparejar(const QString &direccion, quint16 puerto);
    void conectar(const QByteArray &huella, Papel papel, Modo modo = Modo::Extender);
    void terminar();
    Enlace *enlace() const { return m_enlace; }
    bool ultimaSaliente() const { return m_saliente; }
    Canal *abrirCanal(const QString &tipo, int n); // with an open session initiated by this computer
    void puede(bool prestar, bool usar) { m_presta = prestar; m_usa = usar; }
    void ocupar(bool si) { m_ocupada = si; } // no incoming connections while updating
    bool puede(Papel p) const { return p == Papel::Prestar ? m_presta : m_usa; }

Q_SIGNALS:
    void cambianVistos();
    void codigo(const QString &n);
    void emparejado(const QString &nombre);
    void peticion();
    void abierta();
    void retardo(double ms);
    void cerrada(Enlace::Fin f);
    void canal(Canal *c); // incoming, from the peer we have a session with

private:
    void llega();
    void adoptar(Enlace *e);
    void llamar(Enlace *e);
    void anunciar();
    void oir();
    bool anotar(const QByteArray &d, const QHostAddress &de); // true if we should reply to it
    QByteArray tarjeta(bool respuesta) const;

    Identidad *m_yo;
    Servidor m_server;
    QUdpSocket m_udp;
    QTimer m_anuncio;
    QHash<QString, Visto> m_vistos;
    QPointer<Enlace> m_enlace;
    int m_porSaludar = 0;
    bool m_presta = true, m_usa = true, m_saliente = false, m_ocupada = false;
    // An unintentionally dropped session resumes without asking again for one minute
    QByteArray m_cortada;
    Papel m_papelCortado = Papel::Usar;
    QElapsedTimer m_desdeCorte;
    // Anyone on the network can request pairing: each failed attempt increases the backoff before bothering again
    int m_fallidos = 0;
    QDeadlineTimer m_sinEmparejar;
    friend class Pruebas;
};
