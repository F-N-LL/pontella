// Altavoces, micrófono (WASAPI) y cámara (Media Foundation) de Windows
#include "aparatos.h"
#include <QCoreApplication>
#include <QJsonArray>
#include <QPointer>
#include <atomic>
#include <cmath>
#include <functional>
#include <thread>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <initguid.h>
#include <windows.h>
#include <objbase.h>
#include <cguid.h> // antes que los de sonido, que redefinen GUID_NULL
#include <audioclient.h>
#include <audiopolicy.h>
#include <avrt.h>
#include <dmo.h>
#include <dshow.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mmdeviceapi.h>
#include <propsys.h>
#include <wmcodecdsp.h>
#include <wrl/client.h>
#include <wrl/implements.h>
extern "C" {
#include <libswresample/swresample.h>
}
using Microsoft::WRL::ComPtr;

namespace {
struct Com { // cada hilo, el suyo
    const HRESULT r = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ~Com() { if (SUCCEEDED(r)) CoUninitialize(); }
};
QString texto(LPCWSTR t) { return QString::fromWCharArray(t); }

QString porDefecto(EDataFlow que, ERole papel, ComPtr<IMMDevice> *cual = nullptr)
{
    static const QString otro = qEnvironmentVariable("PUENTE_MICRO"); // para las pruebas: su identificador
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

// Lo común de los dos sentidos: abre el aparato por defecto y llama a «tanda» cada vez que Windows pide o da sonido.
// Si se cambia de aparato (se enchufan unos cascos), empieza de nuevo con el otro.
void bucleSonido(const std::atomic<bool> &fin, bool micro, WORD canales, bool flotante, const std::function<bool(IUnknown *, UINT32)> &tanda, const std::function<bool(IAudioClient *)> &abierto, const std::function<void()> &aparte = {})
{
    const Com com;
    DWORD tarea = 0;
    HANDLE prisa = AvSetMmThreadCharacteristicsW(L"Pro Audio", &tarea);
    HANDLE toca = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    while (!fin) {
        [&] {
            ComPtr<IMMDevice> d;
            ComPtr<IAudioClient> c;
            const QString id = porDefecto(micro ? eCapture : eRender, micro ? eCommunications : eConsole, &d);
            if (id.isEmpty() || FAILED(d->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &c))) return;
            if (micro) { // como en una llamada: Windows quita el eco y el ruido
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
            if (FAILED(c->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY, 0, 0, &f, nullptr))
                || FAILED(c->GetBufferSize(&tam)) || FAILED(c->SetEventHandle(toca)) || FAILED(c->GetService(micro ? __uuidof(IAudioCaptureClient) : __uuidof(IAudioRenderClient), &s))) return;
            if (!abierto(c.Get())) return;
            if (FAILED(c->Start())) return;
            for (int vueltas = 1; !fin; ++vueltas) {
                if (WaitForSingleObject(toca, 500) == WAIT_TIMEOUT && micro) continue;
                UINT32 lleno = 0;
                if (FAILED(c->GetCurrentPadding(&lleno)) || !tanda(s.Get(), micro ? 0 : tam - lleno)) break;
                if (vueltas % 100 == 0 && porDefecto(micro ? eCapture : eRender, micro ? eCommunications : eConsole) != id) break;
            }
            c->Stop();
        }();
        if (aparte) aparte();
        for (int i = 0; i < 5 && !fin; ++i) Sleep(100);
    }
    CloseHandle(toca);
    if (prisa) AvRevertMmThreadCharacteristics(prisa);
}

class AltavocesWin : public Altavoces
{
public:
    AltavocesWin()
    {
        m_hilo = std::thread([this] {
            bucleSonido(m_fin, false, 2, true, [this](IUnknown *s, UINT32 n) {
                auto *r = static_cast<IAudioRenderClient *>(s);
                BYTE *b = nullptr;
                if (!n) return true;
                if (FAILED(r->GetBuffer(n, &b))) return false;
                m_colchon.sacar(reinterpret_cast<float *>(b), int(n));
                return SUCCEEDED(r->ReleaseBuffer(n, 0));
            }, [](IAudioClient *c) {
                // Al abrir el micrófono Windows baja lo demás, como en una llamada: aquí lo que suena es la propia llamada
                ComPtr<IAudioSessionControl> s;
                ComPtr<IAudioSessionControl2> s2;
                if (SUCCEEDED(c->GetService(IID_PPV_ARGS(&s))) && SUCCEEDED(s.As(&s2))) s2->SetDuckingPreference(TRUE);
                return true;
            });
        });
    }
    ~AltavocesWin() override { m_fin = true; m_hilo.join(); }
    void poner(const QByteArray &pcm) override { m_colchon.meter(pcm); }
private:
    std::atomic<bool> m_fin = false;
    Colchon m_colchon;
    std::thread m_hilo;
};

// Dónde deja el quitaecos lo que saca
class Bolsa : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, IMediaBuffer>
{
public:
    STDMETHODIMP SetLength(DWORD n) override { if (n > sizeof m_b) return E_INVALIDARG; m_n = n; return S_OK; }
    STDMETHODIMP GetMaxLength(DWORD *n) override { *n = sizeof m_b; return S_OK; }
    STDMETHODIMP GetBufferAndLength(BYTE **b, DWORD *n) override { if (b) *b = m_b; if (n) *n = m_n; return S_OK; }
private:
    BYTE m_b[16384];
    DWORD m_n = 0;
};

// Quien no tiene un micrófono que quite el eco usa el de Windows: escucha a la vez el micrófono y los altavoces por defecto
// y resta lo segundo. Da voz a 22 kHz, de sobra para hablar. Falso si no se puede; si no, no vuelve hasta que toque parar.
bool sinEco(const std::atomic<bool> &fin, const std::function<void(const char *, int)> &sale)
{
    constexpr int Hz = 22050;
    const auto numero = [](EDataFlow que, const QString &id) {
        ComPtr<IMMDeviceEnumerator> e;
        ComPtr<IMMDeviceCollection> c;
        UINT n = 0;
        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&e))) || FAILED(e->EnumAudioEndpoints(que, DEVICE_STATE_ACTIVE, &c)) || FAILED(c->GetCount(&n))) return -1;
        for (UINT i = 0; i < n; ++i) {
            ComPtr<IMMDevice> d;
            LPWSTR t = nullptr;
            if (FAILED(c->Item(i, &d)) || FAILED(d->GetId(&t))) continue;
            const bool es = !texto(t).compare(id, Qt::CaseInsensitive);
            CoTaskMemFree(t);
            if (es) return int(i);
        }
        return -1;
    };
    const QString mic = porDefecto(eCapture, eCommunications), alt = porDefecto(eRender, eConsole);
    const int im = numero(eCapture, mic), ia = numero(eRender, alt);
    ComPtr<IMediaObject> o;
    ComPtr<IPropertyStore> p;
    if (im < 0 || ia < 0 || FAILED(CoCreateInstance(CLSID_CWMAudioAEC, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&o))) || FAILED(o.As(&p))) return false;
    PROPVARIANT v{};
    v.vt = VT_I4;
    v.lVal = 0; // un micrófono, quitando el eco
    if (FAILED(p->SetValue(MFPKEY_WMAAECMA_SYSTEM_MODE, v))) return false;
    v.lVal = LONG((DWORD(ia) << 16) | DWORD(im));
    if (FAILED(p->SetValue(MFPKEY_WMAAECMA_DEVICE_INDEXES, v))) return false;
    WAVEFORMATEX f{WAVE_FORMAT_PCM, 1, Hz, Hz * 2, 2, 16, 0};
    DMO_MEDIA_TYPE t{};
    t.majortype = MEDIATYPE_Audio;
    t.subtype = MEDIASUBTYPE_PCM;
    t.bFixedSizeSamples = TRUE;
    t.lSampleSize = 2;
    t.formattype = FORMAT_WaveFormatEx;
    t.cbFormat = sizeof f;
    t.pbFormat = reinterpret_cast<BYTE *>(&f);
    if (FAILED(o->SetOutputType(0, &t, 0)) || FAILED(o->AllocateStreamingResources())) return false;
    SwrContext *r = nullptr;
    const AVChannelLayout uno = AV_CHANNEL_LAYOUT_MONO;
    if (swr_alloc_set_opts2(&r, &uno, AV_SAMPLE_FMT_S16, 48000, &uno, AV_SAMPLE_FMT_S16, Hz, 0, nullptr) < 0 || swr_init(r) < 0) { swr_free(&r); return false; }
    auto b = Microsoft::WRL::Make<Bolsa>();
    std::vector<qint16> s(32768);
    bool alguna = false;
    qint64 callado = GetTickCount64();
    for (int vueltas = 1; !fin; ++vueltas) {
        DMO_OUTPUT_DATA_BUFFER d{b.Get(), 0, 0, 0};
        do {
            d.dwStatus = 0;
            b->SetLength(0);
            DWORD x = 0;
            const HRESULT h = o->ProcessOutput(0, 1, &d, &x);
            if (FAILED(h)) { d.dwStatus = 0; callado = 0; break; }
            BYTE *q = nullptr;
            DWORD n = 0;
            b->GetBufferAndLength(&q, &n);
            if (h == S_FALSE || !n) break;
            const uint8_t *ent[] = {q};
            uint8_t *sal[] = {reinterpret_cast<uint8_t *>(s.data())};
            const int m = swr_convert(r, sal, int(s.size()), ent, int(n / 2));
            if (m > 0) sale(reinterpret_cast<char *>(s.data()), m * 2);
            alguna = true;
            callado = qint64(GetTickCount64());
        } while (d.dwStatus & DMO_OUTPUT_DATA_BUFFERF_INCOMPLETE);
        if (qint64(GetTickCount64()) - callado > 2000) break; // ha dejado de dar sonido, o nunca lo dio
        if (vueltas % 100 == 0 && (porDefecto(eCapture, eCommunications) != mic || porDefecto(eRender, eConsole) != alt)) break;
        Sleep(10);
    }
    o->FreeStreamingResources();
    swr_free(&r);
    return alguna;
}

class MicrofonoWin : public Microfono
{
public:
    ~MicrofonoWin() override { abrir(false); }
    void abrir(bool si) override
    {
        if (si == m_hilo.joinable()) return;
        if (!si) { m_fin = true; m_hilo.join(); return; }
        m_fin = false;
        m_hilo = std::thread([this] {
            QByteArray junto;
            bool aMano = false, puede = true; // quitar el eco aquí
            const auto sale = [&](const char *b, int n) {
                junto.append(b, n);
                for (; junto.size() >= 1920; junto.remove(0, 1920)) QMetaObject::invokeMethod(this, [this, t = junto.left(1920)] { if (m_hilo.joinable()) Q_EMIT trozo(t); }, Qt::QueuedConnection);
            };
            bucleSonido(m_fin, true, 1, false, [&](IUnknown *s, UINT32) {
                auto *r = static_cast<IAudioCaptureClient *>(s);
                for (;;) {
                    BYTE *b;
                    UINT32 n;
                    DWORD f;
                    const HRESULT h = r->GetBuffer(&b, &n, &f, nullptr, nullptr);
                    if (h == AUDCLNT_S_BUFFER_EMPTY) return true;
                    if (FAILED(h)) return false;
                    if (f & AUDCLNT_BUFFERFLAGS_SILENT) { const QByteArray nada(n * 2, 0); sale(nada.constData(), int(nada.size())); } else sale(reinterpret_cast<char *>(b), int(n * 2));
                    r->ReleaseBuffer(n);
                }
            }, [&](IAudioClient *c) {
                ComPtr<IAudioEffectsManager> m;
                bool eco = false;
                AUDIO_EFFECT *l = nullptr;
                UINT32 n = 0;
                if (SUCCEEDED(c->GetService(IID_PPV_ARGS(&m))) && SUCCEEDED(m->GetAudioEffects(&l, &n)))
                    for (UINT32 i = 0; i < n; ++i) if (l[i].id == AUDIO_EFFECT_TYPE_ACOUSTIC_ECHO_CANCELLATION) {
                        if (l[i].state == AUDIO_EFFECT_STATE_OFF && l[i].canSetState) m->SetAudioEffectState(l[i].id, AUDIO_EFFECT_STATE_ON);
                        eco = true;
                    }
                CoTaskMemFree(l);
                aMano = !eco && puede;
                qInfo("micrófono abierto, %s", eco ? "sin eco" : aMano ? "se le quita el eco aquí" : "con eco");
                return !aMano;
            }, [&] { if (std::exchange(aMano, false)) puede = sinEco(m_fin, sale); });
        });
    }
private:
    std::atomic<bool> m_fin = false;
    std::thread m_hilo;
};

// --- cámara. Los nombres de los ajustes son los del Puente anterior, que ya entiende la aplicación Cámara.
struct Mando { const char *nombre, *modo; bool camara; long cual; };
const Mando Mandos[] = {{"brightness", nullptr, false, VideoProcAmp_Brightness}, {"contrast", nullptr, false, VideoProcAmp_Contrast}, {"saturation", nullptr, false, VideoProcAmp_Saturation},
    {"sharpness", nullptr, false, VideoProcAmp_Sharpness}, {"exposureCompensation", nullptr, false, VideoProcAmp_Gain}, {"colorTemperature", "whiteBalanceMode", false, VideoProcAmp_WhiteBalance},
    {"exposureTime", "exposureMode", true, CameraControl_Exposure}, {"focusDistance", "focusMode", true, CameraControl_Focus}};

class CamaraWin : public Camara
{
public:
    explicit CamaraWin(const QString &id) : m_id(id) {}
    ~CamaraWin() override { encender(false); }
    void encender(bool si) override
    {
        if (si == bool(m_v)) return;
        // Al apagarla no se espera: algunas cámaras tardan en soltarse, y la siguiente vez ya será otro hilo
        if (!si) { m_v->fin = true; m_v.reset(); return; }
        m_v = std::make_shared<Vuelta>();
        std::thread([v = m_v, id = m_id, yo = QPointer<CamaraWin>(this)] { trabajar(v, id, yo); }).detach();
    }
    void ajustar(const QJsonObject &o) override { if (m_v) { const QMutexLocker c(&m_v->mu); m_v->quiere = o; m_v->ajuste = true; } }
    void pedirCompleta() override { if (m_v) m_v->completa = true; }

    static HRESULT dispositivos(IMFActivate ***l, UINT32 *n)
    {
        ComPtr<IMFAttributes> a;
        MFCreateAttributes(&a, 1);
        a->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
        return MFEnumDeviceSources(a.Get(), l, n);
    }
    static QString dato(IMFActivate *a, REFGUID cual)
    {
        LPWSTR t = nullptr;
        UINT32 n;
        if (FAILED(a->GetAllocatedString(cual, &t, &n))) return {};
        const QString s = texto(t);
        CoTaskMemFree(t);
        return s;
    }

private:
    struct Vuelta {
        std::atomic<bool> fin = false, completa = true, ajuste = false;
        QMutex mu;
        QJsonObject quiere;
    };
    using Yo = QPointer<CamaraWin>;
    template<class F> static void decir(const std::shared_ptr<Vuelta> &v, F f)
    {
        // Se encola en la aplicación y allí se mira si esta cámara sigue siendo la que toca
        QMetaObject::invokeMethod(qApp, [v, f] { if (!v->fin) f(); }, Qt::QueuedConnection);
    }
    static const char *error(HRESULT h)
    {
        if (h == E_ACCESSDENIED) return "NotAllowedError";
        if (h == MF_E_VIDEO_RECORDING_DEVICE_PREEMPTED || h == HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION) || h == MF_E_HW_MFT_FAILED_START_STREAMING) return "NotReadableError";
        if (h == MF_E_NOT_FOUND || h == MF_E_VIDEO_RECORDING_DEVICE_INVALIDATED || h == HRESULT_FROM_WIN32(ERROR_DEVICE_NOT_CONNECTED) || h == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)) return "NotFoundError";
        return nullptr;
    }

    struct Rango { long min, max, paso, fabrica, puede; };
    struct Control {
        ComPtr<IAMVideoProcAmp> v;
        ComPtr<IAMCameraControl> c;
        bool rango(const Mando &m, Rango *r) const
        {
            return m.camara ? c && c->GetRange(m.cual, &r->min, &r->max, &r->paso, &r->fabrica, &r->puede) == S_OK : v && v->GetRange(m.cual, &r->min, &r->max, &r->paso, &r->fabrica, &r->puede) == S_OK;
        }
        // Los valores de «automático» y «manual» son los mismos en las dos interfaces
        bool leer(const Mando &m, long *x, long *f) const { return m.camara ? c->Get(m.cual, x, f) == S_OK : v->Get(m.cual, x, f) == S_OK; }
        void poner(const Mando &m, long x, long f) const { if (m.camara) c->Set(m.cual, x, f); else v->Set(m.cual, x, f); }
    };
    // La exposición viene en potencias de dos de segundo y se enseña en décimas de milisegundo
    static double afuera(const Mando &m, long x) { return m.cual == CameraControl_Exposure && m.camara ? std::exp2(double(x)) * 10000 : double(x); }
    static long adentro(const Mando &m, double x) { return std::lround(m.cual == CameraControl_Exposure && m.camara ? std::log2(std::max(x, 1e-4) / 10000) : x); }

    static QJsonObject contar(const Control &k)
    {
        QJsonObject capaz, valores, fabrica;
        for (const auto &m : Mandos) {
            Rango r;
            long x, f;
            if (!k.rango(m, &r) || !k.leer(m, &x, &f)) continue;
            if (r.min < r.max) {
                capaz[m.nombre] = QJsonObject{{"min", afuera(m, r.min)}, {"max", afuera(m, r.max)}, {"step", m.cual == CameraControl_Exposure && m.camara ? afuera(m, r.min) : double(r.paso)}};
                valores[m.nombre] = afuera(m, x);
                fabrica[m.nombre] = afuera(m, r.fabrica);
            }
            if (!m.modo) continue;
            QJsonArray modos;
            if (r.puede & VideoProcAmp_Flags_Auto) modos << "continuous";
            if (r.puede & VideoProcAmp_Flags_Manual) modos << "manual";
            capaz[m.modo] = modos;
            valores[m.modo] = f & VideoProcAmp_Flags_Auto ? "continuous" : "manual";
            fabrica[m.modo] = r.puede & VideoProcAmp_Flags_Auto ? "continuous" : "manual";
        }
        return {{"capacidades", capaz}, {"valores", valores}, {"fabrica", fabrica}};
    }
    static void aplicar(const Control &k, const QJsonObject &o)
    {
        for (const auto &m : Mandos) {
            Rango r;
            if (!k.rango(m, &r)) continue;
            const bool automatico = m.modo && o[m.modo].toString() == "continuous";
            if (automatico && (r.puede & VideoProcAmp_Flags_Auto)) k.poner(m, r.fabrica, VideoProcAmp_Flags_Auto);
            else if (o[m.nombre].isDouble() && (!m.modo || o[m.modo].toString() == "manual")) {
                long x = std::clamp(adentro(m, o[m.nombre].toDouble()), r.min, r.max);
                if (r.paso > 1) x = r.min + (x - r.min) / r.paso * r.paso;
                k.poner(m, x, VideoProcAmp_Flags_Manual);
            } else if (m.modo && o[m.modo].toString() == "manual") { long x, f; if (k.leer(m, &x, &f)) k.poner(m, x, VideoProcAmp_Flags_Manual); }
        }
    }

    static HRESULT abrir(const QString &id, ComPtr<IMFMediaSource> *s, ComPtr<IMFSourceReader> *r, UINT32 *w, UINT32 *h)
    {
        IMFActivate **l = nullptr;
        UINT32 n = 0;
        HRESULT e = dispositivos(&l, &n);
        if (FAILED(e)) return e;
        ComPtr<IMFActivate> esta;
        for (UINT32 i = 0; i < n; ++i) {
            if (!esta && (id.isEmpty() || dato(l[i], MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK) == id)) esta = l[i];
            l[i]->Release();
        }
        CoTaskMemFree(l);
        if (!esta) return MF_E_NOT_FOUND;
        if (FAILED(e = esta->ActivateObject(IID_PPV_ARGS(&*s)))) return e;
        ComPtr<IMFAttributes> a;
        MFCreateAttributes(&a, 1);
        a->SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, TRUE);
        if (FAILED(e = MFCreateSourceReaderFromMediaSource(s->Get(), a.Get(), &*r))) return e;
        // Lo más parecido a 1280x720 y 30 imágenes por segundo
        ComPtr<IMFMediaType> mejor;
        double nota = 1e18;
        UINT32 num = 30, den = 1;
        for (DWORD i = 0;; ++i) {
            ComPtr<IMFMediaType> t;
            if (FAILED((*r)->GetNativeMediaType(DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM), i, &t))) break;
            UINT32 tw = 0, th = 0, fn = 0, fd = 1;
            MFGetAttributeSize(t.Get(), MF_MT_FRAME_SIZE, &tw, &th);
            MFGetAttributeRatio(t.Get(), MF_MT_FRAME_RATE, &fn, &fd);
            if (!tw || !th || !fn || !fd) continue;
            const double q = std::abs(double(tw) - 1280) + std::abs(double(th) - 720) + std::abs(double(fn) / fd - 30) * 40;
            if (q < nota) { nota = q; mejor = t; *w = tw; *h = th; num = fn; den = fd; }
        }
        if (!mejor) return MF_E_INVALIDMEDIATYPE;
        (*r)->SetCurrentMediaType(DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM), nullptr, mejor.Get());
        ComPtr<IMFMediaType> nv;
        MFCreateMediaType(&nv);
        nv->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        nv->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
        MFSetAttributeSize(nv.Get(), MF_MT_FRAME_SIZE, *w, *h);
        MFSetAttributeRatio(nv.Get(), MF_MT_FRAME_RATE, num, den);
        return (*r)->SetCurrentMediaType(DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM), nullptr, nv.Get());
    }

    static void trabajar(const std::shared_ptr<Vuelta> &v, const QString &id, const Yo &yo)
    {
        const Com com;
        MFStartup(MF_VERSION, MFSTARTUP_LITE);
        {
            ComPtr<IMFMediaSource> s;
            ComPtr<IMFSourceReader> r;
            UINT32 w = 0, h = 0;
            HRESULT e = abrir(id, &s, &r, &w, &h);
            if (SUCCEEDED(e)) {
                Control k;
                s.As(&k.v);
                s.As(&k.c);
                Compresor x(int(w) & ~1, int(h) & ~1, 30, 6000000);
                if (!x.vale()) e = E_FAIL;
                bool primera = true;
                while (SUCCEEDED(e) && !v->fin) {
                    DWORD f = 0;
                    ComPtr<IMFSample> m;
                    e = r->ReadSample(DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM), 0, nullptr, &f, nullptr, &m);
                    if (f & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_ENDOFSTREAM)) e = FAILED(e) ? e : MF_E_VIDEO_RECORDING_DEVICE_INVALIDATED;
                    if (FAILED(e) || v->fin) break;
                    if (v->ajuste.exchange(false)) {
                        QJsonObject o;
                        { const QMutexLocker c(&v->mu); o = v->quiere; }
                        aplicar(k, o);
                        decir(v, [yo, j = contar(k)] { if (yo) Q_EMIT yo->informe(j); });
                    }
                    if (!m) continue;
                    if (std::exchange(primera, false)) {
                        auto j = contar(k);
                        j["nueva"] = true;
                        qInfo("cámara: %ux%u, %s", w, h, qPrintable(x.nombre()));
                        decir(v, [yo, j] { if (yo) Q_EMIT yo->informe(j); });
                    }
                    ComPtr<IMFMediaBuffer> b;
                    ComPtr<IMF2DBuffer> b2;
                    BYTE *p = nullptr;
                    LONG paso = LONG(w);
                    if (FAILED(m->GetBufferByIndex(0, &b))) continue;
                    const bool dosD = SUCCEEDED(b.As(&b2)) && SUCCEEDED(b2->Lock2D(&p, &paso));
                    DWORD largo = 0;
                    if (!dosD && FAILED(b->Lock(&p, nullptr, &largo))) continue;
                    DWORD total = 0;
                    b->GetCurrentLength(&total);
                    QList<Compresor::Trozo> l;
                    if (paso > 0 && (dosD || largo >= w * h * 3 / 2)) l = x.entra(p, int(paso), p + size_t(paso) * h, int(paso), v->completa.exchange(false));
                    if (dosD) b2->Unlock2D(); else b->Unlock();
                    for (const auto &t : l) decir(v, [yo, t] { if (yo) Q_EMIT yo->imagen(t.completa, t.datos); });
                }
            }
            if (FAILED(e)) {
                const QString que = error(e) ? QString(error(e)) : QStringLiteral("0x%1").arg(uint(e), 8, 16, QChar('0'));
                decir(v, [yo, que] { if (yo) Q_EMIT yo->informe({{"error", que}}); });
            }
            r.Reset();
            if (s) s->Shutdown();
        }
        MFShutdown();
    }
    const QString m_id;
    std::shared_ptr<Vuelta> m_v;
};
}

std::unique_ptr<Altavoces> Altavoces::crear() { return std::make_unique<AltavocesWin>(); }
std::unique_ptr<Microfono> Microfono::crear() { return std::make_unique<MicrofonoWin>(); }
std::unique_ptr<Camara> Camara::crear(const QString &id) { return std::make_unique<CamaraWin>(id); }
QList<Camara::Una> Camara::lista()
{
    QList<Una> l;
    const HRESULT c = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    MFStartup(MF_VERSION, MFSTARTUP_LITE);
    IMFActivate **a = nullptr;
    UINT32 n = 0;
    if (SUCCEEDED(CamaraWin::dispositivos(&a, &n))) {
        for (UINT32 i = 0; i < n; ++i) { l << Una{CamaraWin::dato(a[i], MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK), CamaraWin::dato(a[i], MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME)}; a[i]->Release(); }
        CoTaskMemFree(a);
    }
    MFShutdown();
    if (SUCCEEDED(c)) CoUninitialize();
    return l;
}
std::unique_ptr<SonidoVirtual> SonidoVirtual::crear(const QString &) { return nullptr; }
std::unique_ptr<CamaraVirtual> CamaraVirtual::crear(const QString &) { return nullptr; }
