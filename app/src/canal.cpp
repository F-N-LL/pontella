#include "canal.h"
#include "enlace.h"
#include "mensajes.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <QSslConfiguration>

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
    connect(m_s, &QSslSocket::encryptedBytesWritten, this, &Canal::seguir, Qt::QueuedConnection);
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

void Canal::enviar(char t, const QByteArray &d)
{
    if (!m_s || !m_listo) return;
    if (m_cola.isEmpty() && d.size() < (1 << 20)) { mensajes::enviar(m_s, t, d); return; }
    if (m_cola.size() - m_ido > 256 * 1024 * 1024) { cerrar(); return; } // not reading
    char c[5] = {t};
    qToLittleEndian(quint32(d.size()), c + 1);
    m_cola.append(c, 5).append(d);
    seguir();
}

void Canal::seguir()
{
    if (!m_s || m_cola.isEmpty() || m_s->bytesToWrite() + m_s->encryptedBytesToWrite() > 512 * 1024) return;
    const auto n = std::min<qsizetype>(256 * 1024, m_cola.size() - m_ido);
    m_s->write(m_cola.constData() + m_ido, n);
    m_ido += n;
    if (m_ido == m_cola.size()) { m_cola = {}; m_ido = 0; }
    m_s->flush();
}

void Canal::leer()
{
    char t;
    QByteArray d;
    while (m_s) {
        const auto h = mensajes::leer(m_s, tope(), &t, &d);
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
