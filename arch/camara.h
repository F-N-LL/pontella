#pragma once
// La cámara del PC como webcam de Arch: descomprime lo que llega y lo escribe en un dispositivo v4l2loopback.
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
    // Lo que ve la aplicación Cámara (D-Bus): org.tahoe.Puente /Camara
    QString estado() const;
    void ajustar(const QJsonObject &o);
    void informe(const QJsonObject &o); // qué sabe hacer la cámara del PC y cómo está
    void conectar(bool si);          // hay un PC al otro lado
    void imagen(const QByteArray &h264);
Q_SIGNALS:
    void cambia();
    void poner(const QByteArray &json); // ajustes para la cámara del PC
    void hacefalta(bool si);         // alguna aplicación la ha abierto: solo entonces se enciende la de verdad
private:
    void mirar();
    void negro();
    void guardar();
    QJsonObject m_capaz, m_valores, m_fabrica, m_pc; // m_pc: lo que ha elegido el usuario
    QString m_error;
    double m_zoom = 1, m_x = .5, m_y = .5; // el recorte se hace aquí: vale para cualquier cámara y en todas las aplicaciones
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
