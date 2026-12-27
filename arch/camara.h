#pragma once
// La cámara del PC como webcam de Arch: descomprime lo que llega y lo escribe en un dispositivo v4l2loopback.
#include <QObject>
#include <QTimer>
struct AVCodecContext; struct AVFrame; struct AVPacket; struct SwsContext;
class Camara : public QObject
{
    Q_OBJECT
public:
    explicit Camara(QObject *padre = nullptr);
    ~Camara() override;
    void conectar(bool si);          // hay un PC al otro lado
    void imagen(const QByteArray &h264);
Q_SIGNALS:
    void hacefalta(bool si);         // alguna aplicación la ha abierto: solo entonces se enciende la de verdad
private:
    void mirar();
    void negro();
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
