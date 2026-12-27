#include "aparatos.h"
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/opt.h>
}

struct Compresor::Dentro {
    AVCodecContext *c = nullptr;
    AVFrame *f = av_frame_alloc();
    AVPacket *p = av_packet_alloc();
    qint64 n = 0;
    ~Dentro() { avcodec_free_context(&c); av_frame_free(&f); av_packet_free(&p); }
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
    f->pts = d->n++;
    f->pict_type = completa ? AV_PICTURE_TYPE_I : AV_PICTURE_TYPE_NONE;
    if (avcodec_send_frame(d->c, f) < 0) return l;
    while (avcodec_receive_packet(d->c, d->p) == 0) {
        l << Trozo{bool(d->p->flags & AV_PKT_FLAG_KEY), QByteArray(reinterpret_cast<const char *>(d->p->data), d->p->size)};
        av_packet_unref(d->p);
    }
    return l;
}
