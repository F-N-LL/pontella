#include "sesion.h"
#include "pantalla.h"
#include <QFile>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QProcess>
#include <QScreen>
#ifdef Q_OS_LINUX
#include "destino_linux.h"
#endif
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

Sesion::Sesion(Red *red, const Piezas &p, QObject *padre) : QObject(padre), m_red(red), m_enlace(red->enlace()), m_piezas(p), m_papel(m_enlace->papel()), m_con(m_enlace->otro().huella), m_modo(m_enlace->modo())
{
    connect(m_enlace, &Enlace::datos, this, &Sesion::datos);
    connect(red, &Red::canal, this, &Sesion::tomar);
    if (p.portapapeles) {
        m_archivos = std::make_unique<Archivos>(p.recibidos);
        m_archivos->vez = [this] { return m_portapapeles ? m_portapapeles->cambios() : 0; };
        connect(m_archivos.get(), &Archivos::listos, this, [this](const QStringList &l) { if (m_portapapeles) m_portapapeles->ponerArchivos(l); });
    }
    m_propio.setSingleShot(true);
    connect(&m_propio, &QTimer::timeout, this, &Sesion::reglas);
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
    for (auto *c : {&m_son, &m_cam, &m_copias, &m_arch}) delete *c;
    qDeleteAll(m_pantallas);
    if (m_destino) m_destino->cerrar();
    if (m_piezas.wifiRapido && m_papel == Papel::Usar) wifi(false);
}

void Sesion::fallar(const QString &porque)
{
    if (std::exchange(m_fin, true)) return;
    Q_EMIT fallo(porque);
    if (m_enlace) m_enlace->terminar(Enlace::Fin::NoPuede);
}

// --- quién maneja. En quien usa, su dueño: puede no dejar, y si toca su ratón o su teclado, lo del otro no llega
bool Sesion::pasa(char t, quint16 c, bool si)
{
    if (t != 'b' && t != 'k') return dejaRaton();
    auto &l = t == 'k' ? m_teclas : m_botones;
    if (!si) return l.remove(c); // si no, se soltó al cambiar las reglas
    if (!(t == 'k' ? dejaTeclado() : dejaRaton())) return false;
    l << c;
    return true;
}

void Sesion::permitir(bool raton, bool teclado)
{
    if (raton == m_raton && teclado == m_teclado) return;
    m_raton = raton;
    m_teclado = teclado;
    reglas();
}

void Sesion::reglas()
{
    const bool presto = m_papel == Papel::Prestar;
    const auto soltar = [&](char t, QSet<quint16> &l) {
        for (const auto c : std::exchange(l, {})) {
            if (presto) { if (m_enlace) m_enlace->mandar(t, pulsa(c, false)); }
            else if (m_destino) { if (t == 'k') m_destino->tecla(c, false); else m_destino->boton(c, false); }
        }
    };
    if (!dejaRaton()) soltar('b', m_botones);
    if (!dejaTeclado()) soltar('k', m_teclas);
    if (!presto) {
        if (m_enlace) m_enlace->mandar('c', QByteArray(1, char((dejaRaton() ? 1 : 0) + (dejaTeclado() ? 2 : 0))));
        if (m_destino && m_alla && dejaRaton()) m_destino->mando(true); // si llegó mientras no se le dejaba
    }
    Q_EMIT cambia();
}

// --- quien presta
void Sesion::prestar()
{
    if (!m_enlace) return;
    m_mons = m_piezas.monitores();
    m_captura = m_piezas.captura();
    if (m_mons.isEmpty() || !m_captura) { fallar(tr("Este equipo todavía no puede prestar sus monitores.")); return; }
    connect(m_captura.get(), &Captura::mover, this, &Sesion::movido);
    connect(m_captura.get(), &Captura::rueda, this, [this](int v, int h) { if (m_enlace && pasa('w')) m_enlace->mandar('w', dos(corto(v), corto(h))); });
    connect(m_captura.get(), &Captura::boton, this, [this](quint16 c, bool si) { if (m_enlace && pasa('b', c, si)) m_enlace->mandar('b', pulsa(c, si)); });
    connect(m_captura.get(), &Captura::tecla, this, [this](quint16 c, bool si) { if (m_enlace && pasa('k', c, si)) m_enlace->mandar('k', pulsa(c, si)); });
    connect(m_captura.get(), &Captura::cambia, this, [this](bool alla) {
        m_alla = alla;
        if (m_enlace) m_enlace->mandar('t', QByteArray(1, alla ? 1 : 0));
        // El principal, el último: es el que se queda delante
        for (qsizetype i = m_pantallas.size(); i-- > 0;) m_pantallas[i]->mostrar(alla);
        if (alla) for (const int ms : {60, 250, 700}) QTimer::singleShot(ms, this, [this] { if (m_captura) m_captura->esconderFlecha(); });
        Q_EMIT cambia();
    });
    if (m_piezas.altavoces) m_altavoces = m_piezas.altavoces();
    if (m_piezas.microfono) m_microfono = m_piezas.microfono();
    if (m_piezas.camara) m_camara = m_piezas.camara();
    if (m_microfono) connect(m_microfono.get(), &Microfono::trozo, this, [this](const QByteArray &d) { if (m_son && m_micOn && m_son->pendiente() < 40000) m_son->enviar('n', d); });
    if (m_camara) {
        connect(m_camara.get(), &Camara::informe, this, [this](const QJsonObject &o) { if (m_cam) m_cam->enviar('j', QJsonDocument(o).toJson(QJsonDocument::Compact)); });
        connect(m_camara.get(), &Camara::imagen, this, [this](bool completa, const QByteArray &d) {
            if (!m_cam) return;
            // Si se acumulan, se corta hasta la siguiente completa
            if (m_cam->pendiente() > 400000) { m_camSalta = true; return; }
            if (m_camSalta && !completa) { m_camara->pedirCompleta(); return; }
            m_camSalta = false;
            m_cam->enviar('i', d);
        });
    }
#ifdef Q_OS_WIN
    SetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED);
#elif defined(Q_OS_LINUX)
    m_despierto = Despierto::mantener();
#endif
    m_enlace->mandar('d', QJsonDocument(Monitor::aJson(m_mons)).toJson(QJsonDocument::Compact));
    // Si se replica, el otro equipo dice antes cuántos monitores va a enseñar y de qué tamaño
    if (m_modo == Modo::Extender) ensenar(m_mons);
}

void Sesion::movido(int x, int y)
{
    if (!m_enlace || !pasa('m')) return;
    // Que el puntero vaya igual de deprisa que la mano aunque la imagen se vea más grande o más pequeña
    double k = 1;
    if (const QSize v = m_modo == Modo::Extender || m_pantallas.isEmpty() ? QSize() : m_pantallas[0]->video(); !v.isEmpty()) k = double(v.width()) / Monitor::encaje(v, {m_mons[0].w, m_mons[0].h}).width();
    m_restoX += x * k;
    m_restoY += y * k;
    const int a = int(m_restoX), b = int(m_restoY);
    m_restoX -= a;
    m_restoY -= b;
    if (a || b) m_enlace->mandar('m', dos(corto(a), corto(b)));
}

void Sesion::ensenar(const QList<Monitor> &suyos)
{
    if (!m_pantallas.isEmpty()) return;
    if (suyos.isEmpty() || suyos.size() > m_mons.size()) { m_enlace->terminar(Enlace::Fin::Protocolo); return; }
    m_mons.resize(suyos.size()); // los que sobren siguen siendo de este equipo
    for (int i = 0; i < m_mons.size(); ++i) {
        auto *p = new Pantalla(i, m_mons[i], m_piezas.oculta);
        m_pantallas << p;
        if (m_piezas.oculta) p->mostrar(true);
        connect(p, &Pantalla::pideCompleta, this, [this, i] { if (m_video[i]) m_video[i]->enviar('r'); });
    }
    m_captura->ventanas(QList<QWindow *>(m_pantallas.begin(), m_pantallas.end()));
    // Hasta que no hay algo que enseñar, este equipo sigue siendo de su dueño
    connect(m_pantallas[0], &Pantalla::primera, this, [this] {
        if (!m_captura->empezar(m_mons[0])) { fallar(tr("El sistema no deja usar el teclado y el ratón.")); return; }
        m_captura->cambiar(true);
    });
    for (auto &c : m_video) if (c) c->enviar('r'); // lo que haya llegado antes de tener dónde verlo se ha perdido
    abrirCanales();
    Q_EMIT cambia();
}

// --- quien usa
void Sesion::usar(const QList<Monitor> &l)
{
    if (l.isEmpty() || !m_mons.isEmpty()) { m_enlace->terminar(Enlace::Fin::Protocolo); return; }
    m_mons = l;
    if (m_modo != Modo::Extender) {
        auto propios = m_piezas.monitores();
        propios.removeIf([](const Monitor &m) { return m.nombre.isEmpty() || m.nombre.contains("Pontella-") || m.nombre.startsWith("Meta-"); }); // las virtuales que aún no se hayan ido
        if (propios.isEmpty()) { fallar(tr("Este equipo no tiene ninguna pantalla encendida que se pueda replicar. Prueba a extender.")); return; }
        if (m_modo == Modo::Mixto) {
            // Los demás, puestos junto a este como estaban junto al del otro equipo
            const auto &yo = m_mons[0] = propios[0];
            for (int i = 1; i < m_mons.size(); ++i) {
                const auto p = Monitor::junto(l[i], {l[0].w, l[0].h}, {0, 0, yo.w, yo.h});
                m_mons[i].x = p.x();
                m_mons[i].y = p.y();
            }
        } else m_mons = propios.first(std::min(propios.size(), l.size()));
        // Si se apaga o se desenchufa lo que se estaba viendo, mejor decirlo que dejar la imagen parada
        connect(qGuiApp, &QGuiApplication::screenRemoved, this, [this] { QTimer::singleShot(1500, this, [this] {
            const auto hay = m_piezas.monitores();
            for (const auto &m : m_mons) if (!m.nombre.isEmpty() && std::none_of(hay.begin(), hay.end(), [&](const Monitor &q) { return q.nombre == m.nombre; })) { fallar(tr("Se ha desconectado la pantalla que se estaba replicando.")); return; }
        }); });
    }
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
    if (!m_destino->abrir(m_mons, &error)) { fallar(error); return; }
    m_enlace->mandar('e', QJsonDocument(Monitor::aJson(m_mons)).toJson(QJsonDocument::Compact));
    m_alla = true;
    if (m_piezas.manoPropia) m_manoPropia = m_piezas.manoPropia();
    if (m_manoPropia) connect(m_manoPropia.get(), &ManoPropia::usada, this, [this] {
        const bool ya = propio();
        m_propio.start(Espera);
        if (!ya) reglas();
    });
    if (m_piezas.wifiRapido) wifi(true);
    if (m_piezas.sonidoVirtual) m_sonidoVirtual = m_piezas.sonidoVirtual();
    if (m_piezas.camaraVirtual) m_camaraVirtual = m_piezas.camaraVirtual();
    if (m_sonidoVirtual) {
        connect(m_sonidoVirtual.get(), &SonidoVirtual::suena, this, [this](const QByteArray &d) {
            // Si la red se atasca, mejor perder un trozo que ir con retraso el resto del rato
            if (m_son && m_son->pendiente() < 40000) m_son->enviar('s', d);
        });
        connect(m_sonidoVirtual.get(), &SonidoVirtual::micro, this, [this](bool si) { m_micOn = si; if (m_son) m_son->enviar('m', QByteArray(1, si)); Q_EMIT cambia(); });
        if (!m_sonidoVirtual->abrir(m_enlace->otro().nombre)) m_sonidoVirtual.reset();
    }
    if (m_camaraVirtual) {
        connect(m_camaraVirtual.get(), &CamaraVirtual::hacefalta, this, [this](bool si) { m_camOn = si; if (m_cam) m_cam->enviar('c', QByteArray(1, si)); Q_EMIT cambia(); });
        connect(m_camaraVirtual.get(), &CamaraVirtual::poner, this, [this](const QJsonObject &o) { if (m_cam) m_cam->enviar('a', QJsonDocument(o).toJson(QJsonDocument::Compact)); });
        if (!m_camaraVirtual->abrir()) m_camaraVirtual.reset();
    }
    abrirCanales();
    Q_EMIT cambia();
}

void Sesion::datos(char t, const QByteArray &d)
{
    if (m_fin) return;
    if (m_papel == Papel::Prestar) { // no recibe órdenes: solo qué va a enseñar el otro y qué deja que se le maneje
        if (t == 'c' && !d.isEmpty()) { m_alli = d[0]; Q_EMIT cambia(); }
        if (t == 'e' && m_captura && m_modo != Modo::Extender) ensenar(Monitor::deJson(QJsonDocument::fromJson(d).array()));
        return;
    }
    if (t == 'd') { usar(Monitor::deJson(QJsonDocument::fromJson(d).array())); return; }
    if (!m_destino) return;
    const auto c = num<quint16>(d, 0);
    const bool si = d.size() > 2 && d[2];
    switch (t) {
    case 'm': if (pasa('m')) m_destino->mover(num<qint16>(d, 0), num<qint16>(d, 2)); break;
    case 'w': if (pasa('w')) m_destino->rueda(num<qint16>(d, 0), num<qint16>(d, 2)); break;
    case 'b': if (c >= 0x110 && c <= 0x117 && pasa('b', c, si)) m_destino->boton(c, si); break;
    case 'k': if (c > 0 && c < 0x100 && pasa('k', c, si)) m_destino->tecla(c, si); break;
    case 't': m_alla = !d.isEmpty() && d[0]; if (!m_alla || dejaRaton()) m_destino->mando(m_alla); Q_EMIT cambia(); break;
    default: break;
    }
}

// --- una conexión por cosa. Las abre quien llamó, y si se cortan las vuelve a abrir.
void Sesion::abrirCanales()
{
    if (m_enlace->entrante()) return;
    for (int i = 0; i < m_mons.size(); ++i) abrirCanal("video", i);
    abrirCanal("sonido", 0);
    abrirCanal("camara", 0);
    if (m_piezas.portapapeles) for (const char *t : {"portapapeles", "archivos"}) abrirCanal(t, 0);
}

void Sesion::abrirCanal(const QString &tipo, int n)
{
    if (!m_enlace || m_fin || m_enlace->fase() != Enlace::Fase::Abierta) return;
    tomar(m_red->abrirCanal(tipo, n));
}

void Sesion::tomar(Canal *c)
{
    const QString t = c->tipo();
    const int n = c->numero();
    QPointer<Canal> *sitio = t == "video" && n >= 0 && n < m_mons.size() ? &m_video[n] : t == "sonido" ? &m_son : t == "camara" ? &m_cam : t == "portapapeles" && m_piezas.portapapeles ? &m_copias : t == "archivos" && m_archivos ? &m_arch : nullptr;
    if (m_fin || m_mons.isEmpty() || !sitio) { c->deleteLater(); return; }
    if (auto *antes = sitio->data()) { antes->disconnect(this); antes->deleteLater(); }
    c->setParent(this);
    *sitio = c;
    const bool mio = !m_enlace->entrante();
    connect(c, &Canal::cerrado, this, [this, sitio, t, n, mio, c] {
        *sitio = nullptr;
        c->deleteLater();
        if (t == "video") { if (m_destino) m_destino->parar(n); }
        else if (t == "sonido" && m_microfono) { m_microfono->abrir(false); m_micOn = false; Q_EMIT cambia(); }
        else if (t == "camara" && m_camara) { m_camara->encender(false); m_camOn = false; Q_EMIT cambia(); }
        else if (t == "archivos") m_archivos->canal(nullptr);
        if (mio) QTimer::singleShot(t == "video" ? 400 : 1500, this, [this, sitio, t, n] { if (!*sitio) abrirCanal(t, n); });
    });
    if (t == "video") tomarVideo(c);
    else if (t == "sonido") tomarSonido(c);
    else if (t == "camara") tomarCamara(c);
    else if (t == "archivos") tomarArchivos(c);
    else tomarCopias(c);
}

void Sesion::tomarSonido(Canal *c)
{
    connect(c, &Canal::mensaje, this, [this](char t, const QByteArray &d) {
        if (t == 's' && m_altavoces && d.size() <= 65536) m_altavoces->poner(d);
        if (t == 'm' && m_microfono && !d.isEmpty()) { m_micOn = d[0]; m_microfono->abrir(m_micOn); Q_EMIT cambia(); }
        if (t == 'n' && m_sonidoVirtual) m_sonidoVirtual->voz(d);
    });
    const auto listo = [this, c] { if (m_sonidoVirtual) c->enviar('m', QByteArray(1, m_sonidoVirtual->microEnUso())); };
    connect(c, &Canal::listo, this, listo);
    c->empezar();
    if (m_enlace->entrante()) listo();
}

void Sesion::tomarCamara(Canal *c)
{
    connect(c, &Canal::mensaje, this, [this](char t, const QByteArray &d) {
        const auto json = [&d] { return QJsonDocument::fromJson(d).object(); };
        if (t == 'c' && m_camara && !d.isEmpty()) { m_camOn = d[0]; m_camSalta = false; m_camara->encender(m_camOn); Q_EMIT cambia(); }
        if (t == 'a' && m_camara) m_camara->ajustar(json());
        if (t == 'i' && m_camaraVirtual) m_camaraVirtual->imagen(d);
        if (t == 'j' && m_camaraVirtual) m_camaraVirtual->informe(json());
    });
    const auto listo = [this, c] { if (m_camaraVirtual) c->enviar('c', QByteArray(1, m_camaraVirtual->enUso())); };
    connect(c, &Canal::listo, this, listo);
    c->empezar();
    if (m_enlace->entrante()) listo();
}

void Sesion::tomarCopias(Canal *c)
{
    if (!m_portapapeles) {
        m_portapapeles = std::make_unique<Portapapeles>(m_destino ? m_destino->copias() : m_captura ? m_captura->copias() : nullptr);
        connect(m_portapapeles.get(), &Portapapeles::copiado, this, [this](const QByteArray &d) { if (m_copias && m_compartir && m_compartirAlli) m_copias->enviar('p', d); });
        connect(m_portapapeles.get(), &Portapapeles::archivos, this, [this](const QStringList &l) { if (m_compartir && m_compartirAlli) m_archivos->ofrecer(l); else m_archivos->olvidar(); });
        connect(m_portapapeles.get(), &Portapapeles::otraCosa, m_archivos.get(), &Archivos::olvidar);
        m_portapapeles->callar(!m_compartir);
    }
    connect(c, &Canal::mensaje, this, [this](char t, const QByteArray &d) {
        if (t == 'p' && m_compartir) m_portapapeles->recibir(d);
        if (t == 't' && !d.isEmpty()) { m_compartirAlli = d[0]; Q_EMIT cambia(); }
    });
    // Al conectar vale lo que ya estuviera copiado en quien presta
    const auto listo = [this, c] {
        c->enviar('t', QByteArray(1, m_compartir));
        if (m_papel == Papel::Prestar) m_portapapeles->reenviar();
    };
    connect(c, &Canal::listo, this, listo);
    c->empezar();
    if (m_enlace->entrante()) listo();
}

void Sesion::tomarArchivos(Canal *c)
{
    m_archivos->canal(c, m_enlace->entrante());
    c->empezar();
}

void Sesion::compartir(bool copias)
{
    if (copias == m_compartir || !m_archivos) return;
    m_compartir = copias;
    if (m_portapapeles) m_portapapeles->callar(!copias);
    if (m_copias) m_copias->enviar('t', QByteArray(1, copias));
    m_archivos->abrir(copias);
    Q_EMIT cambia();
}

// El ahorro del wifi añade hasta 100 ms de retardo. Lo cambia un programita con permiso solo para eso (../instalar-sistema.sh).
void Sesion::wifi(bool rapido)
{
#ifdef Q_OS_LINUX
    for (const char *p : {"/usr/lib/pontella/pontella-wifi", "/usr/local/bin/pontella-wifi", "/usr/local/bin/tahoe-wifi"})
        if (QFile::exists(p)) { QProcess::startDetached(p, {rapido ? "rapido" : "normal"}); return; }
#else
    Q_UNUSED(rapido);
#endif
}

void Sesion::tomarVideo(Canal *c)
{
    const int n = c->numero();
    m_pausa[n] = false;
    const auto marcha = [this, n] { if (m_destino) m_destino->ver(n); };
    connect(c, &Canal::listo, this, marcha);
    connect(c, &Canal::mensaje, this, [this, n, marcha](char t, const QByteArray &d) {
        if (t == 'v' && n < m_pantallas.size() && d.size() > 1) m_pantallas[n]->imagen(d[0], d.mid(1));
        if (t == 'r') marcha();
    });
    const bool entrante = m_enlace && m_enlace->entrante();
    c->empezar();
    if (entrante) marcha();
}
