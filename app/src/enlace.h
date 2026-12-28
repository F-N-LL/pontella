#pragma once
// Conexión de control con otro equipo. Ver ../PROTOCOLO.md
#include "identidad.h"
#include "monitor.h"
#include <QElapsedTimer>
#include <QPointer>
#include <QSslSocket>
#include <QTimer>

enum class Papel { Prestar, Usar }; // lo que hace este equipo: prestar sus monitores y teclado, o usar los del otro
inline Papel contrario(Papel p) { return p == Papel::Prestar ? Papel::Usar : Papel::Prestar; }

class Enlace : public QObject
{
    Q_OBJECT
public:
    static constexpr int Version = 2;
    enum class Fin { Usuario, Rechazado, Ocupado, NoEmparejado, OtroEquipo, YoMismo, Version, Caducado, Cortado, Protocolo, NoPuede };
    Q_ENUM(Fin)
    enum class Fase { Abriendo, Saludo, Numeros, Codigo, Peticion, Abierta, Cerrada };
    Q_ENUM(Fase)

    // Entrante: el otro ha llamado y el cifrado ya está en marcha
    Enlace(Identidad *yo, QSslSocket *s, quint16 miPuerto, QObject *padre);
    // Saliente. Para emparejar, sin huella; para una sesión, con la del equipo esperado.
    Enlace(Identidad *yo, const QString &direccion, quint16 puerto, const QByteArray &esperado, Papel papel, Modo modo, quint16 miPuerto, QObject *padre);

    void empezar();
    void codigoIgual();          // el usuario confirma que los dos equipos enseñan el mismo número
    void responder(bool si);     // a una petición de sesión
    void sinPreguntar() { m_otro.automatico = true; } // vuelve tras un corte
    void terminar(Fin f = Fin::Usuario);
    void mandar(char t, const QByteArray &d) { if (m_fase == Fase::Abierta) enviar(t, d); } // minúsculas: lo de la sesión
    QSslSocket *ceder(); // esta conexión pasa a ser un canal
    Fase fase() const { return m_fase; }
    bool entrante() const { return m_entrante; }
    bool sesion() const { return m_sesion; }
    bool abiertaAlgunaVez() const { return m_oido.isValid(); }
    Papel papel() const { return m_papel; }
    Modo modo() const { return m_modo; } // lo elige quien llama
    const Equipo &otro() const { return m_otro; }
    static QSslConfiguration cifrado(const Identidad &yo);

Q_SIGNALS:
    void presentado();             // ha dicho qué quiere; hasta entonces no ocupa sitio
    void codigo(const QString &n); // seis cifras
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
    bool m_entrante, m_sesion = false, m_yoSi = false, m_elSi = false;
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
