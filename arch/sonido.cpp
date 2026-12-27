#include "sonido.h"
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QStandardPaths>
#include <QTimer>
#include <spa/param/audio/format-utils.h>
#include <spa/param/latency-utils.h>

static constexpr uint32_t Hz = 48000, Colchon = Hz * 2 * 40 / 1000; // 40 ms

Sonido::Sonido(QObject *padre) : QObject(padre) { pw_init(nullptr, nullptr); }
Sonido::~Sonido() { conectar(false); }

void Sonido::conectar(bool si)
{
    if (!si) {
        if (!m_hilo) return;
        pw_thread_loop_stop(m_hilo);
        if (m_alt) pw_stream_destroy(m_alt);
        if (m_mic) pw_stream_destroy(m_mic);
        if (m_core) pw_core_disconnect(m_core);
        if (m_ctx) pw_context_destroy(m_ctx);
        pw_thread_loop_destroy(m_hilo);
        m_alt = m_mic = nullptr;
        m_core = nullptr;
        m_ctx = nullptr;
        m_hilo = nullptr;
        m_enUso = false;
        return;
    }
    if (m_hilo) return;
    spa_ringbuffer_init(&m_anillo);
    m_listo = false;
    m_hilo = pw_thread_loop_new("puente-sonido", nullptr);
    m_ctx = pw_context_new(pw_thread_loop_get_loop(m_hilo), nullptr, 0);
    m_core = m_ctx ? pw_context_connect(m_ctx, nullptr, 0) : nullptr;
    if (!m_core) { qWarning("sonido: no se puede hablar con PipeWire"); conectar(false); return; }

    static const auto eventos = [](void (*f)(void *), bool mic) { pw_stream_events e{}; e.version = PW_VERSION_STREAM_EVENTS; e.process = f; if (mic) e.state_changed = &Sonido::estado; return e; };
    static const pw_stream_events ea = eventos(&Sonido::altavoz, false), em = eventos(&Sonido::microfono, true);
    const auto crear = [this](const char *nombre, const char *texto, const char *clase, const char *icono, const pw_stream_events *e, spa_hook *h, pw_direction dir, uint32_t canales) {
        auto *s = pw_stream_new(m_core, nombre, pw_properties_new(PW_KEY_MEDIA_CLASS, clase, PW_KEY_NODE_NAME, nombre, PW_KEY_NODE_DESCRIPTION, texto, PW_KEY_NODE_NICK, texto,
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
        if (pw_stream_connect(s, dir, PW_ID_ANY, pw_stream_flags(PW_STREAM_FLAG_MAP_BUFFERS), p, 1) < 0) qWarning("sonido: no se puede crear %s", texto);
        return s;
    };
    m_alt = crear("tahoe_puente_altavoces", "Altavoces del PC", "Audio/Sink", "audio-speakers", &ea, &m_oyeAlt, PW_DIRECTION_INPUT, 2);
    m_mic = crear("tahoe_puente_micro", "Micrófono del PC", "Audio/Source", "audio-input-microphone", &em, &m_oyeMic, PW_DIRECTION_OUTPUT, 1);
    // El sonido tarda unos 100 ms más que la imagen en salir por el PC: se avisa y los reproductores atrasan el vídeo
    uint8_t m[256];
    spa_pod_builder b = SPA_POD_BUILDER_INIT(m, sizeof m);
    spa_latency_info l = SPA_LATENCY_INFO(SPA_DIRECTION_INPUT);
    l.min_ns = l.max_ns = 100 * SPA_NSEC_PER_MSEC;
    const spa_pod *p[] = {spa_latency_build(&b, SPA_PARAM_Latency, &l)};
    pw_stream_update_params(m_alt, p, 1);
    pw_thread_loop_start(m_hilo);
    QTimer::singleShot(800, this, &Sonido::preferir);
}

void Sonido::altavoz(void *yo)
{
    auto *s = static_cast<Sonido *>(yo);
    auto *b = pw_stream_dequeue_buffer(s->m_alt);
    if (!b) return;
    const auto &d = b->buffer->datas[0];
    if (d.data && d.chunk->size) {
        const QByteArray q(static_cast<const char *>(d.data) + std::min(d.chunk->offset, d.maxsize), std::min(d.chunk->size, d.maxsize - std::min(d.chunk->offset, d.maxsize)));
        QMetaObject::invokeMethod(s, [s, q] { Q_EMIT s->suena(q); }, Qt::QueuedConnection);
    }
    pw_stream_queue_buffer(s->m_alt, b);
}

void Sonido::microfono(void *yo)
{
    auto *s = static_cast<Sonido *>(yo);
    auto *b = pw_stream_dequeue_buffer(s->m_mic);
    if (!b) return;
    auto &d = b->buffer->datas[0];
    if (d.data) {
        uint32_t n = d.maxsize & ~1u, i;
        if (b->requested) n = std::min<uint32_t>(n, b->requested * 2);
        int32_t hay = spa_ringbuffer_get_read_index(&s->m_anillo, &i);
        if (hay > int32_t(Colchon * 4)) { i += hay - Colchon; hay = Colchon; } // se ha acumulado retraso: se salta
        if (hay >= int32_t(std::max(Colchon, n))) s->m_listo = true;
        if (hay < int32_t(n)) s->m_listo = false;
        if (s->m_listo) { spa_ringbuffer_read_data(&s->m_anillo, s->m_datos, Bytes, i % Bytes, d.data, n); i += n; } else memset(d.data, 0, n);
        spa_ringbuffer_read_update(&s->m_anillo, i);
        d.chunk->offset = 0;
        d.chunk->stride = 2;
        d.chunk->size = n;
    }
    pw_stream_queue_buffer(s->m_mic, b);
}

void Sonido::voz(const QByteArray &pcm)
{
    if (!m_hilo || pcm.size() > qsizetype(Bytes / 2) || pcm.size() % 2) return;
    uint32_t i;
    const int32_t hay = spa_ringbuffer_get_write_index(&m_anillo, &i);
    if (hay < 0 || hay + pcm.size() > qsizetype(Bytes)) return;
    spa_ringbuffer_write_data(&m_anillo, m_datos, Bytes, i % Bytes, pcm.constData(), pcm.size());
    spa_ringbuffer_write_update(&m_anillo, i + pcm.size());
}

void Sonido::estado(void *yo, pw_stream_state, pw_stream_state ahora, const char *)
{
    auto *s = static_cast<Sonido *>(yo);
    const bool si = ahora == PW_STREAM_STATE_STREAMING;
    QMetaObject::invokeMethod(s, [s, si] { if (si != s->m_enUso) { s->m_enUso = si; Q_EMIT s->micro(si); } }, Qt::QueuedConnection);
}

// Solo la primera vez: después WirePlumber recuerda si el usuario prefiere estos o los del portátil
void Sonido::preferir()
{
    const QString marca = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/tahoe/puente/sonido-elegido";
    if (!m_hilo || QFile::exists(marca)) return;
    pw_thread_loop_lock(m_hilo);
    const uint32_t a = pw_stream_get_node_id(m_alt), m = pw_stream_get_node_id(m_mic);
    pw_thread_loop_unlock(m_hilo);
    if (a == PW_ID_ANY || m == PW_ID_ANY) return;
    if (QProcess::execute("wpctl", {"set-default", QString::number(a)}) == 0 && QProcess::execute("wpctl", {"set-default", QString::number(m)}) == 0) { QFile f(marca); (void)f.open(QIODevice::WriteOnly); }
}
