#pragma once
// Finds other computers on the local network and manages the connection to one of them.
#include "channel.h"
#include "link.h"
#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QHash>
#include <QSslServer>
#include <QUdpSocket>

struct Discovered { // announced on the network: unverified, only tells us where to connect
    QString id, name, system, address;
    quint16 port = 0;
    qint64 seenAt = 0;
};

// Anything outside the local network is dropped before speaking
class Server : public QSslServer
{
protected:
    void incomingConnection(qintptr s) override;
};

class Network : public QObject
{
    Q_OBJECT
public:
    static constexpr quint16 Port = 47810;
    explicit Network(Identity *self, QObject *parent = nullptr);
    ~Network() override;
    bool listen(quint16 port = Port, bool loopbackOnly = false); // loopbackOnly: tests, loopback only
    quint16 port() const { return m_server.serverPort(); }
    void announce(bool on);
    QList<Discovered> discovered() const { return m_discovered.values(); }
    const Discovered *findDiscovered(const QByteArray &fingerprint) const;
    static bool isLocal(const QHostAddress &a); // from a private network or one of this computer's own
    static QString idOf(const QByteArray &fingerprint) { return QString::fromLatin1(fingerprint.left(8).toHex()); }

    void pair(const QString &address, quint16 port);
    void connectTo(const QByteArray &fingerprint, Role role, Mode mode = Mode::Extend);
    void closeLink();
    Link *link() const { return m_link; }
    bool lastOutgoing() const { return m_outgoing; }
    Channel *openChannel(const QString &type, int n); // with an open session initiated by this computer
    void setCapabilities(bool canLend, bool canUse) { m_canLend = canLend; m_canUse = canUse; }
    void setBusy(bool on) { m_busy = on; } // no incoming connections while updating
    bool canDo(Role r) const { return r == Role::Lend ? m_canLend : m_canUse; }

Q_SIGNALS:
    void discoveredChanged();
    void code(const QString &n);
    void paired(const QString &name);
    void requested();
    void opened();
    void latency(double ms);
    void closed(Link::CloseReason r);
    void channel(Channel *c); // incoming, from the peer we have a session with

private:
    void onIncoming();
    void adopt(Link *l);
    void dial(Link *l);
    void broadcast();
    void onUdpRead();
    bool record(const QByteArray &d, const QHostAddress &from); // true if we should reply to it
    QByteArray beacon(bool reply) const;

    Identity *m_self;
    Server m_server;
    QUdpSocket m_udp;
    QTimer m_announce;
    QHash<QString, Discovered> m_discovered;
    QPointer<Link> m_link;
    int m_pendingHellos = 0;
    bool m_canLend = true, m_canUse = true, m_outgoing = false, m_busy = false;
    // An unintentionally dropped session resumes without asking again for one minute
    QByteArray m_droppedPeer;
    Role m_droppedRole = Role::Use;
    QElapsedTimer m_droppedAt;
    // Anyone on the network can request pairing: each failed attempt increases the backoff before bothering again
    int m_failedPairs = 0;
    QDeadlineTimer m_pairBackoff;
    friend class Tests;
};
