#pragma once
// The PC's camera as an Arch webcam: decodes incoming video and writes it to a v4l2loopback device.
#include <QJsonObject>
#include <QObject>
#include <QTimer>
struct AVCodecContext; struct AVFrame; struct AVPacket; struct SwsContext;
class Camara : public QObject
{
    Q_OBJECT
public:
    explicit Camara(QObject *padre = nullptr);
    ~Camara() override;
    // What the Camera app sees (D-Bus): org.tahoe.Puente /Camara
    QString estado() const;
    void ajustar(const QJsonObject &o);
    void informe(const QJsonObject &o); // what the PC's camera supports and its current state
    void conectar(bool si);          // there is a PC on the other side
    void imagen(const QByteArray &h264);
Q_SIGNALS:
    void cambia();
    void poner(const QByteArray &json); // controls for the PC's camera
    void hacefalta(bool si);         // an application opened it: only then turn on the real one
private:
    void mirar();
    void negro();
    void guardar();
    QJsonObject m_capaz, m_valores, m_fabrica, m_pc; // m_pc: what the user chose
    QString m_error;
    double m_zoom = 1, m_x = .5, m_y = .5; // cropping happens here: works for any camera and in all applications
    bool m_byn = false, m_viva = false;
    QTimer m_guarda;
    int m_fd = -1;
    bool m_uso = false;
    QString m_ruta;
    QTimer m_vigia, m_relleno;
    QByteArray m_yuyv;
    AVCodecContext *m_dec = nullptr;
    AVFrame *m_fot = nullptr;
    AVPacket *m_paq = nullptr;
    SwsContext *m_sws = nullptr;
};
