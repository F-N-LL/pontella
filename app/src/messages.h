#pragma once
// Wire format for all messages: 1-byte type, 4-byte length (little endian), then payload
#include <QSslSocket>
#include <QTimer>
#include <QtEndian>
#include <optional>
#include <utility>

namespace messages {
inline void send(QSslSocket *s, char t, const QByteArray &d = {})
{
    char h[5] = {t};
    qToLittleEndian(quint32(d.size()), h + 1);
    s->write(h, 5);
    s->write(d);
    s->flush();
}
enum class ReadStatus { None, Ready, TooLarge };
inline ReadStatus read(QSslSocket *s, quint32 limit, char *t, QByteArray *d)
{
    if (s->bytesAvailable() < 5) return ReadStatus::None;
    const QByteArray h = s->peek(5);
    const quint32 n = qFromLittleEndian<quint32>(h.constData() + 1);
    if (n > limit) return ReadStatus::TooLarge;
    if (s->bytesAvailable() < qint64(5 + n)) return ReadStatus::None;
    s->read(5);
    *t = h[0];
    *d = s->read(n);
    return ReadStatus::Ready;
}
// Close gracefully: the last bytes sent still make it out even if the owner is destroyed right away
inline void detach(QSslSocket *s, QObject *owner)
{
    s->disconnect(owner);
    s->setParent(nullptr);
    QObject::connect(s, &QSslSocket::disconnected, s, &QObject::deleteLater);
    QTimer::singleShot(2000, s, [s] { s->abort(); s->deleteLater(); });
    s->disconnectFromHost();
}
}
