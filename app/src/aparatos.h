#pragma once
// Sound and camera. The lending side provides real devices; the using side creates virtual ones visible to all apps.
// Each system provides its own; crear() returns null if unsupported here.
#include <QJsonObject>
#include <QMutex>
#include <QObject>
#include <QStringList>
#include <memory>
#include <vector>

// --- lending side. Audio always at 48 kHz, 16-bit: stereo for output, mono for mic
class Altavoces : public QObject
{
    Q_OBJECT
public:
    using QObject::QObject;
    static std::unique_ptr<Altavoces> crear();
    virtual void poner(const QByteArray &pcm) = 0;
};
class Microfono : public QObject
{
    Q_OBJECT
public:
    using QObject::QObject;
    static std::unique_ptr<Microfono> crear();
    virtual void abrir(bool si) = 0; // only while someone is listening on the other peer
Q_SIGNALS:
    void trozo(const QByteArray &pcm);
};
class Camara : public QObject
{
    Q_OBJECT
public:
    using QObject::QObject;
    struct Una { QString id, nombre; };
    static QList<Una> lista(); // turns none on
    static std::unique_ptr<Camara> crear(const QString &id = {});
    virtual void encender(bool si) = 0;
    virtual void ajustar(const QJsonObject &o) = 0;
    virtual void pedirCompleta() = 0;
Q_SIGNALS:
    void imagen(bool completa, const QByteArray &h264);
    void informe(const QJsonObject &o); // {error} or {nueva, capacidades, valores, fabrica}
};

// --- using side
class SonidoVirtual : public QObject
{
    Q_OBJECT
public:
    using QObject::QObject;
    static std::unique_ptr<SonidoVirtual> crear(const QString &carpeta);
    virtual bool abrir(const QString &otro) = 0;
    virtual void voz(const QByteArray &pcm) = 0;
    virtual bool microEnUso() const = 0;
Q_SIGNALS:
    void suena(const QByteArray &pcm);
    void micro(bool si);
};
class CamaraVirtual : public QObject
{
    Q_OBJECT
public:
    using QObject::QObject;
    static std::unique_ptr<CamaraVirtual> crear(const QString &carpeta);
    virtual bool abrir() = 0;
    virtual void imagen(const QByteArray &h264) = 0;
    virtual void informe(const QJsonObject &o) = 0;
    virtual bool enUso() const = 0;
Q_SIGNALS:
    void hacefalta(bool si);
    void poner(const QJsonObject &o); // controls for the real camera
};

// Audio jitter buffer: grows if the network stutters, and playback rate nudges slightly to avoid building up lag
class Colchon
{
public:
    void meter(const QByteArray &pcm);
    void sacar(float *estereo, int n); // n frames per channel; silence if empty
    struct Medida { int cortes; double ms, meta; };
    Medida medida() const;
private:
    static constexpr int Tam = 1 << 16; // frames per channel
    mutable QMutex m_mu;
    std::vector<float> m_b = std::vector<float>(Tam * 2);
    qint64 m_w = 0, m_r = 0, m_reloj = 0, m_vacio = -1;
    double m_fr = 0, m_media = 0;
    int m_meta = 2400, m_cortes = 0;
    bool m_suena = false;
};

// NV12 frames to H.264, without buffering ahead
class Compresor
{
public:
    Compresor(int w, int h, int porSegundo, int bits, const QString &solo = {}); // "solo": that encoder and no other, for tests
    struct Pantalla {}; // for a display: no bitrate cap, and hardware-accelerated if available
    Compresor(int w, int h, Pantalla, const QString &solo = {});
    ~Compresor();
    bool vale() const;
    QString nombre() const;
    struct Trozo { bool completa; QByteArray datos; };
    QList<Trozo> entra(const uint8_t *y, int pasoY, const uint8_t *uv, int pasoUv, bool completa);
    QList<Trozo> entraBgrx(const uint8_t *p, int paso, bool completa);
private:
    QList<Trozo> comprimir(bool completa);
    struct Dentro;
    std::unique_ptr<Dentro> d;
};
