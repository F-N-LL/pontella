#pragma once
// Los altavoces y el micrófono del PC como dispositivos de sonido de Arch. Van sin comprimir: en casa es poquísimo tráfico.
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
    void voz(const QByteArray &pcm); // lo que oye el micrófono del PC: 48 kHz, 16 bits, un canal
    bool microEnUso() const { return m_enUso; }
Q_SIGNALS:
    void suena(const QByteArray &pcm); // para los altavoces del PC: 48 kHz, 16 bits, estéreo
    void micro(bool si);               // algún programa está escuchando: solo entonces se abre el de verdad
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
    // Colchón del micrófono: absorbe los tirones del wifi
    static constexpr uint32_t Bytes = 1 << 16;
    spa_ringbuffer m_anillo{};
    char m_datos[Bytes];
    bool m_listo = false;
    bool m_enUso = false;
};
