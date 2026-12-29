#include "camera.h"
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
static constexpr int OutW = 1280, OutH = 720;

// PipeWire only inspects the device when it appears: re-announce it so it offers (or hides) the camera.
// Permission to write there is granted by /etc/udev/rules.d/70-tahoe-puente.rules
static void announceCamera(const QString &path)
{
    const auto tell = [f = "/sys/devices/virtual/video4linux/" + QFileInfo(path).fileName() + "/uevent"](const char *what) {
        QFile u(f);
        if (!u.open(QIODevice::WriteOnly | QIODevice::Unbuffered) || u.write(what) < 0) qWarning("camera: cannot announce to PipeWire");
    };
    tell("remove");
    QTimer::singleShot(700, qApp, [tell] { tell("add"); });
}

// Legacy config file path kept for compatibility
static QString settingsFile() { return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/tahoe/puente/camara.json"; }

Camera::Camera(QObject *parent) : QObject(parent)
{
    connect(&m_watcher, &QTimer::timeout, this, &Camera::pollUsers);
    connect(&m_filler, &QTimer::timeout, this, &Camera::writeBlack);
    m_saveTimer.setSingleShot(true);
    m_saveTimer.setInterval(800);
    connect(&m_saveTimer, &QTimer::timeout, this, &Camera::save);
    QFile f(settingsFile());
    if (f.open(QIODevice::ReadOnly)) {
        const auto o = QJsonDocument::fromJson(f.readAll()).object(), l = o["local"].toObject();
        m_remote = o["pc"].toObject();
        m_defaults = o["fabrica"].toObject();
        m_zoom = std::clamp(l["zoom"].toDouble(1), 1., 4.);
        m_x = std::clamp(l["x"].toDouble(.5), 0., 1.);
        m_y = std::clamp(l["y"].toDouble(.5), 0., 1.);
        m_bw = l["byn"].toBool();
    }
}
Camera::~Camera() { if (m_saveTimer.isActive()) save(); setConnected(false); }

void Camera::save()
{
    QSaveFile f(settingsFile());
    if (f.open(QIODevice::WriteOnly)) { f.write(QJsonDocument(QJsonObject{{"pc", m_remote}, {"fabrica", m_defaults}, {"local", QJsonObject{{"zoom", m_zoom}, {"x", m_x}, {"y", m_y}, {"byn", m_bw}}}}).toJson()); f.commit(); }
}
// D-Bus JSON keys kept in Spanish for compatibility with the Camera app
QString Camera::state() const
{
    return QString::fromUtf8(QJsonDocument(QJsonObject{{"conectada", m_fd >= 0}, {"dispositivo", m_path}, {"encendida", m_live}, {"error", m_error}, {"capacidades", m_caps}, {"valores", m_values}, {"fabrica", m_defaults},
        {"local", QJsonObject{{"zoom", m_zoom}, {"x", m_x}, {"y", m_y}, {"byn", m_bw}}}}).toJson(QJsonDocument::Compact));
}
void Camera::adjust(const QJsonObject &o)
{
    bool pc = false;
    if (o["restablecer"].toBool()) { m_zoom = 1; m_x = m_y = .5; m_bw = false; m_remote = m_defaults; pc = true; }
    for (auto i = o.begin(); i != o.end(); ++i) {
        const auto k = i.key();
        if (k == "zoom") m_zoom = std::clamp(i->toDouble(1), 1., 4.);
        else if (k == "x") m_x = std::clamp(i->toDouble(.5), 0., 1.);
        else if (k == "y") m_y = std::clamp(i->toDouble(.5), 0., 1.);
        else if (k == "byn") m_bw = i->toBool();
        else if (m_caps.contains(k)) { m_remote[k] = m_values[k] = *i; pc = true; }
    }
    if (pc) Q_EMIT setControls(QJsonDocument(m_remote).toJson(QJsonDocument::Compact));
    m_saveTimer.start();
    Q_EMIT changed();
}
void Camera::onReport(const QJsonObject &o)
{
    if (o.contains("error")) {
        const auto e = o["error"].toString();
        m_error = e == "NotReadableError" || e == "AbortError" ? "Otro programa de Windows la está usando. Ciérralo y vuelve a abrir Cámara." : e == "NotFoundError" || e == "OverconstrainedError" ? "No está enchufada al PC." : e == "NotAllowedError" ? "Windows no deja usarla: mira Configuración → Privacidad → Cámara." : "Error de la cámara: " + e;
        Q_EMIT changed();
        return;
    }
    m_error.clear();
    m_caps = o["capacidades"].toObject();
    m_values = o["valores"].toObject();
    if (m_defaults.isEmpty() && m_remote.isEmpty() && o["asentada"].toBool()) { m_defaults = m_values; m_saveTimer.start(); }
    // Just turned on: restore how the user left it
    if (o["nueva"].toBool() && !m_remote.isEmpty()) Q_EMIT setControls(QJsonDocument(m_remote).toJson(QJsonDocument::Compact));
    Q_EMIT changed();
}

void Camera::setConnected(bool on)
{
    m_watcher.stop();
    m_filler.stop();
    m_inUse = m_live = false;
    m_error.clear();
    QMetaObject::invokeMethod(this, &Camera::changed, Qt::QueuedConnection);
    if (m_fd >= 0) { ::close(m_fd); m_fd = -1; if (!on) announceCamera(m_path); }
    avcodec_free_context(&m_dec);
    av_frame_free(&m_frame);
    av_packet_free(&m_pkt);
    sws_freeContext(m_sws);
    m_sws = nullptr;
    if (!on) return;
    m_path = qEnvironmentVariable("TAHOE_PUENTE_CAMARA");
    if (m_path.isEmpty()) for (const auto &v : QDir("/sys/devices/virtual/video4linux").entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        QFile f("/sys/devices/virtual/video4linux/" + v + "/name");
        if (f.open(QIODevice::ReadOnly) && f.readAll().contains("(PC)")) m_path = "/dev/" + v;
    }
    if (m_path.isEmpty()) { qWarning("camera: missing v4l2loopback"); return; }
    m_fd = ::open(qPrintable(m_path), O_RDWR | O_NONBLOCK | O_CLOEXEC);
    v4l2_format f{};
    f.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    f.fmt.pix = {.width = OutW, .height = OutH, .pixelformat = V4L2_PIX_FMT_YUYV, .field = V4L2_FIELD_NONE, .bytesperline = OutW * 2, .sizeimage = OutW * OutH * 2, .colorspace = V4L2_COLORSPACE_SRGB};
    if (m_fd < 0 || ioctl(m_fd, VIDIOC_S_FMT, &f) < 0) { qWarning("camera: cannot open %s", qPrintable(m_path)); if (m_fd >= 0) ::close(m_fd); m_fd = -1; return; }
    m_dec = avcodec_alloc_context3(avcodec_find_decoder(AV_CODEC_ID_H264));
    m_dec->flags |= AV_CODEC_FLAG_LOW_DELAY;
    m_dec->thread_count = 1;
    avcodec_open2(m_dec, nullptr, nullptr);
    m_frame = av_frame_alloc();
    m_pkt = av_packet_alloc();
    writeBlack();
    announceCamera(m_path);
    m_filler.start(200); // without frames, applications wouldn't list it
    m_watcher.start(700);
}

void Camera::writeBlack()
{
    m_yuyv.resize(OutW * OutH * 2);
    for (qsizetype i = 0; i < m_yuyv.size(); i += 2) { m_yuyv[i] = 16; m_yuyv[i + 1] = char(128); }
    if (m_fd >= 0) (void)!::write(m_fd, m_yuyv.constData(), m_yuyv.size());
}

// Does any program besides this one have it open? PipeWire monitors only open it for an instant.
void Camera::pollUsers()
{
    bool used = false;
    const QString self = QString::number(getpid());
    for (const auto &p : QDir("/proc").entryList(QDir::Dirs)) {
        if (!p.at(0).isDigit() || p == self) continue;
        const QDir d("/proc/" + p + "/fd");
        for (const auto &f : d.entryInfoList(QDir::Files | QDir::System | QDir::NoDotAndDotDot))
            if (f.symLinkTarget() == m_path) { used = true; break; }
        if (used) break;
    }
    if (used == m_inUse) return;
    m_inUse = used;
    m_error.clear();
    if (!used) { m_live = false; m_filler.start(200); }
    Q_EMIT changed();
    Q_EMIT needed(used);
}

void Camera::pushFrame(const QByteArray &h264)
{
    if (m_fd < 0 || !m_inUse) return;
    m_pkt->data = reinterpret_cast<uint8_t *>(const_cast<char *>(h264.constData()));
    m_pkt->size = int(h264.size());
    if (avcodec_send_packet(m_dec, m_pkt) < 0) return;
    while (avcodec_receive_frame(m_dec, m_frame) == 0) {
        m_filler.stop();
        if (!m_live) { m_live = true; Q_EMIT changed(); }
        // Zoom: use only a slice of the frame
        const int fw = int(m_frame->width / m_zoom) & ~1, fh = int(m_frame->height / m_zoom) & ~1;
        const int ox = int((m_frame->width - fw) * m_x) & ~1, oy = int((m_frame->height - fh) * m_y) & ~1;
        const bool isYuv420 = m_frame->format == AV_PIX_FMT_YUV420P || m_frame->format == AV_PIX_FMT_YUVJ420P; // always, coming from regular H.264
        const uint8_t *in[4] = {m_frame->data[0], m_frame->data[1], m_frame->data[2]};
        const int iw = isYuv420 ? fw : m_frame->width, ih = isYuv420 ? fh : m_frame->height;
        if (isYuv420) { in[0] += oy * m_frame->linesize[0] + ox; in[1] += oy / 2 * m_frame->linesize[1] + ox / 2; in[2] += oy / 2 * m_frame->linesize[2] + ox / 2; }
        // Whole and centered, letterboxed if not 16:9
        const double s = std::min(double(OutW) / iw, double(OutH) / ih);
        const int w = int(iw * s) & ~1, h = int(ih * s) & ~1, x = (OutW - w) / 2 & ~1, y = (OutH - h) / 2;
        m_sws = sws_getCachedContext(m_sws, iw, ih, AVPixelFormat(m_frame->format), w, h, AV_PIX_FMT_YUYV422, SWS_BILINEAR, nullptr, nullptr, nullptr);
        if (!m_sws) return;
        uint8_t *out[4] = {reinterpret_cast<uint8_t *>(m_yuyv.data()) + y * OutW * 2 + x * 2};
        const int stride[4] = {OutW * 2};
        sws_scale(m_sws, in, m_frame->linesize, 0, ih, out, stride);
        if (m_bw) for (qsizetype i = 1; i < m_yuyv.size(); i += 2) m_yuyv[i] = char(128);
        (void)!::write(m_fd, m_yuyv.constData(), m_yuyv.size());
    }
}
