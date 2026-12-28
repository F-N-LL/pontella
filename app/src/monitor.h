#pragma once
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QRect>
#include <algorithm>

// Qué se ve en los monitores prestados. Mixto: el principal repite la pantalla del otro equipo y los demás la amplían
enum class Modo { Extender, Replicar, Mixto };

// En píxeles de verdad, con el principal en 0,0 y el primero de la lista.
// En la lista que recibe Destino, con nombre es uno que este equipo ya tiene y hay que replicar; sin nombre, uno que hay que crear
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
    static QString aTexto(Modo m) { return m == Modo::Replicar ? "replicar" : m == Modo::Mixto ? "mixto" : "extender"; }
    static Modo aModo(const QString &t) { return t == "replicar" ? Modo::Replicar : t == "mixto" ? Modo::Mixto : Modo::Extender; }
    // Dónde queda una imagen dentro de un monitor sin deformarla. Si casi coincide, entero: con escalas raras baila algún píxel
    static QRect encaje(QSize imagen, QSize sitio)
    {
        const QSize s = imagen.scaled(sitio, Qt::KeepAspectRatio);
        if (imagen.isEmpty() || s.isEmpty() || (sitio.width() - s.width() <= sitio.width() / 100 && sitio.height() - s.height() <= sitio.height() / 100)) return {QPoint(), sitio};
        return {QPoint((sitio.width() - s.width()) / 2, (sitio.height() - s.height()) / 2), s};
    }
    // Si «m» está junto a un monitor de tamaño «de», dónde va para quedar igual junto a «a»
    static QPoint junto(const Monitor &m, QSize de, const QRect &a)
    {
        int x = m.x >= de.width() ? a.width() + m.x - de.width() : m.x, y = m.y >= de.height() ? a.height() + m.y - de.height() : m.y;
        // Que se siga tocando con él, o el puntero no podría pasar
        if (m.x >= de.width() || m.x + m.w <= 0) y = std::clamp(y, std::min(100 - m.h, a.height() - 100), std::max(100 - m.h, a.height() - 100));
        else x = std::clamp(x, std::min(100 - m.w, a.width() - 100), std::max(100 - m.w, a.width() - 100));
        return a.topLeft() + QPoint(x, y);
    }
};
