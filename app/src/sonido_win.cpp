#include "sonido_win.h"
#include <avrt.h>

QString porDefecto(EDataFlow que, ERole papel, ComPtr<IMMDevice> *cual)
{
    static const QString otro = qEnvironmentVariable("PONTELLA_MICRO"); // para las pruebas: su identificador
    ComPtr<IMMDeviceEnumerator> e;
    ComPtr<IMMDevice> d;
    LPWSTR id = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&e)))
        || FAILED(que == eCapture && !otro.isEmpty() ? e->GetDevice(reinterpret_cast<LPCWSTR>(otro.utf16()), &d) : e->GetDefaultAudioEndpoint(que, papel, &d)) || FAILED(d->GetId(&id))) return {};
    const QString s = texto(id);
    CoTaskMemFree(id);
    if (cual) *cual = d;
    return s;
}

// Lo común: abre el aparato que toque y llama a «tanda» cada vez que Windows pide o da sonido.
// Si se cambia de aparato (se enchufan unos cascos), empieza de nuevo con el otro.
void bucleSonido(const std::atomic<bool> &fin, ModoSonido modo, const std::function<QString(ComPtr<IMMDevice> *)> &buscar, WORD canales, bool flotante, const std::function<bool(IUnknown *, UINT32)> &tanda, const std::function<bool(IAudioClient *)> &abierto, const std::function<void()> &aparte)
{
    const bool entra = modo != ModoSonido::Suena;
    const Com com;
    DWORD tarea = 0;
    HANDLE prisa = AvSetMmThreadCharacteristicsW(L"Pro Audio", &tarea);
    HANDLE toca = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    while (!fin) {
        [&] {
            ComPtr<IMMDevice> d;
            ComPtr<IAudioClient> c;
            const QString id = buscar(&d);
            if (id.isEmpty() || FAILED(d->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &c))) return;
            if (modo == ModoSonido::Micro) { // como en una llamada: Windows quita el eco y el ruido
                ComPtr<IAudioClient2> c2;
                AudioClientProperties p{};
                p.cbSize = sizeof p;
                p.eCategory = AudioCategory_Communications;
                if (SUCCEEDED(c.As(&c2))) c2->SetClientProperties(&p);
            }
            WAVEFORMATEX f{};
            f.wFormatTag = WORD(flotante ? WAVE_FORMAT_IEEE_FLOAT : WAVE_FORMAT_PCM);
            f.nChannels = canales;
            f.nSamplesPerSec = 48000;
            f.wBitsPerSample = flotante ? 32 : 16;
            f.nBlockAlign = WORD(canales * f.wBitsPerSample / 8);
            f.nAvgBytesPerSec = f.nBlockAlign * 48000;
            UINT32 tam = 0;
            ComPtr<IUnknown> s;
            if (FAILED(c->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY | (modo == ModoSonido::LoQueSuena ? AUDCLNT_STREAMFLAGS_LOOPBACK : 0), 0, 0, &f, nullptr))
                || FAILED(c->GetBufferSize(&tam)) || FAILED(c->SetEventHandle(toca)) || FAILED(c->GetService(entra ? __uuidof(IAudioCaptureClient) : __uuidof(IAudioRenderClient), &s))) return;
            if (!abierto(c.Get())) return;
            if (FAILED(c->Start())) return;
            for (int vueltas = 1; !fin; ++vueltas) {
                const bool nada = WaitForSingleObject(toca, 500) == WAIT_TIMEOUT; // si no suena nada, tampoco avisa
                UINT32 lleno = 0;
                if (FAILED(c->GetCurrentPadding(&lleno)) || (!(nada && entra) && !tanda(s.Get(), entra ? 0 : tam - lleno))) break;
                if ((nada || vueltas % 100 == 0) && buscar(nullptr) != id) break;
            }
            c->Stop();
        }();
        if (aparte) aparte();
        for (int i = 0; i < 5 && !fin; ++i) Sleep(100);
    }
    CloseHandle(toca);
    if (prisa) AvRevertMmThreadCharacteristics(prisa);
}
