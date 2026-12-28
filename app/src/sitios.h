#pragma once
#include "monitor.h"
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

// Dónde puso el usuario cada pantalla, para cada juego de monitores del otro equipo
class Sitios
{
public:
    explicit Sitios(const QString &carpeta) : m_f(carpeta + "/sitio.json") {}
    static QString firma(const QList<Monitor> &l) { QString f; for (const auto &m : l) f += (m.nombre.isEmpty() ? "" : "=") + QStringLiteral("%1x%2,%3,%4;").arg(m.w).arg(m.h).arg(m.x).arg(m.y); return f; }
    QJsonObject de(const QString &firma) const { return todos()[firma].toObject(); }
    void guardar(const QString &firma, const QJsonObject &o) const
    {
        auto t = todos();
        t[firma] = o;
        QSaveFile w(m_f);
        if (w.open(QIODevice::WriteOnly)) { w.write(QJsonDocument(t).toJson()); w.commit(); }
    }
    // Dónde van los monitores nuevos la primera vez cuando el primero de la lista es una réplica, que está en «a». «propios»: todos los de este equipo
    static QList<QPoint> alLado(const QList<Monitor> &l, const QRect &a, const QList<QRect> &propios)
    {
        QList<QPoint> p;
        QRect todo, nuevos;
        bool pisa = false;
        for (const auto &r : propios) todo |= r;
        for (const auto &m : l) {
            if (!m.nombre.isEmpty()) continue;
            const QRect r(Monitor::junto(m, {l[0].w, l[0].h}, a), QSize(m.w, m.h));
            p << r.topLeft();
            nuevos |= r;
            for (const auto &q : propios) pisa = pisa || q.intersects(r);
        }
        if (pisa) for (auto &q : p) q += QPoint(todo.right() + 1 - nuevos.left(), a.top() - nuevos.top()); // ese sitio ya está cogido
        return p;
    }
private:
    QJsonObject todos() const { QFile f(m_f); return f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object() : QJsonObject(); }
    const QString m_f;
};

// Cuando hay monitores de este equipo que no se ven en el otro, el puntero no puede ir a ellos: se perdería
class Corral
{
public:
    void poner(const QList<QRectF> &l) { m_l = l; if (!l.isEmpty()) m_p = l[0].center(); }
    bool hay() const { return !m_l.isEmpty(); }
    void centro() { if (hay()) m_p = m_l[0].center(); }
    QPointF mover(double dx, double dy, int *cual) { return m_p = dentro(m_l, m_p, m_p + QPointF(dx, dy), cual); }
    // De «p» a «q» sin salirse: si en «q» no hay nada, se queda en el borde del que estaba
    static QPointF dentro(const QList<QRectF> &l, const QPointF &p, const QPointF &q, int *cual)
    {
        const auto en = [&l](const QPointF &a) { for (int i = 0; i < l.size(); ++i) if (const auto &r = l[i]; a.x() >= r.left() && a.x() < r.right() && a.y() >= r.top() && a.y() < r.bottom()) return i; return -1; };
        int i = en(q);
        if (i < 0) i = std::max(0, en(p));
        *cual = i;
        return {std::clamp(q.x(), l[i].left(), l[i].right() - 1), std::clamp(q.y(), l[i].top(), l[i].bottom() - 1)};
    }
private:
    QList<QRectF> m_l;
    QPointF m_p;
};
