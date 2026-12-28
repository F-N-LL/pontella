#pragma once
// Un monitor prestado: una ventana que lo tapa entero y enseña el vídeo que llega. Descomprime y pinta en su propio hilo.
#include "monitor.h"
#include <QMutex>
#include <QSize>
#include <QWaitCondition>
#include <QWindow>
#include <atomic>
#include <deque>
#include <memory>
#include <thread>
struct AVFrame;
struct wl_callback;

// H.264 a imágenes, con la gráfica si puede. No guarda imágenes por adelantado: entra una y sale esa misma.
class Descompresor
{
public:
    explicit Descompresor(bool conGrafica = true);
    ~Descompresor();
    // La imagen (NV12 o YUV420P, en memoria) vale hasta la siguiente llamada; nulo si no ha salido ninguna
    const AVFrame *entra(const QByteArray &h264, bool *error);
    bool grafica() const { return m_usaGrafica; }
private:
    struct Dentro;
    std::unique_ptr<Dentro> d;
    bool m_usaGrafica = false;
};

class Pantalla : public QWindow
{
    Q_OBJECT
public:
    Pantalla(int n, const Monitor &m, bool oculta);
    ~Pantalla() override;
    void imagen(bool completa, const QByteArray &h264);
    void mostrar(bool si);
    QSize video() const { return {m_vw, m_vh}; } // lo que mide lo que llega; vacío si aún no ha llegado nada
    struct Medida { int imagenes = 0; double ms = 0; bool grafica = false; QRgb centro = 0; QSize tam; };
    Medida medida(); // desde la última vez
Q_SIGNALS:
    void primera();      // ya hay algo que enseñar
    void pideCompleta(); // no se entiende lo que llega: hace falta una imagen completa
protected:
    void exposeEvent(QExposeEvent *) override;
    bool nativeEvent(const QByteArray &tipo, void *mensaje, qintptr *resultado) override;
private:
    void trabajar();
    void otroCuadro();
    void aSuMonitor();
    struct Trozo { bool completa; QByteArray datos; };
    const int m_n;
    const Monitor m_mon;
    const bool m_oculta;
    std::atomic<int> m_vw = 0, m_vh = 0;
    std::atomic<bool> m_visible = false, m_fin = false;
    bool m_repintar = false, m_libre = false, m_debe = false, m_espera = true;
    QMutex m_mu, m_pintando; // el segundo: que no desaparezca la ventana a medio pintar
    QWaitCondition m_hay;
    wl_callback *m_cuadro = nullptr; // en Wayland, el siguiente cuadro que ha de pedir el escritorio
    std::deque<Trozo> m_cola;
    Medida m_medida;
    std::unique_ptr<class QOpenGLContext> m_gl;
    std::thread m_hilo;
};
