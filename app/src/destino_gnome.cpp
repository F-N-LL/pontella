// Pantallas virtuales, teclado, ratón y portapapeles en GNOME (Mutter en Wayland), con las interfaces de su escritorio remoto.
// Las pantallas duran lo que dure la sesión de D-Bus: si Pontella se cierra de golpe, GNOME las quita solo.
#include "destino_linux.h"
#include "portapapeles.h"
#include "video_linux.h"
#include <QDBusArgument>
#include <QDBusConnectionInterface>
#include <QDBusMetaType>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QGuiApplication>
#include <QMap>
#include <QPointer>
#include <QRect>
#include <QThreadPool>
#include <QTimer>
#include <algorithm>
#include <cmath>
#include <fcntl.h>
#include <climits>
#include <poll.h>
#include <unistd.h>

namespace {
const QString Remoto = "org.gnome.Mutter.RemoteDesktop", Graba = "org.gnome.Mutter.ScreenCast", Coloca = "org.gnome.Mutter.DisplayConfig";
QDBusConnection bus() { return QDBusConnection::sessionBus(); }
QDBusMessage orden(const QString &serv, const QString &ruta, const QString &inter, const QString &que, const QVariantList &a = {})
{
    auto m = QDBusMessage::createMethodCall(serv, ruta, inter, que);
    m.setArguments(a);
    return m;
}

// --- lo que entiende org.gnome.Mutter.DisplayConfig
struct Modo { QString id; int w = 0, h = 0; double hz = 0, escala = 1; QList<double> escalas; QVariantMap mas; };
struct Fisico { QString salida, marca, modelo, serie; QList<Modo> modos; QVariantMap mas; };
struct Nombre { QString salida, marca, modelo, serie; };
struct Logico { int x = 0, y = 0; double escala = 1; uint giro = 0; bool principal = false; QList<Nombre> de; QVariantMap mas; };
struct Puesta { QString salida, modo; QVariantMap mas; };
struct Sitio { int x = 0, y = 0; double escala = 1; uint giro = 0; bool principal = false; QList<Puesta> de; };

const QDBusArgument &operator>>(const QDBusArgument &a, Modo &m) { a.beginStructure(); a >> m.id >> m.w >> m.h >> m.hz >> m.escala >> m.escalas >> m.mas; a.endStructure(); return a; }
const QDBusArgument &operator>>(const QDBusArgument &a, Fisico &f)
{
    a.beginStructure();
    a.beginStructure(); a >> f.salida >> f.marca >> f.modelo >> f.serie; a.endStructure();
    a.beginArray(); f.modos.clear(); while (!a.atEnd()) { Modo m; a >> m; f.modos << m; } a.endArray();
    a >> f.mas;
    a.endStructure();
    return a;
}
const QDBusArgument &operator>>(const QDBusArgument &a, Logico &l)
{
    a.beginStructure();
    a >> l.x >> l.y >> l.escala >> l.giro >> l.principal;
    a.beginArray(); l.de.clear(); while (!a.atEnd()) { Nombre n; a.beginStructure(); a >> n.salida >> n.marca >> n.modelo >> n.serie; a.endStructure(); l.de << n; } a.endArray();
    a >> l.mas;
    a.endStructure();
    return a;
}
QDBusArgument &operator<<(QDBusArgument &a, const Puesta &p) { a.beginStructure(); a << p.salida << p.modo << p.mas; a.endStructure(); return a; }
const QDBusArgument &operator>>(const QDBusArgument &a, Puesta &p) { a.beginStructure(); a >> p.salida >> p.modo >> p.mas; a.endStructure(); return a; }
QDBusArgument &operator<<(QDBusArgument &a, const Sitio &s) { a.beginStructure(); a << s.x << s.y << s.escala << s.giro << s.principal << s.de; a.endStructure(); return a; }
const QDBusArgument &operator>>(const QDBusArgument &a, Sitio &s) { a.beginStructure(); a >> s.x >> s.y >> s.escala >> s.giro >> s.principal >> s.de; a.endStructure(); return a; }
}
Q_DECLARE_METATYPE(Puesta)
Q_DECLARE_METATYPE(Sitio)

namespace {
struct Estado {
    uint serie = 0;
    QList<Fisico> fisicos;
    QList<Logico> logicos;
    bool logica = true; // las posiciones se cuentan ya escaladas
    bool bien = false;
    static Estado leer(const QDBusMessage &m)
    {
        Estado e;
        const auto a = m.arguments();
        if (m.type() != QDBusMessage::ReplyMessage || a.size() < 4) return e;
        e.serie = a[0].toUInt();
        const auto f = a[1].value<QDBusArgument>(), l = a[2].value<QDBusArgument>();
        f.beginArray(); while (!f.atEnd()) { Fisico x; f >> x; e.fisicos << x; } f.endArray();
        l.beginArray(); while (!l.atEnd()) { Logico x; l >> x; e.logicos << x; } l.endArray();
        e.logica = qdbus_cast<QVariantMap>(a[3]).value("layout-mode", 1u).toUInt() == 1;
        e.bien = true;
        return e;
    }
    static bool virtualMia(const QString &marca) { return marca == "MetaVendor" || marca == "MetaVendorVirtual"; }
    const Fisico *fisico(const QString &salida) const { for (const auto &f : fisicos) if (f.salida == salida) return &f; return nullptr; }
    static const Modo *actual(const Fisico &f)
    {
        for (const auto &m : f.modos) if (m.mas["is-current"].toBool()) return &m;
        for (const auto &m : f.modos) if (m.mas["is-preferred"].toBool()) return &m;
        return f.modos.isEmpty() ? nullptr : &f.modos[0];
    }
    QSize tam(const Logico &l) const
    {
        const auto *f = l.de.isEmpty() ? nullptr : fisico(l.de[0].salida);
        const auto *m = f ? actual(*f) : nullptr;
        if (!m) return {};
        QSize s(m->w, m->h);
        if (l.giro % 2) s.transpose();
        return logica ? QSize(int(std::lround(s.width() / l.escala)), int(std::lround(s.height() / l.escala))) : s;
    }
    // Las salidas virtuales, en el orden en que se crearon
    QStringList virtuales() const
    {
        QStringList l;
        for (const auto &f : fisicos) if (virtualMia(f.marca)) l << f.salida;
        std::sort(l.begin(), l.end(), [](const QString &a, const QString &b) { return a.size() != b.size() ? a.size() < b.size() : a < b; });
        return l;
    }
};

QStringList tipos(const QVariantMap &o)
{
    QStringList l;
    const auto v = o["mime-types"];
    // Viene como «(as)»
    if (v.userType() == qMetaTypeId<QDBusArgument>()) {
        const auto a = v.value<QDBusArgument>();
        if (a.currentType() == QDBusArgument::StructureType) { a.beginStructure(); a >> l; a.endStructure(); } else a >> l;
    } else l = v.toStringList();
    return l;
}

// GNOME no deja mirar el portapapeles a quien no está delante, salvo al escritorio remoto
class CopiasGnome : public SistemaCopias
{
    Q_OBJECT
public:
    explicit CopiasGnome(const QString &sesion) : m_sesion(sesion) {}
    void ofrecen(const QStringList &l, bool mia) { m_hay = mia ? QStringList() : l; if (!mia) Q_EMIT cambia(); }
    void poner(std::unique_ptr<QMimeData> m) override
    {
        m_puesto = std::move(m);
        auto f = m_puesto->formats();
        if (m_puesto->hasText() && !m_puesto->hasUrls()) f << "text/plain;charset=utf-8" << "UTF8_STRING";
        f.removeDuplicates();
        bus().call(orden(Remoto, m_sesion, Remoto + ".Session", "SetSelection", {QVariantMap{{"mime-types", f}}}), QDBus::NoBlock);
    }
    void leer(std::function<void(const QMimeData *)> listo) override
    {
        QStringList quiero;
        const auto alguno = [&](const QStringList &l) { for (const auto &q : l) if (m_hay.contains(q)) { quiero << q; return true; } return false; };
        if (!alguno({"text/uri-list"}) && alguno({"text/plain;charset=utf-8", "UTF8_STRING", "text/plain"})) alguno({"text/html"});
        if (quiero.isEmpty()) alguno({"image/png"});
        alguno({"x-kde-passwordManagerHint"});
        if (quiero.isEmpty()) { listo(nullptr); return; }
        QThreadPool::globalInstance()->start([yo = QPointer<CopiasGnome>(this), sesion = m_sesion, quiero, listo, vez = ++m_vez] {
            auto m = std::make_shared<QMimeData>();
            for (const auto &q : quiero) {
                const QDBusReply<QDBusUnixFileDescriptor> r = bus().call(orden(Remoto, sesion, Remoto + ".Session", "SelectionRead", {q}), QDBus::Block, 5000);
                if (!r.isValid()) { qWarning("portapapeles: %s", qPrintable(r.error().message())); return; }
                QByteArray d;
                if (!todo(r.value().fileDescriptor(), &d)) return;
                if (q.startsWith("text/plain") || q == "UTF8_STRING") m->setText(QString::fromUtf8(d)); else m->setData(q, d);
            }
            QMetaObject::invokeMethod(qApp, [yo, m, listo, vez] { if (yo && yo->m_vez == vez) listo(m.get()); }, Qt::QueuedConnection);
        });
    }
    // Un programa va a pegar
    void piden(const QString &formato, uint serie)
    {
        QByteArray d;
        if (m_puesto) d = formato.startsWith("text/plain") || formato == "UTF8_STRING" ? m_puesto->text().toUtf8() : m_puesto->data(formato);
        QThreadPool::globalInstance()->start([sesion = m_sesion, serie, d] {
            const QDBusReply<QDBusUnixFileDescriptor> r = bus().call(orden(Remoto, sesion, Remoto + ".Session", "SelectionWrite", {serie}), QDBus::Block, 5000);
            bool bien = r.isValid();
            if (bien) {
                const int f = r.value().fileDescriptor();
                fcntl(f, F_SETFL, fcntl(f, F_GETFL) | O_NONBLOCK);
                for (qsizetype i = 0; bien && i < d.size();) {
                    pollfd p{f, POLLOUT, 0};
                    const auto n = poll(&p, 1, 5000) == 1 ? write(f, d.constData() + i, size_t(d.size() - i)) : -1;
                    if (n > 0) i += n; else bien = false;
                }
            }
            bus().call(orden(Remoto, sesion, Remoto + ".Session", "SelectionWriteDone", {serie, bien}), QDBus::NoBlock);
        });
    }
private:
    static bool todo(int f, QByteArray *d)
    {
        fcntl(f, F_SETFL, fcntl(f, F_GETFL) | O_NONBLOCK);
        char b[65536];
        for (;;) {
            pollfd p{f, POLLIN, 0};
            if (poll(&p, 1, 5000) != 1) return false;
            const auto n = read(f, b, sizeof b);
            if (n == 0) return true;
            if (n < 0 || d->size() + n > Portapapeles::Tope) return false;
            d->append(b, n);
        }
    }
    const QString m_sesion;
    QStringList m_hay;
    std::unique_ptr<QMimeData> m_puesto;
    int m_vez = 0;
};

// Quien presta no tiene sesión de escritorio remoto: se abre una solo para el portapapeles
class CopiasSolas : public CopiasGnome
{
    Q_OBJECT
public:
    explicit CopiasSolas(const QString &s) : CopiasGnome(s), m_s(s)
    {
        bus().connect(Remoto, s, Remoto + ".Session", "SelectionOwnerChanged", this, SLOT(copiado(QVariantMap)));
        bus().connect(Remoto, s, Remoto + ".Session", "SelectionTransfer", this, SLOT(pegan(QString, uint)));
        bus().call(orden(Remoto, s, Remoto + ".Session", "Start"), QDBus::Block, 5000);
        bus().call(orden(Remoto, s, Remoto + ".Session", "EnableClipboard", {QVariantMap()}), QDBus::Block, 5000);
    }
    ~CopiasSolas() override { bus().call(orden(Remoto, m_s, Remoto + ".Session", "Stop"), QDBus::Block, 2000); }
private Q_SLOTS:
    void copiado(const QVariantMap &o) { ofrecen(tipos(o), o["session-is-owner"].toBool()); }
    void pegan(const QString &formato, uint serie) { piden(formato, serie); }
private:
    const QString m_s;
};

class DestinoGnome;
// Mutter dice por aquí en qué nodo de PipeWire está cada pantalla
class Hilo : public QObject
{
    Q_OBJECT
public:
    Hilo(DestinoGnome *d, int n) : m_d(d), m_n(n) {}
    int veces = 0; // que se ha vuelto a pedir
public Q_SLOTS:
    void nodo(uint id);
private:
    DestinoGnome *m_d;
    const int m_n;
};

class DestinoGnome : public Destino
{
    Q_OBJECT
public:
    explicit DestinoGnome(const QString &carpeta) : m_sitios(carpeta)
    {
        qDBusRegisterMetaType<Puesta>();
        qDBusRegisterMetaType<QList<Puesta>>();
        qDBusRegisterMetaType<Sitio>();
        qDBusRegisterMetaType<QList<Sitio>>();
        m_cambio.setSingleShot(true);
        m_cambio.setInterval(600);
        connect(&m_cambio, &QTimer::timeout, this, [this] { if (m_rep && m_colocado) estado([this](const Estado &e) { colocadas(e); }); });
        bus().connect(Coloca, "/org/gnome/Mutter/DisplayConfig", Coloca, "MonitorsChanged", &m_cambio, SLOT(start()));
        m_colocar.setSingleShot(true);
        m_colocar.setInterval(500);
        connect(&m_colocar, &QTimer::timeout, this, [this] { colocar(); });
    }
    ~DestinoGnome() override { cerrar(); }
    bool permiso() override { return true; }
    SistemaCopias *copias() override { return m_copias.get(); }

    bool abrir(const QList<Monitor> &l, QString *error) override
    {
        cerrar();
        const auto ruta = [error](const QDBusMessage &m) {
            const QDBusReply<QDBusObjectPath> r = bus().call(m, QDBus::Block, 5000);
            if (!r.isValid()) *error = tr("GNOME no deja crear pantallas: %1").arg(r.error().message());
            return r.isValid() ? r.value().path() : QString();
        };
        m_mano = ruta(orden(Remoto, "/org/gnome/Mutter/RemoteDesktop", Remoto, "CreateSession"));
        if (m_mano.isEmpty()) return false;
        const auto id = QDBusInterface(Remoto, m_mano, Remoto + ".Session", bus()).property("SessionId");
        const QString graba = m_graba = ruta(orden(Graba, "/org/gnome/Mutter/ScreenCast", Graba, "CreateSession", {QVariantMap{{"remote-desktop-session-id", id}}}));
        if (graba.isEmpty()) { m_mano.clear(); return false; }
        bus().connect(Remoto, m_mano, Remoto + ".Session", "Closed", this, SLOT(cerrada()));
        bus().connect(Remoto, m_mano, Remoto + ".Session", "SelectionOwnerChanged", this, SLOT(copiado(QVariantMap)));
        bus().connect(Remoto, m_mano, Remoto + ".Session", "SelectionTransfer", this, SLOT(piden(QString, uint)));
        for (int i = 0; i < l.size(); ++i) {
            const QString f = l[i].nombre.isEmpty() // el puntero, aparte
                ? ruta(orden(Graba, graba, Graba + ".Session", "RecordVirtual", {QVariantMap{{"cursor-mode", 2u}}}))
                : ruta(orden(Graba, graba, Graba + ".Session", "RecordMonitor", {l[i].nombre, QVariantMap{{"cursor-mode", 2u}}}));
            if (f.isEmpty()) { cerrar(); return false; }
            auto &p = m_l.emplace_back(new Virtual{.m = l[i], .flujo = f, .hilo = std::make_unique<Hilo>(this, i), .video = nullptr});
            if (!l[i].nombre.isEmpty()) ++m_rep;
            bus().connect(Graba, f, Graba + ".Stream", "PipeWireStreamAdded", p->hilo.get(), SLOT(nodo(uint)));
        }
        const auto r = bus().call(orden(Remoto, m_mano, Remoto + ".Session", "Start"), QDBus::Block, 5000);
        if (r.type() == QDBusMessage::ErrorMessage) { *error = tr("GNOME no deja crear pantallas: %1").arg(r.errorMessage()); cerrar(); return false; }
        m_copias = std::make_unique<CopiasGnome>(m_mano);
        mandar("EnableClipboard", {QVariantMap()});
        m_despierto = noDormir();
        m_aqui = m_porCentrar = m_colocado = false;
        m_intentos = 0;
        m_escala = 1;
        m_corral = {};
        m_colocar.start(m_rep == l.size() ? 0 : 500);
        return true;
    }
    void cerrar() override
    {
        if (m_mano.isEmpty()) return;
        recordar();
        m_colocar.stop();
        for (const auto c : std::exchange(m_teclas, {})) mandar("NotifyKeyboardKeycode", {uint(c), false});
        for (const auto c : std::exchange(m_botones, {})) mandar("NotifyPointerButton", {int(c), false});
        m_l.clear();
        m_rep = 0;
        bus().disconnect(Remoto, m_mano, Remoto + ".Session", "Closed", this, SLOT(cerrada()));
        bus().call(orden(Remoto, m_mano, Remoto + ".Session", "Stop"), QDBus::Block, 2000);
        m_mano.clear();
        m_copias.reset();
        m_despierto = QDBusUnixFileDescriptor();
    }
    void ver(int n) override { if (auto *p = de(n)) { p->ver = true; if (p->video) p->video->ver(true); } }
    void parar(int n) override { if (auto *p = de(n)) { p->ver = false; if (p->video) p->video->ver(false); } }
    void pausar(int n, bool si) override { if (auto *p = de(n); p && p->video) p->video->pausar(si); }

    void mover(int dx, int dy) override
    {
        // La imagen va en píxeles y GNOME cuenta ya escalado
        if (int n = 0; m_corral.hay()) {
            const auto q = m_corral.mover(dx / m_escala, dy / m_escala, &n) - m_rectos[n].topLeft();
            const auto &p = *m_l[size_t(n)];
            mandar("NotifyPointerMotionAbsolute", {p.flujo, q.x() * p.m.w / m_rectos[n].width(), q.y() * p.m.h / m_rectos[n].height()});
        } else mandar("NotifyPointerMotionRelative", {dx / m_escala, dy / m_escala});
    }
    void boton(quint16 c, bool si) override { pulsar(m_botones, c, si); mandar("NotifyPointerButton", {int(c), si}); }
    void tecla(quint16 c, bool si) override { pulsar(m_teclas, c, si); mandar("NotifyKeyboardKeycode", {uint(c), si}); }
    void rueda(int v, int h) override
    {
        // Los pasos enteros, como pasos: hay programas que no entienden otra cosa. Las ruedas finas, a trozos
        if (v % 120 == 0 && h % 120 == 0) {
            if (v) mandar("NotifyPointerAxisDiscrete", {0u, -v / 120});
            if (h) mandar("NotifyPointerAxisDiscrete", {1u, h / 120});
        } else mandar("NotifyPointerAxis", {h / 12., -v / 12., 2u});
    }
    void mando(bool aqui) override
    {
        if (m_mano.isEmpty() || m_aqui == aqui) return;
        m_aqui = aqui;
        centrar();
    }

    void nodo(int n, uint id)
    {
        auto *p = de(n);
        if (!p) return;
        if (!p->m.nombre.isEmpty()) QTimer::singleShot(3000, this, [p = QPointer(p->hilo.get())] { if (p) p->veces = 0; });
        p->video = std::make_unique<VideoPw>(id, QSize(p->m.w, p->m.h), !p->m.nombre.isEmpty());
        connect(p->video.get(), &VideoPw::paquete, this, [this, n](bool c, const QByteArray &d) { Q_EMIT paquete(n, c, d); });
        connect(p->video.get(), &VideoPw::fallo, this, [this](const QString &t) { if (!m_mano.isEmpty()) Q_EMIT perdido(tr("Se ha cortado la imagen de GNOME: %1").arg(t)); });
        if (!p->m.nombre.isEmpty()) connect(p->video.get(), &VideoPw::cortada, this, [this, n] { QTimer::singleShot(300, this, [this, n] { grabarOtraVez(n); }); }, Qt::QueuedConnection);
        if (p->ver) p->video->ver(true);
    }
    void grabarOtraVez(int n)
    {
        auto *p = de(n);
        if (!p || m_mano.isEmpty()) return;
        p->video.reset();
        const QDBusReply<QDBusObjectPath> r = bus().call(orden(Graba, m_graba, Graba + ".Session", "RecordMonitor", {p->m.nombre, QVariantMap{{"cursor-mode", 2u}}}), QDBus::Block, 5000);
        const int van = p->hilo->veces + 1;
        if (!r.isValid()) {
            if (van > 10) { Q_EMIT perdido(tr("Se ha cortado la imagen de GNOME: %1").arg(r.error().message())); return; }
            p->hilo->veces = van;
            QTimer::singleShot(500, this, [this, n] { grabarOtraVez(n); });
            return;
        }
        p->flujo = r.value().path();
        p->hilo = std::make_unique<Hilo>(this, n);
        p->hilo->veces = van;
        bus().connect(Graba, p->flujo, Graba + ".Stream", "PipeWireStreamAdded", p->hilo.get(), SLOT(nodo(uint)));
        bus().call(orden(Graba, p->flujo, Graba + ".Stream", "Start"), QDBus::NoBlock);
        m_cambio.start();
    }

private Q_SLOTS:
    void cerrada()
    {
        if (m_mano.isEmpty()) return;
        m_colocado = false;
        QMetaObject::invokeMethod(this, [this] { if (!m_mano.isEmpty()) Q_EMIT perdido(tr("GNOME ha quitado las pantallas.")); }, Qt::QueuedConnection);
    }
    void copiado(const QVariantMap &o) { if (m_copias) m_copias->ofrecen(tipos(o), o["session-is-owner"].toBool()); }
    void piden(const QString &formato, uint serie) { if (m_copias) m_copias->piden(formato, serie); }

private:
    struct Virtual {
        Monitor m;
        QString flujo;
        std::unique_ptr<Hilo> hilo;
        std::unique_ptr<VideoPw> video;
        bool ver = false;
    };
    static void pulsar(QList<quint16> &l, quint16 c, bool si) { l.removeAll(c); if (si) l << c; }
    Virtual *de(int n) { return n >= 0 && n < int(m_l.size()) ? m_l[size_t(n)].get() : nullptr; }
    void mandar(const QString &que, const QVariantList &a) { if (!m_mano.isEmpty()) bus().call(orden(Remoto, m_mano, Remoto + ".Session", que, a), QDBus::NoBlock); }
    template<class F> void estado(F f)
    {
        auto *w = new QDBusPendingCallWatcher(bus().asyncCall(orden(Coloca, "/org/gnome/Mutter/DisplayConfig", Coloca, "GetCurrentState")), this);
        connect(w, &QDBusPendingCallWatcher::finished, this, [this, w, f] { w->deleteLater(); if (const auto e = Estado::leer(w->reply()); e.bien && !m_mano.isEmpty()) f(e); });
    }
    QString firma() const { QList<Monitor> l; for (const auto &p : m_l) l << p->m; return Sitios::firma(l); }

    // Al llegar, el puntero va al monitor principal del otro; al irse, vuelve a uno de este equipo, donde se vea
    void centrar()
    {
        if (!m_colocado) { m_porCentrar = true; return; }
        m_porCentrar = false;
        const auto &p = *m_l[0];
        mandar("NotifyPointerMotionAbsolute", {p.flujo, p.m.w / 2., p.m.h / 2.});
        m_corral.centro();
        if (m_aqui || m_rep) return; // replicando, el suyo es el de este equipo
        estado([this](const Estado &e) {
            if (m_aqui) return;
            const auto v = e.virtuales();
            const Logico *de = nullptr, *a = nullptr;
            for (const auto &l : e.logicos) {
                if (l.de.isEmpty()) continue;
                if (!v.isEmpty() && l.de[0].salida == v[0]) de = &l; else if (!a && !v.contains(l.de[0].salida)) a = &l;
            }
            if (!de || !a) return;
            const QPointF c = QRectF(QPoint(de->x, de->y), e.tam(*de)).center(), d = QRectF(QPoint(a->x, a->y), e.tam(*a)).center();
            mandar("NotifyPointerMotionRelative", {d.x() - c.x(), d.y() - c.y()});
        });
    }
    // Como están en la mesa; las propias, a la izquierda y a la altura del borde de abajo del principal
    void colocar()
    {
        estado([this](const Estado &e) {
            const auto v = e.virtuales();
            if (v.size() < nuevas()) { if (++m_intentos < 20) m_colocar.start(); return; }
            if (!nuevas()) { colocadas(e); return; }
            QList<Sitio> l;
            const auto anade = [&](const Logico &o, int x, int y) {
                Sitio s{x, y, o.escala, o.giro, o.principal, {}};
                for (const auto &n : o.de) if (const auto *f = e.fisico(n.salida)) if (const auto *m = Estado::actual(*f)) s.de << Puesta{n.salida, m->id, {}};
                l << s;
            };
            const auto g = m_sitios.de(firma());
            QRect propias;
            QMap<QString, QPoint> donde;
            for (const auto &o : e.logicos) if (!o.de.isEmpty() && !v.contains(o.de[0].salida)) propias |= QRect(QPoint(o.x, o.y), e.tam(o));
            for (qsizetype i = 0; i < nuevas(); ++i) { const auto &m = m_l[size_t(i + m_rep)]->m; donde[v[i]] = {m.x, m.y}; }
            if (m_rep) alLado(e, &donde);
            for (const auto &o : e.logicos) {
                if (o.de.isEmpty()) continue;
                const QString s = o.de[0].salida;
                if (const qsizetype i = v.indexOf(s); i >= 0 && g.contains(QString::number(i))) { const auto q = g[QString::number(i)].toObject(); donde[s] = {q["x"].toInt(), q["y"].toInt()}; }
                else if (!v.contains(s) && (!m_rep || g.contains(s))) donde[s] = g.contains(s) ? QPoint(g[s].toObject()["x"].toInt(), g[s].toObject()["y"].toInt()) : QPoint(o.x - propias.right() - 1, o.y - propias.bottom() - 1 + m_l[0]->m.h);
            }
            QPoint menor(INT_MAX, INT_MAX);
            for (const auto &o : e.logicos) if (!o.de.isEmpty()) { const auto q = donde[o.de[0].salida]; menor = {std::min(menor.x(), q.x()), std::min(menor.y(), q.y())}; }
            for (const auto &o : e.logicos) if (!o.de.isEmpty()) { const auto q = donde[o.de[0].salida] - menor; anade(o, q.x(), q.y()); }
            QVariantMap mas;
            auto m = orden(Coloca, "/org/gnome/Mutter/DisplayConfig", Coloca, "ApplyMonitorsConfig");
            m.setArguments({e.serie, 1u, QVariant::fromValue(l), mas}); // 1: solo por ahora, sin tocar lo que el usuario tenga guardado
            auto *w = new QDBusPendingCallWatcher(bus().asyncCall(m), this);
            connect(w, &QDBusPendingCallWatcher::finished, this, [this, w] {
                w->deleteLater();
                if (w->isError()) {
                    qWarning("GNOME no ha colocado las pantallas: %s", qPrintable(w->error().message()));
                    if (++m_intentos < 20) { m_colocar.start(); return; } // han cambiado mientras tanto
                }
                if (m_rep) estado([this](const Estado &e) { colocadas(e); }); else colocadas({});
            });
        });
    }
    // Los monitores nuevos, junto al que se replica; los de este equipo no se mueven
    void alLado(const Estado &e, QMap<QString, QPoint> *donde)
    {
        const auto v = e.virtuales();
        QList<QRect> propios;
        QRect a;
        for (const auto &o : e.logicos) {
            if (o.de.isEmpty() || v.contains(o.de[0].salida)) continue;
            propios << QRect(QPoint(o.x, o.y), e.tam(o));
            (*donde)[o.de[0].salida] = {o.x, o.y};
            for (const auto &n : o.de) if (n.salida == m_l[0]->m.nombre) a = propios.last();
        }
        QList<Monitor> l;
        for (const auto &p : m_l) l << p->m;
        const auto s = Sitios::alLado(l, a, propios);
        for (qsizetype i = 0; i < s.size(); ++i) (*donde)[v[i]] = s[i];
    }
    void colocadas(const Estado &e)
    {
        m_colocado = true;
        if (m_rep && e.bien) {
            const auto v = e.virtuales();
            m_rectos.clear();
            for (size_t i = 0; i < m_l.size(); ++i) {
                const QString s = i < size_t(m_rep) ? m_l[i]->m.nombre : v.value(qsizetype(i) - m_rep);
                for (const auto &o : e.logicos) for (const auto &n : o.de) if (n.salida == s && m_rectos.size() == qsizetype(i)) {
                    m_rectos << QRectF(QPoint(o.x, o.y), e.tam(o));
                    const auto *f = e.fisico(s);
                    const auto *m = f && i < size_t(m_rep) ? Estado::actual(*f) : nullptr;
                    if (m) { m_l[i]->m.w = o.giro % 2 ? m->h : m->w; m_l[i]->m.h = o.giro % 2 ? m->w : m->h; }
                }
            }
            if (m_rectos.size() == qsizetype(m_l.size()) && m_rectos[0].width() > 0) {
                m_escala = m_l[0]->m.w / m_rectos[0].width();
                m_corral = {};
                if (m_rectos.size() < e.logicos.size()) m_corral.poner(m_rectos); // hay alguno que no se ve en el otro equipo
            }
        }
        // Al mover las pantallas GNOME se lleva el puntero con ellas un instante después
        if (m_porCentrar) QTimer::singleShot(300, this, [this] { if (!m_mano.isEmpty() && m_porCentrar) centrar(); });
    }
    qsizetype nuevas() const { return qsizetype(m_l.size()) - m_rep; }
    void recordar()
    {
        if (!std::exchange(m_colocado, false) || !nuevas()) return;
        const auto e = Estado::leer(bus().call(orden(Coloca, "/org/gnome/Mutter/DisplayConfig", Coloca, "GetCurrentState"), QDBus::Block, 1500));
        const auto v = e.virtuales();
        if (!e.bien || v.size() != nuevas()) return;
        QJsonObject o;
        for (const auto &l : e.logicos) if (!l.de.isEmpty()) {
            const auto i = v.indexOf(l.de[0].salida);
            o[i >= 0 ? QString::number(i) : l.de[0].salida] = QJsonObject{{"x", l.x}, {"y", l.y}};
        }
        if (o.size() == e.logicos.size() && o.size() > nuevas()) m_sitios.guardar(firma(), o);
    }

    const Sitios m_sitios;
    QString m_mano; // la sesión de escritorio remoto
    std::vector<std::unique_ptr<Virtual>> m_l;
    std::unique_ptr<CopiasGnome> m_copias;
    QList<quint16> m_teclas, m_botones;
    QTimer m_colocar, m_cambio;
    QString m_graba; // la sesión de grabación
    QDBusUnixFileDescriptor m_despierto;
    int m_rep = 0; // cuántas son réplicas; van las primeras
    double m_escala = 1;
    QList<QRectF> m_rectos;
    Corral m_corral;
    int m_intentos = 0;
    bool m_colocado = false, m_aqui = false, m_porCentrar = false;
};
void Hilo::nodo(uint id) { m_d->nodo(m_n, id); }
}

bool hayGnome()
{
    auto *i = bus().interface();
    return i && i->isServiceRegistered(Graba) && i->isServiceRegistered(Remoto) && qEnvironmentVariable("XDG_SESSION_TYPE", "wayland") == "wayland";
}
std::unique_ptr<SistemaCopias> copiasGnome()
{
    const QDBusReply<QDBusObjectPath> r = bus().call(orden(Remoto, "/org/gnome/Mutter/RemoteDesktop", Remoto, "CreateSession"), QDBus::Block, 5000);
    if (!r.isValid()) { qWarning("portapapeles: %s", qPrintable(r.error().message())); return nullptr; }
    return std::make_unique<CopiasSolas>(r.value().path());
}
QString principalGnome()
{
    const auto e = Estado::leer(bus().call(orden(Coloca, "/org/gnome/Mutter/DisplayConfig", Coloca, "GetCurrentState"), QDBus::Block, 2000));
    for (const auto &l : e.logicos) if (l.principal && !l.de.isEmpty()) return l.de[0].salida;
    return {};
}
std::unique_ptr<Destino> destinoGnome(const QString &carpeta) { return std::make_unique<DestinoGnome>(carpeta); }
#include "destino_gnome.moc"
