// tahoe-puente: los monitores, el teclado, el ratón y la cámara de otro PC, como si estuvieran enchufados aquí.
// Escucha en la red local; solo entra el PC que tiene el certificado (ver ../certificados.sh).
#include "camara.h"
#include "portapapeles.h"
#include "sonido.h"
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

static constexpr quint16 Puerto = 47800;
static QString conf(const char *n) { return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/tahoe/puente/" + n; }
template<typename T> static T num(const QByteArray &b, int i) { return i + int(sizeof(T)) <= b.size() ? qFromLittleEndian<T>(b.constData() + i) : T(0); }

static char oct(const QByteArray &b, int i) { return i < b.size() ? b[i] : 0; }

// Ajustes de la cámara, para la aplicación Cámara
class Ajustes : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.tahoe.Puente.Camara")
public:
    explicit Ajustes(Camara *c) : QObject(c), m_c(c) { connect(c, &Camara::cambia, this, [this] { Q_EMIT Cambia(m_c->estado()); }); }
public Q_SLOTS:
    Q_SCRIPTABLE QString Estado() { return m_c->estado(); }
    Q_SCRIPTABLE void Ajustar(const QString &json) { m_c->ajustar(QJsonDocument::fromJson(json.toUtf8()).object()); }
Q_SIGNALS:
    Q_SCRIPTABLE void Cambia(const QString &json);
private:
    Camara *m_c;
};

class Puente;
struct Pantalla {
    Puente *puente = nullptr;
    int n = 0, w = 0, h = 0, x = 0, y = 0;
    zkde_screencast_stream_unstable_v1 *flujo = nullptr;
    quint64 serie = 0;
    PipeWireEncodedStream *video = nullptr;
    QPointer<QSslSocket> sale;
    QString nombre() const { return QStringLiteral("Puente-%1").arg(n + 1); }
};

// Mensajes: 1 byte de tipo, 4 de longitud y el contenido
static void enviar(QSslSocket *s, char tipo, const QByteArray &d = {})
{
    if (!s) return;
    char c[5] = {tipo};
    qToLittleEndian(quint32(d.size()), c + 1);
    s->write(c, 5);
    s->write(d);
    s->flush();
}

class Puente : public QObject
{
    Q_OBJECT
public:
    bool empezar(wl_display *d)
    {
        static const wl_registry_listener rl = {[](void *yo, wl_registry *r, uint32_t id, const char *i, uint32_t v) {
            auto *p = static_cast<Puente *>(yo);
            if (!std::strcmp(i, zkde_screencast_unstable_v1_interface.name)) p->m_cast = static_cast<zkde_screencast_unstable_v1 *>(wl_registry_bind(r, id, &zkde_screencast_unstable_v1_interface, std::min<uint32_t>(v, zkde_screencast_unstable_v1_interface.version)));
            if (!std::strcmp(i, org_kde_kwin_fake_input_interface.name)) p->m_mano = static_cast<org_kde_kwin_fake_input *>(wl_registry_bind(r, id, &org_kde_kwin_fake_input_interface, std::min<uint32_t>(v, 4)));
        }, [](void *, wl_registry *, uint32_t) {}};
        wl_registry_add_listener(wl_display_get_registry(d), &rl, this);
        wl_display_roundtrip(d);
        if (!m_cast || !m_mano) { qWarning("KWin no da permiso (¿está instalado org.tahoe.puente.desktop?)"); return false; }
        org_kde_kwin_fake_input_authenticate(m_mano, "Puente", "Teclado y ratón del PC");

        const auto ca = QSslCertificate::fromPath(conf("ca.pem"));
        const auto mio = QSslCertificate::fromPath(conf("arch.pem"));
        QFile k(conf("arch.key"));
        if (ca.isEmpty() || mio.isEmpty() || !k.open(QIODevice::ReadOnly)) { qWarning("faltan los certificados en %s", qPrintable(conf(""))); return false; }
        auto c = QSslConfiguration::defaultConfiguration();
        c.setProtocol(QSsl::TlsV1_3OrLater);
        c.setCaCertificates(ca);
        c.setLocalCertificate(mio.first());
        c.setPrivateKey(QSslKey(&k, QSsl::Ec));
        c.setPeerVerifyMode(QSslSocket::VerifyPeer); // sin el certificado del PC no se entra
        m_server.setSslConfiguration(c);
        m_server.setHandshakeTimeout(4000);
        connect(&m_server, &QSslServer::pendingConnectionAvailable, this, &Puente::llega);
        const quint16 puerto = qEnvironmentVariableIntValue("TAHOE_PUENTE_PUERTO") ? quint16(qEnvironmentVariableIntValue("TAHOE_PUENTE_PUERTO")) : Puerto;
        if (!m_server.listen(QHostAddress::AnyIPv4, puerto)) { qWarning("puerto %u ocupado", puerto); return false; }
        connect(&m_camara, &Camara::hacefalta, this, [this](bool si) { enviar(m_control, 'c', QByteArray(1, si ? 1 : 0)); });
        connect(&m_camara, &Camara::poner, this, [this](const QByteArray &j) { enviar(m_control, 'a', j); });
        QDBusConnection::sessionBus().registerObject("/Camara", new Ajustes(&m_camara), QDBusConnection::ExportScriptableContents);
        QDBusConnection::sessionBus().registerService("org.tahoe.Puente");
        connect(&m_sonido, &Sonido::suena, this, [this](const QByteArray &d) {
            // Si el wifi se atasca, mejor perder un trozo que ir con retraso el resto del rato
            if (m_oidos && m_oidos->bytesToWrite() + m_oidos->encryptedBytesToWrite() < 40000) enviar(m_oidos, 's', d);
        });
        connect(&m_sonido, &Sonido::micro, this, [this](bool si) { enviar(m_oidos, 'm', QByteArray(1, si ? 1 : 0)); });
        connect(&m_portapapeles, &Portapapeles::copiado, this, [this](const QByteArray &d) { enviar(m_copias, 'p', d); });
        m_pulso.setInterval(1000);
        connect(&m_pulso, &QTimer::timeout, this, [this] { if (m_oido.elapsed() > 5000) cerrar("el PC ha dejado de responder"); });
        m_colocar.setSingleShot(true);
        m_colocar.setInterval(700);
        connect(&m_colocar, &QTimer::timeout, this, &Puente::colocar);
        qInfo("escuchando en %u", puerto);
        return true;
    }
    ~Puente() override { cerrar("fin"); }

private:
    void llega()
    {
        while (auto *s = qobject_cast<QSslSocket *>(m_server.nextPendingConnection())) {
            // El sistema de certificados ya ha comprobado la firma; aquí se exige además que sea el del PC y no otro
            if (s->peerCertificate().subjectInfo(QSslCertificate::CommonName).value(0) != "tahoe-puente-pc") { s->abort(); s->deleteLater(); continue; }
            s->setSocketOption(QAbstractSocket::LowDelayOption, 1);
            connect(s, &QSslSocket::disconnected, this, [this, s] { if (s == m_control) cerrar("el PC se ha desconectado"); s->deleteLater(); });
            connect(s, &QSslSocket::readyRead, this, [this, s] { leer(s); });
            leer(s);
        }
    }
    void leer(QSslSocket *s)
    {
        for (;;) {
            if (s->bytesAvailable() < 5) return;
            const QByteArray c = s->peek(5);
            const quint32 n = num<quint32>(c, 1);
            if (n > (s == m_copias ? 110u << 20 : 8u << 20)) { s->abort(); return; }
            if (s->bytesAvailable() < qint64(5 + n)) return;
            s->read(5);
            mensaje(s, c[0], s->read(n));
            if (!s->isOpen()) return;
        }
    }
    void mensaje(QSslSocket *s, char t, const QByteArray &d)
    {
        if (t == 'H') { abrir(s, QJsonDocument::fromJson(d).object()); return; }
        if (t == 'S') { if (m_oidos && m_oidos != s) m_oidos->disconnectFromHost(); m_oidos = s; enviar(s, 'm', QByteArray(1, m_sonido.microEnUso() ? 1 : 0)); return; }
        if (t == 'n' && s == m_oidos) { m_sonido.voz(d); return; }
        if (t == 'L') { if (m_copias && m_copias != s) m_copias->disconnectFromHost(); m_copias = s; m_portapapeles.compartir(true); connect(s, &QObject::destroyed, this, [this] { if (!m_copias) m_portapapeles.compartir(false); }); return; }
        if (t == 'p' && s == m_copias) { m_portapapeles.recibir(d); return; }
        if (t == 'V') { ver(s, quint8(oct(d, 0))); return; }
        if (s != m_control) return;
        m_oido.restart();
        switch (t) {
        case 'P': enviar(s, 'P', d); break;
        case 'M': org_kde_kwin_fake_input_pointer_motion(m_mano, wl_fixed_from_int(num<qint16>(d, 0)), wl_fixed_from_int(num<qint16>(d, 2))); break;
        case 'B': pulsar(m_botones, num<quint16>(d, 0), oct(d, 2)); org_kde_kwin_fake_input_button(m_mano, num<quint16>(d, 0), oct(d, 2) ? 1 : 0); break;
        case 'W': {
            const double v = num<qint16>(d, 0) / 120. * 10, h = num<qint16>(d, 2) / 120. * 10;
            if (v) org_kde_kwin_fake_input_axis(m_mano, 0, wl_fixed_from_double(-v));
            if (h) org_kde_kwin_fake_input_axis(m_mano, 1, wl_fixed_from_double(h));
            break; }
        case 'K': pulsar(m_teclas, num<quint16>(d, 0), oct(d, 2)); org_kde_kwin_fake_input_keyboard_key(m_mano, num<quint16>(d, 0), oct(d, 2) ? 1 : 0); break;
        case 'T': mando(oct(d, 0)); break;
        case 'C': m_camara.imagen(d); break;
        case 'I': m_camara.informe(QJsonDocument::fromJson(d).object()); break;
        default: return;
        }
        wl_display_flush(qGuiApp->nativeInterface<QNativeInterface::QWaylandApplication>()->display());
    }
    // Con el ratón en Windows, los monitores del PC no enseñan Arch: si el puntero se quedara allí, el trackpad movería uno que no se ve
    void mando(bool aqui)
    {
        if (m_mando == aqui) return;
        m_mando = aqui;
        for (auto *s : QGuiApplication::screens()) {
            if (aqui ? !s->name().endsWith("Puente-1") : s->name().contains("Puente-")) continue;
            const QPoint c = s->geometry().center();
            org_kde_kwin_fake_input_pointer_motion_absolute(m_mano, wl_fixed_from_int(c.x()), wl_fixed_from_int(c.y()));
            return;
        }
    }
    static void pulsar(QList<quint16> &l, quint16 c, bool si) { l.removeAll(c); if (si) l << c; }

    // Un PC se conecta: aparecen sus pantallas
    void abrir(QSslSocket *s, const QJsonObject &o)
    {
        cerrar("llega otra conexión");
        m_control = s;
        m_mando = true;
        m_oido.start();
        m_pulso.start();
        static zkde_screencast_stream_unstable_v1_listener sl{};
        sl.closed = [](void *d, auto *) { auto *p = static_cast<Pantalla *>(d); QMetaObject::invokeMethod(p->puente, [y = p->puente] { y->cerrar("KWin ha quitado la pantalla"); }, Qt::QueuedConnection); };
        sl.created = [](void *, auto *, uint32_t) {};
        sl.failed = [](void *d, auto *, const char *e) { qWarning("pantalla %d: %s", static_cast<Pantalla *>(d)->n, e); };
        sl.serial = [](void *d, auto *, uint32_t a, uint32_t b) { auto *p = static_cast<Pantalla *>(d); p->serie = quint64(a) << 32 | b; p->puente->comprimir(p); };
        const auto l = o["pantallas"].toArray();
        for (int i = 0; i < std::min<int>(4, l.size()); ++i) {
            const auto q = l[i].toObject();
            auto *p = new Pantalla{.puente = this, .n = i, .w = std::clamp(q["w"].toInt(), 640, 4096), .h = std::clamp(q["h"].toInt(), 480, 4096), .x = q["x"].toInt(), .y = q["y"].toInt()};
            m_pantallas << p;
            p->flujo = zkde_screencast_unstable_v1_stream_virtual_output(m_cast, qPrintable(p->nombre()), p->w, p->h, wl_fixed_from_int(1), ZKDE_SCREENCAST_UNSTABLE_V1_POINTER_EMBEDDED);
            zkde_screencast_stream_unstable_v1_add_listener(p->flujo, &sl, p);
        }
        QDBusInterface lg("org.freedesktop.login1", "/org/freedesktop/login1", "org.freedesktop.login1.Manager", QDBusConnection::systemBus());
        if (const QDBusReply<QDBusUnixFileDescriptor> r = lg.call("Inhibit", "sleep:idle", "Puente", "Se están usando los monitores del PC", "block"); r.isValid()) m_despierto = r.value();
        wifi(true);
        m_camara.conectar(true);
        m_sonido.conectar(true);
        m_colocar.start();
        enviar(s, 'R');
        qInfo("conectado: %lld pantallas", (long long)m_pantallas.size());
    }
    void cerrar(const char *porque)
    {
        if (m_pantallas.isEmpty() && !m_control) return;
        qInfo("desconectado: %s", porque);
        recordar();
        m_pulso.stop();
        m_colocar.stop();
        // Que no se quede ninguna tecla pulsada
        for (const auto c : std::exchange(m_teclas, {})) org_kde_kwin_fake_input_keyboard_key(m_mano, c, 0);
        for (const auto c : std::exchange(m_botones, {})) org_kde_kwin_fake_input_button(m_mano, c, 0);
        m_camara.conectar(false);
        m_sonido.conectar(false);
        for (auto *p : std::exchange(m_pantallas, {})) {
            if (p->sale) p->sale->disconnectFromHost();
            if (p->video) { p->video->disconnect(this); p->video->stop(); p->video->deleteLater(); }
            if (p->flujo) zkde_screencast_stream_unstable_v1_close(p->flujo);
            delete p;
        }
        if (m_copias) m_copias->disconnectFromHost();
        if (m_oidos) m_oidos->disconnectFromHost();
        if (auto s = std::exchange(m_control, nullptr); s) s->disconnectFromHost();
        m_despierto = QDBusUnixFileDescriptor();
        wifi(false);
    }
    // Un monitor pide su imagen. Se empieza de nuevo para que la primera sea completa.
    void ver(QSslSocket *s, int n)
    {
        for (auto *p : m_pantallas) if (p->n == n) { if (p->sale && p->sale != s) p->sale->disconnectFromHost(); p->sale = s; comprimir(p); return; }
        s->disconnectFromHost();
    }
    void comprimir(Pantalla *p)
    {
        if (!p->serie || !p->sale) return;
        if (p->video) { p->video->disconnect(this); p->video->stop(); p->video->deleteLater(); }
        auto *v = p->video = new PipeWireEncodedStream(this);
        v->setObjectSerial(p->serie);
        v->setEncoder(PipeWireBaseEncodedStream::H264Main);
        v->setEncodingPreference(PipeWireBaseEncodedStream::Speed);
        v->setMaxFramerate(119);
        v->setMaxPendingFrames(3);
        v->setQuality(85);
        connect(v, &PipeWireEncodedStream::newPacket, this, [this, p, v](const PipeWireEncodedStream::Packet &k) {
            if (p->video != v || !p->sale) return;
            enviar(p->sale, 'v', QByteArray(1, k.isKeyFrame() ? 1 : 0) + k.data());
            // Si la red no da abasto se deja de comprimir: mejor saltarse imágenes que acumular retraso
            if (p->sale->bytesToWrite() + p->sale->encryptedBytesToWrite() > 400000 && !v->encoderPaused()) {
                v->setEncoderPaused(true);
                auto *t = new QTimer(v);
                connect(t, &QTimer::timeout, v, [p, v, t] { if (!p->sale || p->sale->bytesToWrite() + p->sale->encryptedBytesToWrite() < 60000) { v->setEncoderPaused(false); t->deleteLater(); } });
                t->start(4);
            }
        });
        connect(v, &PipeWireBaseEncodedStream::errorFound, this, [p](const QString &e) { qWarning("pantalla %d: %s", p->n, qPrintable(e)); });
        v->start();
        // KPipeWire solo hace caso al límite si cambia en marcha; con el suyo (60 justos) tira una imagen de cada tres por el redondeo
        v->setMaxFramerate(120);
    }

    // --- colocación: como están en la mesa; el portátil, a la izquierda. Si se recolocan en Ajustes, se recuerda.
    QString firma() const { QString f; for (auto *p : m_pantallas) f += QStringLiteral("%1x%2,%3,%4;").arg(p->w).arg(p->h).arg(p->x).arg(p->y); return f; }
    void colocar()
    {
        if (QGuiApplication::screens().size() < m_pantallas.size() + 1) { if (++m_intentos < 12) m_colocar.start(); return; }
        m_intentos = 0;
        QFile f(conf("sitio.json"));
        const auto g = f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object()[firma()].toObject() : QJsonObject();
        QStringList a;
        QPoint menor(0, 0);
        const QScreen *propia = nullptr;
        for (auto *s : QGuiApplication::screens()) if (!s->name().contains("Puente-")) { propia = s; break; }
        if (!g.isEmpty()) {
            for (auto i = g.begin(); i != g.end(); ++i) {
                const auto q = i.value().toObject();
                a << QStringLiteral("output.%1.position.%2,%3").arg(i.key()).arg(q["x"].toInt()).arg(q["y"].toInt()) << QStringLiteral("output.%1.priority.%2").arg(i.key()).arg(q["p"].toInt());
            }
        } else if (propia && !m_pantallas.isEmpty()) {
            const QPoint yo(-propia->size().width(), m_pantallas[0]->h - propia->size().height());
            menor = yo;
            for (auto *p : m_pantallas) { menor.setX(std::min(menor.x(), p->x)); menor.setY(std::min(menor.y(), p->y)); }
            a << QStringLiteral("output.%1.position.%2,%3").arg(propia->name()).arg(yo.x() - menor.x()).arg(yo.y() - menor.y()) << QStringLiteral("output.%1.priority.1").arg(propia->name());
            for (auto *p : m_pantallas) a << QStringLiteral("output.Virtual-%1.position.%2,%3").arg(p->nombre()).arg(p->x - menor.x()).arg(p->y - menor.y()) << QStringLiteral("output.Virtual-%1.priority.%2").arg(p->nombre()).arg(p->n + 2);
        }
        if (!a.isEmpty()) QProcess::startDetached("kscreen-doctor", a);
        QTimer::singleShot(4000, this, [this] { m_colocado = !m_pantallas.isEmpty(); });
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
            if (s["enabled"].toBool(true)) // las virtuales no traen el campo
                o[s["name"].toString()] = QJsonObject{{"x", s["pos"].toObject()["x"]}, {"y", s["pos"].toObject()["y"]}, {"p", s["priority"]}};
        }
        if (o.size() < m_pantallas.size() + 1) { qWarning("colocación incompleta: %lld de %lld", (long long)o.size(), (long long)m_pantallas.size() + 1); return; }
        QFile f(conf("sitio.json"));
        auto t = f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object() : QJsonObject();
        f.close();
        t[firma()] = o;
        QSaveFile w(conf("sitio.json"));
        if (w.open(QIODevice::WriteOnly)) { w.write(QJsonDocument(t).toJson()); w.commit(); }
    }
    // El ahorro del wifi añade hasta 100 ms de retardo
    static void wifi(bool rapido) { if (!qEnvironmentVariableIsSet("TAHOE_PUENTE_PUERTO")) QProcess::startDetached("/usr/local/bin/tahoe-wifi", {rapido ? "rapido" : "normal"}); }

    zkde_screencast_unstable_v1 *m_cast = nullptr;
    org_kde_kwin_fake_input *m_mano = nullptr;
    QSslServer m_server;
    QPointer<QSslSocket> m_control;
    QList<Pantalla *> m_pantallas;
    QList<quint16> m_teclas, m_botones;
    QTimer m_pulso, m_colocar;
    QElapsedTimer m_oido;
    QDBusUnixFileDescriptor m_despierto;
    Camara m_camara;
    Portapapeles m_portapapeles;
    QPointer<QSslSocket> m_copias, m_oidos;
    Sonido m_sonido;
    int m_intentos = 0;
    bool m_colocado = false;
    bool m_mando = true; // el teclado y el ratón del PC están aquí
};

int main(int c, char **v)
{
    QGuiApplication::setDesktopFileName("org.tahoe.puente");
    QGuiApplication a(c, v);
    a.setQuitOnLastWindowClosed(false);
    auto *n = a.nativeInterface<QNativeInterface::QWaylandApplication>();
    if (!n) return 1;
    Puente p;
    if (!p.empezar(n->display())) return 1;
    return a.exec();
}
#include "main.moc"
