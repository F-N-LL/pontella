// Altavoces y micrófono virtuales (PipeWire) y cámara virtual (v4l2loopback). Los de verdad, en aparatos_linux_presta.cpp.
#include "aparatos.h"
#include "pantalla.h"
#include <QCoreApplication>
#include <QDBusConnection>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QProcess>
#include <QSaveFile>
#include <QTimer>
#include <algorithm>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>
#include <spa/param/latency-utils.h>
#include <spa/utils/ringbuffer.h>
#include <sys/ioctl.h>
#include <unistd.h>
extern "C" {
#include <libavutil/frame.h>
#include <libswscale/swscale.h>
}

namespace {
constexpr uint32_t Hz = 48000, Espera = Hz * 2 * 40 / 1000; // 40 ms

class SonidoPw : public SonidoVirtual
{
    Q_DECLARE_TR_FUNCTIONS(SonidoPw)
public:
    explicit SonidoPw(const QString &carpeta) : m_marca(carpeta + "/sonido-elegido") { pw_init(nullptr, nullptr); }
    ~SonidoPw() override
    {
        if (!m_hilo) return;
        pw_thread_loop_stop(m_hilo);
        if (m_alt) pw_stream_destroy(m_alt);
        if (m_mic) pw_stream_destroy(m_mic);
        if (m_core) pw_core_disconnect(m_core);
        if (m_ctx) pw_context_destroy(m_ctx);
        pw_thread_loop_destroy(m_hilo);
    }
    bool abrir(const QString &otro) override
    {
        spa_ringbuffer_init(&m_anillo);
        m_hilo = pw_thread_loop_new("pontella-sonido", nullptr);
        m_ctx = pw_context_new(pw_thread_loop_get_loop(m_hilo), nullptr, 0);
        m_core = m_ctx ? pw_context_connect(m_ctx, nullptr, 0) : nullptr;
        if (!m_core) { qWarning("sonido: no se puede hablar con PipeWire"); return false; }
        static const auto eventos = [](void (*f)(void *), bool mic) { pw_stream_events e{}; e.version = PW_VERSION_STREAM_EVENTS; e.process = f; if (mic) e.state_changed = &SonidoPw::estado; return e; };
        static const pw_stream_events ea = eventos(&SonidoPw::altavoz, false), em = eventos(&SonidoPw::microfono, true);
        const auto crear = [this](const char *nombre, const QString &t, const char *clase, const char *icono, const pw_stream_events *e, spa_hook *h, pw_direction dir, uint32_t canales) {
            const QByteArray texto = t.toUtf8();
            auto *s = pw_stream_new(m_core, nombre, pw_properties_new(PW_KEY_MEDIA_CLASS, clase, PW_KEY_NODE_NAME, nombre, PW_KEY_NODE_DESCRIPTION, texto.constData(), PW_KEY_NODE_NICK, texto.constData(),
                PW_KEY_NODE_VIRTUAL, "true", PW_KEY_NODE_NETWORK, "true", PW_KEY_NODE_LATENCY, "480/48000", PW_KEY_DEVICE_ICON_NAME, icono, nullptr));
            pw_stream_add_listener(s, h, e, this);
            uint8_t m[1024];
            spa_pod_builder b = SPA_POD_BUILDER_INIT(m, sizeof m);
            spa_audio_info_raw i{};
            i.format = SPA_AUDIO_FORMAT_S16_LE;
            i.rate = Hz;
            i.channels = canales;
            i.position[0] = canales == 1 ? SPA_AUDIO_CHANNEL_MONO : SPA_AUDIO_CHANNEL_FL;
            if (canales == 2) i.position[1] = SPA_AUDIO_CHANNEL_FR;
            const spa_pod *p[] = {spa_format_audio_raw_build(&b, SPA_PARAM_EnumFormat, &i)};
            if (pw_stream_connect(s, dir, PW_ID_ANY, PW_STREAM_FLAG_MAP_BUFFERS, p, 1) < 0) qWarning("sonido: no se puede crear %s", nombre);
            return s;
        };
        m_alt = crear("pontella_altavoces", tr("Altavoces de %1").arg(otro), "Audio/Sink", "audio-speakers", &ea, &m_oyeAlt, PW_DIRECTION_INPUT, 2);
        m_mic = crear("pontella_micro", tr("Micrófono de %1").arg(otro), "Audio/Source", "audio-input-microphone", &em, &m_oyeMic, PW_DIRECTION_OUTPUT, 1);
        // Sale unos 100 ms después que la imagen: se avisa y los reproductores atrasan el vídeo
        uint8_t m[256];
        spa_pod_builder b = SPA_POD_BUILDER_INIT(m, sizeof m);
        spa_latency_info l = SPA_LATENCY_INFO(SPA_DIRECTION_INPUT);
        l.min_ns = l.max_ns = 100 * SPA_NSEC_PER_MSEC;
        const spa_pod *p[] = {spa_latency_build(&b, SPA_PARAM_Latency, &l)};
        pw_stream_update_params(m_alt, p, 1);
        pw_thread_loop_start(m_hilo);
        QTimer::singleShot(800, this, [this] { preferir(); });
        return true;
    }
    void voz(const QByteArray &pcm) override
    {
        if (!m_hilo || pcm.size() > qsizetype(Bytes / 2) || pcm.size() % 2) return;
        uint32_t i;
        const int32_t hay = spa_ringbuffer_get_write_index(&m_anillo, &i);
        if (hay < 0 || hay + pcm.size() > qsizetype(Bytes)) return;
        spa_ringbuffer_write_data(&m_anillo, m_datos, Bytes, i % Bytes, pcm.constData(), uint32_t(pcm.size()));
        spa_ringbuffer_write_update(&m_anillo, i + uint32_t(pcm.size()));
    }
    bool microEnUso() const override { return m_enUso; }

private:
    static void altavoz(void *yo)
    {
        auto *s = static_cast<SonidoPw *>(yo);
        auto *b = pw_stream_dequeue_buffer(s->m_alt);
        if (!b) return;
        const auto &d = b->buffer->datas[0];
        if (d.data && d.chunk->size) {
            const uint32_t o = std::min(d.chunk->offset, d.maxsize), n = std::min(d.chunk->size, d.maxsize - o);
            const QByteArray q(static_cast<const char *>(d.data) + o, n);
            QMetaObject::invokeMethod(s, [s, q] { Q_EMIT s->suena(q); }, Qt::QueuedConnection);
        }
        pw_stream_queue_buffer(s->m_alt, b);
    }
    static void microfono(void *yo)
    {
        auto *s = static_cast<SonidoPw *>(yo);
        auto *b = pw_stream_dequeue_buffer(s->m_mic);
        if (!b) return;
        auto &d = b->buffer->datas[0];
        if (d.data) {
            uint32_t n = d.maxsize & ~1u, i;
            if (b->requested) n = std::min<uint32_t>(n, uint32_t(b->requested) * 2);
            int32_t hay = spa_ringbuffer_get_read_index(&s->m_anillo, &i);
            if (hay > int32_t(Espera * 4)) { i += uint32_t(hay) - Espera; hay = Espera; } // se ha acumulado retraso: se salta
            if (hay >= int32_t(std::max(Espera, n))) s->m_listo = true;
            if (hay < int32_t(n)) s->m_listo = false;
            if (s->m_listo) { spa_ringbuffer_read_data(&s->m_anillo, s->m_datos, Bytes, i % Bytes, d.data, n); i += n; } else memset(d.data, 0, n);
            spa_ringbuffer_read_update(&s->m_anillo, int32_t(i));
            d.chunk->offset = 0;
            d.chunk->stride = 2;
            d.chunk->size = n;
        }
        pw_stream_queue_buffer(s->m_mic, b);
    }
    static void estado(void *yo, pw_stream_state, pw_stream_state ahora, const char *)
    {
        auto *s = static_cast<SonidoPw *>(yo);
        const bool si = ahora == PW_STREAM_STATE_STREAMING;
        QMetaObject::invokeMethod(s, [s, si] { if (std::exchange(s->m_enUso, si) != si) Q_EMIT s->micro(si); }, Qt::QueuedConnection);
    }
    // Solo la primera vez: después WirePlumber recuerda si el usuario prefiere estos o los suyos
    void preferir()
    {
        if (QFile::exists(m_marca)) return;
        pw_thread_loop_lock(m_hilo);
        const uint32_t a = pw_stream_get_node_id(m_alt), m = pw_stream_get_node_id(m_mic);
        pw_thread_loop_unlock(m_hilo);
        if (a == PW_ID_ANY || m == PW_ID_ANY) return;
        if (QProcess::execute("wpctl", {"set-default", QString::number(a)}) == 0 && QProcess::execute("wpctl", {"set-default", QString::number(m)}) == 0) { QFile f(m_marca); (void)f.open(QIODevice::WriteOnly); }
    }
    const QString m_marca;
    pw_thread_loop *m_hilo = nullptr;
    pw_context *m_ctx = nullptr;
    pw_core *m_core = nullptr;
    pw_stream *m_alt = nullptr, *m_mic = nullptr;
    spa_hook m_oyeAlt{}, m_oyeMic{};
    static constexpr uint32_t Bytes = 1 << 16;
    spa_ringbuffer m_anillo{};
    char m_datos[Bytes];
    bool m_listo = false, m_enUso = false;
};

constexpr int An = 1280, Al = 720;

// PipeWire solo mira qué es el dispositivo cuando aparece: se le anuncia otra vez para que ofrezca (o retire) la cámara
void anunciar(const QString &ruta)
{
    if (const QString p = "/usr/lib/pontella/pontella-camara"; QFile::exists(p)) { QProcess::startDetached(p, {}); return; } // con el paquete, lo hace él
    const auto decir = [f = "/sys/devices/virtual/video4linux/" + QFileInfo(ruta).fileName() + "/uevent"](const char *que) {
        QFile u(f);
        if (!u.open(QIODevice::WriteOnly | QIODevice::Unbuffered) || u.write(que) < 0) qWarning("cámara: no se puede anunciar a PipeWire");
    };
    decir("remove");
    QTimer::singleShot(700, qApp, [decir] { decir("add"); });
}

class CamaraV4l : public CamaraVirtual
{
    Q_OBJECT
public:
    explicit CamaraV4l(const QString &carpeta) : m_archivo(carpeta + "/camara.json")
    {
        connect(&m_vigia, &QTimer::timeout, this, [this] { mirar(); });
        connect(&m_relleno, &QTimer::timeout, this, [this] { negro(); });
        m_guarda.setSingleShot(true);
        m_guarda.setInterval(800);
        connect(&m_guarda, &QTimer::timeout, this, [this] { guardar(); });
        QFile f(m_archivo);
        if (f.open(QIODevice::ReadOnly)) {
            const auto o = QJsonDocument::fromJson(f.readAll()).object(), l = o["local"].toObject();
            m_pc = o["pc"].toObject();
            zona(l);
        }
    }
    ~CamaraV4l() override
    {
        if (m_guarda.isActive()) guardar();
        sws_freeContext(m_sws);
        if (m_fd < 0) return;
        ::close(m_fd);
        anunciar(m_ruta);
        for (const char *n : Nombres) if (m_dbus.removeOne(n)) QDBusConnection::sessionBus().unregisterService(n);
        QDBusConnection::sessionBus().unregisterObject("/Camara");
    }
    bool abrir() override
    {
        m_ruta = qEnvironmentVariable("PONTELLA_CAMARA");
        if (m_ruta.isEmpty()) for (const auto &v : QDir("/sys/devices/virtual/video4linux").entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            QFile f("/sys/devices/virtual/video4linux/" + v + "/name");
            if (!f.open(QIODevice::ReadOnly)) continue;
            const auto n = f.readAll();
            if (n.contains("Pontella") || n.contains("(PC)")) m_ruta = "/dev/" + v; // «(PC)»: la que creó el Puente anterior
        }
        if (m_ruta.isEmpty()) { qWarning("cámara: falta la cámara virtual (v4l2loopback)"); return false; }
        m_fd = ::open(qPrintable(m_ruta), O_RDWR | O_NONBLOCK | O_CLOEXEC);
        v4l2_format f{};
        f.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
        auto &x = f.fmt.pix;
        x.width = An;
        x.height = Al;
        x.pixelformat = V4L2_PIX_FMT_YUYV;
        x.field = V4L2_FIELD_NONE;
        x.bytesperline = An * 2;
        x.sizeimage = An * Al * 2;
        x.colorspace = V4L2_COLORSPACE_SRGB;
        // v4l2loopback 0.12 (Ubuntu 24.04) no se da por libre al cerrar si solo se ha usado write(): se arregla apuntándose como escritor y cerrando
        // Y solo se entera de que vuelve a estar libre cuando se le pregunta qué sabe hacer
        const auto formato = [&] { auto g = f; v4l2_capability q{}; if (m_fd >= 0) ioctl(m_fd, VIDIOC_QUERYCAP, &q); if (m_fd < 0 || ioctl(m_fd, VIDIOC_S_FMT, &g) < 0) return false; f = g; return true; };
        bool bien = formato();
        if (!bien && m_fd >= 0) {
            int sale = V4L2_BUF_TYPE_VIDEO_OUTPUT;
            ioctl(m_fd, VIDIOC_STREAMON, &sale);
            ::close(m_fd);
            m_fd = ::open(qPrintable(m_ruta), O_RDWR | O_NONBLOCK | O_CLOEXEC);
            bien = formato();
        }
        if (!bien) { qWarning("cámara: no se puede abrir %s (%s)", qPrintable(m_ruta), strerror(errno)); if (m_fd >= 0) ::close(m_fd); m_fd = -1; return false; }
        m_dec = std::make_unique<Descompresor>(false); // la gráfica no compensa: hay que recortar y escribir en memoria
        negro();
        anunciar(m_ruta);
        m_relleno.start(200); // sin imágenes, las aplicaciones no la ofrecerían
        m_vigia.start(700);
        // Para la aplicación Cámara. El nombre antiguo, solo si no lo tiene el Puente anterior
        auto bus = QDBusConnection::sessionBus();
        bus.registerObject("/Camara", "org.tahoe.Puente.Camara", this, QDBusConnection::ExportScriptableSlots | QDBusConnection::ExportScriptableSignals);
        for (const char *n : Nombres) if (bus.registerService(n)) m_dbus << n;
        Q_EMIT Cambia(Estado());
        return true;
    }
    bool enUso() const override { return m_uso; }
    void informe(const QJsonObject &o) override
    {
        if (o.contains("error")) {
            const auto e = o["error"].toString();
            m_error = e == "NotReadableError" ? tr("Otro programa la está usando en el otro equipo. Ciérralo y vuelve a intentarlo.") : e == "NotFoundError" ? tr("No está enchufada al otro equipo.")
                : e == "NotAllowedError" ? tr("Windows no deja usarla: mira Configuración → Privacidad → Cámara en el otro equipo.") : tr("Error de la cámara: %1").arg(e);
        } else {
            m_error.clear();
            m_capaz = o["capacidades"].toObject();
            m_valores = o["valores"].toObject();
            m_fabrica = o["fabrica"].toObject();
            if (o["nueva"].toBool() && !m_pc.isEmpty()) Q_EMIT poner(m_pc); // recién encendida: como la dejó el usuario
        }
        Q_EMIT Cambia(Estado());
    }
    void imagen(const QByteArray &h264) override
    {
        if (m_fd < 0 || !m_uso) return;
        bool error;
        const AVFrame *f = m_dec->entra(h264, &error);
        if (!f || f->format == AV_PIX_FMT_NV12) return;
        m_relleno.stop();
        // Zoom: solo se usa un trozo de la imagen
        const int fw = int(f->width / m_zoom) & ~1, fh = int(f->height / m_zoom) & ~1;
        const int ox = int((f->width - fw) * m_x) & ~1, oy = int((f->height - fh) * m_y) & ~1;
        const uint8_t *ent[4] = {f->data[0] + oy * f->linesize[0] + ox, f->data[1] + oy / 2 * f->linesize[1] + ox / 2, f->data[2] + oy / 2 * f->linesize[2] + ox / 2};
        // Entera y centrada, con franjas negras si no es 16:9
        const double e = std::min(double(An) / fw, double(Al) / fh);
        const int w = int(fw * e) & ~1, h = int(fh * e) & ~1, x = ((An - w) / 2) & ~1, y = (Al - h) / 2;
        m_sws = sws_getCachedContext(m_sws, fw, fh, AVPixelFormat(f->format), w, h, AV_PIX_FMT_YUYV422, SWS_BILINEAR, nullptr, nullptr, nullptr);
        if (!m_sws) return;
        if (m_hueco != QSize(w, h)) { m_hueco = QSize(w, h); fondo(); }
        uint8_t *sal[4] = {reinterpret_cast<uint8_t *>(m_yuyv.data()) + y * An * 2 + x * 2};
        const int paso[4] = {An * 2};
        sws_scale(m_sws, ent, f->linesize, 0, fh, sal, paso);
        if (m_byn) for (qsizetype i = 1; i < m_yuyv.size(); i += 2) m_yuyv[i] = char(128);
        (void)!::write(m_fd, m_yuyv.constData(), size_t(m_yuyv.size()));
        if (!std::exchange(m_viva, true)) Q_EMIT Cambia(Estado());
    }

public Q_SLOTS:
    Q_SCRIPTABLE QString Estado()
    {
        return QString::fromUtf8(QJsonDocument(QJsonObject{{"conectada", m_fd >= 0}, {"dispositivo", m_ruta}, {"encendida", m_viva}, {"error", m_error}, {"capacidades", m_capaz}, {"valores", m_valores}, {"fabrica", m_fabrica}, {"local", local()}}).toJson(QJsonDocument::Compact));
    }
    Q_SCRIPTABLE void Ajustar(const QString &json)
    {
        const auto o = QJsonDocument::fromJson(json.toUtf8()).object();
        bool pc = false;
        if (o["restablecer"].toBool()) { m_zoom = 1; m_x = m_y = .5; m_byn = false; m_pc = m_fabrica; pc = true; }
        zona(o);
        for (auto i = o.begin(); i != o.end(); ++i) if (m_capaz.contains(i.key())) { m_pc[i.key()] = m_valores[i.key()] = *i; pc = true; }
        if (pc) Q_EMIT poner(m_pc);
        m_guarda.start();
        Q_EMIT Cambia(Estado());
    }
Q_SIGNALS:
    Q_SCRIPTABLE void Cambia(const QString &json);

private:
    static constexpr const char *Nombres[] = {"io.github.paell0.Pontella", "org.tahoe.Puente"};
    QJsonObject local() const { return {{"zoom", m_zoom}, {"x", m_x}, {"y", m_y}, {"byn", m_byn}}; }
    void zona(const QJsonObject &o)
    {
        m_zoom = std::clamp(o["zoom"].toDouble(m_zoom), 1., 4.);
        m_x = std::clamp(o["x"].toDouble(m_x), 0., 1.);
        m_y = std::clamp(o["y"].toDouble(m_y), 0., 1.);
        m_byn = o["byn"].toBool(m_byn);
    }
    void guardar()
    {
        QSaveFile f(m_archivo);
        if (f.open(QIODevice::WriteOnly)) { f.write(QJsonDocument(QJsonObject{{"pc", m_pc}, {"local", local()}}).toJson()); f.commit(); }
    }
    void fondo()
    {
        m_yuyv.resize(An * Al * 2);
        for (qsizetype i = 0; i < m_yuyv.size(); i += 2) { m_yuyv[i] = 16; m_yuyv[i + 1] = char(128); }
    }
    void negro() { fondo(); if (m_fd >= 0) (void)!::write(m_fd, m_yuyv.constData(), size_t(m_yuyv.size())); }
    // ¿La tiene abierta algún programa, aparte de este?
    void mirar()
    {
        bool uso = false;
        const QString yo = QString::number(getpid());
        for (const auto &p : QDir("/proc").entryList(QDir::Dirs)) {
            if (!p.at(0).isDigit() || p == yo) continue;
            for (const auto &f : QDir("/proc/" + p + "/fd").entryInfoList(QDir::Files | QDir::System | QDir::NoDotAndDotDot)) if (f.symLinkTarget() == m_ruta) { uso = true; break; }
            if (uso) break;
        }
        if (uso == m_uso) return;
        m_uso = uso;
        m_error.clear();
        if (!uso) { m_viva = false; m_relleno.start(200); }
        Q_EMIT Cambia(Estado());
        Q_EMIT hacefalta(uso);
    }

    const QString m_archivo;
    QString m_ruta, m_error;
    QStringList m_dbus;
    QJsonObject m_capaz, m_valores, m_fabrica, m_pc; // m_pc: lo que ha elegido el usuario
    double m_zoom = 1, m_x = .5, m_y = .5; // el recorte se hace aquí: vale para cualquier cámara y en todos los programas
    bool m_byn = false, m_viva = false, m_uso = false;
    int m_fd = -1;
    QTimer m_vigia, m_relleno, m_guarda;
    QByteArray m_yuyv;
    QSize m_hueco;
    std::unique_ptr<Descompresor> m_dec;
    SwsContext *m_sws = nullptr;
};
}

std::unique_ptr<SonidoVirtual> SonidoVirtual::crear(const QString &c) { return std::make_unique<SonidoPw>(c); }
std::unique_ptr<CamaraVirtual> CamaraVirtual::crear(const QString &c) { return std::make_unique<CamaraV4l>(c); }
#include "aparatos_linux.moc"
