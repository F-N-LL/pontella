#pragma once
// Sonido y cámara. Quien presta pone los aparatos de verdad; quien usa, unos virtuales que ven todos sus programas.
// Cada sistema tiene los suyos; crear() da nulo si aquí no se puede.
#include <QJsonObject>
#include <QMutex>
#include <QObject>
#include <QStringList>
#include <memory>
#include <vector>

// --- quien presta. Sonido siempre a 48 kHz y 16 bits: estéreo el que suena, un canal el micrófono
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
    virtual void abrir(bool si) = 0; // solo mientras alguien escucha en el otro equipo
Q_SIGNALS:
    void trozo(const QByteArray &pcm);
};
class Camara : public QObject
{
    Q_OBJECT
public:
    using QObject::QObject;
    struct Una { QString id, nombre; };
    static QList<Una> lista(); // no enciende ninguna
    static std::unique_ptr<Camara> crear(const QString &id = {});
    virtual void encender(bool si) = 0;
    virtual void ajustar(const QJsonObject &o) = 0;
    virtual void pedirCompleta() = 0;
Q_SIGNALS:
    void imagen(bool completa, const QByteArray &h264);
    void informe(const QJsonObject &o); // {error} o {nueva, capacidades, valores, fabrica}
};

// --- quien usa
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
    void poner(const QJsonObject &o); // ajustes para la cámara de verdad
};

// Colchón de lo que suena: crece si la red da tirones, y la velocidad se ajusta un pelo para no acumular retraso
class Colchon
{
public:
    void meter(const QByteArray &pcm);
    void sacar(float *estereo, int n); // n muestras por canal; silencio si no hay
    struct Medida { int cortes; double ms, meta; };
    Medida medida() const;
private:
    static constexpr int Tam = 1 << 16; // muestras por canal
    mutable QMutex m_mu;
    std::vector<float> m_b = std::vector<float>(Tam * 2);
    qint64 m_w = 0, m_r = 0, m_reloj = 0, m_vacio = -1;
    double m_fr = 0, m_media = 0;
    int m_meta = 2400, m_cortes = 0;
    bool m_suena = false;
};

// Imágenes NV12 a H.264, sin guardar ninguna por adelantado
class Compresor
{
public:
    Compresor(int w, int h, int porSegundo, int bits, const QString &solo = {}); // «solo»: ese y no otro, para las pruebas
    struct Pantalla {}; // para una pantalla: sin tope de caudal, y con la gráfica si se puede (VAAPI)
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
