// Virtual displays, keyboard, mouse and clipboard on GNOME (Mutter on Wayland), using its remote desktop interfaces.
// Displays live as long as the D-Bus session: if Pontella crashes, GNOME cleans them up.
#include "clipboard.h"
#include "target_linux.h"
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
#include <climits>
#include <cmath>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

namespace {
const QString RemoteSvc = "org.gnome.Mutter.RemoteDesktop", CastSvc = "org.gnome.Mutter.ScreenCast", DisplaySvc = "org.gnome.Mutter.DisplayConfig";
QDBusConnection bus() { return QDBusConnection::sessionBus(); }
QDBusMessage dbusCall(const QString &svc, const QString &path, const QString &iface, const QString &method, const QVariantList &args = {})
{
    auto m = QDBusMessage::createMethodCall(svc, path, iface, method);
    m.setArguments(args);
    return m;
}

// --- what org.gnome.Mutter.DisplayConfig expects
struct DisplayMode { QString id; int w = 0, h = 0; double hz = 0, scale = 1; QList<double> scales; QVariantMap props; };
struct PhysicalMonitor { QString connector, vendor, product, serial; QList<DisplayMode> modes; QVariantMap props; };
struct ConnectorInfo { QString connector, vendor, product, serial; };
struct LogicalMonitor { int x = 0, y = 0; double scale = 1; uint transform = 0; bool primary = false; QList<ConnectorInfo> monitors; QVariantMap props; };
struct MonitorConfig { QString connector, mode; QVariantMap props; };
struct LogicalConfig { int x = 0, y = 0; double scale = 1; uint transform = 0; bool primary = false; QList<MonitorConfig> monitors; };

const QDBusArgument &operator>>(const QDBusArgument &a, DisplayMode &m) { a.beginStructure(); a >> m.id >> m.w >> m.h >> m.hz >> m.scale >> m.scales >> m.props; a.endStructure(); return a; }
const QDBusArgument &operator>>(const QDBusArgument &a, PhysicalMonitor &f)
{
    a.beginStructure();
    a.beginStructure(); a >> f.connector >> f.vendor >> f.product >> f.serial; a.endStructure();
    a.beginArray(); f.modes.clear(); while (!a.atEnd()) { DisplayMode m; a >> m; f.modes << m; } a.endArray();
    a >> f.props;
    a.endStructure();
    return a;
}
const QDBusArgument &operator>>(const QDBusArgument &a, LogicalMonitor &l)
{
    a.beginStructure();
    a >> l.x >> l.y >> l.scale >> l.transform >> l.primary;
    a.beginArray(); l.monitors.clear(); while (!a.atEnd()) { ConnectorInfo n; a.beginStructure(); a >> n.connector >> n.vendor >> n.product >> n.serial; a.endStructure(); l.monitors << n; } a.endArray();
    a >> l.props;
    a.endStructure();
    return a;
}
QDBusArgument &operator<<(QDBusArgument &a, const MonitorConfig &p) { a.beginStructure(); a << p.connector << p.mode << p.props; a.endStructure(); return a; }
const QDBusArgument &operator>>(const QDBusArgument &a, MonitorConfig &p) { a.beginStructure(); a >> p.connector >> p.mode >> p.props; a.endStructure(); return a; }
QDBusArgument &operator<<(QDBusArgument &a, const LogicalConfig &s) { a.beginStructure(); a << s.x << s.y << s.scale << s.transform << s.primary << s.monitors; a.endStructure(); return a; }
const QDBusArgument &operator>>(const QDBusArgument &a, LogicalConfig &s) { a.beginStructure(); a >> s.x >> s.y >> s.scale >> s.transform >> s.primary >> s.monitors; a.endStructure(); return a; }
}
Q_DECLARE_METATYPE(MonitorConfig)
Q_DECLARE_METATYPE(LogicalConfig)

namespace {
struct DisplayState {
    uint serial = 0;
    QList<PhysicalMonitor> physical;
    QList<LogicalMonitor> logical;
    bool logicalLayout = true; // positions are already scaled
    bool valid = false;
    static DisplayState parse(const QDBusMessage &m)
    {
        DisplayState e;
        const auto a = m.arguments();
        if (m.type() != QDBusMessage::ReplyMessage || a.size() < 4) return e;
        e.serial = a[0].toUInt();
        const auto f = a[1].value<QDBusArgument>(), l = a[2].value<QDBusArgument>();
        f.beginArray(); while (!f.atEnd()) { PhysicalMonitor x; f >> x; e.physical << x; } f.endArray();
        l.beginArray(); while (!l.atEnd()) { LogicalMonitor x; l >> x; e.logical << x; } l.endArray();
        e.logicalLayout = qdbus_cast<QVariantMap>(a[3]).value("layout-mode", 1u).toUInt() == 1;
        e.valid = true;
        return e;
    }
    static bool isVirtual(const QString &vendor) { return vendor == "MetaVendor" || vendor == "MetaVendorVirtual"; }
    const PhysicalMonitor *findPhysical(const QString &connector) const { for (const auto &f : physical) if (f.connector == connector) return &f; return nullptr; }
    static const DisplayMode *currentMode(const PhysicalMonitor &f)
    {
        for (const auto &m : f.modes) if (m.props["is-current"].toBool()) return &m;
        for (const auto &m : f.modes) if (m.props["is-preferred"].toBool()) return &m;
        return f.modes.isEmpty() ? nullptr : &f.modes[0];
    }
    QSize logicalSize(const LogicalMonitor &l) const
    {
        const auto *f = l.monitors.isEmpty() ? nullptr : findPhysical(l.monitors[0].connector);
        const auto *m = f ? currentMode(*f) : nullptr;
        if (!m) return {};
        QSize s(m->w, m->h);
        if (l.transform % 2) s.transpose();
        return logicalLayout ? QSize(int(std::lround(s.width() / l.scale)), int(std::lround(s.height() / l.scale))) : s;
    }
    // Virtual outputs, in the order they were created
    QStringList virtualConnectors() const
    {
        QStringList l;
        for (const auto &f : physical) if (isVirtual(f.vendor)) l << f.connector;
        std::sort(l.begin(), l.end(), [](const QString &a, const QString &b) { return a.size() != b.size() ? a.size() < b.size() : a < b; });
        return l;
    }
};

QStringList mimeTypes(const QVariantMap &o)
{
    QStringList l;
    const auto v = o["mime-types"];
    // Arrives as "(as)"
    if (v.userType() == qMetaTypeId<QDBusArgument>()) {
        const auto a = v.value<QDBusArgument>();
        if (a.currentType() == QDBusArgument::StructureType) { a.beginStructure(); a >> l; a.endStructure(); } else a >> l;
    } else l = v.toStringList();
    return l;
}

// GNOME denies clipboard access to background apps, except remote desktop
class GnomeClipboard : public ClipboardBackend
{
    Q_OBJECT
public:
    explicit GnomeClipboard(const QString &session) : m_session(session) {}
    void onOffer(const QStringList &l, bool isOwner) { m_offered = isOwner ? QStringList() : l; if (!isOwner) Q_EMIT changed(); }
    void set(std::unique_ptr<QMimeData> m) override
    {
        m_data = std::move(m);
        auto f = m_data->formats();
        if (m_data->hasText() && !m_data->hasUrls()) f << "text/plain;charset=utf-8" << "UTF8_STRING";
        f.removeDuplicates();
        bus().call(dbusCall(RemoteSvc, m_session, RemoteSvc + ".Session", "SetSelection", {QVariantMap{{"mime-types", f}}}), QDBus::NoBlock);
    }
    void read(std::function<void(const QMimeData *)> done) override
    {
        QStringList wanted;
        const auto pick = [&](const QStringList &l) { for (const auto &q : l) if (m_offered.contains(q)) { wanted << q; return true; } return false; };
        if (!pick({"text/uri-list"}) && pick({"text/plain;charset=utf-8", "UTF8_STRING", "text/plain"})) pick({"text/html"});
        if (wanted.isEmpty()) pick({"image/png"});
        pick({"x-kde-passwordManagerHint"});
        if (wanted.isEmpty()) { done(nullptr); return; }
        QThreadPool::globalInstance()->start([self = QPointer<GnomeClipboard>(this), session = m_session, wanted, done, seq = ++m_seq] {
            auto m = std::make_shared<QMimeData>();
            for (const auto &q : wanted) {
                const QDBusReply<QDBusUnixFileDescriptor> r = bus().call(dbusCall(RemoteSvc, session, RemoteSvc + ".Session", "SelectionRead", {q}), QDBus::Block, 5000);
                if (!r.isValid()) { qWarning("clipboard: %s", qPrintable(r.error().message())); return; }
                QByteArray d;
                if (!readAll(r.value().fileDescriptor(), &d)) return;
                if (q.startsWith("text/plain") || q == "UTF8_STRING") m->setText(QString::fromUtf8(d)); else m->setData(q, d);
            }
            QMetaObject::invokeMethod(qApp, [self, m, done, seq] { if (self && self->m_seq == seq) done(m.get()); }, Qt::QueuedConnection);
        });
    }
    // An app is about to paste
    void onTransfer(const QString &mime, uint serial)
    {
        QByteArray d;
        if (m_data) d = mime.startsWith("text/plain") || mime == "UTF8_STRING" ? m_data->text().toUtf8() : m_data->data(mime);
        QThreadPool::globalInstance()->start([session = m_session, serial, d] {
            const QDBusReply<QDBusUnixFileDescriptor> r = bus().call(dbusCall(RemoteSvc, session, RemoteSvc + ".Session", "SelectionWrite", {serial}), QDBus::Block, 5000);
            bool ok = r.isValid();
            if (ok) {
                const int f = r.value().fileDescriptor();
                fcntl(f, F_SETFL, fcntl(f, F_GETFL) | O_NONBLOCK);
                for (qsizetype i = 0; ok && i < d.size();) {
                    pollfd p{f, POLLOUT, 0};
                    const auto n = poll(&p, 1, 5000) == 1 ? write(f, d.constData() + i, size_t(d.size() - i)) : -1;
                    if (n > 0) i += n; else ok = false;
                }
            }
            bus().call(dbusCall(RemoteSvc, session, RemoteSvc + ".Session", "SelectionWriteDone", {serial, ok}), QDBus::NoBlock);
        });
    }
private:
    static bool readAll(int f, QByteArray *d)
    {
        fcntl(f, F_SETFL, fcntl(f, F_GETFL) | O_NONBLOCK);
        char b[65536];
        for (;;) {
            pollfd p{f, POLLIN, 0};
            if (poll(&p, 1, 5000) != 1) return false;
            const auto n = read(f, b, sizeof b);
            if (n == 0) return true;
            if (n < 0 || d->size() + n > Clipboard::MaxSize) return false;
            d->append(b, n);
        }
    }
    const QString m_session;
    QStringList m_offered;
    std::unique_ptr<QMimeData> m_data;
    int m_seq = 0;
};

// The lending side has no remote desktop session: open one just for the clipboard
class StandaloneClipboard : public GnomeClipboard
{
    Q_OBJECT
public:
    explicit StandaloneClipboard(const QString &s) : GnomeClipboard(s), m_path(s)
    {
        bus().connect(RemoteSvc, s, RemoteSvc + ".Session", "SelectionOwnerChanged", this, SLOT(onOwnerChanged(QVariantMap)));
        bus().connect(RemoteSvc, s, RemoteSvc + ".Session", "SelectionTransfer", this, SLOT(onSelectionTransfer(QString, uint)));
        bus().call(dbusCall(RemoteSvc, s, RemoteSvc + ".Session", "Start"), QDBus::Block, 5000);
        bus().call(dbusCall(RemoteSvc, s, RemoteSvc + ".Session", "EnableClipboard", {QVariantMap()}), QDBus::Block, 5000);
    }
    ~StandaloneClipboard() override { bus().call(dbusCall(RemoteSvc, m_path, RemoteSvc + ".Session", "Stop"), QDBus::Block, 2000); }
private Q_SLOTS:
    void onOwnerChanged(const QVariantMap &o) { onOffer(mimeTypes(o), o["session-is-owner"].toBool()); }
    void onSelectionTransfer(const QString &mime, uint serial) { onTransfer(mime, serial); }
private:
    const QString m_path;
};

class GnomeTarget;
// Mutter tells us here which PipeWire node holds each screen
class StreamWatcher : public QObject
{
    Q_OBJECT
public:
    StreamWatcher(GnomeTarget *d, int n) : m_target(d), m_n(n) {}
    int retries = 0; // requested again
public Q_SLOTS:
    void onNode(uint id);
private:
    GnomeTarget *m_target;
    const int m_n;
};

class GnomeTarget : public Target
{
    Q_OBJECT
public:
    explicit GnomeTarget(const QString &dir) : m_layouts(dir)
    {
        qDBusRegisterMetaType<MonitorConfig>();
        qDBusRegisterMetaType<QList<MonitorConfig>>();
        qDBusRegisterMetaType<LogicalConfig>();
        qDBusRegisterMetaType<QList<LogicalConfig>>();
        m_changeTimer.setSingleShot(true);
        m_changeTimer.setInterval(600);
        connect(&m_changeTimer, &QTimer::timeout, this, [this] { if (m_mirrorCount && m_arranged) queryState([this](const DisplayState &e) { onArranged(e); }); });
        bus().connect(DisplaySvc, "/org/gnome/Mutter/DisplayConfig", DisplaySvc, "MonitorsChanged", &m_changeTimer, SLOT(start()));
        m_arrangeTimer.setSingleShot(true);
        m_arrangeTimer.setInterval(500);
        connect(&m_arrangeTimer, &QTimer::timeout, this, [this] { arrange(); });
    }
    ~GnomeTarget() override { close(); }
    bool hasPermission() override { return true; }
    ClipboardBackend *clipboardBackend() override { return m_clip.get(); }

    bool open(const QList<Monitor> &l, QString *error) override
    {
        close();
        const auto getPath = [error](const QDBusMessage &m) {
            const QDBusReply<QDBusObjectPath> r = bus().call(m, QDBus::Block, 5000);
            if (!r.isValid()) *error = tr("GNOME no deja crear pantallas: %1").arg(r.error().message());
            return r.isValid() ? r.value().path() : QString();
        };
        m_rdSession = getPath(dbusCall(RemoteSvc, "/org/gnome/Mutter/RemoteDesktop", RemoteSvc, "CreateSession"));
        if (m_rdSession.isEmpty()) return false;
        const auto id = QDBusInterface(RemoteSvc, m_rdSession, RemoteSvc + ".Session", bus()).property("SessionId");
        const QString cast = m_castSession = getPath(dbusCall(CastSvc, "/org/gnome/Mutter/ScreenCast", CastSvc, "CreateSession", {QVariantMap{{"remote-desktop-session-id", id}}}));
        if (cast.isEmpty()) { m_rdSession.clear(); return false; }
        bus().connect(RemoteSvc, m_rdSession, RemoteSvc + ".Session", "Closed", this, SLOT(onClosed()));
        bus().connect(RemoteSvc, m_rdSession, RemoteSvc + ".Session", "SelectionOwnerChanged", this, SLOT(onOwnerChanged(QVariantMap)));
        bus().connect(RemoteSvc, m_rdSession, RemoteSvc + ".Session", "SelectionTransfer", this, SLOT(onSelectionTransfer(QString, uint)));
        for (int i = 0; i < l.size(); ++i) {
            const QString f = l[i].name.isEmpty() // cursor separately
                ? getPath(dbusCall(CastSvc, cast, CastSvc + ".Session", "RecordVirtual", {QVariantMap{{"cursor-mode", 2u}}}))
                : getPath(dbusCall(CastSvc, cast, CastSvc + ".Session", "RecordMonitor", {l[i].name, QVariantMap{{"cursor-mode", 2u}}}));
            if (f.isEmpty()) { close(); return false; }
            auto &p = m_slots.emplace_back(new Slot{.mon = l[i], .streamPath = f, .watcher = std::make_unique<StreamWatcher>(this, i), .video = nullptr});
            if (!l[i].name.isEmpty()) ++m_mirrorCount;
            bus().connect(CastSvc, f, CastSvc + ".Stream", "PipeWireStreamAdded", p->watcher.get(), SLOT(onNode(uint)));
        }
        const auto r = bus().call(dbusCall(RemoteSvc, m_rdSession, RemoteSvc + ".Session", "Start"), QDBus::Block, 5000);
        if (r.type() == QDBusMessage::ErrorMessage) { *error = tr("GNOME no deja crear pantallas: %1").arg(r.errorMessage()); close(); return false; }
        m_clip = std::make_unique<GnomeClipboard>(m_rdSession);
        callSession("EnableClipboard", {QVariantMap()});
        m_inhibitFd = inhibitSleep();
        m_here = m_needCenter = m_arranged = false;
        m_attempts = 0;
        m_scale = 1;
        m_fence = {};
        m_arrangeTimer.start(m_mirrorCount == l.size() ? 0 : 500);
        return true;
    }
    void close() override
    {
        if (m_rdSession.isEmpty()) return;
        saveLayout();
        m_arrangeTimer.stop();
        for (const auto c : std::exchange(m_keys, {})) callSession("NotifyKeyboardKeycode", {uint(c), false});
        for (const auto c : std::exchange(m_buttons, {})) callSession("NotifyPointerButton", {int(c), false});
        m_slots.clear();
        m_mirrorCount = 0;
        bus().disconnect(RemoteSvc, m_rdSession, RemoteSvc + ".Session", "Closed", this, SLOT(onClosed()));
        bus().call(dbusCall(RemoteSvc, m_rdSession, RemoteSvc + ".Session", "Stop"), QDBus::Block, 2000);
        m_rdSession.clear();
        m_clip.reset();
        m_inhibitFd = QDBusUnixFileDescriptor();
    }
    void startVideo(int n) override { if (auto *p = slot(n)) { p->active = true; if (p->video) p->video->setActive(true); } }
    void stopVideo(int n) override { if (auto *p = slot(n)) { p->active = false; if (p->video) p->video->setActive(false); } }
    void setPaused(int n, bool on) override { if (auto *p = slot(n); p && p->video) p->video->setPaused(on); }

    void movePointer(int dx, int dy) override
    {
        // Video is in pixels while GNOME uses scaled coordinates
        if (int n = 0; m_fence.active()) {
            const auto q = m_fence.move(dx / m_scale, dy / m_scale, &n) - m_rects[n].topLeft();
            const auto &p = *m_slots[size_t(n)];
            callSession("NotifyPointerMotionAbsolute", {p.streamPath, q.x() * p.mon.w / m_rects[n].width(), q.y() * p.mon.h / m_rects[n].height()});
        } else callSession("NotifyPointerMotionRelative", {dx / m_scale, dy / m_scale});
    }
    void mouseButton(quint16 c, bool pressed) override { trackHeld(m_buttons, c, pressed); callSession("NotifyPointerButton", {int(c), pressed}); }
    void keyEvent(quint16 c, bool pressed) override { trackHeld(m_keys, c, pressed); callSession("NotifyKeyboardKeycode", {uint(c), pressed}); }
    void mouseWheel(int v, int h) override
    {
        // Whole steps as discrete steps: some apps don't handle smooth scroll. Fine wheels as fractions
        if (v % 120 == 0 && h % 120 == 0) {
            if (v) callSession("NotifyPointerAxisDiscrete", {0u, -v / 120});
            if (h) callSession("NotifyPointerAxisDiscrete", {1u, h / 120});
        } else callSession("NotifyPointerAxis", {h / 12., -v / 12., 2u});
    }
    void setControl(bool here) override
    {
        if (m_rdSession.isEmpty() || m_here == here) return;
        m_here = here;
        centerPointer();
    }

    void onPipeWireNode(int n, uint id)
    {
        auto *p = slot(n);
        if (!p) return;
        if (!p->mon.name.isEmpty()) QTimer::singleShot(3000, this, [w = QPointer(p->watcher.get())] { if (w) w->retries = 0; });
        p->video = std::make_unique<PwVideo>(id, QSize(p->mon.w, p->mon.h), !p->mon.name.isEmpty());
        connect(p->video.get(), &PwVideo::packet, this, [this, n](bool c, const QByteArray &d) { Q_EMIT packet(n, c, d); });
        connect(p->video.get(), &PwVideo::failed, this, [this](const QString &t) { if (!m_rdSession.isEmpty()) Q_EMIT lost(tr("Se ha cortado la imagen de GNOME: %1").arg(t)); });
        if (!p->mon.name.isEmpty()) connect(p->video.get(), &PwVideo::disconnected, this, [this, n] { QTimer::singleShot(300, this, [this, n] { rerecord(n); }); }, Qt::QueuedConnection);
        if (p->active) p->video->setActive(true);
    }
    void rerecord(int n)
    {
        auto *p = slot(n);
        if (!p || m_rdSession.isEmpty()) return;
        p->video.reset();
        const QDBusReply<QDBusObjectPath> r = bus().call(dbusCall(CastSvc, m_castSession, CastSvc + ".Session", "RecordMonitor", {p->mon.name, QVariantMap{{"cursor-mode", 2u}}}), QDBus::Block, 5000);
        const int tries = p->watcher->retries + 1;
        if (!r.isValid()) {
            if (tries > 10) { Q_EMIT lost(tr("Se ha cortado la imagen de GNOME: %1").arg(r.error().message())); return; }
            p->watcher->retries = tries;
            QTimer::singleShot(500, this, [this, n] { rerecord(n); });
            return;
        }
        p->streamPath = r.value().path();
        p->watcher = std::make_unique<StreamWatcher>(this, n);
        p->watcher->retries = tries;
        bus().connect(CastSvc, p->streamPath, CastSvc + ".Stream", "PipeWireStreamAdded", p->watcher.get(), SLOT(onNode(uint)));
        bus().call(dbusCall(CastSvc, p->streamPath, CastSvc + ".Stream", "Start"), QDBus::NoBlock);
        m_changeTimer.start();
    }

private Q_SLOTS:
    void onClosed()
    {
        if (m_rdSession.isEmpty()) return;
        m_arranged = false;
        QMetaObject::invokeMethod(this, [this] { if (!m_rdSession.isEmpty()) Q_EMIT lost(tr("GNOME ha quitado las pantallas.")); }, Qt::QueuedConnection);
    }
    void onOwnerChanged(const QVariantMap &o) { if (m_clip) m_clip->onOffer(mimeTypes(o), o["session-is-owner"].toBool()); }
    void onSelectionTransfer(const QString &mime, uint serial) { if (m_clip) m_clip->onTransfer(mime, serial); }

private:
    struct Slot {
        Monitor mon;
        QString streamPath;
        std::unique_ptr<StreamWatcher> watcher;
        std::unique_ptr<PwVideo> video;
        bool active = false;
    };
    static void trackHeld(QList<quint16> &l, quint16 c, bool pressed) { l.removeAll(c); if (pressed) l << c; }
    Slot *slot(int n) { return n >= 0 && n < int(m_slots.size()) ? m_slots[size_t(n)].get() : nullptr; }
    void callSession(const QString &method, const QVariantList &args) { if (!m_rdSession.isEmpty()) bus().call(dbusCall(RemoteSvc, m_rdSession, RemoteSvc + ".Session", method, args), QDBus::NoBlock); }
    template<class F> void queryState(F fn)
    {
        auto *w = new QDBusPendingCallWatcher(bus().asyncCall(dbusCall(DisplaySvc, "/org/gnome/Mutter/DisplayConfig", DisplaySvc, "GetCurrentState")), this);
        connect(w, &QDBusPendingCallWatcher::finished, this, [this, w, fn] { w->deleteLater(); if (const auto e = DisplayState::parse(w->reply()); e.valid && !m_rdSession.isEmpty()) fn(e); });
    }
    QString layoutSig() const { QList<Monitor> l; for (const auto &p : m_slots) l << p->mon; return Layouts::signature(l); }

    // On arrival, move pointer to the peer's primary monitor; on leaving, back to one on this computer where it's visible
    void centerPointer()
    {
        if (!m_arranged) { m_needCenter = true; return; }
        m_needCenter = false;
        const auto &p = *m_slots[0];
        callSession("NotifyPointerMotionAbsolute", {p.streamPath, p.mon.w / 2., p.mon.h / 2.});
        m_fence.center();
        if (m_here || m_mirrorCount) return; // when mirroring, its primary is this computer's
        queryState([this](const DisplayState &e) {
            if (m_here) return;
            const auto v = e.virtualConnectors();
            const LogicalMonitor *from = nullptr, *to = nullptr;
            for (const auto &l : e.logical) {
                if (l.monitors.isEmpty()) continue;
                if (!v.isEmpty() && l.monitors[0].connector == v[0]) from = &l; else if (!to && !v.contains(l.monitors[0].connector)) to = &l;
            }
            if (!from || !to) return;
            const QPointF c = QRectF(QPoint(from->x, from->y), e.logicalSize(*from)).center(), d = QRectF(QPoint(to->x, to->y), e.logicalSize(*to)).center();
            callSession("NotifyPointerMotionRelative", {d.x() - c.x(), d.y() - c.y()});
        });
    }
    // As arranged on the desk; local ones on the left, aligned with the primary's bottom edge
    void arrange()
    {
        queryState([this](const DisplayState &e) {
            const auto v = e.virtualConnectors();
            if (v.size() < virtualCount()) { if (++m_attempts < 20) m_arrangeTimer.start(); return; }
            if (!virtualCount()) { onArranged(e); return; }
            QList<LogicalConfig> l;
            const auto addLogical = [&](const LogicalMonitor &o, int x, int y) {
                LogicalConfig s{x, y, o.scale, o.transform, o.primary, {}};
                for (const auto &n : o.monitors) if (const auto *f = e.findPhysical(n.connector)) if (const auto *m = DisplayState::currentMode(*f)) s.monitors << MonitorConfig{n.connector, m->id, {}};
                l << s;
            };
            const auto saved = m_layouts.get(layoutSig());
            QRect localBounds;
            QMap<QString, QPoint> pos;
            for (const auto &o : e.logical) if (!o.monitors.isEmpty() && !v.contains(o.monitors[0].connector)) localBounds |= QRect(QPoint(o.x, o.y), e.logicalSize(o));
            for (qsizetype i = 0; i < virtualCount(); ++i) { const auto &m = m_slots[size_t(i + m_mirrorCount)]->mon; pos[v[i]] = {m.x, m.y}; }
            if (m_mirrorCount) placeBeside(e, &pos);
            for (const auto &o : e.logical) {
                if (o.monitors.isEmpty()) continue;
                const QString s = o.monitors[0].connector;
                if (const qsizetype i = v.indexOf(s); i >= 0 && saved.contains(QString::number(i))) { const auto q = saved[QString::number(i)].toObject(); pos[s] = {q["x"].toInt(), q["y"].toInt()}; }
                else if (!v.contains(s) && (!m_mirrorCount || saved.contains(s))) pos[s] = saved.contains(s) ? QPoint(saved[s].toObject()["x"].toInt(), saved[s].toObject()["y"].toInt()) : QPoint(o.x - localBounds.right() - 1, o.y - localBounds.bottom() - 1 + m_slots[0]->mon.h);
            }
            QPoint minPt(INT_MAX, INT_MAX);
            for (const auto &o : e.logical) if (!o.monitors.isEmpty()) { const auto q = pos[o.monitors[0].connector]; minPt = {std::min(minPt.x(), q.x()), std::min(minPt.y(), q.y())}; }
            for (const auto &o : e.logical) if (!o.monitors.isEmpty()) { const auto q = pos[o.monitors[0].connector] - minPt; addLogical(o, q.x(), q.y()); }
            QVariantMap extra;
            auto m = dbusCall(DisplaySvc, "/org/gnome/Mutter/DisplayConfig", DisplaySvc, "ApplyMonitorsConfig");
            m.setArguments({e.serial, 1u, QVariant::fromValue(l), extra}); // 1: temporary only, without touching the user's saved layout
            auto *w = new QDBusPendingCallWatcher(bus().asyncCall(m), this);
            connect(w, &QDBusPendingCallWatcher::finished, this, [this, w] {
                w->deleteLater();
                if (w->isError()) {
                    qWarning("GNOME did not arrange the displays: %s", qPrintable(w->error().message()));
                    if (++m_attempts < 20) { m_arrangeTimer.start(); return; } // changed meanwhile
                }
                if (m_mirrorCount) queryState([this](const DisplayState &e) { onArranged(e); }); else onArranged({});
            });
        });
    }
    // New monitors next to the mirrored one; this computer's own don't move
    void placeBeside(const DisplayState &e, QMap<QString, QPoint> *pos)
    {
        const auto v = e.virtualConnectors();
        QList<QRect> local;
        QRect mirrorRect;
        for (const auto &o : e.logical) {
            if (o.monitors.isEmpty() || v.contains(o.monitors[0].connector)) continue;
            local << QRect(QPoint(o.x, o.y), e.logicalSize(o));
            (*pos)[o.monitors[0].connector] = {o.x, o.y};
            for (const auto &n : o.monitors) if (n.connector == m_slots[0]->mon.name) mirrorRect = local.last();
        }
        QList<Monitor> l;
        for (const auto &p : m_slots) l << p->mon;
        const auto s = Layouts::placeBeside(l, mirrorRect, local);
        for (qsizetype i = 0; i < s.size(); ++i) (*pos)[v[i]] = s[i];
    }
    void onArranged(const DisplayState &e)
    {
        m_arranged = true;
        if (m_mirrorCount && e.valid) {
            const auto v = e.virtualConnectors();
            m_rects.clear();
            for (size_t i = 0; i < m_slots.size(); ++i) {
                const QString s = i < size_t(m_mirrorCount) ? m_slots[i]->mon.name : v.value(qsizetype(i) - m_mirrorCount);
                for (const auto &o : e.logical) for (const auto &n : o.monitors) if (n.connector == s && m_rects.size() == qsizetype(i)) {
                    m_rects << QRectF(QPoint(o.x, o.y), e.logicalSize(o));
                    const auto *f = e.findPhysical(s);
                    const auto *m = f && i < size_t(m_mirrorCount) ? DisplayState::currentMode(*f) : nullptr;
                    if (m) { m_slots[i]->mon.w = o.transform % 2 ? m->h : m->w; m_slots[i]->mon.h = o.transform % 2 ? m->w : m->h; }
                }
            }
            if (m_rects.size() == qsizetype(m_slots.size()) && m_rects[0].width() > 0) {
                m_scale = m_slots[0]->mon.w / m_rects[0].width();
                m_fence = {};
                if (m_rects.size() < e.logical.size()) m_fence.setBounds(m_rects); // some aren't shown on the other computer
            }
        }
        // Moving displays makes GNOME pull the pointer along a moment later
        if (m_needCenter) QTimer::singleShot(300, this, [this] { if (!m_rdSession.isEmpty() && m_needCenter) centerPointer(); });
    }
    qsizetype virtualCount() const { return qsizetype(m_slots.size()) - m_mirrorCount; }
    void saveLayout()
    {
        if (!std::exchange(m_arranged, false) || !virtualCount()) return;
        const auto e = DisplayState::parse(bus().call(dbusCall(DisplaySvc, "/org/gnome/Mutter/DisplayConfig", DisplaySvc, "GetCurrentState"), QDBus::Block, 1500));
        const auto v = e.virtualConnectors();
        if (!e.valid || v.size() != virtualCount()) return;
        QJsonObject o;
        for (const auto &l : e.logical) if (!l.monitors.isEmpty()) {
            const auto i = v.indexOf(l.monitors[0].connector);
            o[i >= 0 ? QString::number(i) : l.monitors[0].connector] = QJsonObject{{"x", l.x}, {"y", l.y}};
        }
        if (o.size() == e.logical.size() && o.size() > virtualCount()) m_layouts.save(layoutSig(), o);
    }

    const Layouts m_layouts;
    QString m_rdSession; // remote desktop session
    std::vector<std::unique_ptr<Slot>> m_slots;
    std::unique_ptr<GnomeClipboard> m_clip;
    QList<quint16> m_keys, m_buttons;
    QTimer m_arrangeTimer, m_changeTimer;
    QString m_castSession; // screencast session
    QDBusUnixFileDescriptor m_inhibitFd;
    int m_mirrorCount = 0; // how many are mirrors; they go first
    double m_scale = 1;
    QList<QRectF> m_rects;
    PointerFence m_fence;
    int m_attempts = 0;
    bool m_arranged = false, m_here = false, m_needCenter = false;
};
void StreamWatcher::onNode(uint id) { m_target->onPipeWireNode(m_n, id); }
}

bool hasGnome()
{
    auto *i = bus().interface();
    return i && i->isServiceRegistered(CastSvc) && i->isServiceRegistered(RemoteSvc) && qEnvironmentVariable("XDG_SESSION_TYPE", "wayland") == "wayland";
}
std::unique_ptr<ClipboardBackend> createGnomeClipboard()
{
    const QDBusReply<QDBusObjectPath> r = bus().call(dbusCall(RemoteSvc, "/org/gnome/Mutter/RemoteDesktop", RemoteSvc, "CreateSession"), QDBus::Block, 5000);
    if (!r.isValid()) { qWarning("clipboard: %s", qPrintable(r.error().message())); return nullptr; }
    return std::make_unique<StandaloneClipboard>(r.value().path());
}
QString gnomePrimaryMonitor()
{
    const auto e = DisplayState::parse(bus().call(dbusCall(DisplaySvc, "/org/gnome/Mutter/DisplayConfig", DisplaySvc, "GetCurrentState"), QDBus::Block, 2000));
    for (const auto &l : e.logical) if (l.primary && !l.monitors.isEmpty()) return l.monitors[0].connector;
    return {};
}
std::unique_ptr<Target> createGnomeTarget(const QString &dir) { return std::make_unique<GnomeTarget>(dir); }
#include "target_gnome.moc"
