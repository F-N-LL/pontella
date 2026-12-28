#pragma once
// Recibe por PipeWire las imágenes de una pantalla virtual y las comprime. Si no da tiempo, se salta las intermedias.
#include "aparatos.h"
#include <QByteArray>
#include <QObject>
#include <QSize>
#include <condition_variable>
#include <mutex>
#include <thread>
struct pw_thread_loop;
struct pw_context;
struct pw_core;
struct pw_stream;
struct spa_pod;
struct spa_meta;

class VideoPw : public QObject
{
    Q_OBJECT
public:
    VideoPw(quint32 nodo, QSize tam, bool existe = false, QObject *padre = nullptr); // existe: el tamaño y el ritmo los pone ella
    ~VideoPw() override;
    bool vale() const { return m_flujo; }
    void ver(bool si);     // empieza (con una imagen completa) o para de comprimir; la pantalla sigue existiendo
    void pausar(bool si);
    void recibir();        // de PipeWire, en su hilo
    void formato(quint32 id, const spa_pod *p);
    // GNOME da el puntero aparte: la versión 50 no manda imágenes nuevas cuando solo se mueve él
    struct Puntero { bool hay = false; int x = 0, y = 0, dx = 0, dy = 0, w = 0, h = 0; std::vector<uint8_t> dibujo; }; // RGBA, ya multiplicado
    static void dibujar(std::vector<uint8_t> &bgrx, QSize tam, const Puntero &p);
Q_SIGNALS:
    void paquete(bool completa, const QByteArray &h264);
    void fallo(const QString &porque);
    void cortada(); // GNOME deja de darla si al monitor le cambian la resolución: hay que pedirla otra vez
private:
    void trabajar();
    bool leerPuntero(const spa_meta *m);
    QSize m_tam, m_tamUltima; // con m_mu; el primero solo lo cambia el hilo de PipeWire
    pw_thread_loop *m_hilo = nullptr;
    pw_context *m_ctx = nullptr;
    pw_core *m_core = nullptr;
    pw_stream *m_flujo = nullptr;
    struct Oyente;
    std::unique_ptr<Oyente> m_oye;
    std::mutex m_mu;
    std::condition_variable m_hay;
    std::vector<uint8_t> m_ultima, m_trabajo; // BGRx, sin relleno al final de cada fila
    Puntero m_puntero;
    bool m_empezada = false; // solo del hilo de PipeWire
    bool m_nueva = false, m_ver = false, m_pausa = false, m_completa = false, m_fin = false;
    std::thread m_obrero;
};
