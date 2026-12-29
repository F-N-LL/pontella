#pragma once
// The PC's speakers and microphone as Arch audio devices. Uncompressed: tiny bandwidth on a home network.
#include <QObject>
#include <pipewire/pipewire.h>
#include <spa/utils/ringbuffer.h>
class Audio : public QObject
{
    Q_OBJECT
public:
    explicit Audio(QObject *parent = nullptr);
    ~Audio() override;
    void setConnected(bool on);
    void pushVoice(const QByteArray &pcm); // what the PC's mic hears: 48 kHz, 16-bit, mono
    bool micInUse() const { return m_inUse; }
Q_SIGNALS:
    void audioOut(const QByteArray &pcm); // for the PC's speakers: 48 kHz, 16-bit, stereo
    void micActive(bool on);              // some app is listening: only then open the real mic
private:
    static void onSpeaker(void *self);
    static void onMic(void *self);
    static void onState(void *self, pw_stream_state prev, pw_stream_state now, const char *error);
    void setDefault();
    pw_thread_loop *m_loop = nullptr;
    pw_context *m_ctx = nullptr;
    pw_core *m_core = nullptr;
    pw_stream *m_spk = nullptr, *m_mic = nullptr;
    spa_hook m_spkHook{}, m_micHook{};
    // Microphone jitter buffer: absorbs Wi-Fi stutters
    static constexpr uint32_t Bytes = 1 << 16;
    spa_ringbuffer m_ring{};
    char m_data[Bytes];
    bool m_ready = false;
    bool m_inUse = false;
};
