#include "video_linux.h"
#include <algorithm>
#include <cstring>
#include <QTimer>
#include <pipewire/pipewire.h>
#include <spa/buffer/meta.h>
#include <spa/param/video/format-utils.h>
#include <utility>

struct VideoPw::Oyente { spa_hook h{}; };

VideoPw::VideoPw(quint32 nodo, QSize tam, bool existe, QObject *padre) : QObject(padre), m_tam(tam), m_oye(new Oyente)
{
    pw_init(nullptr, nullptr);
    m_hilo = pw_thread_loop_new("pontella-video", nullptr);
    m_ctx = pw_context_new(pw_thread_loop_get_loop(m_hilo), nullptr, 0);
    m_core = m_ctx ? pw_context_connect(m_ctx, nullptr, 0) : nullptr;
    if (!m_core) { qWarning("vídeo: no se puede hablar con PipeWire"); return; }
    static const pw_stream_events ev = [] {
        pw_stream_events e{};
        e.version = PW_VERSION_STREAM_EVENTS;
        e.process = [](void *y) { static_cast<VideoPw *>(y)->recibir(); };
        e.param_changed = [](void *y, uint32_t id, const spa_pod *p) { static_cast<VideoPw *>(y)->formato(id, p); };
        e.state_changed = [](void *y, pw_stream_state, pw_stream_state s, const char *t) {
            if (s != PW_STREAM_STATE_ERROR) return;
            auto *v = static_cast<VideoPw *>(y);
            QMetaObject::invokeMethod(v, [v, q = QString::fromUtf8(t)] { Q_EMIT v->fallo(q); }, Qt::QueuedConnection);
        };
        return e;
    }();
    auto *s = pw_stream_new(m_core, "pontella-pantalla", pw_properties_new(PW_KEY_MEDIA_TYPE, "Video", PW_KEY_MEDIA_CATEGORY, "Capture", PW_KEY_MEDIA_ROLE, "Screen", nullptr));
    pw_stream_add_listener(s, &m_oye->h, &ev, this);
    // El tamaño y las imágenes por segundo que se piden aquí son los que tendrá la pantalla
    uint8_t m[1024];
    spa_pod_builder b = SPA_POD_BUILDER_INIT(m, sizeof m);
    spa_rectangle t = SPA_RECTANGLE(uint32_t(tam.width()), uint32_t(tam.height()));
    spa_rectangle t0 = SPA_RECTANGLE(16, 16), t1 = SPA_RECTANGLE(16384, 16384);
    spa_fraction cero = SPA_FRACTION(0, 1), max = SPA_FRACTION(120, 1), uno = SPA_FRACTION(1, 1), mil = SPA_FRACTION(1000, 1);
    spa_pod_frame fr;
    spa_pod_builder_push_object(&b, &fr, SPA_TYPE_OBJECT_Format, SPA_PARAM_EnumFormat);
    spa_pod_builder_add(&b,
        SPA_FORMAT_mediaType, SPA_POD_Id(SPA_MEDIA_TYPE_video), SPA_FORMAT_mediaSubtype, SPA_POD_Id(SPA_MEDIA_SUBTYPE_raw),
        SPA_FORMAT_VIDEO_format, SPA_POD_CHOICE_ENUM_Id(3, SPA_VIDEO_FORMAT_BGRx, SPA_VIDEO_FORMAT_BGRx, SPA_VIDEO_FORMAT_BGRA),
        SPA_FORMAT_VIDEO_framerate, SPA_POD_Fraction(&cero), 0);
    if (existe) spa_pod_builder_add(&b, SPA_FORMAT_VIDEO_size, SPA_POD_CHOICE_RANGE_Rectangle(&t, &t0, &t1), SPA_FORMAT_VIDEO_maxFramerate, SPA_POD_CHOICE_RANGE_Fraction(&max, &uno, &mil), 0);
    else spa_pod_builder_add(&b, SPA_FORMAT_VIDEO_size, SPA_POD_Rectangle(&t), SPA_FORMAT_VIDEO_maxFramerate, SPA_POD_Fraction(&max), 0);
    const spa_pod *p[] = {static_cast<spa_pod *>(spa_pod_builder_pop(&b, &fr))};
    if (pw_stream_connect(s, PW_DIRECTION_INPUT, nodo, pw_stream_flags(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS), p, 1) < 0) { pw_stream_destroy(s); return; }
    m_flujo = s;
    m_obrero = std::thread([this] { trabajar(); });
    pw_thread_loop_start(m_hilo);
    if (!existe) return;
    // GNOME no da la imagen de un monitor que está quieto hasta que algo se mueve en él. Pararla y seguir hace que lo dibuje entero
    auto *r = new QTimer(this);
    connect(r, &QTimer::timeout, this, [this, r, n = 0]() mutable {
        { const std::lock_guard g(m_mu); if (!m_ultima.empty() || ++n > 20) { r->stop(); return; } }
        const auto poner = [this](bool si) { pw_thread_loop_lock(m_hilo); pw_stream_set_active(m_flujo, si); pw_thread_loop_unlock(m_hilo); };
        poner(false);
        QTimer::singleShot(60, this, [poner] { poner(true); });
    });
    r->start(400);
}

VideoPw::~VideoPw()
{
    if (m_hilo) pw_thread_loop_stop(m_hilo);
    { const std::lock_guard g(m_mu); m_fin = true; }
    m_hay.notify_all();
    if (m_obrero.joinable()) m_obrero.join();
    if (m_flujo) pw_stream_destroy(m_flujo);
    if (m_core) pw_core_disconnect(m_core);
    if (m_ctx) pw_context_destroy(m_ctx);
    if (m_hilo) pw_thread_loop_destroy(m_hilo);
}

void VideoPw::ver(bool si)
{
    { const std::lock_guard g(m_mu); m_ver = si; m_pausa = false; m_completa = si; }
    m_hay.notify_all();
}
void VideoPw::pausar(bool si)
{
    { const std::lock_guard g(m_mu); m_pausa = si; }
    m_hay.notify_all();
}

void VideoPw::formato(quint32 id, const spa_pod *f)
{
    if (id != SPA_PARAM_Format) return;
    if (!f) { if (std::exchange(m_empezada, false)) QMetaObject::invokeMethod(this, [this] { Q_EMIT cortada(); }, Qt::QueuedConnection); return; }
    m_empezada = true;
    spa_video_info_raw v{};
    if (spa_format_video_raw_parse(f, &v) >= 0 && v.size.width && v.size.height) { const std::lock_guard g(m_mu); m_tam = QSize(int(v.size.width), int(v.size.height)); }
    uint8_t m[512];
    spa_pod_builder b = SPA_POD_BUILDER_INIT(m, sizeof m);
    const auto cursor = [](int l) { return int(sizeof(spa_meta_cursor) + sizeof(spa_meta_bitmap)) + l * l * 4; };
    // En memoria normal: hay que copiarla para comprimirla en otro hilo
    const spa_pod *p[] = {static_cast<spa_pod *>(spa_pod_builder_add_object(&b, SPA_TYPE_OBJECT_ParamBuffers, SPA_PARAM_Buffers,
        SPA_PARAM_BUFFERS_buffers, SPA_POD_CHOICE_RANGE_Int(4, 2, 8), SPA_PARAM_BUFFERS_dataType, SPA_POD_CHOICE_FLAGS_Int((1 << SPA_DATA_MemFd) | (1 << SPA_DATA_MemPtr)))),
        static_cast<spa_pod *>(spa_pod_builder_add_object(&b, SPA_TYPE_OBJECT_ParamMeta, SPA_PARAM_Meta, SPA_PARAM_META_type, SPA_POD_Id(SPA_META_Cursor),
            SPA_PARAM_META_size, SPA_POD_CHOICE_RANGE_Int(cursor(384), cursor(1), cursor(512))))};
    pw_stream_update_params(m_flujo, p, 2);
}

void VideoPw::recibir()
{
    bool algo = false;
    pw_buffer *imagen = nullptr;
    while (auto *b = pw_stream_dequeue_buffer(m_flujo)) {
        const auto *m = static_cast<spa_meta *>(spa_buffer_find_meta(b->buffer, SPA_META_Cursor));
        if (m && m->data && m->size >= sizeof(spa_meta_cursor)) algo |= leerPuntero(m);
        // Los que solo traen el puntero vienen sin imagen
        const auto &d = b->buffer->datas[0];
        if (d.data && d.chunk->size && !(d.chunk->flags & SPA_CHUNK_FLAG_CORRUPTED)) std::swap(b, imagen);
        if (b) pw_stream_queue_buffer(m_flujo, b);
    }
    if (imagen) {
        const auto &d = imagen->buffer->datas[0];
        const size_t w = size_t(m_tam.width()) * 4, h = size_t(m_tam.height());
        const size_t paso = d.chunk->stride > 0 ? size_t(d.chunk->stride) : w;
        if (paso >= w && d.chunk->offset + paso * (h - 1) + w <= d.maxsize) {
            const auto *s = static_cast<const uint8_t *>(d.data) + d.chunk->offset;
            const std::lock_guard g(m_mu);
            m_ultima.resize(w * h);
            m_tamUltima = m_tam;
            for (size_t i = 0; i < h; ++i) memcpy(m_ultima.data() + i * w, s + i * paso, w);
            algo = true;
        }
        pw_stream_queue_buffer(m_flujo, imagen);
    }
    if (!algo) return;
    { const std::lock_guard g(m_mu); m_nueva = true; }
    m_hay.notify_all();
}

// Devuelve si ha cambiado algo
bool VideoPw::leerPuntero(const spa_meta *m)
{
    const auto *c = static_cast<const spa_meta_cursor *>(m->data);
    const std::lock_guard g(m_mu);
    auto &p = m_puntero;
    if (!spa_meta_cursor_is_valid(c)) return std::exchange(p.hay, false); // está en otra pantalla
    bool cambia = !p.hay || p.x != c->position.x || p.y != c->position.y;
    p.hay = true;
    p.x = c->position.x;
    p.y = c->position.y;
    // El dibujo solo viene cuando es otro
    if (c->bitmap_offset < sizeof(spa_meta_cursor) || c->bitmap_offset + sizeof(spa_meta_bitmap) > m->size) return cambia;
    const auto *b = SPA_PTROFF(c, c->bitmap_offset, const spa_meta_bitmap);
    const size_t w = b->size.width, h = b->size.height, paso = b->stride > 0 ? size_t(b->stride) : w * 4;
    p.w = p.h = 0;
    p.dx = c->hotspot.x;
    p.dy = c->hotspot.y;
    if (!w || !h || w > 512 || h > 512 || paso < w * 4 || c->bitmap_offset + b->offset + paso * (h - 1) + w * 4 > m->size || (b->format != SPA_VIDEO_FORMAT_RGBA && b->format != SPA_VIDEO_FORMAT_BGRA)) return true;
    p.w = int(w);
    p.h = int(h);
    p.dibujo.resize(w * h * 4);
    for (size_t i = 0; i < h; ++i) memcpy(p.dibujo.data() + i * w * 4, SPA_PTROFF(b, b->offset + i * paso, const uint8_t), w * 4);
    if (b->format == SPA_VIDEO_FORMAT_BGRA) for (size_t i = 0; i < p.dibujo.size(); i += 4) std::swap(p.dibujo[i], p.dibujo[i + 2]);
    return true;
}

void VideoPw::dibujar(std::vector<uint8_t> &q, QSize tam, const Puntero &p)
{
    if (!p.hay) return;
    const int ox = p.x - p.dx, oy = p.y - p.dy;
    for (int y = std::max(0, -oy); y < p.h && oy + y < tam.height(); ++y)
        for (int x = std::max(0, -ox); x < p.w && ox + x < tam.width(); ++x) {
            const uint8_t *s = p.dibujo.data() + (size_t(y) * size_t(p.w) + size_t(x)) * 4;
            uint8_t *d = q.data() + (size_t(oy + y) * size_t(tam.width()) + size_t(ox + x)) * 4;
            const int resto = 255 - s[3];
            for (int i = 0; i < 3; ++i) d[i] = uint8_t(std::min(255, s[2 - i] + d[i] * resto / 255));
        }
}

void VideoPw::trabajar()
{
    std::unique_ptr<Compresor> x;
    Puntero puntero;
    QSize tam, deX;
    for (;;) {
        bool completa;
        {
            std::unique_lock g(m_mu);
            m_hay.wait(g, [this] { return m_fin || (m_ver && !m_pausa && !m_ultima.empty() && (m_nueva || m_completa)); });
            if (m_fin) return;
            m_nueva = false;
            completa = std::exchange(m_completa, false);
            m_trabajo = m_ultima; // «ultima» se queda: hace falta si piden otra completa y no cambia nada
            puntero = m_puntero;
            tam = m_tamUltima;
        }
        dibujar(m_trabajo, tam, puntero);
        if (!x || deX != tam) { // al replicar, el usuario puede cambiarle la resolución
            deX = tam;
            completa = true;
            x.reset();
            x = std::make_unique<Compresor>(tam.width() & ~1, tam.height() & ~1, Compresor::Pantalla{});
            if (!x->vale()) { QMetaObject::invokeMethod(this, [this] { Q_EMIT fallo(tr("No se puede comprimir la imagen.")); }, Qt::QueuedConnection); return; }
            qInfo("pantalla de %dx%d: %s", tam.width(), tam.height(), qPrintable(x->nombre()));
        }
        for (const auto &t : x->entraBgrx(m_trabajo.data(), tam.width() * 4, completa))
            QMetaObject::invokeMethod(this, [this, t] { Q_EMIT paquete(t.completa, t.datos); }, Qt::QueuedConnection);
    }
}
