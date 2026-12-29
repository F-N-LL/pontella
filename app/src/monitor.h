#pragma once
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QRect>
#include <algorithm>

// What appears on lent monitors. Mixto: primary mirrors the peer's screen and the rest extend it
enum class Modo { Extender, Replicar, Mixto };

// In real pixels, with the primary at 0,0 and first in the list.
// In the list passed to Destino, named ones already exist and are mirrored; unnamed ones are created
struct Monitor {
    int x = 0, y = 0, w = 0, h = 0;
    QString nombre = {}; // what this computer calls it; not sent
    bool operator==(const Monitor &) const = default;
    static constexpr int Max = 4;
    static QJsonArray aJson(const QList<Monitor> &l)
    {
        QJsonArray a;
        for (const auto &m : l) a << QJsonObject{{"x", m.x}, {"y", m.y}, {"w", m.w}, {"h", m.h}};
        return a;
    }
    // From the peer: empty list if invalid
    static QList<Monitor> deJson(const QJsonArray &a)
    {
        QList<Monitor> l;
        for (const auto &v : a) {
            const auto o = v.toObject();
            const Monitor m{o["x"].toInt(), o["y"].toInt(), o["w"].toInt(), o["h"].toInt()};
            if (l.size() == Max || m.w < 320 || m.h < 320 || m.w > 8192 || m.h > 8192 || qAbs(m.x) > 32768 || qAbs(m.y) > 32768) return {};
            l << m;
        }
        return l;
    }
    static QString aTexto(Modo m) { return m == Modo::Replicar ? "replicar" : m == Modo::Mixto ? "mixto" : "extender"; }
    static Modo aModo(const QString &t) { return t == "replicar" ? Modo::Replicar : t == "mixto" ? Modo::Mixto : Modo::Extender; }
    // Where an image fits inside a monitor without distortion. If nearly exact, fill it: odd scales can be off by a pixel
    static QRect encaje(QSize imagen, QSize sitio)
    {
        const QSize s = imagen.scaled(sitio, Qt::KeepAspectRatio);
        if (imagen.isEmpty() || s.isEmpty() || (sitio.width() - s.width() <= sitio.width() / 100 && sitio.height() - s.height() <= sitio.height() / 100)) return {QPoint(), sitio};
        return {QPoint((sitio.width() - s.width()) / 2, (sitio.height() - s.height()) / 2), s};
    }
    // If "m" sits next to a monitor of size "de", where to put it to match next to "a"
    static QPoint junto(const Monitor &m, QSize de, const QRect &a)
    {
        int x = m.x >= de.width() ? a.width() + m.x - de.width() : m.x, y = m.y >= de.height() ? a.height() + m.y - de.height() : m.y;
        // Keep them touching, or the pointer couldn't cross
        if (m.x >= de.width() || m.x + m.w <= 0) y = std::clamp(y, std::min(100 - m.h, a.height() - 100), std::max(100 - m.h, a.height() - 100));
        else x = std::clamp(x, std::min(100 - m.w, a.width() - 100), std::max(100 - m.w, a.width() - 100));
        return a.topLeft() + QPoint(x, y);
    }
};
