#pragma once
// A lent monitor: a window covering it completely and displaying incoming video. Decodes and renders on its own thread.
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

// H.264 to frames, using hardware if available. Never buffers ahead: one frame in, that same frame out.
class Descompresor
{
public:
    explicit Descompresor(bool conGrafica = true);
    ~Descompresor();
    // The frame (NV12 or YUV420P, in memory) stays valid until the next call; null if none came out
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
    QSize video() const { return {m_vw, m_vh}; } // size of the incoming video; empty if nothing has arrived yet
    struct Medida { int imagenes = 0; double ms = 0; bool grafica = false; QRgb centro = 0; QSize tam; };
    Medida medida(); // since last time
Q_SIGNALS:
    void primera();      // there is something to show
    void pideCompleta(); // incoming stream isn't understood: need a keyframe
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
    QMutex m_mu, m_pintando; // the second: prevent the window from disappearing mid-paint
    QWaitCondition m_hay;
    wl_callback *m_cuadro = nullptr; // on Wayland, the next frame to be requested by the compositor
    std::deque<Trozo> m_cola;
    Medida m_medida;
    std::unique_ptr<class QOpenGLContext> m_gl;
    std::thread m_hilo;
};
