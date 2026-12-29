#include "audio_win.h"
#include <avrt.h>

QString defaultDevice(EDataFlow flow, ERole role, ComPtr<IMMDevice> *out)
{
    static const QString overrideId = qEnvironmentVariable("PONTELLA_MIC"); // for tests: its device ID
    ComPtr<IMMDeviceEnumerator> e;
    ComPtr<IMMDevice> d;
    LPWSTR id = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&e)))
        || FAILED(flow == eCapture && !overrideId.isEmpty() ? e->GetDevice(reinterpret_cast<LPCWSTR>(overrideId.utf16()), &d) : e->GetDefaultAudioEndpoint(flow, role, &d)) || FAILED(d->GetId(&id))) return {};
    const QString s = fromWide(id);
    CoTaskMemFree(id);
    if (out) *out = d;
    return s;
}

// Shared loop: opens the active device and calls "chunk" whenever Windows wants or gives audio.
// If the device changes (e.g. headphones plugged in), restarts with the new one.
void audioLoop(const std::atomic<bool> &stop, AudioMode mode, const std::function<QString(ComPtr<IMMDevice> *)> &find, WORD channels, bool isFloat, const std::function<bool(IUnknown *, UINT32)> &chunk, const std::function<bool(IAudioClient *)> &onOpen, const std::function<void()> &onClose)
{
    const bool capturing = mode != AudioMode::Render;
    const Com com;
    DWORD taskIdx = 0;
    HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &taskIdx);
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    while (!stop) {
        [&] {
            ComPtr<IMMDevice> d;
            ComPtr<IAudioClient> c;
            const QString id = find(&d);
            if (id.isEmpty() || FAILED(d->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &c))) return;
            if (mode == AudioMode::Capture) { // as in a call: Windows cancels echo and noise
                ComPtr<IAudioClient2> c2;
                AudioClientProperties p{};
                p.cbSize = sizeof p;
                p.eCategory = AudioCategory_Communications;
                if (SUCCEEDED(c.As(&c2))) c2->SetClientProperties(&p);
            }
            WAVEFORMATEX f{};
            f.wFormatTag = WORD(isFloat ? WAVE_FORMAT_IEEE_FLOAT : WAVE_FORMAT_PCM);
            f.nChannels = channels;
            f.nSamplesPerSec = 48000;
            f.wBitsPerSample = isFloat ? 32 : 16;
            f.nBlockAlign = WORD(channels * f.wBitsPerSample / 8);
            f.nAvgBytesPerSec = f.nBlockAlign * 48000;
            UINT32 bufSize = 0;
            ComPtr<IUnknown> svc;
            if (FAILED(c->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY | (mode == AudioMode::Loopback ? AUDCLNT_STREAMFLAGS_LOOPBACK : 0), 0, 0, &f, nullptr))
                || FAILED(c->GetBufferSize(&bufSize)) || FAILED(c->SetEventHandle(event)) || FAILED(c->GetService(capturing ? __uuidof(IAudioCaptureClient) : __uuidof(IAudioRenderClient), &svc))) return;
            if (!onOpen(c.Get())) return;
            if (FAILED(c->Start())) return;
            for (int iter = 1; !stop; ++iter) {
                const bool timedOut = WaitForSingleObject(event, 500) == WAIT_TIMEOUT; // if nothing is playing, it doesn't signal either
                UINT32 padding = 0;
                if (FAILED(c->GetCurrentPadding(&padding)) || (!(timedOut && capturing) && !chunk(svc.Get(), capturing ? 0 : bufSize - padding))) break;
                if ((timedOut || iter % 100 == 0) && find(nullptr) != id) break;
            }
            c->Stop();
        }();
        if (onClose) onClose();
        for (int i = 0; i < 5 && !stop; ++i) Sleep(100);
    }
    CloseHandle(event);
    if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
}
