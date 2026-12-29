#pragma once
// Who this computer is (its own certificate, created on first run) and which peers it is paired with.
#include "monitor.h"
#include <QList>
#include <QObject>
#include <QSslCertificate>
#include <QSslKey>
#include <array>

enum class Papel { Prestar, Usar }; // what this computer does: lend its monitors and keyboard, or use the peer's
inline Papel contrario(Papel p) { return p == Papel::Prestar ? Papel::Usar : Papel::Prestar; }
inline QString aTexto(Papel p) { return p == Papel::Prestar ? QStringLiteral("prestar") : QStringLiteral("usar"); }

struct Equipo {
    QByteArray huella; // SHA-256 of its certificate: this is what identifies it, not the name
    QString nombre, sistema, direccion;
    quint16 puerto = 0;
    // Can connect without asking, depending on this computer's role: lending monitors is not giving away control
    std::array<bool, 2> automatico = {};
    Modo modo = Modo::Extender; // last choice made when calling it
    QString papel = {}; // and what this computer did: prestar, usar; empty if not chosen yet
};

class Identidad : public QObject
{
    Q_OBJECT
public:
    explicit Identidad(const QString &carpeta = {}, QObject *padre = nullptr);
    bool preparar(QString *error);
    const QSslCertificate &certificado() const { return m_cert; }
    const QSslKey &clave() const { return m_clave; }
    QByteArray huella() const { return m_huella; }
    QString carpeta() const { return m_carpeta; }
    QString camara() const { return m_camara; } // chosen camera to lend; empty means the first
    void elegirCamara(const QString &id) { m_camara = id; guardarAjustes(); }
    bool actualizar() const { return m_actualizar; } // check for new versions
    void actualizar(bool si) { m_actualizar = si; guardarAjustes(); }
    QString nombre() const { return m_nombre; }
    bool automatico(const QByteArray &huella, Papel p) const { const auto *e = equipo(huella); return e && e->automatico[int(p)]; }
    static QString sistema(); // windows, linux
    static QString limpio(const QString &nombre); // remote name, safe to display

    const QList<Equipo> &equipos() const { return m_equipos; }
    const Equipo *equipo(const QByteArray &huella) const;
    void guardar(const Equipo &e);
    void olvidar(const QByteArray &huella);
Q_SIGNALS:
    void cambia();

private:
    bool crear(QString *error);
    bool escribir(const QString &nombre, const QByteArray &datos) const;
    void guardarLista();
    void guardarAjustes() const;
    QString m_carpeta, m_nombre, m_camara;
    bool m_actualizar = true;
    QSslCertificate m_cert;
    QSslKey m_clave;
    QByteArray m_huella;
    QList<Equipo> m_equipos;
    friend class Pruebas;
};
