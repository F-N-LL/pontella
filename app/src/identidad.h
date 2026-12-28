#pragma once
// Quién es este equipo (un certificado propio, creado la primera vez) y con cuáles está emparejado.
#include "monitor.h"
#include <QList>
#include <QObject>
#include <QSslCertificate>
#include <QSslKey>

struct Equipo {
    QByteArray huella; // SHA-256 de su certificado: es lo que lo identifica, no el nombre
    QString nombre, sistema, direccion;
    quint16 puerto = 0;
    bool automatico = false; // puede conectarse sin preguntar
    Modo modo = Modo::Extender; // lo último que se eligió al llamarlo
    QString papel = {}; // y qué hacía este equipo: prestar, usar; vacío, aún no se ha elegido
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
    QString camara() const { return m_camara; } // la elegida para prestar; vacío, la primera
    void elegirCamara(const QString &id);
    QString nombre() const { return m_nombre; }
    static QString sistema(); // windows, linux
    static QString limpio(const QString &nombre); // nombre ajeno, apto para enseñarlo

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
    QString m_carpeta, m_nombre, m_camara;
    QSslCertificate m_cert;
    QSslKey m_clave;
    QByteArray m_huella;
    QList<Equipo> m_equipos;
    friend class Pruebas;
};
