// Virtual displays, keyboard and mouse on KDE Plasma (KWin on Wayland).
// KWin only grants permission to the executable listed in its .desktop file (see ../instalar.sh)
#include "captura.h"
#include "destino_linux.h"
#include "wayland-fake-input-client-protocol.h"
#include "wayland-screencast-client-protocol.h"
#ifdef PONTELLA_KPIPEWIRE
#include <PipeWireEncodedStream>
using Video = PipeWireEncodedStream;
#else // before Plasma 6.8, KPipeWire cannot pause: encode like on GNOME
#include "video_linux.h"
using Video = VideoPw;
#endif
#include <QGuiApplication>
#include <QProcess>
#include <QScreen>
#include <QTimer>
#include <algorithm>
#include <cstring>
#include <map>

namespace {
#ifdef PONTELLA_KPIPEWIRE
constexpr uint32_t VersionCast = 6; // the version that reports serial numbers
#else
constexpr uint32_t VersionCast = 5; // a newer version would send events we don't handle here
#endif
class DestinoKwin;
struct Virtual {
    DestinoKwin *dueno = nullptr;
    int n = 0;
    Monitor m;
    zkde_screencast_stream_unstable_v1 *flujo = nullptr;
    quint64 serie = 0; // without KPipeWire, the node
    Video *video = nullptr;
    bool pedida = false;
    bool replica() const { return !m.nombre.isEmpty(); }
    QString nombre() const { return replica() ? m.nombre : QStringLiteral("Pontella-%1").arg(n + 1); }
};

class DestinoKwin : public Destino
{
    Q_DECLARE_TR_FUNCTIONS(DestinoKwin)
public:
    explicit DestinoKwin(const QString &carpeta) : m_sitios(carpeta)
    {
        m_colocar.setSingleShot(true);
        m_colocar.setInterval(700);
        connect(&m_colocar, &QTimer::timeout, this, [this] { colocar(); });
        m_cambio.setSingleShot(true);
        m_cambio.setInterval(500);
        connect(&m_cambio, &QTimer::timeout, this, [this] { cambiadas(); });
    }
    ~DestinoKwin() override { cerrar(); }
    bool permiso() override { return permisos(); }

    bool abrir(const QList<Monitor> &l, QString *error) override
    {
        cerrar();
        if (!permisos()) { *error = tr("KDE no da permiso a Pontella para crear pantallas. Hay que instalarlo, no solo abrirlo."); return false; }
        static zkde_screencast_stream_unstable_v1_listener oye{};
        oye.closed = [](void *d, auto *) { auto *y = static_cast<Virtual *>(d)->dueno; QMetaObject::invokeMethod(y, [y] { if (!y->m_l.empty()) Q_EMIT y->perdido(tr("KDE ha quitado la pantalla.")); }, Qt::QueuedConnection); };
#ifdef PONTELLA_KPIPEWIRE
        oye.created = [](void *, auto *, uint32_t) {};
        oye.failed = [](void *d, auto *, const char *e) { auto *y = static_cast<Virtual *>(d)->dueno; const auto t = QString::fromUtf8(e); QMetaObject::invokeMethod(y, [y, t] { if (!y->m_l.empty()) Q_EMIT y->perdido(tr("KDE no ha podido crear la pantalla: %1").arg(t)); }, Qt::QueuedConnection); };
        oye.serial = [](void *d, auto *, uint32_t a, uint32_t b) { auto *p = static_cast<Virtual *>(d); p->serie = quint64(a) << 32 | b; p->dueno->comprimir(*p); };
#else
        oye.created = [](void *d, auto *, uint32_t nodo) { auto *p = static_cast<Virtual *>(d); p->serie = nodo; p->dueno->comprimir(*p); };
#endif
        for (int i = 0; i < l.size(); ++i) {
            auto &p = m_l.emplace_back(new Virtual{.dueno = this, .n = i, .m = l[i]});
            if (p->replica()) {
                auto *s = pantalla(*p);
                auto *w = s ? s->nativeInterface<QNativeInterface::QWaylandScreen>() : nullptr;
                if (!w) { *error = tr("No se encuentra la pantalla %1.").arg(p->nombre()); m_l.pop_back(); cerrar(); return false; }
                p->flujo = zkde_screencast_unstable_v1_stream_output(m_cast, w->output(), ZKDE_SCREENCAST_UNSTABLE_V1_POINTER_EMBEDDED);
            } else p->flujo = zkde_screencast_unstable_v1_stream_virtual_output(m_cast, qPrintable(p->nombre()), p->m.w, p->m.h, wl_fixed_from_int(1), ZKDE_SCREENCAST_UNSTABLE_V1_POINTER_EMBEDDED);
            zkde_screencast_stream_unstable_v1_add_listener(p->flujo, &oye, p.get());
        }
        volcar();
        m_despierto = noDormir();
        m_aqui = m_porCentrar = false;
        acorralar();
        for (auto &p : m_l) if (auto *s = p->replica() ? pantalla(*p) : nullptr) connect(s, &QScreen::geometryChanged, &m_cambio, qOverload<>(&QTimer::start), Qt::UniqueConnection);
        m_intentos = 0;
        m_colocar.start();
        return true;
    }
    void cerrar() override
    {
        if (m_l.empty()) return;
        recordar();
        m_colocar.stop();
        for (const auto c : std::exchange(m_teclas, {})) org_kde_kwin_fake_input_keyboard_key(m_mano, c, 0);
        for (const auto c : std::exchange(m_botones, {})) org_kde_kwin_fake_input_button(m_mano, c, 0);
        for (auto &p : m_l) { quitarVideo(*p); zkde_screencast_stream_unstable_v1_close(p->flujo); } // "close" already destroys it
        m_l.clear();
        m_despierto = QDBusUnixFileDescriptor();
        volcar();
    }
    void ver(int n) override { if (auto *p = de(n)) { p->pedida = true; comprimir(*p); } }
    void parar(int n) override { if (auto *p = de(n)) { p->pedida = false; quitarVideo(*p); } }
    void pausar(int n, bool si) override { if (auto *p = de(n); p && p->video) {
#ifdef PONTELLA_KPIPEWIRE
        p->video->setEncoderPaused(si);
#else
        p->video->pausar(si);
#endif
    } }

    void mover(int dx, int dy) override
    {
        if (m_l.empty()) return;
        // Video is in pixels while KWin uses scaled coordinates
        const double k = m_l[0]->replica() ? m_escala : 1;
        if (int cual; m_corral.hay()) {
            const auto p = m_corral.mover(dx / k, dy / k, &cual);
            org_kde_kwin_fake_input_pointer_motion_absolute(m_mano, wl_fixed_from_double(p.x()), wl_fixed_from_double(p.y()));
        } else org_kde_kwin_fake_input_pointer_motion(m_mano, wl_fixed_from_double(dx / k), wl_fixed_from_double(dy / k));
        volcar();
    }
    void boton(quint16 c, bool si) override { if (m_l.empty()) return; pulsar(m_botones, c, si); org_kde_kwin_fake_input_button(m_mano, c, si); volcar(); }
    void tecla(quint16 c, bool si) override { if (m_l.empty()) return; pulsar(m_teclas, c, si); org_kde_kwin_fake_input_keyboard_key(m_mano, c, si); volcar(); }
    void rueda(int v, int h) override
    {
        if (m_l.empty()) return;
        if (v) org_kde_kwin_fake_input_axis(m_mano, 0, wl_fixed_from_double(-v / 12.));
        if (h) org_kde_kwin_fake_input_axis(m_mano, 1, wl_fixed_from_double(h / 12.));
        volcar();
    }
    // While control is on the other computer, its monitors don't show this one: leaving the pointer there would let the trackpad move an invisible one
    void mando(bool aqui) override
    {
        if (m_l.empty() || m_aqui == aqui) return;
        m_aqui = aqui;
        centrar();
    }

private:
    void centrar()
    {
        m_porCentrar = false;
        for (auto *s : QGuiApplication::screens()) {
            if (m_aqui || m_l[0]->replica() ? s != pantalla(*m_l[0]) : s->name().contains("Pontella-")) continue;
            m_corral.centro();
            const QPoint c = s->geometry().center();
            org_kde_kwin_fake_input_pointer_motion_absolute(m_mano, wl_fixed_from_int(c.x()), wl_fixed_from_int(c.y()));
            volcar();
            return;
        }
        m_porCentrar = true; // Qt hasn't seen the new screen yet
    }
    static QScreen *pantalla(const Virtual &p)
    {
        for (auto *s : QGuiApplication::screens()) if (p.replica() ? s->name() == p.nombre() : s->name().endsWith(p.nombre())) return s;
        return nullptr;
    }
    int nuevas() const { return int(std::count_if(m_l.begin(), m_l.end(), [](const auto &p) { return !p->replica(); })); }
    // One of the mirrored displays changed resolution or scale
    void cambiadas()
    {
        const auto l = Captura::monitores();
        for (auto &p : m_l) for (const auto &m : l) if (p->replica() && m.nombre == p->m.nombre && (m.w != p->m.w || m.h != p->m.h)) { p->m.w = m.w; p->m.h = m.h; comprimir(*p); }
        acorralar();
    }
    // When mirroring, the pointer never leaves what is visible
    void acorralar()
    {
        m_corral = {};
        if (m_l.empty() || !m_l[0]->replica()) return;
        QList<QRectF> l;
        for (const auto &p : m_l) if (auto *s = pantalla(*p)) l << s->geometry();
        if (!l.isEmpty()) m_escala = std::max(.1, m_l[0]->m.w / l[0].width());
        if (l.size() < QGuiApplication::screens().size()) m_corral.poner(l);
    }
    static wl_display *pantallaWl()
    {
        auto *n = qGuiApp->nativeInterface<QNativeInterface::QWaylandApplication>();
        return n ? n->display() : nullptr;
    }
    static void volcar() { if (auto *d = pantallaWl()) wl_display_flush(d); }
    static void pulsar(QList<quint16> &l, quint16 c, bool si) { l.removeAll(c); if (si) l << c; }
    Virtual *de(int n) { return n >= 0 && n < int(m_l.size()) ? m_l[size_t(n)].get() : nullptr; }

    bool permisos()
    {
        if (m_cast && m_mano) return true;
        auto *d = pantallaWl();
        if (!d) return false;
        static const wl_registry_listener rl = {[](void *yo, wl_registry *r, uint32_t id, const char *i, uint32_t v) {
            auto *p = static_cast<DestinoKwin *>(yo);
            if (!p->m_cast && !std::strcmp(i, zkde_screencast_unstable_v1_interface.name)) p->m_cast = static_cast<zkde_screencast_unstable_v1 *>(wl_registry_bind(r, id, &zkde_screencast_unstable_v1_interface, std::min<uint32_t>(v, VersionCast)));
            if (!p->m_mano && !std::strcmp(i, org_kde_kwin_fake_input_interface.name)) p->m_mano = static_cast<org_kde_kwin_fake_input *>(wl_registry_bind(r, id, &org_kde_kwin_fake_input_interface, std::min<uint32_t>(v, 4)));
        }, [](void *, wl_registry *, uint32_t) {}};
        auto *r = wl_display_get_registry(d);
        wl_registry_add_listener(r, &rl, this);
        wl_display_roundtrip(d);
        wl_registry_destroy(r); // don't call back into this object after it is gone
        if (!m_cast || !m_mano) return false;
        org_kde_kwin_fake_input_authenticate(m_mano, "Pontella", "Teclado y ratón de otro equipo");
        return true;
    }
    void quitarVideo(Virtual &p)
    {
        if (!p.video) return;
        p.video->disconnect(this);
#ifdef PONTELLA_KPIPEWIRE
        p.video->stop();
#else
        p.video->ver(false);
#endif
        p.video->deleteLater();
        p.video = nullptr;
    }
    void comprimir(Virtual &p)
    {
        if (!p.serie || !p.pedida) return;
        quitarVideo(p);
#ifdef PONTELLA_KPIPEWIRE
        auto *v = p.video = new Video(this);
        v->setObjectSerial(p.serie);
        v->setEncoder(PipeWireBaseEncodedStream::H264Main);
        v->setEncodingPreference(PipeWireBaseEncodedStream::Speed);
        v->setMaxFramerate(119);
        v->setMaxPendingFrames(3);
        v->setQuality(85);
        connect(v, &PipeWireEncodedStream::newPacket, this, [this, n = p.n](const PipeWireEncodedStream::Packet &k) { Q_EMIT paquete(n, k.isKeyFrame(), k.data()); });
        connect(v, &PipeWireBaseEncodedStream::errorFound, this, [n = p.n](const QString &e) { qWarning("pantalla %d: %s", n, qPrintable(e)); });
        v->start();
        // KPipeWire only honors the cap if changed at runtime; at its default (exact 60) it drops one in three frames due to rounding
        v->setMaxFramerate(120);
#else
        auto *v = p.video = new Video(quint32(p.serie), {p.m.w, p.m.h}, true, this);
        connect(v, &Video::paquete, this, [this, n = p.n](bool completa, const QByteArray &d) { Q_EMIT paquete(n, completa, d); });
        connect(v, &Video::fallo, this, [n = p.n](const QString &e) { qWarning("pantalla %d: %s", n, qPrintable(e)); });
        v->ver(true);
#endif
    }

    // --- layout: as arranged on the desk; local ones on the left. Repositioning in Settings is remembered.
    QString firma() const { QList<Monitor> l; for (const auto &p : m_l) l << p->m; return Sitios::firma(l); }
    void colocar()
    {
        if (m_l.empty()) return;
        int hay = 0;
        const QScreen *propia = nullptr;
        for (auto *s : QGuiApplication::screens()) { if (s->name().contains("Pontella-")) ++hay; else if (!propia) propia = s; }
        if (hay < nuevas()) { if (++m_intentos < 12) m_colocar.start(); return; }
        if (!nuevas()) { if (m_porCentrar) centrar(); return; }
        const auto g = m_sitios.de(firma());
        QStringList a;
        const auto poner = [&a](const QString &s, int x, int y, int prioridad) { a << QStringLiteral("output.%1.position.%2,%3").arg(s).arg(x).arg(y) << QStringLiteral("output.%1.priority.%2").arg(s).arg(prioridad); };
        if (!g.isEmpty()) {
            for (auto i = g.begin(); i != g.end(); ++i) { const auto q = i.value().toObject(); poner(i.key(), q["x"].toInt(), q["y"].toInt(), q["p"].toInt()); }
        } else if (const auto *en = m_l[0]->replica() ? pantalla(*m_l[0]) : nullptr) {
            QList<Monitor> l;
            QList<QRect> suyas;
            QList<QPair<QString, QPoint>> donde{{en->name(), en->geometry().topLeft()}};
            for (const auto &p : m_l) l << p->m;
            for (auto *s : QGuiApplication::screens()) if (!s->name().contains("Pontella-")) { suyas << s->geometry(); if (s != en) donde << qMakePair(s->name(), s->geometry().topLeft()); }
            const auto sitios = Sitios::alLado(l, en->geometry(), suyas);
            for (qsizetype i = 0; i < sitios.size(); ++i) donde << qMakePair("Virtual-" + m_l[size_t(l.size() - sitios.size() + i)]->nombre(), sitios[i]);
            QPoint menor = donde[0].second;
            for (const auto &d : donde) menor = {std::min(menor.x(), d.second.x()), std::min(menor.y(), d.second.y())};
            for (qsizetype i = 0; i < donde.size(); ++i) poner(donde[i].first, donde[i].second.x() - menor.x(), donde[i].second.y() - menor.y(), int(i) + 1);
        } else if (propia) {
            const QPoint yo(-propia->size().width(), m_l[0]->m.h - propia->size().height());
            QPoint menor = yo;
            for (const auto &p : m_l) { menor.setX(std::min(menor.x(), p->m.x)); menor.setY(std::min(menor.y(), p->m.y)); }
            poner(propia->name(), yo.x() - menor.x(), yo.y() - menor.y(), 1);
            for (const auto &p : m_l) poner("Virtual-" + p->nombre(), p->m.x - menor.x(), p->m.y - menor.y(), p->n + 2);
        }
        if (!a.isEmpty()) QProcess::startDetached("kscreen-doctor", a);
        QTimer::singleShot(4000, this, [this] { m_colocado = !m_l.empty(); acorralar(); });
        if (m_porCentrar) centrar();
    }
    void recordar()
    {
        if (!std::exchange(m_colocado, false)) return;
        QProcess q;
        q.start("kscreen-doctor", {"-j"});
        if (!q.waitForFinished(1500)) { qWarning("no se ha podido recordar la colocación: %s", qPrintable(q.errorString())); return; }
        QJsonObject o;
        for (const auto &v : QJsonDocument::fromJson(q.readAllStandardOutput()).object()["outputs"].toArray()) {
            const auto s = v.toObject();
            if (s["enabled"].toBool(true)) // virtual ones omit the field
                o[s["name"].toString()] = QJsonObject{{"x", s["pos"].toObject()["x"]}, {"y", s["pos"].toObject()["y"]}, {"p", s["priority"]}};
        }
        if (o.size() < nuevas() + 1) return; // incomplete: better keep the previous one
        m_sitios.guardar(firma(), o);
    }

    const Sitios m_sitios;
    zkde_screencast_unstable_v1 *m_cast = nullptr;
    org_kde_kwin_fake_input *m_mano = nullptr;
    std::vector<std::unique_ptr<Virtual>> m_l;
    QList<quint16> m_teclas, m_botones;
    QTimer m_colocar, m_cambio;
    QDBusUnixFileDescriptor m_despierto;
    Corral m_corral;
    double m_escala = 1;
    int m_intentos = 0;
    bool m_colocado = false, m_aqui = false, m_porCentrar = false;
};
}

bool hayKwin() { return qGuiApp->nativeInterface<QNativeInterface::QWaylandApplication>() && qEnvironmentVariable("XDG_CURRENT_DESKTOP").split(':').contains("KDE"); }
std::unique_ptr<Destino> destinoKwin(const QString &carpeta) { return std::make_unique<DestinoKwin>(carpeta); }
