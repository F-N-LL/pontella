#pragma once
// Forma de todos los mensajes: 1 byte de tipo, 4 de longitud (little endian) y los datos
#include <QSslSocket>
#include <QTimer>
#include <QtEndian>
#include <optional>
#include <utility>

namespace mensajes {
inline void enviar(QSslSocket *s, char t, const QByteArray &d = {})
{
    char c[5] = {t};
    qToLittleEndian(quint32(d.size()), c + 1);
    s->write(c, 5);
    s->write(d);
    s->flush();
}
enum class Hay { Nada, Uno, Enorme };
inline Hay leer(QSslSocket *s, quint32 tope, char *t, QByteArray *d)
{
    if (s->bytesAvailable() < 5) return Hay::Nada;
    const QByteArray c = s->peek(5);
    const quint32 n = qFromLittleEndian<quint32>(c.constData() + 1);
    if (n > tope) return Hay::Enorme;
    if (s->bytesAvailable() < qint64(5 + n)) return Hay::Nada;
    s->read(5);
    *t = c[0];
    *d = s->read(n);
    return Hay::Uno;
}
// Cierra sin prisa: lo último que se ha mandado llega a salir aunque su dueño desaparezca ya
inline void soltar(QSslSocket *s, QObject *dueno)
{
    s->disconnect(dueno);
    s->setParent(nullptr);
    QObject::connect(s, &QSslSocket::disconnected, s, &QObject::deleteLater);
    QTimer::singleShot(2000, s, [s] { s->abort(); s->deleteLater(); });
    s->disconnectFromHost();
}
}
