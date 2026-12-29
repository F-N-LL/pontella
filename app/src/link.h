#pragma once
// Control connection with another peer. See ../../docs/protocol.md
#include "identity.h"
#include "monitor.h"
#include <QElapsedTimer>
#include <QPointer>
#include <QSslSocket>
#include <QTimer>

class Link : public QObject
{
    Q_OBJECT
public:
    static constexpr int Version = 2;
    enum class CloseReason { User, Rejected, Busy, Unpaired, WrongPeer, Self, Version, TimedOut, Dropped, Protocol, Unsupported };
    Q_ENUM(CloseReason)
    enum class Phase { Opening, Greeting, Nonces, Code, Request, Open, Closed };
    Q_ENUM(Phase)

    // Incoming: the peer connected and TLS is already active
    Link(Identity *self, QSslSocket *s, quint16 localPort, QObject *parent);
    // Outgoing. Without fingerprint when pairing; with the expected peer's for a session.
    Link(Identity *self, const QString &address, quint16 port, const QByteArray &expected, Role role, Mode mode, quint16 localPort, QObject *parent);

    void start();
    void confirmCode();          // user confirms both computers show the same code
    void reply(bool accept);     // to a session request
    void skipPrompt() { m_skipPrompt = true; } // returning after a drop
    void close(CloseReason r = CloseReason::User);
    void sendSession(char t, const QByteArray &d) { if (m_phase == Phase::Open) send(t, d); } // lowercase: session messages
    QSslSocket *releaseSocket(); // this connection becomes a channel
    Phase phase() const { return m_phase; }
    bool incoming() const { return m_incoming; }
    bool isSession() const { return m_session; }
    bool confirmed() const { return m_localOk; } // local user already approved the code
    bool wasEverOpen() const { return m_heard.isValid(); }
    Role role() const { return m_role; }
    Mode mode() const { return m_mode; } // chosen by the caller
    const Peer &peer() const { return m_peer; }
    static QSslConfiguration tlsConfig(const Identity &self);

Q_SIGNALS:
    void introduced();           // stated what it wants; until then it takes no slot
    void code(const QString &n); // six digits
    void paired();
    void requested();
    void opened();
    void latency(double ms);
    void data(char t, const QByteArray &d);
    void channelRequested(const QString &type, int n);
    void closed(Link::CloseReason r);

private:
    void setup();
    void onEncrypted();
    void onReadyRead();
    void onMessage(char t, const QByteArray &d);
    void onGreeting(const QJsonObject &o);
    void sendGreeting();
    void send(char t, const QByteArray &d = {});
    void computeCode(const QByteArray &remoteNonce);
    void maybePaired();
    void open();
    void finish(CloseReason r);
    void dropSocket();

    Identity *m_self;
    QPointer<QSslSocket> m_sock;
    bool m_incoming, m_session = false, m_localOk = false, m_remoteOk = false, m_skipPrompt = false;
    Phase m_phase = Phase::Opening;
    Role m_role = Role::Use;
    Mode m_mode = Mode::Extend;
    Peer m_peer;
    QByteArray m_expected, m_nonce, m_commitment;
    QString m_address;
    quint16 m_port = 0, m_localPort;
    friend class Tests;
    QTimer m_timeout, m_heartbeat;
    QElapsedTimer m_pingClock, m_heard;
};
