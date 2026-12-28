#include "aparatos.h"
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/opt.h>
#include <libavutil/hwcontext.h>
#include <libswscale/swscale.h>
}

struct Compresor::Dentro {
    AVCodecContext *c = nullptr;
    AVFrame *f = av_frame_alloc();
    AVPacket *p = av_packet_alloc();
    qint64 n = 0;
    SwsContext *sws = nullptr;
    AVBufferRef *grafica = nullptr; // solo VAAPI
    ~Dentro() { sws_freeContext(sws); av_buffer_unref(&grafica); avcodec_free_context(&c); av_frame_free(&f); av_packet_free(&p); }
};

Compresor::Compresor(int w, int h, int porSegundo, int bits, const QString &solo) : d(new Dentro)
{
    // h264_mf solo con la gráfica: por programa retiene 16 imágenes, medio segundo
    for (const char *n : {"h264_mf", "libopenh264", "libx264"}) {
        const AVCodec *k = avcodec_find_encoder_by_name(n);
        if (!k || (!solo.isEmpty() && solo != QLatin1String(n))) continue;
        auto *c = avcodec_alloc_context3(k);
        c->width = w;
        c->height = h;
        c->time_base = {1, porSegundo};
        c->framerate = {porSegundo, 1};
        c->pix_fmt = !qstrcmp(n, "h264_mf") ? AV_PIX_FMT_NV12 : AV_PIX_FMT_YUV420P;
        c->bit_rate = bits;
        c->gop_size = porSegundo * 2;
        c->max_b_frames = 0;
        c->flags |= AV_CODEC_FLAG_LOW_DELAY;
        AVDictionary *o = nullptr;
        if (!qstrcmp(n, "h264_mf")) { av_dict_set(&o, "scenario", "video_conference", 0); av_dict_set(&o, "rate_control", "cbr", 0); av_dict_set(&o, "hw_encoding", "1", 0); }
        if (!qstrcmp(n, "libx264")) { av_dict_set(&o, "tune", "zerolatency", 0); av_dict_set(&o, "preset", "veryfast", 0); }
        const int r = avcodec_open2(c, k, &o);
        av_dict_free(&o);
        if (r < 0) { avcodec_free_context(&c); continue; }
        d->c = c;
        d->f->format = c->pix_fmt;
        d->f->width = w;
        d->f->height = h;
        if (av_frame_get_buffer(d->f, 0) < 0) avcodec_free_context(&d->c);
        return;
    }
}
Compresor::Compresor(int w, int h, Pantalla, const QString &solo) : d(new Dentro)
{
    av_log_set_level(AV_LOG_FATAL); // que no haya esa gráfica es normal, y libx264 lo cuenta todo
    for (const char *n : {"h264_vaapi", "h264_nvenc", "h264_amf", "h264_qsv", "h264_mf", "libx264", "libopenh264"}) {
        const AVCodec *k = avcodec_find_encoder_by_name(n);
        if (!k || (!solo.isEmpty() && solo != QLatin1String(n))) continue;
#ifdef Q_OS_WIN
        if (!qstrcmp(n, "h264_vaapi")) continue;
#else
        if (QByteArrayView(n).startsWith("h264_") && qstrcmp(n, "h264_vaapi")) continue;
#endif
        const bool va = !qstrcmp(n, "h264_vaapi"), otra = !va && QByteArrayView(n).startsWith("h264_");
        auto *c = avcodec_alloc_context3(k);
        c->width = w;
        c->height = h;
        c->time_base = {1, 120};
        c->framerate = {120, 1};
        c->pix_fmt = va ? AV_PIX_FMT_VAAPI : otra ? AV_PIX_FMT_NV12 : AV_PIX_FMT_YUV420P;
        c->gop_size = 1200; // las completas se piden cuando hacen falta
        c->max_b_frames = 0;
        c->flags |= AV_CODEC_FLAG_LOW_DELAY;
        AVDictionary *o = nullptr;
        bool bien = true;
        if (va) {
            bien = av_hwdevice_ctx_create(&d->grafica, AV_HWDEVICE_TYPE_VAAPI, nullptr, nullptr, 0) >= 0;
            if (auto *r = bien ? av_hwframe_ctx_alloc(d->grafica) : nullptr) {
                auto *q = reinterpret_cast<AVHWFramesContext *>(r->data);
                q->format = AV_PIX_FMT_VAAPI;
                q->sw_format = AV_PIX_FMT_NV12;
                q->width = w;
                q->height = h;
                q->initial_pool_size = 4;
                bien = av_hwframe_ctx_init(r) >= 0;
                c->hw_frames_ctx = r;
            }
            c->global_quality = 22;
            av_dict_set(&o, "rc_mode", "CQP", 0);
            av_dict_set(&o, "async_depth", "1", 0);
        } else if (!qstrcmp(n, "libx264")) {
            av_dict_set(&o, "tune", "zerolatency", 0);
            av_dict_set(&o, "preset", "ultrafast", 0);
            av_dict_set(&o, "crf", "20", 0);
            av_dict_set(&o, "forced-idr", "1", 0);
        } else if (!qstrcmp(n, "h264_nvenc")) {
            for (const auto &[k2, v] : {std::pair("preset", "p2"), {"tune", "ull"}, {"rc", "constqp"}, {"qp", "22"}, {"delay", "0"}, {"zerolatency", "1"}, {"forced-idr", "1"}}) av_dict_set(&o, k2, v, 0);
        } else if (!qstrcmp(n, "h264_amf")) {
            for (const auto &[k2, v] : {std::pair("usage", "ultralowlatency"), {"quality", "speed"}, {"rc", "cqp"}, {"qp_i", "22"}, {"qp_p", "22"}, {"forced_idr", "1"}}) av_dict_set(&o, k2, v, 0);
        } else if (!qstrcmp(n, "h264_qsv")) {
            c->global_quality = 22;
            for (const auto &[k2, v] : {std::pair("preset", "veryfast"), {"async_depth", "1"}, {"forced_idr", "1"}, {"look_ahead", "0"}}) av_dict_set(&o, k2, v, 0);
        } else {
            c->bit_rate = 25000000;
            if (otra) { av_dict_set(&o, "scenario", "display_remoting", 0); av_dict_set(&o, "rate_control", "ld_vbr", 0); av_dict_set(&o, "hw_encoding", "1", 0); }
        }
        bien = bien && avcodec_open2(c, k, &o) >= 0;
        av_dict_free(&o);
        d->f->format = va ? AV_PIX_FMT_NV12 : c->pix_fmt;
        d->f->width = w;
        d->f->height = h;
        d->c = c;
        // Hay gráficas que se abren y luego no comprimen: se prueba con una imagen
        if (bien && av_frame_get_buffer(d->f, 0) >= 0) {
            for (int i = 0; i < 3 && d->f->data[i]; ++i) memset(d->f->data[i], 128, size_t(d->f->linesize[i]) * size_t(i ? h / 2 : h));
            if (!comprimir(true).isEmpty()) return;
        }
        avcodec_free_context(&d->c);
        av_buffer_unref(&d->grafica);
        av_frame_unref(d->f);
        d->n = 0;
    }
}

QList<Compresor::Trozo> Compresor::entraBgrx(const uint8_t *p, int paso, bool completa)
{
    if (!d->c || av_frame_make_writable(d->f) < 0) return {};
    // Sin decir el color, sale BT.601 de rango limitado, que es lo acordado (PROTOCOLO.md)
    d->sws = sws_getCachedContext(d->sws, d->f->width, d->f->height, AV_PIX_FMT_BGR0, d->f->width, d->f->height, AVPixelFormat(d->f->format), SWS_POINT, nullptr, nullptr, nullptr);
    if (!d->sws) return {};
    sws_scale(d->sws, &p, &paso, 0, d->f->height, d->f->data, d->f->linesize);
    return comprimir(completa || d->n == 1); // la 0 fue la de ensayo
}
Compresor::~Compresor() = default;
bool Compresor::vale() const { return d->c; }
QString Compresor::nombre() const { return d->c ? QString::fromLatin1(d->c->codec->name) : QString(); }

QList<Compresor::Trozo> Compresor::entra(const uint8_t *y, int pasoY, const uint8_t *uv, int pasoUv, bool completa)
{
    QList<Trozo> l;
    if (!d->c || av_frame_make_writable(d->f) < 0) return l;
    auto *f = d->f;
    for (int i = 0; i < f->height; ++i) memcpy(f->data[0] + i * f->linesize[0], y + i * pasoY, size_t(f->width));
    for (int i = 0; i < f->height / 2; ++i) {
        const uint8_t *s = uv + i * pasoUv;
        if (f->format == AV_PIX_FMT_NV12) { memcpy(f->data[1] + i * f->linesize[1], s, size_t(f->width)); continue; }
        uint8_t *u = f->data[1] + i * f->linesize[1], *v = f->data[2] + i * f->linesize[2];
        for (int x = 0; x < f->width / 2; ++x) { u[x] = s[x * 2]; v[x] = s[x * 2 + 1]; }
    }
    return comprimir(completa);
}

QList<Compresor::Trozo> Compresor::comprimir(bool completa)
{
    QList<Trozo> l;
    AVFrame *f = d->f, *en = nullptr;
    if (d->grafica) {
        en = av_frame_alloc();
        if (av_hwframe_get_buffer(d->c->hw_frames_ctx, en, 0) < 0 || av_hwframe_transfer_data(en, f, 0) < 0) { av_frame_free(&en); return l; }
        f = en;
    }
    f->pts = d->n++;
    f->pict_type = completa ? AV_PICTURE_TYPE_I : AV_PICTURE_TYPE_NONE;
    const int r = avcodec_send_frame(d->c, f);
    av_frame_free(&en);
    if (r < 0) return l;
    while (avcodec_receive_packet(d->c, d->p) == 0) {
        l << Trozo{bool(d->p->flags & AV_PKT_FLAG_KEY), QByteArray(reinterpret_cast<const char *>(d->p->data), d->p->size)};
        av_packet_unref(d->p);
    }
    return l;
}
