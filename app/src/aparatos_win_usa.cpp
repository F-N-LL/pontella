// Lo que ven los programas de este Windows cuando usa los aparatos de otro equipo: el sonido, el micrófono y la cámara
#include "aparatos.h"
#include "camara_win.h"
#include "pantalla.h"
#include "sonido_win.h"
#include <QFile>
#include <QTimer>
#include <atomic>
#include <thread>
#include <audiopolicy.h>
#include <endpointvolume.h>
#include <functiondiscoverykeys_devpkey.h>
#include <mfapi.h>
#include <mfvirtualcamera.h>
extern "C" {
#include <libavutil/frame.h>
#include <libswscale/swscale.h>
}

namespace {
// VB-CABLE, si el usuario lo tiene: lo que se pone en «CABLE Input» sale por el micrófono «CABLE Output»
bool esCable(IMMDevice *d)
{
    ComPtr<IPropertyStore> p;
    PROPVARIANT v{};
    if (FAILED(d->OpenPropertyStore(STGM_READ, &p)) || FAILED(p->GetValue(PKEY_DeviceInterface_FriendlyName, &v))) return false;
    const bool es = v.vt == VT_LPWSTR && texto(v.pwszVal).contains("VB-Audio Virtual Cable");
    PropVariantClear(&v);
    return es;
}
QString cable(EDataFlow que, ComPtr<IMMDevice> *cual = nullptr)
{
    ComPtr<IMMDeviceEnumerator> e;
    ComPtr<IMMDeviceCollection> c;
    UINT n = 0;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&e))) || FAILED(e->EnumAudioEndpoints(que, DEVICE_STATE_ACTIVE, &c)) || FAILED(c->GetCount(&n))) return {};
    for (UINT i = 0; i < n; ++i) {
        ComPtr<IMMDevice> d;
        LPWSTR id = nullptr;
        if (FAILED(c->Item(i, &d)) || !esCable(d.Get()) || FAILED(d->GetId(&id))) continue;
        const QString s = texto(id);
        CoTaskMemFree(id);
        if (cual) *cual = d;
        return s;
    }
    return {};
}

class SonidoWin : public SonidoVirtual
{
    Q_OBJECT
public:
    explicit SonidoWin(const QString &carpeta) : m_marca(carpeta + "/silencio") {}
    ~SonidoWin() override
    {
        m_fin = true;
        for (auto *h : {&m_oye, &m_habla, &m_mira}) if (h->joinable()) h->join();
    }
    bool abrir(const QString &) override
    {
        m_oye = std::thread([this] {
            const Com com;
            hablar(); // si la última vez se quedó a medias
            ComPtr<IMMDevice> este;
            bool avisado = false;
            bucleSonido(m_fin, ModoSonido::LoQueSuena, [&](ComPtr<IMMDevice> *d) {
                ComPtr<IMMDevice> q;
                const auto id = porDefecto(eRender, eConsole, &q);
                if (id.isEmpty()) return id;
                if (esCable(q.Get())) { // si no, el otro equipo se oiría a sí mismo
                    if (!std::exchange(avisado, true)) qWarning("sonido: Windows tiene VB-CABLE como salida; hay que elegir otra para oírlo en el otro equipo");
                    return QString();
                }
                if (d) *d = este = q;
                return id;
            }, 2, false, [this](IUnknown *s, UINT32) {
                auto *r = static_cast<IAudioCaptureClient *>(s);
                for (;;) {
                    BYTE *b;
                    UINT32 n;
                    DWORD f;
                    const HRESULT h = r->GetBuffer(&b, &n, &f, nullptr, nullptr);
                    if (h == AUDCLNT_S_BUFFER_EMPTY) return true;
                    if (FAILED(h)) return false;
                    const QByteArray q = f & AUDCLNT_BUFFERFLAGS_SILENT ? QByteArray(n * 4, 0) : QByteArray(reinterpret_cast<char *>(b), n * 4);
                    r->ReleaseBuffer(n);
                    QMetaObject::invokeMethod(this, [this, q] { Q_EMIT suena(q); }, Qt::QueuedConnection);
                }
            }, [&](IAudioClient *) { callar(este.Get()); return true; }, [this] { hablar(); });
        });
        m_habla = std::thread([this] {
            bucleSonido(m_fin, ModoSonido::Suena, [](ComPtr<IMMDevice> *d) { return cable(eRender, d); }, 2, true, [this](IUnknown *s, UINT32 n) {
                auto *r = static_cast<IAudioRenderClient *>(s);
                BYTE *b = nullptr;
                if (!n) return true;
                if (FAILED(r->GetBuffer(n, &b))) return false;
                m_colchon.sacar(reinterpret_cast<float *>(b), int(n));
                return SUCCEEDED(r->ReleaseBuffer(n, 0));
            }, [](IAudioClient *) { return true; });
        });
        m_mira = std::thread([this] {
            const Com com;
            while (!m_fin) {
                const bool si = usan();
                if (m_enUso.exchange(si) != si) QMetaObject::invokeMethod(this, [this, si] { Q_EMIT micro(si); }, Qt::QueuedConnection);
                for (int i = 0; i < 5 && !m_fin; ++i) Sleep(100);
            }
        });
        return true;
    }
    void voz(const QByteArray &pcm) override
    {
        QByteArray dos(pcm.size() / 2 * 4, Qt::Uninitialized);
        const auto *e = reinterpret_cast<const qint16 *>(pcm.constData());
        auto *s = reinterpret_cast<qint16 *>(dos.data());
        for (qsizetype i = 0; i < pcm.size() / 2; ++i) s[i * 2] = s[i * 2 + 1] = e[i];
        m_colchon.meter(dos);
    }
    bool microEnUso() const override { return m_enUso; }

private:
    // Lo que suena ha de oírse en el otro equipo, no en los dos. Se apunta, por si Pontella no llega a devolverlo
    void callar(IMMDevice *d)
    {
        ComPtr<IAudioEndpointVolume> v;
        LPWSTR id = nullptr;
        BOOL ya = FALSE;
        if (!d || FAILED(d->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, &v)) || FAILED(v->GetMute(&ya)) || ya || FAILED(d->GetId(&id))) return;
        QFile f(m_marca);
        if (f.open(QIODevice::WriteOnly) && f.write(texto(id).toUtf8()) > 0) { f.close(); v->SetMute(TRUE, nullptr); }
        CoTaskMemFree(id);
    }
    void hablar()
    {
        QFile f(m_marca);
        if (!f.open(QIODevice::ReadOnly)) return;
        const auto id = QString::fromUtf8(f.readAll());
        ComPtr<IMMDeviceEnumerator> e;
        ComPtr<IMMDevice> d;
        ComPtr<IAudioEndpointVolume> v;
        if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&e))) && SUCCEEDED(e->GetDevice(reinterpret_cast<LPCWSTR>(id.utf16()), &d)) && SUCCEEDED(d->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, &v))) v->SetMute(FALSE, nullptr);
        f.remove();
    }
    static bool usan()
    {
        ComPtr<IMMDevice> d;
        ComPtr<IAudioSessionManager2> m;
        ComPtr<IAudioSessionEnumerator> l;
        int n = 0;
        if (cable(eCapture, &d).isEmpty() || FAILED(d->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, &m)) || FAILED(m->GetSessionEnumerator(&l)) || FAILED(l->GetCount(&n))) return false;
        for (int i = 0; i < n; ++i) {
            ComPtr<IAudioSessionControl> s;
            AudioSessionState e;
            if (SUCCEEDED(l->GetSession(i, &s)) && SUCCEEDED(s->GetState(&e)) && e == AudioSessionStateActive) return true;
        }
        return false;
    }
    const QString m_marca;
    std::atomic<bool> m_fin = false, m_enUso = false;
    Colchon m_colchon;
    std::thread m_oye, m_habla, m_mira;
};

// La cámara la pone camara_dll.cpp, que carga Windows. Aquí se crea y se le dejan las imágenes en memoria compartida
class CamaraWin11 : public CamaraVirtual
{
    Q_OBJECT
public:
    using Crear = decltype(&MFCreateVirtualCamera);
    static Crear crear() // Windows 11 o posterior
    {
        static const auto f = [] { const HMODULE m = LoadLibraryExW(L"mfsensorgroup.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32); return m ? reinterpret_cast<Crear>(GetProcAddress(m, "MFCreateVirtualCamera")) : nullptr; }();
        return f;
    }
    static bool instalada() { return RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Classes\\CLSID\\" PONTELLA_CAMARA L"\\InprocServer32", nullptr, RRF_RT_REG_SZ, nullptr, nullptr, nullptr) == ERROR_SUCCESS; }
    ~CamaraWin11() override
    {
        m_fin = true;
        if (m_hilo.joinable()) m_hilo.join();
        soltar();
        sws_freeContext(m_sws);
    }
    bool abrir() override
    {
        // La prueba lee la DLL directamente, sin crear la cámara
        if (qEnvironmentVariableIsEmpty("PONTELLA_CAMARA")) m_hilo = std::thread([this] {
            const Com com;
            MFStartup(MF_VERSION, MFSTARTUP_LITE);
            {
                ComPtr<IMFVirtualCamera> c;
                HRESULT r = crear()(MFVirtualCameraType_SoftwareCameraSource, MFVirtualCameraLifetime_Session, MFVirtualCameraAccess_CurrentUser, L"Pontella", PONTELLA_CAMARA, nullptr, 0, &c);
                if (SUCCEEDED(r)) r = c->Start(nullptr);
                if (FAILED(r)) qWarning("cámara: Windows no deja crear la virtual (0x%08lx)", static_cast<unsigned long>(r));
                while (!m_fin) Sleep(50);
                if (c) c->Remove();
            }
            MFShutdown();
        });
        connect(&m_vigia, &QTimer::timeout, this, [this] { mirar(); });
        m_vigia.start(300);
        return true;
    }
    void imagen(const QByteArray &h264) override
    {
        if (!m_f || !m_uso) return;
        bool error;
        const AVFrame *f = m_dec.entra(h264, &error);
        if (!f) return;
        // Entera y centrada, con franjas negras si no es 16:9
        constexpr int An = Fotogramas::An, Al = Fotogramas::Al;
        const double e = std::min(double(An) / f->width, double(Al) / f->height);
        const int w = int(f->width * e) & ~1, h = int(f->height * e) & ~1, x = ((An - w) / 2) & ~1, y = ((Al - h) / 2) & ~1;
        m_sws = sws_getCachedContext(m_sws, f->width, f->height, AVPixelFormat(f->format), w, h, AV_PIX_FMT_NV12, SWS_BILINEAR, nullptr, nullptr, nullptr);
        if (!m_sws) return;
        m_cual = (m_cual + 1) % 3;
        BYTE *p = m_f->nv12[m_cual];
        if (w < An || h < Al) { memset(p, 16, size_t(An) * Al); memset(p + An * Al, 128, size_t(An) * Al / 2); }
        uint8_t *sal[4] = {p + y * An + x, p + An * Al + y / 2 * An + x};
        const int paso[4] = {An, An};
        sws_scale(m_sws, f->data, f->linesize, 0, f->height, sal, paso);
        InterlockedExchange(&m_f->cual, m_cual);
        InterlockedExchange64(&m_f->llega, LONG64(GetTickCount64()));
    }
    void informe(const QJsonObject &o) override { if (o.contains("error")) qWarning("cámara del otro equipo: %s", qPrintable(o["error"].toString())); }
    bool enUso() const override { return m_uso; }

private:
    void soltar()
    {
        if (m_f) UnmapViewOfFile(m_f);
        if (m_h) CloseHandle(m_h);
        m_f = nullptr;
        m_h = nullptr;
    }
    // La memoria solo existe mientras un programa usa la cámara
    void mirar()
    {
        if (!m_f) for (const auto *n : MemoriaCamara) {
            if ((m_h = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, n))) { m_f = static_cast<Fotogramas *>(MapViewOfFile(m_h, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(Fotogramas))); break; }
        }
        const LONG64 p = m_f ? InterlockedCompareExchange64(&m_f->pide, 0, 0) : 0;
        const bool uso = p && LONG64(GetTickCount64()) - p < 2000;
        if (!uso) soltar();
        if (std::exchange(m_uso, uso) != uso) Q_EMIT hacefalta(uso);
    }
    std::atomic<bool> m_fin = false;
    std::thread m_hilo;
    QTimer m_vigia;
    HANDLE m_h = nullptr;
    Fotogramas *m_f = nullptr;
    LONG m_cual = 0;
    bool m_uso = false;
    Descompresor m_dec{false};
    SwsContext *m_sws = nullptr;
};
}

std::unique_ptr<SonidoVirtual> SonidoVirtual::crear(const QString &c) { return std::make_unique<SonidoWin>(c); }
std::unique_ptr<CamaraVirtual> CamaraVirtual::crear(const QString &)
{
    if (qEnvironmentVariableIsEmpty("PONTELLA_CAMARA") && (!CamaraWin11::crear() || !CamaraWin11::instalada())) return nullptr;
    return std::make_unique<CamaraWin11>();
}
#include "aparatos_win_usa.moc"
