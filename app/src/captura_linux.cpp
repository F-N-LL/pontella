// Quien presta, en Linux con Wayland. Ningún programa puede quedarse con el teclado y el ratón desde fuera, así que se hace desde
// las propias ventanas que tapan los monitores: el puntero se bloquea y se pide que los atajos del escritorio no se los quede él.
// Desde este equipo no se ven las teclas; para ir al otro con los dos Ctrl está pontella-dosctrl (../instalar-sistema.sh).
#include "captura.h"
#include "destino_linux.h"
#include "portapapeles.h"
#include "wl-atajos.h"
#include "wl-relativo.h"
#include "wl-salidas.h"
#include "wl-sujeta.h"
#include <QElapsedTimer>
#include <QExposeEvent>
#include <QGuiApplication>
#include <QHash>
#include <QKeyEvent>
#include <QProcess>
#include <QScreen>
#include <QSet>
#include <QTimer>
#include <QWindow>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <wayland-client.h>
#if QT_VERSION < QT_VERSION_CHECK(6, 5, 0)
#include <qpa/qplatformnativeinterface.h>
#endif

namespace {
wl_display *pantallaWl()
{
#if QT_VERSION < QT_VERSION_CHECK(6, 5, 0)
    if (!QGuiApplication::platformName().startsWith("wayland")) return nullptr;
    return static_cast<wl_display *>(QGuiApplication::platformNativeInterface()->nativeResourceForIntegration("wl_display"));
#else
    auto *n = qGuiApp->nativeInterface<QNativeInterface::QWaylandApplication>();
    return n ? n->display() : nullptr;
#endif
}
wl_surface *superficie(QWindow *w)
{
    if (!w->handle()) return nullptr;
#if QT_VERSION < QT_VERSION_CHECK(6, 5, 0)
    return static_cast<wl_surface *>(QGuiApplication::platformNativeInterface()->nativeResourceForWindow("surface", w)); // winId() es solo un número de orden
#else
    return reinterpret_cast<wl_surface *>(w->winId());
#endif
}

// El del paquete o el de instalar-sistema.sh
QString dosCtrl()
{
    for (const char *p : {"/usr/lib/pontella/pontella-dosctrl", "/usr/local/bin/pontella-dosctrl"}) if (QFile::exists(p)) return p;
    return {};
}

class CapturaWl : public Captura
{
public:
    CapturaWl()
    {
        m_foco.setSingleShot(true);
        m_foco.setInterval(400);
        // Se ha bloqueado la sesión o ha salido un aviso delante: se devuelve el mando
        connect(&m_foco, &QTimer::timeout, this, [this] { if (m_alla && !m_v.contains(QGuiApplication::focusWindow())) cambiar(false); });
    }
    ~CapturaWl() override { terminar(); }
    void ventanas(const QList<QWindow *> &l) override { m_v = l; }
    SistemaCopias *copias() override { if (!m_copias && hayGnome()) m_copias = copiasGnome(); return m_copias.get(); }

    bool empezar(const Monitor &) override
    {
        auto *d = pantallaWl();
        if (!d || m_marcha) return false;
        static const wl_registry_listener oye = {[](void *y, wl_registry *r, uint32_t id, const char *i, uint32_t) {
            auto *t = static_cast<CapturaWl *>(y);
            const auto coge = [&](auto *&donde, const wl_interface &que, uint32_t v) { if (!donde && !std::strcmp(i, que.name)) donde = static_cast<std::remove_reference_t<decltype(donde)>>(wl_registry_bind(r, id, &que, v)); };
            coge(t->m_asiento, wl_seat_interface, 1);
            coge(t->m_sujeta, zwp_pointer_constraints_v1_interface, 1);
            coge(t->m_relativo, zwp_relative_pointer_manager_v1_interface, 1);
            coge(t->m_atajos, zwp_keyboard_shortcuts_inhibit_manager_v1_interface, 1);
        }, [](void *, wl_registry *, uint32_t) {}};
        if (!m_asiento) {
            auto *r = wl_display_get_registry(d);
            wl_registry_add_listener(r, &oye, this);
            wl_display_roundtrip(d);
            wl_registry_destroy(r);
        }
        if (!m_asiento || !m_sujeta || !m_relativo) return false;
        if (!m_atajos) qWarning("captura: este escritorio se queda con sus atajos");
        m_raton = wl_seat_get_pointer(m_asiento);
        m_mueve = zwp_relative_pointer_manager_v1_get_relative_pointer(m_relativo, m_raton);
        static const zwp_relative_pointer_v1_listener om = {[](void *y, zwp_relative_pointer_v1 *, uint32_t, uint32_t, wl_fixed_t dx, wl_fixed_t dy, wl_fixed_t, wl_fixed_t) { static_cast<CapturaWl *>(y)->alMover(wl_fixed_to_double(dx), wl_fixed_to_double(dy)); }};
        zwp_relative_pointer_v1_add_listener(m_mueve, &om, this);
        qApp->installEventFilter(this);
        m_marcha = true;
        connect(&m_ctrl, &QProcess::readyReadStandardOutput, this, [this] {
            m_ctrl.readAllStandardOutput();
            // Al volver, las mismas teclas llegan por los dos caminos
            if (!m_alla && m_cambio.elapsed() > 500) cambiar(true);
        });
        if (avisaDosCtrl()) m_ctrl.start(dosCtrl(), QStringList());
        return true;
    }
    void terminar() override
    {
        if (!std::exchange(m_marcha, false)) return;
        qApp->removeEventFilter(this);
        m_foco.stop();
        soltar();
        m_alla = false;
        m_teclas.clear();
        m_botones.clear();
        zwp_relative_pointer_v1_destroy(m_mueve);
        wl_pointer_destroy(m_raton);
        m_ctrl.disconnect(this);
        m_ctrl.closeWriteChannel();
        if (m_ctrl.state() != QProcess::NotRunning && !m_ctrl.waitForFinished(500)) m_ctrl.kill();
        m_copias.reset();
    }
    void cambiar(bool alla) override
    {
        if (!m_marcha || m_alla == alla) return;
        m_cambio.start();
        m_ctrlI = m_ctrlD = false;
        if (!alla) { // que no se quede nada pulsado en el otro equipo
            volcar();
            for (const auto c : std::exchange(m_teclas, {})) Q_EMIT tecla(c, false);
            for (const auto c : std::exchange(m_botones, {})) Q_EMIT boton(c, false);
            soltar(); // antes de que se escondan las ventanas
        }
        m_alla = alla;
        if (alla) m_foco.start(espera(3000)); else m_foco.stop();
        Q_EMIT cambia(alla);
    }

protected:
    bool eventFilter(QObject *o, QEvent *e) override
    {
        auto *w = qobject_cast<QWindow *>(o);
        if (!m_alla || !w || !m_v.contains(w)) return false;
        switch (e->type()) {
        case QEvent::Expose: if (w->isExposed()) agarrar(w); return false;
        case QEvent::FocusIn: m_foco.stop(); m_contestado = m_contestado || m_sinFoco; return false;
        case QEvent::FocusOut: m_foco.start(espera(400)); m_sinFoco = true; return false;
        case QEvent::ShortcutOverride: return true;
        case QEvent::KeyPress: case QEvent::KeyRelease: {
            const auto *k = static_cast<QKeyEvent *>(e);
            const bool si = e->type() == QEvent::KeyPress;
            if (k->isAutoRepeat() || k->nativeScanCode() < 9) return true; // las repeticiones las hace el otro
            const auto c = quint16(k->nativeScanCode() - 8); // la posición física: la distribución la pone el otro equipo
            if (c == 29) m_ctrlI = si;
            if (c == 97) m_ctrlD = si;
            volcar();
            if (si && m_ctrlI && m_ctrlD && (c == 29 || c == 97)) { QMetaObject::invokeMethod(this, [this] { cambiar(false); }, Qt::QueuedConnection); return true; }
            if (si == m_teclas.contains(c)) return true;
            if (si) m_teclas << c; else m_teclas.remove(c);
            Q_EMIT tecla(c, si);
            return true;
        }
        case QEvent::MouseButtonPress: case QEvent::MouseButtonRelease: case QEvent::MouseButtonDblClick: {
            const bool si = e->type() != QEvent::MouseButtonRelease;
            quint16 b = 0;
            switch (static_cast<QMouseEvent *>(e)->button()) {
            case Qt::LeftButton: b = 272; break;
            case Qt::RightButton: b = 273; break;
            case Qt::MiddleButton: b = 274; break;
            case Qt::ExtraButton1: b = 275; break;
            case Qt::ExtraButton2: b = 276; break;
            default: return true;
            }
            if (si == m_botones.contains(b)) return true;
            volcar();
            if (si) m_botones << b; else m_botones.remove(b);
            Q_EMIT boton(b, si);
            return true;
        }
        case QEvent::Wheel: {
            const auto p = static_cast<QWheelEvent *>(e)->angleDelta();
            volcar();
            if (!p.isNull()) Q_EMIT rueda(p.y(), -p.x());
            return true;
        }
        default: return false;
        }
    }

private:
    struct Garra { zwp_locked_pointer_v1 *raton = nullptr; zwp_keyboard_shortcuts_inhibitor_v1 *atajos = nullptr; };
    // La primera vez GNOME pregunta si se le pueden quitar los atajos, y mientras tanto las ventanas no tienen el foco
    int espera(int ms) const { return m_atajos && !m_contestado ? 60000 : ms; }
    void agarrar(QWindow *w)
    {
        auto *s = superficie(w);
        if (!s || m_garras.contains(w)) return;
        Garra g;
        g.raton = zwp_pointer_constraints_v1_lock_pointer(m_sujeta, s, m_raton, nullptr, ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_PERSISTENT);
        if (m_atajos) g.atajos = zwp_keyboard_shortcuts_inhibit_manager_v1_inhibit_shortcuts(m_atajos, s, m_asiento);
        static const zwp_keyboard_shortcuts_inhibitor_v1_listener oye = {[](void *y, zwp_keyboard_shortcuts_inhibitor_v1 *) { static_cast<CapturaWl *>(y)->m_contestado = true; }, [](void *, zwp_keyboard_shortcuts_inhibitor_v1 *) {}};
        if (g.atajos) zwp_keyboard_shortcuts_inhibitor_v1_add_listener(g.atajos, &oye, this);
        m_garras[w] = g;
        wl_display_flush(pantallaWl());
    }
    void soltar()
    {
        for (const auto &g : std::exchange(m_garras, {})) {
            if (g.raton) zwp_locked_pointer_v1_destroy(g.raton);
            if (g.atajos) zwp_keyboard_shortcuts_inhibitor_v1_destroy(g.atajos);
        }
        if (auto *d = pantallaWl()) wl_display_flush(d);
    }
    // Un ratón de juegos manda mil avisos por segundo: los seguidos se suman, sin perder los trozos de píxel
    void alMover(double dx, double dy)
    {
        if (!m_alla || !m_v.contains(QGuiApplication::focusWindow())) return;
        m_x += dx;
        m_y += dy;
        if (!std::exchange(m_avisado, true)) QMetaObject::invokeMethod(this, [this] { m_avisado = false; volcar(); }, Qt::QueuedConnection);
    }
    void volcar()
    {
        const double x = std::trunc(m_x), y = std::trunc(m_y);
        m_x -= x;
        m_y -= y;
        if (x || y) Q_EMIT mover(int(x), int(y));
    }

    QList<QWindow *> m_v;
    QHash<QWindow *, Garra> m_garras;
    std::unique_ptr<SistemaCopias> m_copias;
    wl_seat *m_asiento = nullptr;
    zwp_pointer_constraints_v1 *m_sujeta = nullptr;
    zwp_relative_pointer_manager_v1 *m_relativo = nullptr;
    zwp_keyboard_shortcuts_inhibit_manager_v1 *m_atajos = nullptr;
    wl_pointer *m_raton = nullptr;
    zwp_relative_pointer_v1 *m_mueve = nullptr;
    QProcess m_ctrl;
    QTimer m_foco;
    QElapsedTimer m_cambio;
    QSet<quint16> m_teclas, m_botones;
    double m_x = 0, m_y = 0;
    bool m_marcha = false, m_alla = false, m_avisado = false, m_ctrlI = false, m_ctrlD = false, m_contestado = false, m_sinFoco = false;
};

struct Aviso { void (*f)(void *); void *y; };
struct Salida {
    wl_output *o = nullptr;
    zxdg_output_v1 *x = nullptr;
    QString nombre;
    int w = 0, h = 0, giro = 0;
    QRect r; // en las medidas del escritorio, ya escaladas
};
}

// En una conexión propia: Qt no dice los píxeles de verdad cuando la escala no es un número entero
QList<Monitor> Captura::monitores()
{
    if (!hay()) return {};
    struct Todo { std::vector<std::unique_ptr<Salida>> l; zxdg_output_manager_v1 *m = nullptr; } t;
    auto *d = wl_display_connect(nullptr);
    if (!d) return {};
    static const wl_registry_listener oye = {[](void *y, wl_registry *r, uint32_t id, const char *i, uint32_t v) {
        auto *t = static_cast<Todo *>(y);
        if (!std::strcmp(i, wl_output_interface.name) && v >= 2) { auto &s = t->l.emplace_back(new Salida); s->o = static_cast<wl_output *>(wl_registry_bind(r, id, &wl_output_interface, std::min(v, 4u))); }
        if (!std::strcmp(i, zxdg_output_manager_v1_interface.name)) t->m = static_cast<zxdg_output_manager_v1 *>(wl_registry_bind(r, id, &zxdg_output_manager_v1_interface, std::min(v, 3u)));
    }, [](void *, wl_registry *, uint32_t) {}};
    static const wl_output_listener os = {
        [](void *y, wl_output *, int32_t, int32_t, int32_t, int32_t, int32_t, const char *, const char *, int32_t g) { static_cast<Salida *>(y)->giro = g; },
        [](void *y, wl_output *, uint32_t f, int32_t w, int32_t h, int32_t) { if (f & WL_OUTPUT_MODE_CURRENT) { static_cast<Salida *>(y)->w = w; static_cast<Salida *>(y)->h = h; } },
        [](void *, wl_output *) {}, [](void *, wl_output *, int32_t) {},
        [](void *y, wl_output *, const char *n) { static_cast<Salida *>(y)->nombre = QString::fromUtf8(n); }, [](void *, wl_output *, const char *) {}};
    static const zxdg_output_v1_listener ox = {
        [](void *y, zxdg_output_v1 *, int32_t a, int32_t b) { static_cast<Salida *>(y)->r.moveTo(a, b); }, [](void *y, zxdg_output_v1 *, int32_t a, int32_t b) { static_cast<Salida *>(y)->r.setSize({a, b}); },
        [](void *, zxdg_output_v1 *) {}, [](void *, zxdg_output_v1 *, const char *) {}, [](void *, zxdg_output_v1 *, const char *) {}};
    auto *r = wl_display_get_registry(d);
    wl_registry_add_listener(r, &oye, &t);
    wl_display_roundtrip(d);
    for (auto &s : t.l) {
        wl_output_add_listener(s->o, &os, s.get());
        if (t.m) { s->x = zxdg_output_manager_v1_get_xdg_output(t.m, s->o); zxdg_output_v1_add_listener(s->x, &ox, s.get()); }
    }
    wl_display_roundtrip(d);
    wl_display_roundtrip(d);
    wl_display_disconnect(d); // y con ella, todo lo de arriba

    QString principal = hayGnome() ? principalGnome() : QString();
    if (principal.isEmpty() && qGuiApp->primaryScreen()) principal = qGuiApp->primaryScreen()->name();
    std::erase_if(t.l, [](const auto &s) { return s->w < 320 || s->h < 320 || s->r.isEmpty(); });
    for (auto &s : t.l) if (s->giro % 2) std::swap(s->w, s->h);
    std::stable_sort(t.l.begin(), t.l.end(), [&](const auto &a, const auto &b) { return (a->nombre == principal) > (b->nombre == principal); });
    QList<Monitor> l;
    bool igual = true;
    for (const auto &s : t.l) {
        if (l.size() == Monitor::Max) break;
        const double k = double(s->w) / s->r.width(), k0 = double(t.l[0]->w) / t.l[0]->r.width();
        igual = igual && std::abs(k - k0) < .01;
        l << Monitor{int(std::lround((s->r.x() - t.l[0]->r.x()) * k0)), int(std::lround((s->r.y() - t.l[0]->r.y()) * k0)), s->w, s->h, s->nombre};
    }
    // Con escalas distintas quedarían huecos o se pisarían: se ponen en fila, en el orden en que están
    if (!igual) {
        QList<int> orden;
        for (int i = 0; i < l.size(); ++i) orden << i;
        std::sort(orden.begin(), orden.end(), [&](int a, int b) { return t.l[size_t(a)]->r.x() < t.l[size_t(b)]->r.x(); });
        int x = 0;
        for (const int i : orden) { l[i].x = x; l[i].y = 0; x += l[i].w; }
        const int menos = l[0].x;
        for (auto &m : l) m.x -= menos;
    }
    return l;
}

// Para pintar solo cuando el escritorio lo pide: con la pantalla apagada no devuelve lo pintado, y esperarlo dejaría Pontella colgado
wl_callback *pedirCuadro(QWindow *w, void (*f)(void *), void *y)
{
    auto *s = pantallaWl() ? superficie(w) : nullptr;
    if (!s) return nullptr;
    static const wl_callback_listener oye = {[](void *y, wl_callback *, uint32_t) { auto *a = static_cast<Aviso *>(y); a->f(a->y); }};
    auto *c = wl_surface_frame(s);
    wl_callback_add_listener(c, &oye, new Aviso{f, y});
    return c;
}
void soltarCuadro(wl_callback *c)
{
    if (!c) return;
    delete static_cast<Aviso *>(wl_callback_get_user_data(c));
    wl_callback_destroy(c);
}

bool Captura::avisaDosCtrl() { return !dosCtrl().isEmpty(); }
bool Captura::hay() { return pantallaWl(); }
std::unique_ptr<Captura> Captura::crear() { return std::make_unique<CapturaWl>(); }
