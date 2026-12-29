#include "mesa.h"
#include <QPainter>
#include <QPainterPath>

static const Colores Oscuro{
    .fondo = 0x111926, .lado = 0x162131, .tarjeta = 0x1B283C, .elevado = 0x23334B, .borde = 0x2B3E59, .bordeFuerte = 0x3E5678, .campo = 0x5B789F,
    .texto = 0xF2F7FC, .suave = 0xA5B7D0,
    .acento = 0x38BDF8, .acentoTexto = 0x38BDF8, .relleno = 0x38BDF8, .encima = 0x08131E, .acentoSuave = 0x122E44, .acentoBorde = 0x257CA8, .pantalla = 0x257CA8,
    .enRed = 0x34D399, .enRedTexto = 0x34D399, .enRedSuave = 0x10322B, .sinRed = 0x8899B0, .sinRedSuave = 0x1E293B,
    .alerta = 0xE11D48, .alertaSuave = 0x381423, .alertaBorde = 0xBE185D, .alertaTexto = 0xFDA4AF, .blanco = 0xFFFFFF,
    .aviso = 0xF59E0B, .avisoTexto = 0xF59E0B, .avisoSuave = 0x332510, .avisoBorde = 0xB45309, .foco = 0x7DD3FC};
// Where accent holds text, or is text, go a shade darker than in highlights for readability (4.5:1)
static const Colores Claro{
    .fondo = 0xF4F7FB, .lado = 0xE9EFF7, .tarjeta = 0xFFFFFF, .elevado = 0xE2E8F0, .borde = 0xCBD5E1, .bordeFuerte = 0x94A3B8, .campo = 0x7C8CA3,
    .texto = 0x0F172A, .suave = 0x475569,
    .acento = 0x0284C7, .acentoTexto = 0x0369A1, .relleno = 0x0277B3, .encima = 0xFFFFFF, .acentoSuave = 0xE0F2FE, .acentoBorde = 0x7DB9DE, .pantalla = 0x0277B3,
    .enRed = 0x059669, .enRedTexto = 0x047857, .enRedSuave = 0xD1FAE5, .sinRed = 0x64748B, .sinRedSuave = 0xE2E8F0,
    .alerta = 0xBE123C, .alertaSuave = 0xFFE4E6, .alertaBorde = 0xBE123C, .alertaTexto = 0x9F1239, .blanco = 0xFFFFFF,
    .aviso = 0xD97706, .avisoTexto = 0x92400E, .avisoSuave = 0xFEF3C7, .avisoBorde = 0xD97706, .foco = 0x0F172A};
static const Colores *ahora = &Oscuro;
const Colores &colores() { return *ahora; }
void ponerColores(bool oscuro) { ahora = oscuro ? &Oscuro : &Claro; }

QFont letra(QFont f, int px, bool fuerte)
{
    f.setPixelSize(px);
    f.setWeight(fuerte ? QFont::Bold : QFont::Normal);
    return f;
}

void Dibujo::paintEvent(QPaintEvent *)
{
    const auto &c = colores();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const auto lapiz = [&p](const QColor &t, qreal g) { p.setPen(QPen(t, g, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin)); };
    // Each in its original drawing coordinates
    const auto escala = [&](qreal w, qreal h) { p.scale(width() / w, height() / h); };
    lapiz(c.*m_tinta, 2);
    switch (m_que) {
    case Equipo:
        escala(60, 60);
        p.setPen(QPen(c.acentoBorde, 2));
        p.setBrush(c.acentoSuave);
        p.drawRoundedRect(QRectF(1, 1, 58, 58), 12, 12);
        p.setBrush(Qt::NoBrush);
        lapiz(c.*m_tinta, 2.5);
        p.drawRoundedRect(QRectF(18.75, 20, 22.5, 16.25), 2.5, 2.5);
        p.drawLine(QPointF(25, 40), QPointF(35, 40));
        p.drawLine(QPointF(30, 36.25), QPointF(30, 40));
        break;
    case Vacio:
        escala(84, 44);
        lapiz(c.*m_tinta, 1.8);
        p.setBrush(c.tarjeta);
        p.drawRoundedRect(QRectF(4, 3, 30, 22), 4, 4);
        p.drawLine(QPointF(13, 30), QPointF(25, 30));
        p.drawLine(QPointF(19, 25), QPointF(19, 30));
        lapiz(c.campo, 1.8);
        p.drawLine(QPointF(59, 38), QPointF(71, 38));
        p.drawLine(QPointF(65, 33), QPointF(65, 38));
        p.setPen(QPen(c.campo, 1.8, Qt::DashLine));
        p.setBrush(c.lado);
        p.drawRoundedRect(QRectF(50, 11, 30, 22), 4, 4);
        break;
    case Triangulo:
        escala(24, 24);
        p.drawPolygon(QPolygonF({{12, 3}, {22, 20}, {2, 20}}));
        p.drawLine(QPointF(12, 10), QPointF(12, 14));
        p.drawLine(QPointF(12, 17), QPointF(12, 17.3));
        break;
    case Camara:
        escala(16, 16);
        lapiz(c.*m_tinta, 1.6);
        p.drawRoundedRect(QRectF(1.5, 4, 9.5, 8), 1.5, 1.5);
        p.drawPolyline(QPolygonF({{11, 6.5}, {14.5, 4.5}, {14.5, 11.5}, {11, 9.5}}));
        break;
    case Micro: {
        escala(16, 16);
        lapiz(c.*m_tinta, 1.6);
        p.drawRoundedRect(QRectF(5.5, 1.5, 5, 8), 2.5, 2.5);
        QPainterPath s({3, 7.5});
        s.cubicTo(3, 10.2, 5.2, 12, 8, 12);
        s.cubicTo(10.8, 12, 13, 10.2, 13, 7.5);
        p.drawPath(s);
        p.drawLine(QPointF(8, 12), QPointF(8, 14.5));
        break;
    }
    case Flecha:
        p.translate(width() / 2., height() / 2.);
        if (m_tumbada) p.rotate(90);
        p.drawLine(QPointF(0, -7), QPointF(0, 7));
        p.drawPolyline(QPolygonF({{-3.5, -3.5}, {0, -7}, {3.5, -3.5}}));
        p.drawPolyline(QPolygonF({{-3.5, 3.5}, {0, 7}, {3.5, 3.5}}));
        break;
    }
}

// --- the desk
void Mesa::poner(bool previa, Papel papel, const QList<Hueco> &arriba, const QList<Hueco> &abajo)
{
    m_previa = previa;
    m_papel = papel;
    m_arriba = arriba;
    m_abajo = abajo;
    updateGeometry();
    update();
}

void Mesa::previa(const QString &yo, const QString &otro, Papel papel, Modo modo, int mios)
{
    QList<Hueco> a, b;
    const auto numero = [](int i) { return tr("Monitor %1").arg(i + 1); };
    if (papel == Papel::Prestar) {
        m_deArriba = tr("%1 · el otro equipo").arg(otro);
        m_deAbajo = tr("%1 · este equipo").arg(yo);
        a << Hueco{tr("Su pantalla"), {}, Clase::Normal};
        for (int i = 0; i < mios; ++i) {
            if (modo == Modo::Extender) b << Hueco{numero(i), tr("Pantalla nueva"), Clase::Extra};
            else if (!i) b << Hueco{numero(i), tr("Su misma pantalla"), Clase::Replica};
            else if (modo == Modo::Mixto) b << Hueco{numero(i), tr("Amplía su escritorio"), Clase::Extra};
            else b << Hueco{numero(i), tr("Si tiene más pantallas"), Clase::Normal}; // mirror only if the other side has one to show
        }
        if (b.isEmpty()) b << Hueco{tr("Tus monitores"), {}, Clase::Normal};
    } else {
        m_deArriba = tr("%1 · este equipo").arg(yo);
        m_deAbajo = tr("%1 · el otro equipo").arg(otro);
        for (int i = 0; i < mios; ++i) a << Hueco{numero(i), {}, Clase::Normal};
        if (a.isEmpty()) a << Hueco{tr("Tu pantalla"), {}, Clase::Normal};
        if (modo == Modo::Extender) b << Hueco{tr("Sus monitores"), tr("Pantallas nuevas de este equipo"), Clase::Extra};
        else if (modo == Modo::Replicar) b << Hueco{tr("Sus monitores"), tr("Lo mismo que aquí"), Clase::Replica};
        else b << Hueco{tr("El principal"), tr("Tu misma pantalla"), Clase::Replica} << Hueco{tr("Los demás"), tr("Si tiene más de uno"), Clase::Extra};
    }
    poner(true, papel, a, b);
}

void Mesa::reparto(Papel papel, Modo modo, int cuantos)
{
    QList<Hueco> b;
    const bool presto = papel == Papel::Prestar;
    for (int i = 0; i < cuantos; ++i) {
        const bool extra = modo == Modo::Extender || (modo == Modo::Mixto && i);
        b << Hueco{tr("Monitor %1").arg(i + 1), extra ? presto ? tr("Amplía su escritorio") : tr("Amplía tu escritorio") : presto ? tr("Su misma pantalla") : tr("Tu misma pantalla"), extra ? Clase::Extra : Clase::Replica};
    }
    poner(false, papel, {}, b);
}

void Mesa::hueco(QPainter &p, const QRectF &r, const Hueco &h) const
{
    const auto &c = colores();
    const bool replica = h.clase == Clase::Replica, extra = h.clase == Clase::Extra;
    p.setPen(replica ? QPen(c.relleno, 1.8) : extra ? QPen(c.acento, 1.8, Qt::CustomDashLine) : QPen(c.campo, 1.5));
    if (extra) { auto l = p.pen(); l.setDashPattern({3, 2}); l.setCapStyle(Qt::FlatCap); p.setPen(l); }
    p.setBrush(replica ? c.relleno : c.fondo);
    p.drawRoundedRect(r, 5, 5);
    // Whatever fits: if not everything fits, show name first and whether it's mirror or extra
    const QFont gordo = letra(font(), 12, true), fino = letra(font(), 12, false);
    const QFontMetricsF mg(gordo), mf(fino);
    const qreal sitio = r.width() - 8;
    const QString clase = replica ? tr("Réplica") : extra ? tr("Extra") : QString(), junto = clase.isEmpty() ? h.nombre : h.nombre + " · " + clase;
    const bool cabe = mg.horizontalAdvance(junto) <= sitio;
    const QString uno = cabe ? junto : h.nombre, dos = cabe ? h.detalle : clase;
    const auto escribir = [&](const QFont &f, const QFontMetricsF &m, const QString &t, const QColor &q, const QRectF &en) {
        p.setFont(f);
        p.setPen(q);
        p.drawText(en, Qt::AlignCenter, m.elidedText(t, Qt::ElideRight, sitio));
    };
    const QColor claro = replica ? c.encima : extra ? c.acentoTexto : c.texto;
    if (dos.isEmpty()) { escribir(gordo, mg, uno, claro, r); return; }
    const qreal medio = r.center().y();
    escribir(gordo, mg, uno, claro, {r.x(), medio - 18, r.width(), 18});
    escribir(fino, mf, dos, replica ? c.encima : c.suave, {r.x(), medio, r.width(), 17});
}

void Mesa::fila(QPainter &p, const QRectF &r, const QList<Hueco> &l, qreal ancho) const
{
    const qreal entre = l.size() > 2 ? 6 : 14, w = qMin(ancho, (r.width() - entre * (l.size() - 1)) / qMax<qsizetype>(1, l.size()));
    qreal x = r.center().x() - (w * l.size() + entre * (l.size() - 1)) / 2;
    for (const auto &h : l) { hueco(p, {x, r.y(), w, r.height()}, h); x += w + entre; }
}

void Mesa::paintEvent(QPaintEvent *)
{
    const auto &c = colores();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const qreal w = width();
    if (!m_previa) { fila(p, {1, 3, w - 2, 48}, m_abajo, 240); return; }
    const auto caja = [&](const QRectF &r, const QString &de, bool viva) {
        p.setPen(QPen(viva ? c.acento : c.bordeFuerte, viva ? 1.8 : 1.5));
        p.setBrush(viva ? c.acentoSuave : c.fondo);
        p.drawRoundedRect(r, 9, 9);
        const QFont f = letra(font(), 12, true);
        p.setFont(f);
        p.setPen(viva ? c.texto : c.suave);
        // The ending says which computer it is: if it doesn't fit, elide the name
        const auto corte = de.lastIndexOf(" · ");
        const QFontMetricsF m(f);
        const QString fin = de.mid(corte);
        p.drawText(QRectF(r.x(), r.y() + 7, r.width(), 18), Qt::AlignCenter, m.elidedText(de.left(corte), Qt::ElideRight, r.width() - 20 - m.horizontalAdvance(fin)) + fin);
    };
    // Top: the computer whose screen is streamed
    const qreal alto = qMin(w - 2, qMax<qreal>(250, m_arriba.size() * 90 + 20));
    const QRectF a((w - alto) / 2, 4, alto, 70), b(1, 120, w - 2, 114);
    caja(a, m_deArriba, false);
    fila(p, {a.x() + 10, a.y() + 29, a.width() - 20, 32}, m_arriba, 104);
    // The link
    const qreal x = w / 2;
    p.setPen(QPen(c.acento, 2.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    p.drawLine(QPointF(x, 79), QPointF(x, 114));
    p.drawPolyline(QPolygonF({{x - 7, 106}, {x, 115}, {x + 7, 106}}));
    const QString t = m_papel == Papel::Prestar ? tr("Se ve en tus monitores") : tr("Se ve en sus monitores");
    const QFont f = letra(font(), 12, true);
    const QRectF nota(x + 13, 84, qMin(w / 2 - 14, QFontMetricsF(f).horizontalAdvance(t) + 18), 24);
    p.setPen(QPen(c.acentoBorde, 1));
    p.setBrush(c.acentoSuave);
    p.drawRoundedRect(nota, 5, 5);
    p.setFont(f);
    p.setPen(c.acentoTexto);
    p.drawText(nota, Qt::AlignCenter, t);
    // Bottom: the lent monitors with the keyboard and mouse in charge
    caja(b, m_deAbajo, true);
    fila(p, {b.x() + 10, b.y() + 30, b.width() - 20, 48}, m_abajo, m_abajo.size() == 1 ? 230 : 160);
    const QString que[] = {m_papel == Papel::Prestar ? tr("Tu teclado") : tr("Su teclado"), m_papel == Papel::Prestar ? tr("Tu ratón") : tr("Su ratón")};
    qreal px = x - 96;
    for (int i = 0; i < 2; ++i) {
        const QRectF r(px, b.y() + 86, i ? 78 : 106, 20);
        p.setPen(QPen(c.bordeFuerte, 1));
        p.setBrush(c.elevado);
        p.drawRoundedRect(r, i ? 10 : 4, i ? 10 : 4);
        p.setFont(letra(font(), 12, false));
        p.setPen(c.texto);
        p.drawText(r, Qt::AlignCenter, que[i]);
        px += 114;
    }
}
