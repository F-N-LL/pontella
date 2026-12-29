#pragma once
// The PC's speakers and microphone as Arch audio devices. Uncompressed: tiny bandwidth on a home network.
#include <QObject>
#include <pipewire/pipewire.h>
#include <spa/utils/ringbuffer.h>
class Sonido : public QObject
{
    Q_OBJECT
public:
    explicit Sonido(QObject *padre = nullptr);
    ~Sonido() override;
    void conectar(bool si);
    void voz(const QByteArray &pcm); // what the PC's mic hears: 48 kHz, 16-bit, mono
    bool microEnUso() const { return m_enUso; }
Q_SIGNALS:
    void suena(const QByteArray &pcm); // for the PC's speakers: 48 kHz, 16-bit, stereo
    void micro(bool si);               // some app is listening: only then open the real mic
private:
    static void altavoz(void *yo);
    static void microfono(void *yo);
    static void estado(void *yo, pw_stream_state antes, pw_stream_state ahora, const char *error);
    void preferir();
    pw_thread_loop *m_hilo = nullptr;
    pw_context *m_ctx = nullptr;
    pw_core *m_core = nullptr;
    pw_stream *m_alt = nullptr, *m_mic = nullptr;
    spa_hook m_oyeAlt{}, m_oyeMic{};
    // Microphone jitter buffer: absorbs Wi-Fi stutters
    static constexpr uint32_t Bytes = 1 << 16;
    spa_ringbuffer m_anillo{};
    char m_datos[Bytes];
    bool m_listo = false;
    bool m_enUso = false;
};
