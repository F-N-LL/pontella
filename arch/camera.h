#pragma once
// The PC's camera as an Arch webcam: decodes incoming video and writes it to a v4l2loopback device.
#include <QJsonObject>
#include <QObject>
#include <QTimer>
struct AVCodecContext; struct AVFrame; struct AVPacket; struct SwsContext;
class Camera : public QObject
{
    Q_OBJECT
public:
    explicit Camera(QObject *parent = nullptr);
    ~Camera() override;
    // What the Camera app sees (D-Bus): org.tahoe.Puente /Camara
    QString state() const;
    void adjust(const QJsonObject &o);
    void onReport(const QJsonObject &o); // what the PC's camera supports and its current state
    void setConnected(bool on);          // there is a PC on the other side
    void pushFrame(const QByteArray &h264);
Q_SIGNALS:
    void changed();
    void setControls(const QByteArray &json); // controls for the PC's camera
    void needed(bool on);                     // an application opened it: only then turn on the real one
private:
    void pollUsers();
    void writeBlack();
    void save();
    QJsonObject m_caps, m_values, m_defaults, m_remote; // m_remote: what the user chose
    QString m_error;
    double m_zoom = 1, m_x = .5, m_y = .5; // cropping happens here: works for any camera and in all applications
    bool m_bw = false, m_live = false;
    QTimer m_saveTimer;
    int m_fd = -1;
    bool m_inUse = false;
    QString m_path;
    QTimer m_watcher, m_filler;
    QByteArray m_yuyv;
    AVCodecContext *m_dec = nullptr;
    AVFrame *m_frame = nullptr;
    AVPacket *m_pkt = nullptr;
    SwsContext *m_sws = nullptr;
};
