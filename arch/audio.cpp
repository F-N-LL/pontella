#include "audio.h"
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QStandardPaths>
#include <QTimer>
#include <spa/param/audio/format-utils.h>
#include <spa/param/latency-utils.h>

static constexpr uint32_t SampleRate = 48000, Prebuffer = SampleRate * 2 * 40 / 1000; // 40 ms

Audio::Audio(QObject *parent) : QObject(parent) { pw_init(nullptr, nullptr); }
Audio::~Audio() { setConnected(false); }

void Audio::setConnected(bool on)
{
    if (!on) {
        if (!m_loop) return;
        pw_thread_loop_stop(m_loop);
        if (m_spk) pw_stream_destroy(m_spk);
        if (m_mic) pw_stream_destroy(m_mic);
        if (m_core) pw_core_disconnect(m_core);
        if (m_ctx) pw_context_destroy(m_ctx);
        pw_thread_loop_destroy(m_loop);
        m_spk = m_mic = nullptr;
        m_core = nullptr;
        m_ctx = nullptr;
        m_loop = nullptr;
        m_inUse = false;
        return;
    }
    if (m_loop) return;
    spa_ringbuffer_init(&m_ring);
    m_ready = false;
    // PipeWire thread and node names kept for compatibility with saved defaults
    m_loop = pw_thread_loop_new("puente-sonido", nullptr);
    m_ctx = pw_context_new(pw_thread_loop_get_loop(m_loop), nullptr, 0);
    m_core = m_ctx ? pw_context_connect(m_ctx, nullptr, 0) : nullptr;
    if (!m_core) { qWarning("audio: cannot talk to PipeWire"); setConnected(false); return; }

    static const auto events = [](void (*f)(void *), bool mic) { pw_stream_events e{}; e.version = PW_VERSION_STREAM_EVENTS; e.process = f; if (mic) e.state_changed = &Audio::onState; return e; };
    static const pw_stream_events es = events(&Audio::onSpeaker, false), em = events(&Audio::onMic, true);
    const auto makeStream = [this](const char *name, const char *label, const char *mediaClass, const char *icon, const pw_stream_events *e, spa_hook *h, pw_direction dir, uint32_t channels) {
        auto *s = pw_stream_new(m_core, name, pw_properties_new(PW_KEY_MEDIA_CLASS, mediaClass, PW_KEY_NODE_NAME, name, PW_KEY_NODE_DESCRIPTION, label, PW_KEY_NODE_NICK, label,
            PW_KEY_NODE_VIRTUAL, "true", PW_KEY_NODE_NETWORK, "true", PW_KEY_NODE_LATENCY, "480/48000", PW_KEY_DEVICE_ICON_NAME, icon, nullptr));
        pw_stream_add_listener(s, h, e, this);
        uint8_t m[1024];
        spa_pod_builder b = SPA_POD_BUILDER_INIT(m, sizeof m);
        spa_audio_info_raw i{};
        i.format = SPA_AUDIO_FORMAT_S16_LE;
        i.rate = SampleRate;
        i.channels = channels;
        i.position[0] = channels == 1 ? SPA_AUDIO_CHANNEL_MONO : SPA_AUDIO_CHANNEL_FL;
        if (channels == 2) i.position[1] = SPA_AUDIO_CHANNEL_FR;
        const spa_pod *p[] = {spa_format_audio_raw_build(&b, SPA_PARAM_EnumFormat, &i)};
        if (pw_stream_connect(s, dir, PW_ID_ANY, pw_stream_flags(PW_STREAM_FLAG_MAP_BUFFERS), p, 1) < 0) qWarning("audio: cannot create %s", label);
        return s;
    };
    m_spk = makeStream("tahoe_puente_altavoces", "Altavoces del PC", "Audio/Sink", "audio-speakers", &es, &m_spkHook, PW_DIRECTION_INPUT, 2);
    m_mic = makeStream("tahoe_puente_micro", "Micrófono del PC", "Audio/Source", "audio-input-microphone", &em, &m_micHook, PW_DIRECTION_OUTPUT, 1);
    // Audio plays about 100 ms later than video on the PC: report it so players delay video
    uint8_t m[256];
    spa_pod_builder b = SPA_POD_BUILDER_INIT(m, sizeof m);
    spa_latency_info l = SPA_LATENCY_INFO(SPA_DIRECTION_INPUT);
    l.min_ns = l.max_ns = 100 * SPA_NSEC_PER_MSEC;
    const spa_pod *p[] = {spa_latency_build(&b, SPA_PARAM_Latency, &l)};
    pw_stream_update_params(m_spk, p, 1);
    pw_thread_loop_start(m_loop);
    QTimer::singleShot(800, this, &Audio::setDefault);
}

void Audio::onSpeaker(void *self)
{
    auto *s = static_cast<Audio *>(self);
    auto *b = pw_stream_dequeue_buffer(s->m_spk);
    if (!b) return;
    const auto &d = b->buffer->datas[0];
    if (d.data && d.chunk->size) {
        const QByteArray q(static_cast<const char *>(d.data) + std::min(d.chunk->offset, d.maxsize), std::min(d.chunk->size, d.maxsize - std::min(d.chunk->offset, d.maxsize)));
        QMetaObject::invokeMethod(s, [s, q] { Q_EMIT s->audioOut(q); }, Qt::QueuedConnection);
    }
    pw_stream_queue_buffer(s->m_spk, b);
}

void Audio::onMic(void *self)
{
    auto *s = static_cast<Audio *>(self);
    auto *b = pw_stream_dequeue_buffer(s->m_mic);
    if (!b) return;
    auto &d = b->buffer->datas[0];
    if (d.data) {
        uint32_t n = d.maxsize & ~1u, i;
        if (b->requested) n = std::min<uint32_t>(n, b->requested * 2);
        int32_t avail = spa_ringbuffer_get_read_index(&s->m_ring, &i);
        if (avail > int32_t(Prebuffer * 4)) { i += avail - Prebuffer; avail = Prebuffer; } // lag built up: drop
        if (avail >= int32_t(std::max(Prebuffer, n))) s->m_ready = true;
        if (avail < int32_t(n)) s->m_ready = false;
        if (s->m_ready) { spa_ringbuffer_read_data(&s->m_ring, s->m_data, Bytes, i % Bytes, d.data, n); i += n; } else memset(d.data, 0, n);
        spa_ringbuffer_read_update(&s->m_ring, i);
        d.chunk->offset = 0;
        d.chunk->stride = 2;
        d.chunk->size = n;
    }
    pw_stream_queue_buffer(s->m_mic, b);
}

void Audio::pushVoice(const QByteArray &pcm)
{
    if (!m_loop || pcm.size() > qsizetype(Bytes / 2) || pcm.size() % 2) return;
    uint32_t i;
    const int32_t filled = spa_ringbuffer_get_write_index(&m_ring, &i);
    if (filled < 0 || filled + pcm.size() > qsizetype(Bytes)) return;
    spa_ringbuffer_write_data(&m_ring, m_data, Bytes, i % Bytes, pcm.constData(), pcm.size());
    spa_ringbuffer_write_update(&m_ring, i + pcm.size());
}

void Audio::onState(void *self, pw_stream_state, pw_stream_state now, const char *)
{
    auto *s = static_cast<Audio *>(self);
    const bool on = now == PW_STREAM_STATE_STREAMING;
    QMetaObject::invokeMethod(s, [s, on] { if (on != s->m_inUse) { s->m_inUse = on; Q_EMIT s->micActive(on); } }, Qt::QueuedConnection);
}

// First time only: afterwards WirePlumber remembers whether the user prefers these or the laptop's
void Audio::setDefault()
{
    // Marker file path kept for compatibility
    const QString marker = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/tahoe/puente/sonido-elegido";
    if (!m_loop || QFile::exists(marker)) return;
    pw_thread_loop_lock(m_loop);
    const uint32_t a = pw_stream_get_node_id(m_spk), m = pw_stream_get_node_id(m_mic);
    pw_thread_loop_unlock(m_loop);
    if (a == PW_ID_ANY || m == PW_ID_ANY) return;
    if (QProcess::execute("wpctl", {"set-default", QString::number(a)}) == 0 && QProcess::execute("wpctl", {"set-default", QString::number(m)}) == 0) { QFile f(marker); (void)f.open(QIODevice::WriteOnly); }
}
