#include "sesion.h"
#include "pantalla.h"
#include <QJsonDocument>
#include <QtEndian>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

template<typename T> static T num(const QByteArray &b, int i) { return i + int(sizeof(T)) <= b.size() ? qFromLittleEndian<T>(b.constData() + i) : T(0); }
static QByteArray dos(qint16 a, qint16 b)
{
    QByteArray d(4, 0);
    qToLittleEndian(a, d.data());
    qToLittleEndian(b, d.data() + 2);
    return d;
}
static QByteArray pulsa(quint16 c, bool si)
{
    QByteArray d(3, 0);
    qToLittleEndian(c, d.data());
    d[2] = si;
    return d;
}
static qint16 corto(int v) { return qint16(std::clamp(v, -32000, 32000)); }

Sesion::Sesion(Red *red, const Piezas &p, QObject *padre) : QObject(padre), m_red(red), m_enlace(red->enlace()), m_piezas(p), m_papel(m_enlace->papel())
{
    connect(m_enlace, &Enlace::datos, this, &Sesion::datos);
    connect(red, &Red::canal, this, &Sesion::tomar);
    if (m_papel == Papel::Prestar) QMetaObject::invokeMethod(this, [this] { prestar(); }, Qt::QueuedConnection); // con las señales ya conectadas
}

Sesion::~Sesion()
{
    m_fin = true;
#ifdef Q_OS_WIN
    if (m_papel == Papel::Prestar) SetThreadExecutionState(ES_CONTINUOUS);
#endif
    if (m_captura) m_captura->terminar();
    for (auto &c : m_video) delete c;
    qDeleteAll(m_pantallas);
    if (m_destino) m_destino->cerrar();
}

void Sesion::fallar(const QString &porque)
{
    if (std::exchange(m_fin, true)) return;
    Q_EMIT fallo(porque);
    if (m_enlace) m_enlace->terminar(Enlace::Fin::NoPuede);
}

// --- quien presta
void Sesion::prestar()
{
    if (!m_enlace) return;
    m_mons = m_piezas.monitores();
    m_captura = m_piezas.captura();
    if (m_mons.isEmpty() || !m_captura) { fallar(tr("Este equipo todavía no puede prestar sus monitores.")); return; }
    connect(m_captura.get(), &Captura::mover, this, [this](int x, int y) { if (m_enlace) m_enlace->mandar('m', dos(corto(x), corto(y))); });
    connect(m_captura.get(), &Captura::rueda, this, [this](int v, int h) { if (m_enlace) m_enlace->mandar('w', dos(corto(v), corto(h))); });
    connect(m_captura.get(), &Captura::boton, this, [this](quint16 c, bool si) { if (m_enlace) m_enlace->mandar('b', pulsa(c, si)); });
    connect(m_captura.get(), &Captura::tecla, this, [this](quint16 c, bool si) { if (m_enlace) m_enlace->mandar('k', pulsa(c, si)); });
    connect(m_captura.get(), &Captura::cambia, this, [this](bool alla) {
        m_alla = alla;
        if (m_enlace) m_enlace->mandar('t', QByteArray(1, alla ? 1 : 0));
        // El principal, el último: es el que se queda delante
        for (qsizetype i = m_pantallas.size(); i-- > 0;) m_pantallas[i]->mostrar(alla);
        if (alla) for (const int ms : {60, 250, 700}) QTimer::singleShot(ms, this, [this] { if (m_captura) m_captura->esconderFlecha(); });
        Q_EMIT cambia();
    });
    for (int i = 0; i < m_mons.size(); ++i) {
        auto *p = new Pantalla(i, m_mons[i], m_piezas.oculta);
        m_pantallas << p;
        if (m_piezas.oculta) p->mostrar(true);
        connect(p, &Pantalla::pideCompleta, this, [this, i] { if (m_video[i]) m_video[i]->enviar('r'); });
    }
    // Hasta que no hay algo que enseñar, este equipo sigue siendo de su dueño
    connect(m_pantallas[0], &Pantalla::primera, this, [this] {
        if (!m_captura->empezar(m_mons[0])) { fallar(tr("Windows no deja usar el teclado y el ratón.")); return; }
        m_captura->cambiar(true);
    });
#ifdef Q_OS_WIN
    SetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED);
#endif
    m_enlace->mandar('d', QJsonDocument(Monitor::aJson(m_mons)).toJson(QJsonDocument::Compact));
    if (!m_enlace->entrante()) for (int i = 0; i < m_mons.size(); ++i) abrirCanal(i);
    Q_EMIT cambia();
}

// --- quien usa
void Sesion::usar(const QList<Monitor> &l)
{
    if (l.isEmpty() || !m_mons.isEmpty()) { m_enlace->terminar(Enlace::Fin::Protocolo); return; }
    m_mons = l;
    m_destino = m_piezas.destino ? m_piezas.destino() : nullptr;
    if (!m_destino) { fallar(tr("Este equipo todavía no puede usar los monitores de otro.")); return; }
    connect(m_destino.get(), &Destino::perdido, this, &Sesion::fallar);
    connect(m_destino.get(), &Destino::paquete, this, [this](int n, bool completa, const QByteArray &d) {
        auto *c = n >= 0 && n < Monitor::Max ? m_video[n].data() : nullptr;
        if (!c) return;
        c->enviar('v', QByteArray(1, completa ? 1 : 0) + d);
        // Si la red no da abasto se deja de comprimir: mejor saltarse imágenes que acumular retraso
        if (c->pendiente() < 400000 || std::exchange(m_pausa[n], true)) return;
        m_destino->pausar(n, true);
        auto *t = new QTimer(c);
        connect(t, &QTimer::timeout, this, [this, t, c, n] {
            if (c->pendiente() > 60000) return;
            t->stop();
            t->deleteLater();
            m_pausa[n] = false;
            m_destino->pausar(n, false);
        });
        t->start(4);
    });
    QString error;
    if (!m_destino->abrir(l, &error)) { fallar(error); return; }
    m_alla = true;
    if (!m_enlace->entrante()) for (int i = 0; i < m_mons.size(); ++i) abrirCanal(i);
    Q_EMIT cambia();
}

void Sesion::datos(char t, const QByteArray &d)
{
    if (m_fin || m_papel != Papel::Usar) return; // quien presta no recibe órdenes
    if (t == 'd') { usar(Monitor::deJson(QJsonDocument::fromJson(d).array())); return; }
    if (!m_destino) return;
    const auto c = num<quint16>(d, 0);
    const bool si = d.size() > 2 && d[2];
    switch (t) {
    case 'm': m_destino->mover(num<qint16>(d, 0), num<qint16>(d, 2)); break;
    case 'w': m_destino->rueda(num<qint16>(d, 0), num<qint16>(d, 2)); break;
    case 'b': if (c >= 0x110 && c <= 0x117) m_destino->boton(c, si); break;
    case 'k': if (c > 0 && c < 0x100) m_destino->tecla(c, si); break;
    case 't': m_alla = !d.isEmpty() && d[0]; m_destino->mando(m_alla); Q_EMIT cambia(); break;
    default: break;
    }
}

// --- vídeo: una conexión por monitor
void Sesion::abrirCanal(int n)
{
    if (!m_enlace || m_fin || m_enlace->fase() != Enlace::Fase::Abierta) return;
    tomar(m_red->abrirCanal("video", n));
}

void Sesion::tomar(Canal *c)
{
    const int n = c->numero();
    if (m_fin || c->tipo() != "video" || n < 0 || n >= m_mons.size()) { c->deleteLater(); return; }
    if (auto *antes = m_video[n].data()) { antes->disconnect(this); antes->deleteLater(); }
    c->setParent(this);
    m_video[n] = c;
    m_pausa[n] = false;
    const auto marcha = [this, n] { if (m_destino) m_destino->ver(n); };
    connect(c, &Canal::listo, this, marcha);
    connect(c, &Canal::mensaje, this, [this, n, marcha](char t, const QByteArray &d) {
        if (t == 'v' && n < m_pantallas.size() && d.size() > 1) m_pantallas[n]->imagen(d[0], d.mid(1));
        if (t == 'r') marcha();
    });
    connect(c, &Canal::cerrado, this, [this, n, c] {
        m_video[n] = nullptr;
        c->deleteLater();
        if (m_destino) m_destino->parar(n);
        // Lo vuelve a abrir quien lo abrió
        if (m_enlace && !m_enlace->entrante()) QTimer::singleShot(400, this, [this, n] { if (!m_video[n]) abrirCanal(n); });
    });
    const bool entrante = m_enlace && m_enlace->entrante();
    c->empezar();
    if (entrante) marcha();
}
