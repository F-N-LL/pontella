#include "camara.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>
#include <QStandardPaths>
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

static QString archivo() { return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/tahoe/puente/camara.json"; }

Camara::Camara(QObject *padre) : QObject(padre)
{
    connect(&m_vigia, &QTimer::timeout, this, &Camara::mirar);
    connect(&m_relleno, &QTimer::timeout, this, &Camara::negro);
    m_guarda.setSingleShot(true);
    m_guarda.setInterval(800);
    connect(&m_guarda, &QTimer::timeout, this, &Camara::guardar);
    QFile f(archivo());
    if (f.open(QIODevice::ReadOnly)) {
        const auto o = QJsonDocument::fromJson(f.readAll()).object(), l = o["local"].toObject();
        m_pc = o["pc"].toObject();
        m_fabrica = o["fabrica"].toObject();
        m_zoom = std::clamp(l["zoom"].toDouble(1), 1., 4.);
        m_x = std::clamp(l["x"].toDouble(.5), 0., 1.);
        m_y = std::clamp(l["y"].toDouble(.5), 0., 1.);
        m_byn = l["byn"].toBool();
    }
}
Camara::~Camara() { if (m_guarda.isActive()) guardar(); conectar(false); }

void Camara::guardar()
{
    QSaveFile f(archivo());
    if (f.open(QIODevice::WriteOnly)) { f.write(QJsonDocument(QJsonObject{{"pc", m_pc}, {"fabrica", m_fabrica}, {"local", QJsonObject{{"zoom", m_zoom}, {"x", m_x}, {"y", m_y}, {"byn", m_byn}}}}).toJson()); f.commit(); }
}
QString Camara::estado() const
{
    return QString::fromUtf8(QJsonDocument(QJsonObject{{"conectada", m_fd >= 0}, {"dispositivo", m_ruta}, {"encendida", m_viva}, {"error", m_error}, {"capacidades", m_capaz}, {"valores", m_valores}, {"fabrica", m_fabrica},
        {"local", QJsonObject{{"zoom", m_zoom}, {"x", m_x}, {"y", m_y}, {"byn", m_byn}}}}).toJson(QJsonDocument::Compact));
}
void Camara::ajustar(const QJsonObject &o)
{
    bool pc = false;
    if (o["restablecer"].toBool()) { m_zoom = 1; m_x = m_y = .5; m_byn = false; m_pc = m_fabrica; pc = true; }
    for (auto i = o.begin(); i != o.end(); ++i) {
        const auto k = i.key();
        if (k == "zoom") m_zoom = std::clamp(i->toDouble(1), 1., 4.);
        else if (k == "x") m_x = std::clamp(i->toDouble(.5), 0., 1.);
        else if (k == "y") m_y = std::clamp(i->toDouble(.5), 0., 1.);
        else if (k == "byn") m_byn = i->toBool();
        else if (m_capaz.contains(k)) { m_pc[k] = m_valores[k] = *i; pc = true; }
    }
    if (pc) Q_EMIT poner(QJsonDocument(m_pc).toJson(QJsonDocument::Compact));
    m_guarda.start();
    Q_EMIT cambia();
}
void Camara::informe(const QJsonObject &o)
{
    if (o.contains("error")) {
        const auto e = o["error"].toString();
        m_error = e == "NotReadableError" || e == "AbortError" ? "Otro programa de Windows la está usando. Ciérralo y vuelve a abrir Cámara." : e == "NotFoundError" || e == "OverconstrainedError" ? "No está enchufada al PC." : e == "NotAllowedError" ? "Windows no deja usarla: mira Configuración → Privacidad → Cámara." : "Error de la cámara: " + e;
        Q_EMIT cambia();
        return;
    }
    m_error.clear();
    m_capaz = o["capacidades"].toObject();
    m_valores = o["valores"].toObject();
    if (m_fabrica.isEmpty() && m_pc.isEmpty() && o["asentada"].toBool()) { m_fabrica = m_valores; m_guarda.start(); }
    // Recién encendida: vuelve a como la dejó el usuario
    if (o["nueva"].toBool() && !m_pc.isEmpty()) Q_EMIT poner(QJsonDocument(m_pc).toJson(QJsonDocument::Compact));
    Q_EMIT cambia();
}

void Camara::conectar(bool si)
{
    m_vigia.stop();
    m_relleno.stop();
    m_uso = m_viva = false;
    m_error.clear();
    QMetaObject::invokeMethod(this, &Camara::cambia, Qt::QueuedConnection);
    if (m_fd >= 0) { ::close(m_fd); m_fd = -1; if (!si) anunciar(m_ruta); }
    avcodec_free_context(&m_dec);
    av_frame_free(&m_fot);
    av_packet_free(&m_paq);
    sws_freeContext(m_sws);
    m_sws = nullptr;
    if (!si) return;
    m_ruta = qEnvironmentVariable("TAHOE_PUENTE_CAMARA");
    if (m_ruta.isEmpty()) for (const auto &v : QDir("/sys/devices/virtual/video4linux").entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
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
    m_error.clear();
    if (!uso) { m_viva = false; m_relleno.start(200); }
    Q_EMIT cambia();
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
        if (!m_viva) { m_viva = true; Q_EMIT cambia(); }
        // Zoom: solo se usa un trozo de la imagen
        const int fw = int(m_fot->width / m_zoom) & ~1, fh = int(m_fot->height / m_zoom) & ~1;
        const int ox = int((m_fot->width - fw) * m_x) & ~1, oy = int((m_fot->height - fh) * m_y) & ~1;
        const bool d = m_fot->format == AV_PIX_FMT_YUV420P || m_fot->format == AV_PIX_FMT_YUVJ420P; // siempre, viniendo de H.264 normal
        const uint8_t *ent[4] = {m_fot->data[0], m_fot->data[1], m_fot->data[2]};
        const int ew = d ? fw : m_fot->width, eh = d ? fh : m_fot->height;
        if (d) { ent[0] += oy * m_fot->linesize[0] + ox; ent[1] += oy / 2 * m_fot->linesize[1] + ox / 2; ent[2] += oy / 2 * m_fot->linesize[2] + ox / 2; }
        // Entera y centrada, con franjas negras si no es 16:9
        const double e = std::min(double(An) / ew, double(Al) / eh);
        const int w = int(ew * e) & ~1, h = int(eh * e) & ~1, x = (An - w) / 2 & ~1, y = (Al - h) / 2;
        m_sws = sws_getCachedContext(m_sws, ew, eh, AVPixelFormat(m_fot->format), w, h, AV_PIX_FMT_YUYV422, SWS_BILINEAR, nullptr, nullptr, nullptr);
        if (!m_sws) return;
        uint8_t *sal[4] = {reinterpret_cast<uint8_t *>(m_yuyv.data()) + y * An * 2 + x * 2};
        const int paso[4] = {An * 2};
        sws_scale(m_sws, ent, m_fot->linesize, 0, eh, sal, paso);
        if (m_byn) for (qsizetype i = 1; i < m_yuyv.size(); i += 2) m_yuyv[i] = char(128);
        (void)!::write(m_fd, m_yuyv.constData(), m_yuyv.size());
    }
}
