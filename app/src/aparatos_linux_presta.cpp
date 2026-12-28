// Altavoces y micrófono (PipeWire) y cámara (V4L2) de verdad, en Linux
#include "aparatos.h"
#include <QDir>
#include <QGuiApplication>
#include <QJsonArray>
#include <QPointer>
#include <atomic>
#include <fcntl.h>
#include <functional>
#include <linux/videodev2.h>
#include <pipewire/impl.h>
#include <pipewire/pipewire.h>
#include <poll.h>
#include <spa/param/audio/format-utils.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <thread>
#include <unistd.h>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
}

namespace {
// Un flujo de sonido con su propio hilo. «tanda» recibe la memoria y cuántas muestras por canal: devuelve las que ha puesto
class Flujo
{
public:
    Flujo(bool sale, uint32_t canales, spa_audio_format f, const char *nombre, bool sinEco, std::function<void(void *, uint32_t)> tanda) : m_sale(sale), m_paso(canales * (f == SPA_AUDIO_FORMAT_F32_LE ? 4 : 2)), m_tanda(std::move(tanda))
    {
        pw_init(nullptr, nullptr);
        m_hilo = pw_thread_loop_new("pontella-aparato", nullptr);
        m_ctx = pw_context_new(pw_thread_loop_get_loop(m_hilo), nullptr, 0);
        // Quita del micrófono lo que esté sonando por los altavoces por defecto
        if (m_ctx && sinEco) sinEco = pw_context_load_module(m_ctx, "libpipewire-module-echo-cancel",
            "{ monitor.mode = true  audio.channels = 1  audio.position = [ MONO ]  capture.props = { node.name = \"pontella_eco_micro\" }  source.props = { node.name = \"pontella_sin_eco\"  node.description = \"Pontella, sin eco\" } }", nullptr);
        m_core = m_ctx ? pw_context_connect(m_ctx, nullptr, 0) : nullptr;
        if (!m_core) { qWarning("sonido: no se puede hablar con PipeWire"); return; }
        if (!sale) qInfo("micrófono abierto, %s", sinEco ? "sin eco" : "con eco");
        auto *p = pw_properties_new(PW_KEY_MEDIA_TYPE, "Audio", PW_KEY_MEDIA_CATEGORY, sale ? "Playback" : "Capture", PW_KEY_MEDIA_ROLE, "Communication", PW_KEY_NODE_NAME, nombre,
            PW_KEY_APP_NAME, "Pontella", PW_KEY_NODE_LATENCY, "480/48000", nullptr);
        if (sinEco && !sale) pw_properties_set(p, "target.object", "pontella_sin_eco");
        m_s = pw_stream_new(m_core, nombre, p);
        static const pw_stream_events ev = [] { pw_stream_events e{}; e.version = PW_VERSION_STREAM_EVENTS; e.process = [](void *y) { static_cast<Flujo *>(y)->procesar(); }; return e; }();
        pw_stream_add_listener(m_s, &m_oye, &ev, this);
        uint8_t m[1024];
        spa_pod_builder b = SPA_POD_BUILDER_INIT(m, sizeof m);
        spa_audio_info_raw i{};
        i.format = f;
        i.rate = 48000;
        i.channels = canales;
        i.position[0] = canales == 1 ? SPA_AUDIO_CHANNEL_MONO : SPA_AUDIO_CHANNEL_FL;
        if (canales == 2) i.position[1] = SPA_AUDIO_CHANNEL_FR;
        const spa_pod *q[] = {spa_format_audio_raw_build(&b, SPA_PARAM_EnumFormat, &i)};
        if (pw_stream_connect(m_s, sale ? PW_DIRECTION_OUTPUT : PW_DIRECTION_INPUT, PW_ID_ANY, pw_stream_flags(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS), q, 1) < 0) qWarning("sonido: no se puede abrir %s", nombre);
        pw_thread_loop_start(m_hilo);
    }
    ~Flujo()
    {
        if (m_hilo) pw_thread_loop_stop(m_hilo);
        if (m_s) pw_stream_destroy(m_s);
        if (m_core) pw_core_disconnect(m_core);
        if (m_ctx) pw_context_destroy(m_ctx);
        if (m_hilo) pw_thread_loop_destroy(m_hilo);
    }
private:
    void procesar()
    {
        auto *b = pw_stream_dequeue_buffer(m_s);
        if (!b) return;
        auto &d = b->buffer->datas[0];
        if (d.data && m_sale) {
            uint32_t n = d.maxsize / m_paso;
            if (b->requested) n = std::min(n, uint32_t(b->requested));
            m_tanda(d.data, n);
            d.chunk->offset = 0;
            d.chunk->stride = int32_t(m_paso);
            d.chunk->size = n * m_paso;
        } else if (d.data && d.chunk->size) {
            const uint32_t o = std::min(d.chunk->offset, d.maxsize);
            m_tanda(static_cast<char *>(d.data) + o, std::min(d.chunk->size, d.maxsize - o) / m_paso);
        }
        pw_stream_queue_buffer(m_s, b);
    }
    const bool m_sale;
    const uint32_t m_paso;
    const std::function<void(void *, uint32_t)> m_tanda;
    pw_thread_loop *m_hilo = nullptr;
    pw_context *m_ctx = nullptr;
    pw_core *m_core = nullptr;
    pw_stream *m_s = nullptr;
    spa_hook m_oye{};
};

class AltavocesPw : public Altavoces
{
public:
    void poner(const QByteArray &pcm) override { m_colchon.meter(pcm); }
private:
    Colchon m_colchon;
    Flujo m_f{true, 2, SPA_AUDIO_FORMAT_F32_LE, "pontella-suena", false, [this](void *d, uint32_t n) { m_colchon.sacar(static_cast<float *>(d), int(n)); }};
};

class MicrofonoPw : public Microfono
{
public:
    void abrir(bool si) override
    {
        if (si == bool(m_f)) return;
        if (!si) { m_f.reset(); return; }
        m_junto.clear();
        m_f = std::make_unique<Flujo>(false, 1, SPA_AUDIO_FORMAT_S16_LE, "pontella-escucha", true, [this](void *d, uint32_t n) {
            m_junto.append(static_cast<char *>(d), n * 2);
            for (; m_junto.size() >= 1920; m_junto.remove(0, 1920)) QMetaObject::invokeMethod(this, [this, t = m_junto.left(1920)] { if (m_f) Q_EMIT trozo(t); }, Qt::QueuedConnection);
        });
    }
private:
    QByteArray m_junto; // solo en el hilo del sonido, mientras hay flujo
    std::unique_ptr<Flujo> m_f;
};

// --- cámara. Los nombres y las unidades son los de siempre (PROTOCOLO.md); la exposición ya viene en décimas de milisegundo
struct Mando { const char *nombre; uint32_t cual; const char *modo; uint32_t autom; };
const Mando Mandos[] = {{"brightness", V4L2_CID_BRIGHTNESS, nullptr, 0}, {"contrast", V4L2_CID_CONTRAST, nullptr, 0}, {"saturation", V4L2_CID_SATURATION, nullptr, 0}, {"sharpness", V4L2_CID_SHARPNESS, nullptr, 0},
    {"exposureCompensation", V4L2_CID_GAIN, nullptr, 0}, {"colorTemperature", V4L2_CID_WHITE_BALANCE_TEMPERATURE, "whiteBalanceMode", V4L2_CID_AUTO_WHITE_BALANCE},
    {"exposureTime", V4L2_CID_EXPOSURE_ABSOLUTE, "exposureMode", V4L2_CID_EXPOSURE_AUTO}, {"focusDistance", V4L2_CID_FOCUS_ABSOLUTE, "focusMode", V4L2_CID_FOCUS_AUTO}};

int pide(int f, unsigned long que, void *a) { int r; do r = ioctl(f, que, a); while (r < 0 && errno == EINTR); return r; }

struct Una2 { QString ruta, id, nombre; };
QList<Una2> camaras()
{
    QList<Una2> l;
    for (const auto &n : QDir("/dev").entryList({"video*"}, QDir::System, QDir::Name)) {
        const QString r = "/dev/" + n;
        const int f = ::open(qPrintable(r), O_RDWR | O_NONBLOCK | O_CLOEXEC); // abrirla no la enciende
        if (f < 0) continue;
        v4l2_capability c{};
        v4l2_fmtdesc d{};
        d.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        const bool vale = pide(f, VIDIOC_QUERYCAP, &c) == 0 && (c.device_caps & V4L2_CAP_VIDEO_CAPTURE) && (c.device_caps & V4L2_CAP_STREAMING) && pide(f, VIDIOC_ENUM_FMT, &d) == 0;
        ::close(f);
        const auto nombre = QString::fromUtf8(reinterpret_cast<char *>(c.card));
        // La virtual de Pontella no se presta: daría vueltas
        if (vale && !(!qstrcmp(reinterpret_cast<char *>(c.driver), "v4l2 loopback") && (nombre == "Pontella" || nombre.endsWith("(PC)")))) l << Una2{r, QString::fromUtf8(reinterpret_cast<char *>(c.bus_info)) + "/" + nombre, nombre};
    }
    return l;
}

class CamaraV4 : public Camara
{
public:
    explicit CamaraV4(const QString &id) : m_id(id) {}
    ~CamaraV4() override { encender(false); }
    void encender(bool si) override
    {
        if (si == bool(m_v)) return;
        if (!si) { m_v->fin = true; m_v.reset(); return; } // sin esperar: la siguiente vez ya será otro hilo
        m_v = std::make_shared<Vuelta>();
        std::thread([v = m_v, id = m_id, yo = QPointer<CamaraV4>(this)] { trabajar(v, id, yo); }).detach();
    }
    void ajustar(const QJsonObject &o) override { if (m_v) { const QMutexLocker c(&m_v->mu); m_v->quiere = o; m_v->ajuste = true; } }
    void pedirCompleta() override { if (m_v) m_v->completa = true; }

private:
    struct Vuelta {
        std::atomic<bool> fin = false, completa = true, ajuste = false;
        QMutex mu;
        QJsonObject quiere;
    };
    using Yo = QPointer<CamaraV4>;
    template<class F> static void decir(const std::shared_ptr<Vuelta> &v, F f) { QMetaObject::invokeMethod(qApp, [v, f] { if (!v->fin) f(); }, Qt::QueuedConnection); }
    static bool rango(int f, uint32_t cual, v4l2_queryctrl *q) { *q = {}; q->id = cual; return pide(f, VIDIOC_QUERYCTRL, q) == 0 && !(q->flags & V4L2_CTRL_FLAG_DISABLED); }
    static int leer(int f, uint32_t cual) { v4l2_control c{cual, 0}; return pide(f, VIDIOC_G_CTRL, &c) == 0 ? c.value : 0; }
    static void poner(int f, uint32_t cual, int x) { v4l2_control c{cual, x}; pide(f, VIDIOC_S_CTRL, &c); }
    static bool esAuto(const Mando &m, int x) { return m.autom == V4L2_CID_EXPOSURE_AUTO ? x != V4L2_EXPOSURE_MANUAL : x; }
    static void ponerAuto(int f, const Mando &m, bool si)
    {
        if (m.autom != V4L2_CID_EXPOSURE_AUTO) { poner(f, m.autom, si); return; }
        if (!si) { poner(f, m.autom, V4L2_EXPOSURE_MANUAL); return; }
        poner(f, m.autom, V4L2_EXPOSURE_AUTO); // casi todas solo tienen uno de los dos
        poner(f, m.autom, V4L2_EXPOSURE_APERTURE_PRIORITY);
    }
    static QJsonObject contar(int f)
    {
        QJsonObject capaz, valores, fabrica;
        for (const auto &m : Mandos) {
            v4l2_queryctrl q, a;
            if (!rango(f, m.cual, &q)) continue;
            if (q.minimum < q.maximum) {
                capaz[m.nombre] = QJsonObject{{"min", q.minimum}, {"max", q.maximum}, {"step", std::max(1, q.step)}};
                valores[m.nombre] = leer(f, m.cual);
                fabrica[m.nombre] = q.default_value;
            }
            if (!m.modo) continue;
            const bool hay = rango(f, m.autom, &a);
            capaz[m.modo] = hay ? QJsonArray{"continuous", "manual"} : QJsonArray{"manual"};
            valores[m.modo] = hay && esAuto(m, leer(f, m.autom)) ? "continuous" : "manual";
            fabrica[m.modo] = hay && esAuto(m, a.default_value) ? "continuous" : "manual";
        }
        return {{"capacidades", capaz}, {"valores", valores}, {"fabrica", fabrica}};
    }
    static void aplicar(int f, const QJsonObject &o)
    {
        for (const auto &m : Mandos) {
            v4l2_queryctrl q;
            if (!rango(f, m.cual, &q)) continue;
            const auto modo = m.modo ? o[m.modo].toString() : QString();
            if (modo == "continuous") { ponerAuto(f, m, true); continue; }
            if (modo == "manual") ponerAuto(f, m, false);
            if (o[m.nombre].isDouble() && (!m.modo || modo == "manual")) poner(f, m.cual, std::clamp(int(std::lround(o[m.nombre].toDouble())), q.minimum, q.maximum));
        }
    }
    // Lo más parecido a 1280x720 y 30 imágenes por segundo
    static bool elegir(int f, v4l2_format *sale)
    {
        double nota = 1e18;
        v4l2_fract ritmo{1, 30};
        for (const uint32_t tipo : {V4L2_PIX_FMT_YUYV, V4L2_PIX_FMT_NV12, V4L2_PIX_FMT_MJPEG}) {
            v4l2_frmsizeenum t{};
            for (t.pixel_format = tipo; pide(f, VIDIOC_ENUM_FRAMESIZES, &t) == 0; ++t.index) {
                uint32_t w = 1280, h = 720;
                if (t.type == V4L2_FRMSIZE_TYPE_DISCRETE) { w = t.discrete.width; h = t.discrete.height; }
                else { w = std::clamp(w, t.stepwise.min_width, t.stepwise.max_width); h = std::clamp(h, t.stepwise.min_height, t.stepwise.max_height); }
                v4l2_frmivalenum i{};
                i.pixel_format = tipo;
                i.width = w;
                i.height = h;
                double mejor = 1e9;
                v4l2_fract r{1, 30};
                for (; pide(f, VIDIOC_ENUM_FRAMEINTERVALS, &i) == 0; ++i.index) {
                    if (i.type != V4L2_FRMIVAL_TYPE_DISCRETE) { mejor = 0; r = {1, 30}; break; }
                    if (!i.discrete.numerator) continue;
                    const double x = std::abs(double(i.discrete.denominator) / i.discrete.numerator - 30);
                    if (x < mejor) { mejor = x; r = i.discrete; }
                }
                if (mejor > 1e8) mejor = 0; // no lo dice
                const double q = std::abs(double(w) - 1280) + std::abs(double(h) - 720) + mejor * 40;
                if (q < nota) { nota = q; ritmo = r; sale->fmt.pix.width = w; sale->fmt.pix.height = h; sale->fmt.pix.pixelformat = tipo; }
                if (t.type != V4L2_FRMSIZE_TYPE_DISCRETE) break;
            }
        }
        if (nota > 1e17) return false;
        sale->type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        sale->fmt.pix.field = V4L2_FIELD_ANY;
        if (pide(f, VIDIOC_S_FMT, sale) < 0) return false;
        v4l2_streamparm p{};
        p.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        p.parm.capture.timeperframe = ritmo;
        pide(f, VIDIOC_S_PARM, &p);
        return true;
    }

    static void trabajar(const std::shared_ptr<Vuelta> &v, const QString &id, const Yo &yo)
    {
        const auto fallo = [&](const char *que) { decir(v, [yo, q = QString::fromLatin1(que)] { if (yo) Q_EMIT yo->informe({{"error", q}}); }); };
        const auto l = camaras();
        QString ruta;
        for (const auto &c : l) if (ruta.isEmpty() && (id.isEmpty() || c.id == id)) ruta = c.ruta;
        const int f = ruta.isEmpty() ? -1 : ::open(qPrintable(ruta), O_RDWR | O_NONBLOCK | O_CLOEXEC);
        if (f < 0) { fallo(ruta.isEmpty() ? "NotFoundError" : errno == EACCES ? "NotAllowedError" : "NotReadableError"); return; }
        struct Trozo { void *p = MAP_FAILED; size_t n = 0; } mem[4];
        v4l2_format fmt{};
        v4l2_requestbuffers pet{};
        pet.count = 4;
        pet.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        pet.memory = V4L2_MEMORY_MMAP;
        int tipo = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        bool bien = elegir(f, &fmt) && pide(f, VIDIOC_REQBUFS, &pet) == 0 && pet.count >= 2;
        for (uint32_t i = 0; bien && i < std::min(pet.count, 4u); ++i) {
            v4l2_buffer b{};
            b.type = pet.type;
            b.memory = V4L2_MEMORY_MMAP;
            b.index = i;
            bien = pide(f, VIDIOC_QUERYBUF, &b) == 0;
            if (bien) mem[i] = {mmap(nullptr, b.length, PROT_READ | PROT_WRITE, MAP_SHARED, f, b.m.offset), b.length};
            bien = bien && mem[i].p != MAP_FAILED && pide(f, VIDIOC_QBUF, &b) == 0;
        }
        bien = bien && pide(f, VIDIOC_STREAMON, &tipo) == 0;
        const int w = int(fmt.fmt.pix.width) & ~1, h = int(fmt.fmt.pix.height) & ~1, paso = int(fmt.fmt.pix.bytesperline);
        if (!bien) fallo("NotReadableError");
        else {
            Compresor x(w, h, 30, 6000000);
            SwsContext *sws = nullptr;
            AVCodecContext *jpg = nullptr;
            AVPacket *paq = av_packet_alloc();
            AVFrame *cuadro = av_frame_alloc();
            if (fmt.fmt.pix.pixelformat == V4L2_PIX_FMT_MJPEG) {
                const auto *k = avcodec_find_decoder(AV_CODEC_ID_MJPEG);
                jpg = k ? avcodec_alloc_context3(k) : nullptr;
                if (jpg) { jpg->thread_count = 1; if (avcodec_open2(jpg, k, nullptr) < 0) avcodec_free_context(&jpg); }
            }
            std::vector<uint8_t> nv(size_t(w) * size_t(h) * 3 / 2);
            bool primera = true;
            int malas = 0;
            while (!v->fin && x.vale()) {
                pollfd p{f, POLLIN, 0};
                const int r = poll(&p, 1, 500);
                if (v->ajuste.exchange(false)) {
                    QJsonObject o;
                    { const QMutexLocker c(&v->mu); o = v->quiere; }
                    aplicar(f, o);
                    decir(v, [yo, j = contar(f)] { if (yo) Q_EMIT yo->informe(j); });
                }
                if (r == 0) { if (++malas > 10) { fallo("NotReadableError"); break; } continue; }
                v4l2_buffer b{};
                b.type = pet.type;
                b.memory = V4L2_MEMORY_MMAP;
                if (pide(f, VIDIOC_DQBUF, &b) < 0) { if (errno == EAGAIN) continue; fallo(errno == ENODEV ? "NotFoundError" : "NotReadableError"); break; }
                malas = 0;
                const auto *s = static_cast<const uint8_t *>(mem[b.index].p);
                const uint8_t *ent[4] = {s};
                int pasos[4] = {paso};
                AVPixelFormat de = AV_PIX_FMT_YUYV422;
                bool hay = !(b.flags & V4L2_BUF_FLAG_ERROR) && b.bytesused;
                if (fmt.fmt.pix.pixelformat == V4L2_PIX_FMT_NV12) { de = AV_PIX_FMT_NV12; ent[1] = s + size_t(paso) * fmt.fmt.pix.height; pasos[1] = paso; hay = hay && b.bytesused >= size_t(paso) * fmt.fmt.pix.height * 3 / 2; }
                else if (fmt.fmt.pix.pixelformat == V4L2_PIX_FMT_MJPEG) {
                    hay = hay && jpg && av_new_packet(paq, int(b.bytesused)) == 0;
                    if (hay) { memcpy(paq->data, s, b.bytesused); hay = avcodec_send_packet(jpg, paq) == 0 && avcodec_receive_frame(jpg, cuadro) == 0 && cuadro->width >= w && cuadro->height >= h; av_packet_unref(paq); }
                    if (hay) { de = AVPixelFormat(cuadro->format); for (int i = 0; i < 4; ++i) { ent[i] = cuadro->data[i]; pasos[i] = cuadro->linesize[i]; } }
                } else hay = hay && b.bytesused >= size_t(paso) * size_t(h);
                if (hay) {
                    uint8_t *sal[4] = {nv.data(), nv.data() + size_t(w) * size_t(h)};
                    const int ps[4] = {w, w};
                    sws = sws_getCachedContext(sws, w, h, de, w, h, AV_PIX_FMT_NV12, SWS_POINT, nullptr, nullptr, nullptr);
                    if (sws) sws_scale(sws, ent, pasos, 0, h, sal, ps);
                }
                pide(f, VIDIOC_QBUF, &b);
                if (!hay) continue;
                if (std::exchange(primera, false)) {
                    auto j = contar(f);
                    j["nueva"] = true;
                    qInfo("cámara: %dx%d, %.4s, %s", w, h, reinterpret_cast<const char *>(&fmt.fmt.pix.pixelformat), qPrintable(x.nombre()));
                    decir(v, [yo, j] { if (yo) Q_EMIT yo->informe(j); });
                }
                for (const auto &t : x.entra(nv.data(), w, nv.data() + size_t(w) * size_t(h), w, v->completa.exchange(false))) decir(v, [yo, t] { if (yo) Q_EMIT yo->imagen(t.completa, t.datos); });
            }
            sws_freeContext(sws);
            avcodec_free_context(&jpg);
            av_packet_free(&paq);
            av_frame_free(&cuadro);
            pide(f, VIDIOC_STREAMOFF, &tipo);
        }
        for (auto &m : mem) if (m.p != MAP_FAILED) munmap(m.p, m.n);
        ::close(f);
    }
    const QString m_id;
    std::shared_ptr<Vuelta> m_v;
};
}

std::unique_ptr<Altavoces> Altavoces::crear() { return std::make_unique<AltavocesPw>(); }
std::unique_ptr<Microfono> Microfono::crear() { return std::make_unique<MicrofonoPw>(); }
std::unique_ptr<Camara> Camara::crear(const QString &id) { return std::make_unique<CamaraV4>(id); }
QList<Camara::Una> Camara::lista() { QList<Una> l; for (const auto &c : camaras()) l << Una{c.id, c.nombre}; return l; }
