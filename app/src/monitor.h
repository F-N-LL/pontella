#pragma once
#include <QJsonArray>
#include <QJsonObject>
#include <QList>

// En píxeles de verdad, con el principal en 0,0 y el primero de la lista
struct Monitor {
    int x = 0, y = 0, w = 0, h = 0;
    QString nombre = {}; // cómo lo llama este equipo; no se manda
    bool operator==(const Monitor &) const = default;
    static constexpr int Max = 4;
    static QJsonArray aJson(const QList<Monitor> &l)
    {
        QJsonArray a;
        for (const auto &m : l) a << QJsonObject{{"x", m.x}, {"y", m.y}, {"w", m.w}, {"h", m.h}};
        return a;
    }
    // Vienen del otro equipo: lista vacía si no tienen sentido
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
};
