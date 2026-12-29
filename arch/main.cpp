// tahoe-puente: another PC's monitors, keyboard, mouse and camera, as if plugged in here.
// Listens on the local network; only the PC with the certificate is allowed in (see ../certificates.sh).
#include "audio.h"
#include "camera.h"
#include "clipboard.h"
#include "wayland-fake-input-client-protocol.h"
#include "wayland-screencast-client-protocol.h"
#include <PipeWireEncodedStream>
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusReply>
#include <QDBusUnixFileDescriptor>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QProcess>
#include <QSaveFile>
#include <QScreen>
#include <QSslConfiguration>
#include <QSslKey>
#include <QSslServer>
#include <QSslSocket>
#include <QStandardPaths>
#include <QTimer>
#include <QtEndian>
#include <algorithm>
#include <cstring>

static constexpr quint16 DefaultPort = 47800;
// Legacy config directory kept for compatibility
static QString configPath(const char *n) { return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/tahoe/puente/" + n; }
template<typename T> static T readLe(const QByteArray &b, int i) { return i + int(sizeof(T)) <= b.size() ? qFromLittleEndian<T>(b.constData() + i) : T(0); }

static char byteAt(const QByteArray &b, int i) { return i < b.size() ? b[i] : 0; }

// Camera controls, for the Camera app (D-Bus interface and method names kept for compatibility)
class CameraControls : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.tahoe.Puente.Camara")
public:
    explicit CameraControls(Camera *c) : QObject(c), m_c(c) { connect(c, &Camera::changed, this, [this] { Q_EMIT Cambia(m_c->state()); }); }
public Q_SLOTS:
    Q_SCRIPTABLE QString Estado() { return m_c->state(); }
    Q_SCRIPTABLE void Ajustar(const QString &json) { m_c->adjust(QJsonDocument::fromJson(json.toUtf8()).object()); }
Q_SIGNALS:
    Q_SCRIPTABLE void Cambia(const QString &json);
private:
    Camera *m_c;
};

class Bridge;
struct Display {
    Bridge *bridge = nullptr;
    int n = 0, w = 0, h = 0, x = 0, y = 0;
    zkde_screencast_stream_unstable_v1 *stream = nullptr;
    quint64 serial = 0;
    PipeWireEncodedStream *video = nullptr;
    QPointer<QSslSocket> out;
    // Virtual output prefix kept for compatibility with saved layouts
    QString name() const { return QStringLiteral("Puente-%1").arg(n + 1); }
};

// Messages: 1-byte type, 4-byte length, then payload
static void sendPacket(QSslSocket *s, char type, const QByteArray &d = {})
{
    if (!s) return;
    char c[5] = {type};
    qToLittleEndian(quint32(d.size()), c + 1);
    s->write(c, 5);
    s->write(d);
    s->flush();
}

class Bridge : public QObject
{
    Q_OBJECT
public:
    bool start(wl_display *d)
    {
        static const wl_registry_listener rl = {[](void *self, wl_registry *r, uint32_t id, const char *i, uint32_t v) {
            auto *p = static_cast<Bridge *>(self);
            if (!std::strcmp(i, zkde_screencast_unstable_v1_interface.name)) p->m_cast = static_cast<zkde_screencast_unstable_v1 *>(wl_registry_bind(r, id, &zkde_screencast_unstable_v1_interface, std::min<uint32_t>(v, zkde_screencast_unstable_v1_interface.version)));
            if (!std::strcmp(i, org_kde_kwin_fake_input_interface.name)) p->m_input = static_cast<org_kde_kwin_fake_input *>(wl_registry_bind(r, id, &org_kde_kwin_fake_input_interface, std::min<uint32_t>(v, 4)));
        }, [](void *, wl_registry *, uint32_t) {}};
        wl_registry_add_listener(wl_display_get_registry(d), &rl, this);
        wl_display_roundtrip(d);
        if (!m_cast || !m_input) { qWarning("KWin denied permission (is org.tahoe.puente.desktop installed?)"); return false; }
        org_kde_kwin_fake_input_authenticate(m_input, "Puente", "PC keyboard and mouse");

        const auto ca = QSslCertificate::fromPath(configPath("ca.pem"));
        const auto selfCert = QSslCertificate::fromPath(configPath("arch.pem"));
        QFile k(configPath("arch.key"));
        if (ca.isEmpty() || selfCert.isEmpty() || !k.open(QIODevice::ReadOnly)) { qWarning("missing certificates in %s", qPrintable(configPath(""))); return false; }
        auto c = QSslConfiguration::defaultConfiguration();
        c.setProtocol(QSsl::TlsV1_3OrLater);
        c.setCaCertificates(ca);
        c.setLocalCertificate(selfCert.first());
        c.setPrivateKey(QSslKey(&k, QSsl::Ec));
        c.setPeerVerifyMode(QSslSocket::VerifyPeer); // no entry without the PC's certificate
        m_server.setSslConfiguration(c);
        m_server.setHandshakeTimeout(4000);
        connect(&m_server, &QSslServer::pendingConnectionAvailable, this, &Bridge::onIncoming);
        const quint16 port = qEnvironmentVariableIntValue("TAHOE_PUENTE_PUERTO") ? quint16(qEnvironmentVariableIntValue("TAHOE_PUENTE_PUERTO")) : DefaultPort;
        if (!m_server.listen(QHostAddress::AnyIPv4, port)) { qWarning("port %u in use", port); return false; }
        connect(&m_camera, &Camera::needed, this, [this](bool on) { sendPacket(m_control, 'c', QByteArray(1, on ? 1 : 0)); });
        connect(&m_camera, &Camera::setControls, this, [this](const QByteArray &j) { sendPacket(m_control, 'a', j); });
        QDBusConnection::sessionBus().registerObject("/Camara", new CameraControls(&m_camera), QDBusConnection::ExportScriptableContents);
        QDBusConnection::sessionBus().registerService("org.tahoe.Puente");
        connect(&m_audio, &Audio::audioOut, this, [this](const QByteArray &d) {
            // If Wi-Fi stalls, better drop a chunk than lag from then on
            if (m_audioSock && m_audioSock->bytesToWrite() + m_audioSock->encryptedBytesToWrite() < 40000) sendPacket(m_audioSock, 's', d);
        });
        connect(&m_audio, &Audio::micActive, this, [this](bool on) { sendPacket(m_audioSock, 'm', QByteArray(1, on ? 1 : 0)); });
        connect(&m_clipboard, &Clipboard::copied, this, [this](const QByteArray &d) { sendPacket(m_clipSock, 'p', d); });
        m_heartbeat.setInterval(1000);
        connect(&m_heartbeat, &QTimer::timeout, this, [this] { if (m_heard.elapsed() > 5000) close("PC stopped responding"); });
        m_placeTimer.setSingleShot(true);
        m_placeTimer.setInterval(700);
        connect(&m_placeTimer, &QTimer::timeout, this, &Bridge::placeDisplays);
        qInfo("listening on %u", port);
        return true;
    }
    ~Bridge() override { close("exit"); }

private:
    void onIncoming()
    {
        while (auto *s = qobject_cast<QSslSocket *>(m_server.nextPendingConnection())) {
            // TLS already checked the signature; here we also require it to be the PC's certificate and no other
            if (s->peerCertificate().subjectInfo(QSslCertificate::CommonName).value(0) != "tahoe-puente-pc") { s->abort(); s->deleteLater(); continue; }
            s->setSocketOption(QAbstractSocket::LowDelayOption, 1);
            connect(s, &QSslSocket::disconnected, this, [this, s] { if (s == m_control) close("PC disconnected"); s->deleteLater(); });
            connect(s, &QSslSocket::readyRead, this, [this, s] { onReadyRead(s); });
            onReadyRead(s);
        }
    }
    void onReadyRead(QSslSocket *s)
    {
        for (;;) {
            if (s->bytesAvailable() < 5) return;
            const QByteArray c = s->peek(5);
            const quint32 n = readLe<quint32>(c, 1);
            if (n > (s == m_clipSock ? 110u << 20 : 8u << 20)) { s->abort(); return; }
            if (s->bytesAvailable() < qint64(5 + n)) return;
            s->read(5);
            onMessage(s, c[0], s->read(n));
            if (!s->isOpen()) return;
        }
    }
    void onMessage(QSslSocket *s, char t, const QByteArray &d)
    {
        if (t == 'H') { open(s, QJsonDocument::fromJson(d).object()); return; }
        if (t == 'S') { if (m_audioSock && m_audioSock != s) m_audioSock->disconnectFromHost(); m_audioSock = s; sendPacket(s, 'm', QByteArray(1, m_audio.micInUse() ? 1 : 0)); return; }
        if (t == 'n' && s == m_audioSock) { m_audio.pushVoice(d); return; }
        if (t == 'L') { if (m_clipSock && m_clipSock != s) m_clipSock->disconnectFromHost(); m_clipSock = s; m_clipboard.setEnabled(true); connect(s, &QObject::destroyed, this, [this] { if (!m_clipSock) m_clipboard.setEnabled(false); }); return; }
        if (t == 'p' && s == m_clipSock) { m_clipboard.receive(d); return; }
        if (t == 'V') { attachVideo(s, quint8(byteAt(d, 0))); return; }
        if (s != m_control) return;
        m_heard.restart();
        switch (t) {
        case 'P': sendPacket(s, 'P', d); break;
        case 'M': org_kde_kwin_fake_input_pointer_motion(m_input, wl_fixed_from_int(readLe<qint16>(d, 0)), wl_fixed_from_int(readLe<qint16>(d, 2))); break;
        case 'B': trackKey(m_buttons, readLe<quint16>(d, 0), byteAt(d, 2)); org_kde_kwin_fake_input_button(m_input, readLe<quint16>(d, 0), byteAt(d, 2) ? 1 : 0); break;
        case 'W': {
            const double v = readLe<qint16>(d, 0) / 120. * 10, h = readLe<qint16>(d, 2) / 120. * 10;
            if (v) org_kde_kwin_fake_input_axis(m_input, 0, wl_fixed_from_double(-v));
            if (h) org_kde_kwin_fake_input_axis(m_input, 1, wl_fixed_from_double(h));
            break; }
        case 'K': trackKey(m_keys, readLe<quint16>(d, 0), byteAt(d, 2)); org_kde_kwin_fake_input_keyboard_key(m_input, readLe<quint16>(d, 0), byteAt(d, 2) ? 1 : 0); break;
        case 'T': setControl(byteAt(d, 0)); break;
        case 'C': m_camera.pushFrame(d); break;
        case 'I': m_camera.onReport(QJsonDocument::fromJson(d).object()); break;
        default: return;
        }
        wl_display_flush(qGuiApp->nativeInterface<QNativeInterface::QWaylandApplication>()->display());
    }
    // With the mouse on Windows, the PC's monitors don't show Arch: leaving the pointer there would let the trackpad move an invisible one
    void setControl(bool here)
    {
        if (m_here == here) return;
        m_here = here;
        for (auto *s : QGuiApplication::screens()) {
            if (here ? !s->name().endsWith("Puente-1") : s->name().contains("Puente-")) continue;
            const QPoint c = s->geometry().center();
            org_kde_kwin_fake_input_pointer_motion_absolute(m_input, wl_fixed_from_int(c.x()), wl_fixed_from_int(c.y()));
            return;
        }
    }
    static void trackKey(QList<quint16> &l, quint16 c, bool on) { l.removeAll(c); if (on) l << c; }

    // A PC connects: its displays appear
    void open(QSslSocket *s, const QJsonObject &o)
    {
        close("another connection arrived");
        m_control = s;
        m_here = true;
        m_heard.start();
        m_heartbeat.start();
        static zkde_screencast_stream_unstable_v1_listener sl{};
        sl.closed = [](void *d, auto *) { auto *p = static_cast<Display *>(d); QMetaObject::invokeMethod(p->bridge, [y = p->bridge] { y->close("KWin removed the display"); }, Qt::QueuedConnection); };
        sl.created = [](void *, auto *, uint32_t) {};
        sl.failed = [](void *d, auto *, const char *e) { qWarning("display %d: %s", static_cast<Display *>(d)->n, e); };
        sl.serial = [](void *d, auto *, uint32_t a, uint32_t b) { auto *p = static_cast<Display *>(d); p->serial = quint64(a) << 32 | b; p->bridge->startEncoding(p); };
        // Wire JSON key "pantallas" kept for compatibility with the Windows client
        const auto l = o["pantallas"].toArray();
        for (int i = 0; i < std::min<int>(4, l.size()); ++i) {
            const auto q = l[i].toObject();
            auto *p = new Display{.bridge = this, .n = i, .w = std::clamp(q["w"].toInt(), 640, 4096), .h = std::clamp(q["h"].toInt(), 480, 4096), .x = q["x"].toInt(), .y = q["y"].toInt()};
            m_displays << p;
            p->stream = zkde_screencast_unstable_v1_stream_virtual_output(m_cast, qPrintable(p->name()), p->w, p->h, wl_fixed_from_int(1), ZKDE_SCREENCAST_UNSTABLE_V1_POINTER_EMBEDDED);
            zkde_screencast_stream_unstable_v1_add_listener(p->stream, &sl, p);
        }
        QDBusInterface lg("org.freedesktop.login1", "/org/freedesktop/login1", "org.freedesktop.login1.Manager", QDBusConnection::systemBus());
        if (const QDBusReply<QDBusUnixFileDescriptor> r = lg.call("Inhibit", "sleep:idle", "Puente", "Using PC monitors", "block"); r.isValid()) m_awake = r.value();
        setWifi(true);
        m_camera.setConnected(true);
        m_audio.setConnected(true);
        m_placeTimer.start();
        sendPacket(s, 'R');
        qInfo("connected: %lld displays", (long long)m_displays.size());
    }
    void close(const char *reason)
    {
        if (m_displays.isEmpty() && !m_control) return;
        qInfo("disconnected: %s", reason);
        rememberLayout();
        m_heartbeat.stop();
        m_placeTimer.stop();
        // Don't leave any key held down
        for (const auto c : std::exchange(m_keys, {})) org_kde_kwin_fake_input_keyboard_key(m_input, c, 0);
        for (const auto c : std::exchange(m_buttons, {})) org_kde_kwin_fake_input_button(m_input, c, 0);
        m_camera.setConnected(false);
        m_audio.setConnected(false);
        for (auto *p : std::exchange(m_displays, {})) {
            if (p->out) p->out->disconnectFromHost();
            if (p->video) { p->video->disconnect(this); p->video->stop(); p->video->deleteLater(); }
            if (p->stream) zkde_screencast_stream_unstable_v1_close(p->stream);
            delete p;
        }
        if (m_clipSock) m_clipSock->disconnectFromHost();
        if (m_audioSock) m_audioSock->disconnectFromHost();
        if (auto s = std::exchange(m_control, nullptr); s) s->disconnectFromHost();
        m_awake = QDBusUnixFileDescriptor();
        setWifi(false);
    }
    // A monitor requests its video. Restart so the first frame is a keyframe.
    void attachVideo(QSslSocket *s, int n)
    {
        for (auto *p : m_displays) if (p->n == n) { if (p->out && p->out != s) p->out->disconnectFromHost(); p->out = s; startEncoding(p); return; }
        s->disconnectFromHost();
    }
    void startEncoding(Display *p)
    {
        if (!p->serial || !p->out) return;
        if (p->video) { p->video->disconnect(this); p->video->stop(); p->video->deleteLater(); }
        auto *v = p->video = new PipeWireEncodedStream(this);
        v->setObjectSerial(p->serial);
        v->setEncoder(PipeWireBaseEncodedStream::H264Main);
        v->setEncodingPreference(PipeWireBaseEncodedStream::Speed);
        v->setMaxFramerate(119);
        v->setMaxPendingFrames(3);
        v->setQuality(85);
        connect(v, &PipeWireEncodedStream::newPacket, this, [this, p, v](const PipeWireEncodedStream::Packet &k) {
            if (p->video != v || !p->out) return;
            sendPacket(p->out, 'v', QByteArray(1, k.isKeyFrame() ? 1 : 0) + k.data());
            // If the network can't keep up, pause encoding: better drop frames than build up latency
            if (p->out->bytesToWrite() + p->out->encryptedBytesToWrite() > 400000 && !v->encoderPaused()) {
                v->setEncoderPaused(true);
                auto *t = new QTimer(v);
                connect(t, &QTimer::timeout, v, [p, v, t] { if (!p->out || p->out->bytesToWrite() + p->out->encryptedBytesToWrite() < 60000) { v->setEncoderPaused(false); t->deleteLater(); } });
                t->start(4);
            }
        });
        connect(v, &PipeWireBaseEncodedStream::errorFound, this, [p](const QString &e) { qWarning("display %d: %s", p->n, qPrintable(e)); });
        v->start();
        // KPipeWire only honors the cap if changed at runtime; at its default (exact 60) it drops one in three frames due to rounding
        v->setMaxFramerate(120);
    }

    // --- layout: as arranged on the desk; laptop on the left. Repositioning in Settings is remembered.
    QString layoutKey() const { QString f; for (auto *p : m_displays) f += QStringLiteral("%1x%2,%3,%4;").arg(p->w).arg(p->h).arg(p->x).arg(p->y); return f; }
    void placeDisplays()
    {
        if (QGuiApplication::screens().size() < m_displays.size() + 1) { if (++m_retries < 12) m_placeTimer.start(); return; }
        m_retries = 0;
        // Saved layout filename kept for compatibility
        QFile f(configPath("sitio.json"));
        const auto g = f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object()[layoutKey()].toObject() : QJsonObject();
        QStringList args;
        QPoint origin(0, 0);
        const QScreen *local = nullptr;
        for (auto *s : QGuiApplication::screens()) if (!s->name().contains("Puente-")) { local = s; break; }
        if (!g.isEmpty()) {
            for (auto i = g.begin(); i != g.end(); ++i) {
                const auto q = i.value().toObject();
                args << QStringLiteral("output.%1.position.%2,%3").arg(i.key()).arg(q["x"].toInt()).arg(q["y"].toInt()) << QStringLiteral("output.%1.priority.%2").arg(i.key()).arg(q["p"].toInt());
            }
        } else if (local && !m_displays.isEmpty()) {
            const QPoint selfPos(-local->size().width(), m_displays[0]->h - local->size().height());
            origin = selfPos;
            for (auto *p : m_displays) { origin.setX(std::min(origin.x(), p->x)); origin.setY(std::min(origin.y(), p->y)); }
            args << QStringLiteral("output.%1.position.%2,%3").arg(local->name()).arg(selfPos.x() - origin.x()).arg(selfPos.y() - origin.y()) << QStringLiteral("output.%1.priority.1").arg(local->name());
            for (auto *p : m_displays) args << QStringLiteral("output.Virtual-%1.position.%2,%3").arg(p->name()).arg(p->x - origin.x()).arg(p->y - origin.y()) << QStringLiteral("output.Virtual-%1.priority.%2").arg(p->name()).arg(p->n + 2);
        }
        if (!args.isEmpty()) QProcess::startDetached("kscreen-doctor", args);
        QTimer::singleShot(4000, this, [this] { m_placed = !m_displays.isEmpty(); });
    }
    void rememberLayout()
    {
        if (!std::exchange(m_placed, false)) return;
        QProcess q;
        q.start("kscreen-doctor", {"-j"});
        if (!q.waitForFinished(1500)) { qWarning("could not save layout: %s", qPrintable(q.errorString())); return; }
        QJsonObject o;
        for (const auto &v : QJsonDocument::fromJson(q.readAllStandardOutput()).object()["outputs"].toArray()) {
            const auto s = v.toObject();
            if (s["enabled"].toBool(true)) // virtual ones omit the field
                o[s["name"].toString()] = QJsonObject{{"x", s["pos"].toObject()["x"]}, {"y", s["pos"].toObject()["y"]}, {"p", s["priority"]}};
        }
        if (o.size() < m_displays.size() + 1) { qWarning("incomplete layout: %lld of %lld", (long long)o.size(), (long long)m_displays.size() + 1); return; }
        QFile f(configPath("sitio.json"));
        auto t = f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object() : QJsonObject();
        f.close();
        t[layoutKey()] = o;
        QSaveFile w(configPath("sitio.json"));
        if (w.open(QIODevice::WriteOnly)) { w.write(QJsonDocument(t).toJson()); w.commit(); }
    }
    // Wi-Fi power saving adds up to 100 ms of latency; installed helper path and args kept for compatibility
    static void setWifi(bool fast) { if (!qEnvironmentVariableIsSet("TAHOE_PUENTE_PUERTO")) QProcess::startDetached("/usr/local/bin/tahoe-wifi", {fast ? "rapido" : "normal"}); }

    zkde_screencast_unstable_v1 *m_cast = nullptr;
    org_kde_kwin_fake_input *m_input = nullptr;
    QSslServer m_server;
    QPointer<QSslSocket> m_control;
    QList<Display *> m_displays;
    QList<quint16> m_keys, m_buttons;
    QTimer m_heartbeat, m_placeTimer;
    QElapsedTimer m_heard;
    QDBusUnixFileDescriptor m_awake;
    Camera m_camera;
    Clipboard m_clipboard;
    QPointer<QSslSocket> m_clipSock, m_audioSock;
    Audio m_audio;
    int m_retries = 0;
    bool m_placed = false;
    bool m_here = true; // the PC's keyboard and mouse are here
};

int main(int c, char **v)
{
    QGuiApplication::setDesktopFileName("org.tahoe.puente");
    QGuiApplication a(c, v);
    a.setQuitOnLastWindowClosed(false);
    auto *n = a.nativeInterface<QNativeInterface::QWaylandApplication>();
    if (!n) return 1;
    Bridge p;
    if (!p.start(n->display())) return 1;
    return a.exec();
}
#include "main.moc"
