#pragma once
// Separate connection for a single stream (e.g. one monitor's video), so it doesn't stall the others.
// Always opened by the caller: this way the firewall only needs to allow incoming connections on one side.
#include "identity.h"
#include <QPointer>
#include <QSslSocket>
#include <QTimer>

class Channel : public QObject
{
    Q_OBJECT
public:
    // Incoming: already verified by Network
    Channel(QSslSocket *s, const QString &type, int n, QObject *parent);
    // Outgoing
    Channel(Identity *self, const QString &address, quint16 port, const QByteArray &expected, const QString &type, int n, QObject *parent);
    ~Channel() override;
    QString type() const { return m_type; }
    int number() const { return m_n; }
    void send(char t, const QByteArray &d = {});
    qint64 pending() const { return m_sock ? m_sock->bytesToWrite() + m_sock->encryptedBytesToWrite() + m_queue.size() : 0; }
    void start(); // after connecting signals
Q_SIGNALS:
    void ready();
    void message(char t, const QByteArray &d);
    void closed();
private:
    void setup();
    void onReadyRead();
    void close();
    void flushQueue();
    QByteArray m_queue; // large payloads (a copied file) are sent in chunks so encryption doesn't stall the mouse
    qsizetype m_sent = 0;
    // Channel name "portapapeles" kept for network protocol compatibility
    quint32 maxMessage() const { return !m_ready ? 1024u : m_type == "portapapeles" ? 110u << 20 : 8u << 20; }
    QPointer<QSslSocket> m_sock;
    bool m_ready;
    QByteArray m_expected, m_greeting;
    QString m_type, m_address;
    int m_n;
    quint16 m_port = 0;
    QTimer m_timeout;
    friend class Tests;
};
