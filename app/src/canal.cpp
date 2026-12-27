#include "canal.h"
#include "enlace.h"
#include "mensajes.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <QSslConfiguration>

static constexpr quint32 Tope = 8 << 20;

Canal::Canal(QSslSocket *s, const QString &tipo, int n, QObject *padre) : QObject(padre), m_s(s), m_listo(true), m_tipo(tipo), m_n(n)
{
    s->setParent(this);
    preparar();
}

Canal::Canal(Identidad *yo, const QString &direccion, quint16 puerto, const QByteArray &esperado, const QString &tipo, int n, QObject *padre)
    : QObject(padre), m_s(new QSslSocket(this)), m_listo(false), m_esperado(esperado), m_tipo(tipo), m_direccion(direccion), m_n(n), m_puerto(puerto)
{
    m_saludo = QJsonDocument(QJsonObject{{"version", Enlace::Version}, {"quiere", "canal"}, {"tipo", tipo}, {"n", n}}).toJson(QJsonDocument::Compact);
    m_s->setSslConfiguration(Enlace::cifrado(*yo));
    preparar();
    connect(m_s, &QSslSocket::encrypted, this, [this] {
        const auto c = m_s->peerCertificate();
        if (c.isNull() || c.digest(QCryptographicHash::Sha256) != m_esperado) { cerrar(); return; }
        m_s->setSocketOption(QAbstractSocket::LowDelayOption, 1);
        mensajes::enviar(m_s, 'H', m_saludo);
    });
}

Canal::~Canal() { if (m_s) mensajes::soltar(m_s, this); }

void Canal::preparar()
{
    connect(m_s, &QSslSocket::readyRead, this, &Canal::leer);
    connect(m_s, &QSslSocket::disconnected, this, &Canal::cerrar);
    connect(m_s, &QSslSocket::errorOccurred, this, [this] { if (!m_listo) cerrar(); });
    m_plazo.setSingleShot(true);
    connect(&m_plazo, &QTimer::timeout, this, &Canal::cerrar);
}

void Canal::empezar()
{
    if (!m_s) return;
    if (m_listo) { mensajes::enviar(m_s, 'R'); leer(); return; }
    m_plazo.start(6000);
    m_s->connectToHostEncrypted(m_direccion, m_puerto);
}

void Canal::enviar(char t, const QByteArray &d) { if (m_s && m_listo) mensajes::enviar(m_s, t, d); }

void Canal::leer()
{
    char t;
    QByteArray d;
    while (m_s) {
        const auto h = mensajes::leer(m_s, m_listo ? Tope : 1024, &t, &d);
        if (h == mensajes::Hay::Nada) return;
        if (h == mensajes::Hay::Enorme) { cerrar(); return; }
        if (m_listo) { Q_EMIT mensaje(t, d); continue; }
        if (t != 'R') { cerrar(); return; }
        m_listo = true;
        m_plazo.stop();
        Q_EMIT listo();
    }
}

void Canal::cerrar()
{
    if (!m_s) return;
    m_plazo.stop();
    auto *s = m_s.data();
    m_s = nullptr;
    mensajes::soltar(s, this);
    Q_EMIT cerrado();
}
