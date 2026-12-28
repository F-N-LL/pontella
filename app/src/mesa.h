#pragma once
// Lo que se dibuja a mano: los colores de los dos temas, los iconos y «Así quedará tu mesa»
#include "enlace.h"
#include <QColor>
#include <QCoreApplication>
#include <QWidget>

struct Colores {
    QColor fondo, lado, tarjeta, elevado, borde, bordeFuerte, campo; // campo: el borde de lo que se rellena o se marca
    QColor texto, suave;
    QColor acento, acentoTexto, relleno, encima, acentoSuave, acentoBorde, pantalla; // relleno: el botón principal, y encima su texto
    QColor enRed, enRedTexto, enRedSuave, sinRed, sinRedSuave;
    QColor alerta, alertaSuave, alertaBorde, alertaTexto, blanco;
    QColor aviso, avisoTexto, avisoSuave, avisoBorde, foco;
};
using Tinta = QColor Colores::*;
const Colores &colores();
void ponerColores(bool oscuro);
QFont letra(QFont f, int px, bool fuerte);

class Dibujo : public QWidget
{
public:
    enum Que { Equipo, Vacio, Triangulo, Camara, Micro, Flecha };
    Dibujo(Que q, QSize t, Tinta tinta = &Colores::acento) : m_que(q), m_tinta(tinta) { setFixedSize(t); }
    void tumbar(bool si) { m_tumbada = si; update(); } // la flecha, en horizontal
protected:
    void paintEvent(QPaintEvent *) override;
private:
    Que m_que;
    Tinta m_tinta;
    bool m_tumbada = false;
};

// Los monitores de este equipo se saben; los del otro, solo cuando ya hay sesión: antes no se dice cuántos son
class Mesa : public QWidget
{
    Q_DECLARE_TR_FUNCTIONS(Mesa)
public:
    Mesa() { setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed); }
    void previa(const QString &yo, const QString &otro, Papel papel, Modo modo, int mios); // los dos equipos
    void reparto(Papel papel, Modo modo, int cuantos);                                    // solo los monitores en uso
    QSize sizeHint() const override { return {300, m_previa ? 236 : 54}; }
    QSize minimumSizeHint() const override { return {200, sizeHint().height()}; }
protected:
    void paintEvent(QPaintEvent *) override;
private:
    enum class Clase { Normal, Replica, Extra };
    struct Hueco { QString nombre, detalle; Clase clase; };
    void poner(bool previa, Papel papel, const QList<Hueco> &arriba, const QList<Hueco> &abajo);
    void hueco(QPainter &p, const QRectF &r, const Hueco &h) const;
    void fila(QPainter &p, const QRectF &r, const QList<Hueco> &l, qreal ancho) const;
    bool m_previa = false;
    Papel m_papel = Papel::Usar;
    QString m_deArriba, m_deAbajo;
    QList<Hueco> m_arriba, m_abajo;
};
