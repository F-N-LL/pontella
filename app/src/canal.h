#pragma once
// Separate connection for a single stream (e.g. one monitor's video), so it doesn't stall the others.
// Always opened by the caller: this way the firewall only needs to allow incoming connections on one side.
#include "identidad.h"
#include <QPointer>
#include <QSslSocket>
#include <QTimer>

class Canal : public QObject
{
    Q_OBJECT
public:
    // Incoming: already verified by Red
    Canal(QSslSocket *s, const QString &tipo, int n, QObject *padre);
    // Outgoing
    Canal(Identidad *yo, const QString &direccion, quint16 puerto, const QByteArray &esperado, const QString &tipo, int n, QObject *padre);
    ~Canal() override;
    QString tipo() const { return m_tipo; }
    int numero() const { return m_n; }
    void enviar(char t, const QByteArray &d = {});
    qint64 pendiente() const { return m_s ? m_s->bytesToWrite() + m_s->encryptedBytesToWrite() + m_cola.size() : 0; }
    void empezar(); // after connecting signals
Q_SIGNALS:
    void listo();
    void mensaje(char t, const QByteArray &d);
    void cerrado();
private:
    void preparar();
    void leer();
    void cerrar();
    void seguir();
    QByteArray m_cola; // large payloads (a copied file) are sent in chunks so encryption doesn't stall the mouse
    qsizetype m_ido = 0;
    quint32 tope() const { return !m_listo ? 1024u : m_tipo == "portapapeles" ? 110u << 20 : 8u << 20; }
    QPointer<QSslSocket> m_s;
    bool m_listo;
    QByteArray m_esperado, m_saludo;
    QString m_tipo, m_direccion;
    int m_n;
    quint16 m_puerto = 0;
    QTimer m_plazo;
    friend class Pruebas;
};
