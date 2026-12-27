#pragma once
// Encuentra otros equipos en la red local y lleva la conexión con uno de ellos.
#include "enlace.h"
#include <QHash>
#include <QSslServer>
#include <QUdpSocket>

struct Visto { // anunciado por la red: sin comprobar, solo sirve para saber a dónde llamar
    QString id, nombre, sistema, direccion;
    quint16 puerto = 0;
    qint64 hora = 0;
};

class Red : public QObject
{
    Q_OBJECT
public:
    static constexpr quint16 Puerto = 47810;
    explicit Red(Identidad *yo, QObject *padre = nullptr);
    ~Red() override;
    bool escuchar(quint16 puerto = Puerto, bool soloAqui = false); // soloAqui: pruebas, sin salir del equipo
    quint16 puerto() const { return m_server.serverPort(); }
    void anunciarse(bool si);
    QList<Visto> vistos() const { return m_vistos.values(); }
    const Visto *visto(const QByteArray &huella) const;
    static QString idDe(const QByteArray &huella) { return QString::fromLatin1(huella.left(8).toHex()); }

    void emparejar(const QString &direccion, quint16 puerto);
    void conectar(const QByteArray &huella, Papel papel);
    void terminar();
    Enlace *enlace() const { return m_enlace; }

Q_SIGNALS:
    void cambianVistos();
    void codigo(const QString &n);
    void emparejado(const QString &nombre);
    void peticion();
    void abierta();
    void retardo(double ms);
    void cerrada(Enlace::Fin f);

private:
    void llega();
    void adoptar(Enlace *e);
    void llamar(Enlace *e);
    void anunciar();
    void oir();
    void anotar(const QByteArray &d, const QHostAddress &de);

    Identidad *m_yo;
    QSslServer m_server;
    QUdpSocket m_udp;
    QTimer m_anuncio;
    QHash<QString, Visto> m_vistos;
    QPointer<Enlace> m_enlace;
    int m_porSaludar = 0;
    friend class Pruebas;
};
