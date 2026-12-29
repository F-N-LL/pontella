#pragma once
// Control connection with another peer. See ../PROTOCOLO.md
#include "identidad.h"
#include "monitor.h"
#include <QElapsedTimer>
#include <QPointer>
#include <QSslSocket>
#include <QTimer>

class Enlace : public QObject
{
    Q_OBJECT
public:
    static constexpr int Version = 2;
    enum class Fin { Usuario, Rechazado, Ocupado, NoEmparejado, OtroEquipo, YoMismo, Version, Caducado, Cortado, Protocolo, NoPuede };
    Q_ENUM(Fin)
    enum class Fase { Abriendo, Saludo, Numeros, Codigo, Peticion, Abierta, Cerrada };
    Q_ENUM(Fase)

    // Incoming: the peer connected and TLS is already active
    Enlace(Identidad *yo, QSslSocket *s, quint16 miPuerto, QObject *padre);
    // Outgoing. Without fingerprint when pairing; with the expected peer's for a session.
    Enlace(Identidad *yo, const QString &direccion, quint16 puerto, const QByteArray &esperado, Papel papel, Modo modo, quint16 miPuerto, QObject *padre);

    void empezar();
    void codigoIgual();          // user confirms both computers show the same code
    void responder(bool si);     // to a session request
    void sinPreguntar() { m_sinPreguntar = true; } // returning after a drop
    void terminar(Fin f = Fin::Usuario);
    void mandar(char t, const QByteArray &d) { if (m_fase == Fase::Abierta) enviar(t, d); } // lowercase: session messages
    QSslSocket *ceder(); // this connection becomes a channel
    Fase fase() const { return m_fase; }
    bool entrante() const { return m_entrante; }
    bool sesion() const { return m_sesion; }
    bool confirmado() const { return m_yoSi; } // local user already approved the code
    bool abiertaAlgunaVez() const { return m_oido.isValid(); }
    Papel papel() const { return m_papel; }
    Modo modo() const { return m_modo; } // chosen by the caller
    const Equipo &otro() const { return m_otro; }
    static QSslConfiguration cifrado(const Identidad &yo);

Q_SIGNALS:
    void presentado();             // stated what it wants; until then it takes no slot
    void codigo(const QString &n); // six digits
    void emparejado();
    void peticion();
    void abierta();
    void retardo(double ms);
    void datos(char t, const QByteArray &d);
    void pideCanal(const QString &tipo, int n);
    void cerrada(Enlace::Fin f);

private:
    void preparar();
    void cifrada();
    void leer();
    void mensaje(char t, const QByteArray &d);
    void saludo(const QJsonObject &o);
    void saludar();
    void enviar(char t, const QByteArray &d = {});
    void calcular(const QByteArray &suyo);
    void quizaEmparejado();
    void abrir();
    void cerrar(Fin f);
    void soltar();

    Identidad *m_yo;
    QPointer<QSslSocket> m_s;
    bool m_entrante, m_sesion = false, m_yoSi = false, m_elSi = false, m_sinPreguntar = false;
    Fase m_fase = Fase::Abriendo;
    Papel m_papel = Papel::Usar;
    Modo m_modo = Modo::Extender;
    Equipo m_otro;
    QByteArray m_esperado, m_numero, m_compromiso;
    QString m_direccion;
    quint16 m_puerto = 0, m_miPuerto;
    friend class Pruebas;
    QTimer m_plazo, m_pulso;
    QElapsedTimer m_reloj, m_oido;
};
