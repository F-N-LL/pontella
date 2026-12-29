#pragma once
// Receives frames of a virtual display over PipeWire and encodes them. Drops intermediate frames if behind.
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
    VideoPw(quint32 nodo, QSize tam, bool existe = false, QObject *padre = nullptr); // existing: it sets its own size and rate
    ~VideoPw() override;
    bool vale() const { return m_flujo; }
    void ver(bool si);     // starts (with a keyframe) or pauses encoding; the display keeps existing
    void pausar(bool si);
    void recibir();        // from PipeWire, on its thread
    void formato(quint32 id, const spa_pod *p);
    // GNOME sends the cursor separately: version 50 sends no new frames when only the cursor moves
    struct Puntero { bool hay = false; int x = 0, y = 0, dx = 0, dy = 0, w = 0, h = 0; std::vector<uint8_t> dibujo; }; // premultiplied RGBA
    static void dibujar(std::vector<uint8_t> &bgrx, QSize tam, const Puntero &p);
Q_SIGNALS:
    void paquete(bool completa, const QByteArray &h264);
    void fallo(const QString &porque);
    void cortada(); // GNOME stops delivering frames if the monitor changes resolution: request it again
private:
    void trabajar();
    bool leerPuntero(const spa_meta *m);
    QSize m_tam, m_tamUltima; // guarded by m_mu; the first is only modified on the PipeWire thread
    pw_thread_loop *m_hilo = nullptr;
    pw_context *m_ctx = nullptr;
    pw_core *m_core = nullptr;
    pw_stream *m_flujo = nullptr;
    struct Oyente;
    std::unique_ptr<Oyente> m_oye;
    std::mutex m_mu;
    std::condition_variable m_hay;
    std::vector<uint8_t> m_ultima, m_trabajo; // BGRx, no row padding
    Puntero m_puntero;
    bool m_empezada = false; // PipeWire thread only
    bool m_nueva = false, m_ver = false, m_pausa = false, m_completa = false, m_fin = false;
    std::thread m_obrero;
};
