#include "camara.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <sys/ioctl.h>
#include <unistd.h>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
}
static constexpr int An = 1280, Al = 720;

// PipeWire solo mira qué es el dispositivo cuando aparece: se le anuncia otra vez para que ofrezca (o retire) la cámara.
// El permiso para escribir ahí lo da /etc/udev/rules.d/70-tahoe-puente.rules
static void anunciar(const QString &ruta)
{
    const auto decir = [f = "/sys/devices/virtual/video4linux/" + QFileInfo(ruta).fileName() + "/uevent"](const char *que) {
        QFile u(f);
        if (!u.open(QIODevice::WriteOnly | QIODevice::Unbuffered) || u.write(que) < 0) qWarning("cámara: no se puede anunciar a PipeWire");
    };
    decir("remove");
    QTimer::singleShot(700, qApp, [decir] { decir("add"); });
}

Camara::Camara(QObject *padre) : QObject(padre)
{
    connect(&m_vigia, &QTimer::timeout, this, &Camara::mirar);
    connect(&m_relleno, &QTimer::timeout, this, &Camara::negro);
}
Camara::~Camara() { conectar(false); }

void Camara::conectar(bool si)
{
    m_vigia.stop();
    m_relleno.stop();
    m_uso = false;
    if (m_fd >= 0) { ::close(m_fd); m_fd = -1; if (!si) anunciar(m_ruta); }
    avcodec_free_context(&m_dec);
    av_frame_free(&m_fot);
    av_packet_free(&m_paq);
    sws_freeContext(m_sws);
    m_sws = nullptr;
    if (!si) return;
    for (const auto &v : QDir("/sys/devices/virtual/video4linux").entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        QFile f("/sys/devices/virtual/video4linux/" + v + "/name");
        if (f.open(QIODevice::ReadOnly) && f.readAll().contains("(PC)")) m_ruta = "/dev/" + v;
    }
    if (m_ruta.isEmpty()) { qWarning("cámara: falta v4l2loopback"); return; }
    m_fd = ::open(qPrintable(m_ruta), O_RDWR | O_NONBLOCK | O_CLOEXEC);
    v4l2_format f{};
    f.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    f.fmt.pix = {.width = An, .height = Al, .pixelformat = V4L2_PIX_FMT_YUYV, .field = V4L2_FIELD_NONE, .bytesperline = An * 2, .sizeimage = An * Al * 2, .colorspace = V4L2_COLORSPACE_SRGB};
    if (m_fd < 0 || ioctl(m_fd, VIDIOC_S_FMT, &f) < 0) { qWarning("cámara: no se puede abrir %s", qPrintable(m_ruta)); if (m_fd >= 0) ::close(m_fd); m_fd = -1; return; }
    m_dec = avcodec_alloc_context3(avcodec_find_decoder(AV_CODEC_ID_H264));
    m_dec->flags |= AV_CODEC_FLAG_LOW_DELAY;
    m_dec->thread_count = 1;
    avcodec_open2(m_dec, nullptr, nullptr);
    m_fot = av_frame_alloc();
    m_paq = av_packet_alloc();
    negro();
    anunciar(m_ruta);
    m_relleno.start(200); // sin imágenes, las aplicaciones no la ofrecerían
    m_vigia.start(700);
}

void Camara::negro()
{
    m_yuyv.resize(An * Al * 2);
    for (qsizetype i = 0; i < m_yuyv.size(); i += 2) { m_yuyv[i] = 16; m_yuyv[i + 1] = char(128); }
    if (m_fd >= 0) (void)!::write(m_fd, m_yuyv.constData(), m_yuyv.size());
}

// ¿La tiene abierta algún programa, aparte de este? Los vigilantes de PipeWire solo la abren un instante.
void Camara::mirar()
{
    bool uso = false;
    const QString yo = QString::number(getpid());
    for (const auto &p : QDir("/proc").entryList(QDir::Dirs)) {
        if (!p.at(0).isDigit() || p == yo) continue;
        const QDir d("/proc/" + p + "/fd");
        for (const auto &f : d.entryInfoList(QDir::Files | QDir::System | QDir::NoDotAndDotDot))
            if (f.symLinkTarget() == m_ruta) { uso = true; break; }
        if (uso) break;
    }
    if (uso == m_uso) return;
    m_uso = uso;
    if (!uso) m_relleno.start(200);
    Q_EMIT hacefalta(uso);
}

void Camara::imagen(const QByteArray &h264)
{
    if (m_fd < 0 || !m_uso) return;
    m_paq->data = reinterpret_cast<uint8_t *>(const_cast<char *>(h264.constData()));
    m_paq->size = int(h264.size());
    if (avcodec_send_packet(m_dec, m_paq) < 0) return;
    while (avcodec_receive_frame(m_dec, m_fot) == 0) {
        m_relleno.stop();
        // Entera y centrada, con franjas negras si no es 16:9
        const double e = std::min(double(An) / m_fot->width, double(Al) / m_fot->height);
        const int w = int(m_fot->width * e) & ~1, h = int(m_fot->height * e) & ~1, x = (An - w) / 2 & ~1, y = (Al - h) / 2;
        m_sws = sws_getCachedContext(m_sws, m_fot->width, m_fot->height, AVPixelFormat(m_fot->format), w, h, AV_PIX_FMT_YUYV422, SWS_BILINEAR, nullptr, nullptr, nullptr);
        if (!m_sws) return;
        uint8_t *sal[4] = {reinterpret_cast<uint8_t *>(m_yuyv.data()) + y * An * 2 + x * 2};
        const int paso[4] = {An * 2};
        sws_scale(m_sws, m_fot->data, m_fot->linesize, 0, m_fot->height, sal, paso);
        (void)!::write(m_fd, m_yuyv.constData(), m_yuyv.size());
    }
}
