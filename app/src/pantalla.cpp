#include "pantalla.h"
#include <cmath>
#include <QCursor>
#include <QElapsedTimer>
#include <QOpenGLContext>
#include <QOpenGLExtraFunctions>
#include <QOpenGLShaderProgram>
#include <QMatrix3x3>
#include <QScreen>
#include <QGuiApplication>
#include <QThread>
#include <QVector2D>
#include <QVector3D>
#include <QSurfaceFormat>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext.h>
}
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#ifdef Q_OS_LINUX
#include "destino_linux.h"
wl_callback *pedirCuadro(QWindow *, void (*)(void *), void *); // in captura_linux.cpp
void soltarCuadro(wl_callback *);
#endif

struct Descompresor::Dentro {
    AVCodecContext *c = nullptr;
    AVPacket *p = av_packet_alloc();
    AVFrame *f = av_frame_alloc(), *abajo = av_frame_alloc();
    AVBufferRef *hw = nullptr;
    AVPixelFormat pedido = AV_PIX_FMT_NONE;
    ~Dentro() { avcodec_free_context(&c); av_packet_free(&p); av_frame_free(&f); av_frame_free(&abajo); av_buffer_unref(&hw); }
};

Descompresor::Descompresor(bool conGrafica) : d(new Dentro)
{
    const AVCodec *k = avcodec_find_decoder(AV_CODEC_ID_H264);
    if (!k) return;
#ifdef Q_OS_WIN
    constexpr auto tipo = AV_HWDEVICE_TYPE_D3D11VA;
#else
    constexpr auto tipo = AV_HWDEVICE_TYPE_VAAPI;
#endif
    if (conGrafica && av_hwdevice_ctx_create(&d->hw, tipo, nullptr, nullptr, 0) == 0)
        for (int i = 0; const AVCodecHWConfig *q = avcodec_get_hw_config(k, i); ++i)
            if (q->device_type == tipo && (q->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX)) d->pedido = q->pix_fmt;
    d->c = avcodec_alloc_context3(k);
    d->c->flags |= AV_CODEC_FLAG_LOW_DELAY;
    d->c->thread_count = 1; // with more, each thread buffers a frame
    d->c->opaque = d.get();
    if (d->pedido != AV_PIX_FMT_NONE) d->c->hw_device_ctx = av_buffer_ref(d->hw);
    d->c->get_format = [](AVCodecContext *c, const AVPixelFormat *l) {
        const auto quiero = static_cast<Dentro *>(c->opaque)->pedido;
        for (auto *i = l; *i != AV_PIX_FMT_NONE; ++i) if (*i == quiero) return *i;
        return avcodec_default_get_format(c, l);
    };
    if (avcodec_open2(d->c, k, nullptr) < 0) avcodec_free_context(&d->c);
}
Descompresor::~Descompresor() = default;

const AVFrame *Descompresor::entra(const QByteArray &h264, bool *error)
{
    *error = true;
    if (!d->c || h264.isEmpty() || av_new_packet(d->p, int(h264.size())) < 0) return nullptr;
    memcpy(d->p->data, h264.constData(), size_t(h264.size()));
    const int r = avcodec_send_packet(d->c, d->p);
    av_packet_unref(d->p);
    if (r < 0) return nullptr;
    const AVFrame *sale = nullptr;
    for (;;) {
        const int q = avcodec_receive_frame(d->c, d->f);
        if (q == AVERROR(EAGAIN)) break;
        if (q < 0) return nullptr;
        m_usaGrafica = d->f->hw_frames_ctx;
        if (!m_usaGrafica) { av_frame_unref(d->abajo); av_frame_move_ref(d->abajo, d->f); }
        else {
            av_frame_unref(d->abajo);
            if (av_hwframe_transfer_data(d->abajo, d->f, 0) < 0) return nullptr;
            av_frame_copy_props(d->abajo, d->f);
            d->abajo->width = d->f->width; // without the padding the GPU adds
            d->abajo->height = d->f->height;
        }
        if (d->abajo->format != AV_PIX_FMT_NV12 && d->abajo->format != AV_PIX_FMT_YUV420P && d->abajo->format != AV_PIX_FMT_YUVJ420P) return nullptr;
        sale = d->abajo;
    }
    *error = false;
    return sale;
}

Pantalla::Pantalla(int n, const Monitor &m, bool oculta) : m_n(n), m_mon(m), m_oculta(oculta)
{
    setSurfaceType(QSurface::OpenGLSurface);
    QSurfaceFormat f;
    f.setSwapInterval(0);
    f.setSwapBehavior(QSurfaceFormat::DoubleBuffer);
    setFormat(f);
    setTitle(QStringLiteral("Pontella %1").arg(n + 1));
#ifndef Q_OS_WIN
    // On Wayland the compositor decides placement: request fullscreen on that monitor
    if (!oculta) { setFlags(Qt::Window | Qt::FramelessWindowHint); aSuMonitor(); }
    else
#endif
    setFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | (oculta ? Qt::WindowDoesNotAcceptFocus | Qt::WindowTransparentForInput : Qt::WindowFlags()));
    setCursor(Qt::BlankCursor);
    create();
#ifdef Q_OS_WIN
    // In Windows coordinates, independent of per-monitor scaling
    SetWindowPos(HWND(winId()), HWND_TOPMOST, m.x - (oculta ? 30000 : 0), m.y, m.w, m.h, SWP_NOACTIVATE);
#else
    if (oculta || m.nombre.isEmpty()) setGeometry(m.x, m.y, m.w, m.h);
#endif
    m_gl = std::make_unique<QOpenGLContext>();
    m_gl->setFormat(requestedFormat());
    if (!m_gl->create()) qWarning("pantalla %d: no hay OpenGL", n);
    m_gl->moveToThread(nullptr); // picked up by the render thread
    m_hilo = std::thread([this] { trabajar(); });
}

// Qt requests fullscreen where it thinks the window is: without geometry, all would land on the first monitor
void Pantalla::aSuMonitor()
{
    for (auto *s : QGuiApplication::screens()) if (s->name() == m_mon.nombre) { setScreen(s); setGeometry(s->geometry()); }
}

void Pantalla::exposeEvent(QExposeEvent *)
{
    const QMutexLocker c(&m_mu);
    m_repintar = true;
    m_hay.wakeAll();
}

bool Pantalla::nativeEvent(const QByteArray &tipo, void *mensaje, qintptr *resultado)
{
#ifdef Q_OS_WIN
    if (static_cast<MSG *>(mensaje)->message == WM_SETCURSOR) { SetCursor(nullptr); *resultado = TRUE; return true; }
#endif
    return QWindow::nativeEvent(tipo, mensaje, resultado);
}

Pantalla::~Pantalla()
{
    { const QMutexLocker c(&m_mu); m_fin = true; }
    m_hay.wakeAll();
    m_hilo.join();
#ifdef Q_OS_LINUX
    soltarCuadro(m_cuadro);
#endif
}

// On the window thread
void Pantalla::otroCuadro()
{
#ifdef Q_OS_LINUX
    const QMutexLocker c(&m_mu); // and not m_pintando: the render thread may be waiting for this window to service the compositor
    soltarCuadro(std::exchange(m_cuadro, nullptr));
    m_libre = true;
    m_hay.wakeAll();
#endif
}

void Pantalla::imagen(bool completa, const QByteArray &h264)
{
    const QMutexLocker c(&m_mu);
    if (m_espera && !completa) return;
    m_espera = false;
    if (completa) m_cola.clear(); // the previous one is no longer needed
    m_cola.push_back({completa, h264});
    if (m_cola.size() > 240) { m_cola.clear(); m_espera = true; QMetaObject::invokeMethod(this, [this] { Q_EMIT pideCompleta(); }, Qt::QueuedConnection); }
    m_hay.wakeAll();
}

void Pantalla::mostrar(bool si)
{
    if (si) {
#ifdef Q_OS_WIN
        show();
        SetWindowPos(HWND(winId()), HWND_TOPMOST, m_mon.x - (m_oculta ? 30000 : 0), m_mon.y, m_mon.w, m_mon.h, m_oculta ? SWP_NOACTIVATE : 0);
#else
        if (m_oculta) show(); else { aSuMonitor(); showFullScreen(); }
#endif
#ifdef Q_OS_LINUX
        if (hayGnome()) {} // gives focus to the last opened window, which is this one; requesting it without touching it doesn't grant it
        else
#endif
        if (!m_n && !m_oculta) requestActivate();
    } else {
        m_visible = false;
        const QMutexLocker p(&m_pintando);
#ifdef Q_OS_LINUX
        { const QMutexLocker c(&m_mu); soltarCuadro(std::exchange(m_cuadro, nullptr)); }
#endif
        hide();
    }
    const QMutexLocker c(&m_mu);
    m_visible = si;
    m_repintar = si;
    m_hay.wakeAll();
}

Pantalla::Medida Pantalla::medida()
{
    const QMutexLocker c(&m_mu);
    auto m = m_medida;
    if (m.imagenes) m.ms /= m.imagenes;
    m_medida.imagenes = 0;
    m_medida.ms = 0;
    return m;
}

static const char *const Vertices = "attribute vec2 p; varying vec2 t; uniform vec2 k; void main() { t = vec2(p.x, 1.0 - p.y) * k; gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0); }";
static const char *const Colores = "varying vec2 t; uniform sampler2D ty, tu, tv; uniform bool nv12; uniform mat3 m; uniform vec3 o;"
                                   "void main() { vec3 c = vec3(texture2D(ty, t).r, nv12 ? texture2D(tu, t).rg : vec2(texture2D(tu, t).r, texture2D(tv, t).r)); gl_FragColor = vec4(m * (c - o), 1.0); }";

void Pantalla::trabajar()
{
    m_gl->moveToThread(QThread::currentThread());
    auto dec = std::make_unique<Descompresor>();
    std::unique_ptr<QOpenGLShaderProgram> prog;
    GLuint tex[3] = {};
    QSize tamTex[3];
    AVFrame *pendiente = nullptr; // the latest frame that arrived while hidden
    bool hayImagen = false, avisada = false, nv12 = true;
    int fallos = 0;
    QMatrix3x3 matriz;
    QVector3D resta;
    bool gl = false, intentado = false;
    QOpenGLExtraFunctions *f = nullptr;
    // On Wayland this isn't possible until the window is visible
    const auto preparar = [&] {
        intentado = true;
        gl = m_gl->isValid() && m_gl->makeCurrent(this);
        if (!gl) { qWarning("pantalla %d: no se puede pintar", m_n); return; }
        f = m_gl->extraFunctions();
        prog = std::make_unique<QOpenGLShaderProgram>();
        prog->addShaderFromSourceCode(QOpenGLShader::Vertex, Vertices);
        prog->addShaderFromSourceCode(QOpenGLShader::Fragment, Colores);
        prog->bindAttributeLocation("p", 0);
        if (!prog->link()) qWarning("pantalla %d: %s", m_n, qPrintable(prog->log()));
        f->glGenTextures(3, tex);
    };
#ifdef Q_OS_WIN
    preparar();
#endif

    const auto subir = [&](int i, const uint8_t *d, int paso, int w, int h, bool dos) {
        f->glActiveTexture(GL_TEXTURE0 + i);
        f->glBindTexture(GL_TEXTURE_2D, tex[i]);
        f->glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        f->glPixelStorei(GL_UNPACK_ROW_LENGTH, dos ? paso / 2 : paso);
        const GLenum forma = dos ? GL_RG : GL_RED;
        if (tamTex[i] != QSize(w, dos ? -h : h)) {
            tamTex[i] = QSize(w, dos ? -h : h);
            f->glTexImage2D(GL_TEXTURE_2D, 0, dos ? GL_RG8 : GL_R8, w, h, 0, forma, GL_UNSIGNED_BYTE, d);
            for (const auto p : {GL_TEXTURE_MIN_FILTER, GL_TEXTURE_MAG_FILTER}) f->glTexParameteri(GL_TEXTURE_2D, p, GL_LINEAR);
            for (const auto p : {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T}) f->glTexParameteri(GL_TEXTURE_2D, p, GL_CLAMP_TO_EDGE);
        } else f->glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, forma, GL_UNSIGNED_BYTE, d);
    };
    const auto cargar = [&](const AVFrame *a) {
        nv12 = a->format == AV_PIX_FMT_NV12;
        const int w = a->width, h = a->height, w2 = (w + 1) / 2, h2 = (h + 1) / 2;
        subir(0, a->data[0], a->linesize[0], w, h, false);
        subir(1, a->data[1], a->linesize[1], w2, h2, nv12);
        if (!nv12) subir(2, a->data[2], a->linesize[2], w2, h2, false);
        // Whatever the video signals; if unspecified, limited-range BT.601, which is what KDE (KPipeWire) produces
        const bool entero = a->color_range == AVCOL_RANGE_JPEG, viejo = a->colorspace != AVCOL_SPC_BT709;
        const float kr = viejo ? .299f : .2126f, kb = viejo ? .114f : .0722f, kg = 1 - kr - kb;
        const float sy = entero ? 1 : 255.f / 219, sc = entero ? 1 : 255.f / 224;
        const float v[9] = {sy, 0, 2 * (1 - kr) * sc, sy, -2 * (1 - kb) * kb / kg * sc, -2 * (1 - kr) * kr / kg * sc, sy, 2 * (1 - kb) * sc, 0};
        matriz = QMatrix3x3(v);
        resta = {entero ? 0 : 16.f / 255, 128.f / 255, 128.f / 255};
        hayImagen = true;
    };
    const auto pintar = [&] {
#ifdef Q_OS_WIN
        const QSize sitio(m_mon.w, m_mon.h);
#else
        const QSizeF s = QSizeF(size()) * devicePixelRatio(); // with scaling, it may not match the monitor exactly
        const QSize sitio(int(std::lround(s.width())), int(std::lround(s.height())));
#endif
        const QRect r = Monitor::encaje(tamTex[0], sitio);
        f->glViewport(0, 0, sitio.width(), sitio.height());
        f->glClearColor(0, 0, 0, 1);
        f->glClear(GL_COLOR_BUFFER_BIT); // when mirroring there may be leftover space
        f->glViewport(r.x(), sitio.height() - r.y() - r.height(), r.width(), r.height());
        prog->bind();
        prog->setUniformValue("ty", 0);
        prog->setUniformValue("tu", 1);
        prog->setUniformValue("tv", 2);
        prog->setUniformValue("nv12", nv12);
        prog->setUniformValue("m", matriz);
        prog->setUniformValue("o", resta);
        prog->setUniformValue("k", QVector2D(1, 1));
        static const float esquinas[] = {0, 0, 1, 0, 0, 1, 1, 1};
        prog->enableAttributeArray(0);
        prog->setAttributeArray(0, esquinas, 2);
        f->glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    };

    while (!m_fin) {
        std::deque<Trozo> l;
        bool otra, ocupada; // busy: compositor hasn't presented the previous frame yet
        {
            QMutexLocker c(&m_mu);
            while (!m_fin && m_cola.empty() && !m_repintar && !m_libre) m_hay.wait(&m_mu);
            l.swap(m_cola);
            otra = std::exchange(m_repintar, false);
            m_libre = false;
            ocupada = m_cuadro;
        }
        if (m_fin) break;
        const AVFrame *nueva = nullptr;
        QElapsedTimer t;
        t.start();
        int cuantas = 0;
        bool mal = false;
        for (const auto &q : l) {
            bool error;
            if (const auto *a = dec->entra(q.datos, &error)) { nueva = a; ++cuantas; }
            if (error) { mal = true; break; }
        }
        if (mal) {
            // The GPU can fail (driver reset, unsupported size): on the second failure fall back to software
            dec = std::make_unique<Descompresor>(++fallos < 2);
            { const QMutexLocker c(&m_mu); m_cola.clear(); m_espera = true; }
            QMetaObject::invokeMethod(this, [this] { Q_EMIT pideCompleta(); }, Qt::QueuedConnection);
            continue;
        }
        QRgb centro = 0;
#ifndef Q_OS_WIN
        const QMutexLocker pinta(&m_pintando);
        const bool puede = m_visible && isExposed() && !ocupada;
        otra = otra || pendiente;
        if (!puede && otra) m_debe = true;
        else if (puede) otra = std::exchange(m_debe, false) || otra;
        if (nueva && !puede) { av_frame_free(&pendiente); pendiente = av_frame_clone(nueva); }
        if (puede) {
            if (!intentado) preparar(); else if (gl) m_gl->makeCurrent(this); // the surface is recreated each time it is shown
            if (gl && !nueva && pendiente) cargar(pendiente);
            av_frame_free(&pendiente);
        }
        if (gl && puede) {
#else
        if (gl) {
#endif
            if (nueva) cargar(nueva);
            if (hayImagen && (nueva || otra) && m_visible) {
                pintar();
                if (m_oculta) { uchar b[4]; f->glReadPixels(m_mon.w / 2, m_mon.h / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, b); centro = qRgb(b[0], b[1], b[2]); }
#ifdef Q_OS_LINUX
                { const QMutexLocker c(&m_mu); m_cuadro = pedirCuadro(this, [](void *y) { static_cast<Pantalla *>(y)->otroCuadro(); }, this); }
#endif
                m_gl->swapBuffers(this);
            }
        }
        if (!nueva) continue;
        m_vw = nueva->width;
        m_vh = nueva->height;
        {
            const QMutexLocker c(&m_mu);
            m_medida.imagenes += cuantas;
            m_medida.ms += double(t.nsecsElapsed()) / 1e6;
            m_medida.grafica = dec->grafica();
            m_medida.tam = {nueva->width, nueva->height};
            if (centro) m_medida.centro = centro;
        }
        if (!std::exchange(avisada, true)) QMetaObject::invokeMethod(this, [this] { Q_EMIT primera(); }, Qt::QueuedConnection);
    }
    av_frame_free(&pendiente);
#ifdef Q_OS_WIN
    if (gl) { prog.reset(); f->glDeleteTextures(3, tex); m_gl->doneCurrent(); }
#else
    if (gl) m_gl->doneCurrent(); // without a window we can't delete them individually: they go with the context
#endif
    m_gl.reset(); // on the same thread that used it
}
