// La cámara virtual de Windows 11: una fuente de Media Foundation que enseña lo que Pontella deja en memoria compartida.
// La carga el servicio de cámaras de Windows (sesión 0, con pocos permisos), y solo da imágenes mientras un programa la usa.
#include "camara_win.h"
#include <initguid.h>
#include <ks.h>
#include <ksmedia.h>
#include <ksproxy.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfvirtualcamera.h>
#include <sddl.h>
#include <wrl/client.h>
#include <wrl/implements.h>
#include <wrl/module.h>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
using namespace Microsoft::WRL;
#define VA(x) if (const HRESULT hr_ = (x); FAILED(hr_)) return hr_

namespace {
constexpr int An = Fotogramas::An, Al = Fotogramas::Al;

// Los objetos de Media Foundation son también listas de atributos: todo se le pasa a una de las suyas
template<class B> class Atributos : public B
{
public:
    HRESULT nacer() { return MFCreateAttributes(&m_a, 8); }
    STDMETHODIMP GetItem(REFGUID k, PROPVARIANT *v) override { return m_a->GetItem(k, v); }
    STDMETHODIMP GetItemType(REFGUID k, MF_ATTRIBUTE_TYPE *t) override { return m_a->GetItemType(k, t); }
    STDMETHODIMP CompareItem(REFGUID k, REFPROPVARIANT v, BOOL *r) override { return m_a->CompareItem(k, v, r); }
    STDMETHODIMP Compare(IMFAttributes *a, MF_ATTRIBUTES_MATCH_TYPE t, BOOL *r) override { return m_a->Compare(a, t, r); }
    STDMETHODIMP GetUINT32(REFGUID k, UINT32 *v) override { return m_a->GetUINT32(k, v); }
    STDMETHODIMP GetUINT64(REFGUID k, UINT64 *v) override { return m_a->GetUINT64(k, v); }
    STDMETHODIMP GetDouble(REFGUID k, double *v) override { return m_a->GetDouble(k, v); }
    STDMETHODIMP GetGUID(REFGUID k, GUID *v) override { return m_a->GetGUID(k, v); }
    STDMETHODIMP GetStringLength(REFGUID k, UINT32 *n) override { return m_a->GetStringLength(k, n); }
    STDMETHODIMP GetString(REFGUID k, LPWSTR s, UINT32 n, UINT32 *m) override { return m_a->GetString(k, s, n, m); }
    STDMETHODIMP GetAllocatedString(REFGUID k, LPWSTR *s, UINT32 *n) override { return m_a->GetAllocatedString(k, s, n); }
    STDMETHODIMP GetBlobSize(REFGUID k, UINT32 *n) override { return m_a->GetBlobSize(k, n); }
    STDMETHODIMP GetBlob(REFGUID k, UINT8 *b, UINT32 n, UINT32 *m) override { return m_a->GetBlob(k, b, n, m); }
    STDMETHODIMP GetAllocatedBlob(REFGUID k, UINT8 **b, UINT32 *n) override { return m_a->GetAllocatedBlob(k, b, n); }
    STDMETHODIMP GetUnknown(REFGUID k, REFIID i, LPVOID *v) override { return m_a->GetUnknown(k, i, v); }
    STDMETHODIMP SetItem(REFGUID k, REFPROPVARIANT v) override { return m_a->SetItem(k, v); }
    STDMETHODIMP DeleteItem(REFGUID k) override { return m_a->DeleteItem(k); }
    STDMETHODIMP DeleteAllItems() override { return m_a->DeleteAllItems(); }
    STDMETHODIMP SetUINT32(REFGUID k, UINT32 v) override { return m_a->SetUINT32(k, v); }
    STDMETHODIMP SetUINT64(REFGUID k, UINT64 v) override { return m_a->SetUINT64(k, v); }
    STDMETHODIMP SetDouble(REFGUID k, double v) override { return m_a->SetDouble(k, v); }
    STDMETHODIMP SetGUID(REFGUID k, REFGUID v) override { return m_a->SetGUID(k, v); }
    STDMETHODIMP SetString(REFGUID k, LPCWSTR s) override { return m_a->SetString(k, s); }
    STDMETHODIMP SetBlob(REFGUID k, const UINT8 *b, UINT32 n) override { return m_a->SetBlob(k, b, n); }
    STDMETHODIMP SetUnknown(REFGUID k, IUnknown *v) override { return m_a->SetUnknown(k, v); }
    STDMETHODIMP LockStore() override { return m_a->LockStore(); }
    STDMETHODIMP UnlockStore() override { return m_a->UnlockStore(); }
    STDMETHODIMP GetCount(UINT32 *n) override { return m_a->GetCount(n); }
    STDMETHODIMP GetItemByIndex(UINT32 i, GUID *k, PROPVARIANT *v) override { return m_a->GetItemByIndex(i, k, v); }
    STDMETHODIMP CopyAllItems(IMFAttributes *a) override { return m_a->CopyAllItems(a); }
protected:
    ComPtr<IMFAttributes> m_a;
};

// Lo que Pontella deja y lo que ve quien usa la cámara
class Memoria
{
public:
    ~Memoria() { cerrar(); }
    void abrir()
    {
        if (m_f) return;
        SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, FALSE};
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;GA;;;SY)(A;;GA;;;LS)(A;;GA;;;OW)(A;;GRGW;;;IU)", SDDL_REVISION_1, &sa.lpSecurityDescriptor, nullptr)) return;
        for (const auto *n : MemoriaCamara) if (!m_h) m_h = CreateFileMappingW(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, 0, sizeof(Fotogramas), n);
        LocalFree(sa.lpSecurityDescriptor);
        if (m_h) m_f = static_cast<Fotogramas *>(MapViewOfFile(m_h, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(Fotogramas)));
        if (m_f) InterlockedExchange64(&m_f->pide, LONG64(GetTickCount64()));
    }
    void cerrar()
    {
        if (m_f) { InterlockedExchange64(&m_f->pide, 0); UnmapViewOfFile(m_f); }
        if (m_h) CloseHandle(m_h);
        m_f = nullptr;
        m_h = nullptr;
    }
    // Nulo: aún no ha llegado nada, o hace rato que no llega
    const BYTE *ultima()
    {
        if (!m_f) return nullptr;
        const auto ya = LONG64(GetTickCount64());
        InterlockedExchange64(&m_f->pide, ya);
        const LONG64 l = InterlockedCompareExchange64(&m_f->llega, 0, 0);
        const LONG c = InterlockedCompareExchange(&m_f->cual, 0, 0);
        return l && ya - l < 3000 && c >= 0 && c < 3 ? m_f->nv12[c] : nullptr;
    }
private:
    HANDLE m_h = nullptr;
    Fotogramas *m_f = nullptr;
};

HRESULT tipo(const GUID &que, IMFMediaType **sale)
{
    ComPtr<IMFMediaType> t;
    VA(MFCreateMediaType(&t));
    const bool nv = que == MFVideoFormat_NV12;
    const UINT32 bytes = UINT32(nv ? An * Al * 3 / 2 : An * Al * 2);
    t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    t->SetGUID(MF_MT_SUBTYPE, que);
    MFSetAttributeSize(t.Get(), MF_MT_FRAME_SIZE, An, Al);
    MFSetAttributeRatio(t.Get(), MF_MT_FRAME_RATE, 30, 1);
    MFSetAttributeRatio(t.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    t->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    t->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
    t->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES, TRUE);
    t->SetUINT32(MF_MT_DEFAULT_STRIDE, UINT32(nv ? An : An * 2));
    t->SetUINT32(MF_MT_SAMPLE_SIZE, bytes);
    t->SetUINT32(MF_MT_AVG_BITRATE, bytes * 8 * 30);
    t->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT601);
    t->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
    *sale = t.Detach();
    return S_OK;
}

class Flujo : public RuntimeClass<RuntimeClassFlags<ClassicCom>, Atributos<Implements<RuntimeClassFlags<ClassicCom>, ChainInterfaces<IMFMediaStream2, IMFMediaStream, IMFMediaEventGenerator>, IMFAttributes, IKsControl>>>
{
public:
    ~Flujo() override { parar(false); }
    HRESULT nacer(IMFMediaSource *fuente)
    {
        VA(Atributos::nacer());
        m_fuente = fuente;
        SetGUID(MF_DEVICESTREAM_STREAM_CATEGORY, PINNAME_VIDEO_CAPTURE);
        SetUINT32(MF_DEVICESTREAM_STREAM_ID, 0);
        SetUINT32(MF_DEVICESTREAM_FRAMESERVER_SHARED, 1);
        SetUINT32(MF_DEVICESTREAM_ATTRIBUTE_FRAMESOURCE_TYPES, MFFrameSourceTypes_Color);
        VA(MFCreateEventQueue(&m_cola));
        ComPtr<IMFMediaType> a, b;
        VA(tipo(MFVideoFormat_NV12, &a));
        VA(tipo(MFVideoFormat_YUY2, &b));
        IMFMediaType *l[] = {a.Get(), b.Get()};
        VA(MFCreateStreamDescriptor(0, 2, l, &m_que));
        ComPtr<IMFMediaTypeHandler> h;
        VA(m_que->GetMediaTypeHandler(&h));
        return h->SetCurrentMediaType(a.Get());
    }
    HRESULT empezar(IMFMediaType *t)
    {
        parar(false);
        const std::lock_guard c(m_mu);
        if (!m_cola) return MF_E_SHUTDOWN;
        if (t) VA(t->GetGUID(MF_MT_SUBTYPE, &m_formato));
        if (m_reparte && t) { m_reparte->UninitializeSampleAllocator(); VA(m_reparte->InitializeSampleAllocator(10, t)); }
        m_estado = MF_STREAM_STATE_RUNNING;
        m_hilo = std::thread([this] { trabajar(); });
        return m_cola->QueueEventParamVar(MEStreamStarted, GUID_NULL, S_OK, nullptr);
    }
    HRESULT parar(bool avisa = true)
    {
        std::thread h;
        {
            const std::lock_guard c(m_mu);
            m_estado = MF_STREAM_STATE_STOPPED;
            m_piden.clear();
            h.swap(m_hilo);
        }
        m_hay.notify_all();
        if (h.joinable()) h.join();
        const std::lock_guard c(m_mu);
        if (m_reparte) m_reparte->UninitializeSampleAllocator();
        if (!m_cola) return MF_E_SHUTDOWN;
        return avisa ? m_cola->QueueEventParamVar(MEStreamStopped, GUID_NULL, S_OK, nullptr) : S_OK;
    }
    void apagar()
    {
        parar(false);
        const std::lock_guard c(m_mu);
        if (m_cola) m_cola->Shutdown();
        m_cola.Reset();
        m_fuente = nullptr;
        m_reparte.Reset();
    }
    HRESULT repartidor(IUnknown *r) { const std::lock_guard c(m_mu); m_reparte.Reset(); return r->QueryInterface(IID_PPV_ARGS(&m_reparte)); }

    ComPtr<IMFMediaEventQueue> cola() { const std::lock_guard c(m_mu); return m_cola; }
    STDMETHODIMP BeginGetEvent(IMFAsyncCallback *a, IUnknown *b) override { const auto q = cola(); return q ? q->BeginGetEvent(a, b) : MF_E_SHUTDOWN; }
    STDMETHODIMP EndGetEvent(IMFAsyncResult *a, IMFMediaEvent **b) override { const auto q = cola(); return q ? q->EndGetEvent(a, b) : MF_E_SHUTDOWN; }
    STDMETHODIMP GetEvent(DWORD f, IMFMediaEvent **b) override { const auto q = cola(); return q ? q->GetEvent(f, b) : MF_E_SHUTDOWN; }
    STDMETHODIMP QueueEvent(MediaEventType t, REFGUID g, HRESULT h, const PROPVARIANT *v) override { const auto q = cola(); return q ? q->QueueEventParamVar(t, g, h, v) : MF_E_SHUTDOWN; }
    STDMETHODIMP GetMediaSource(IMFMediaSource **s) override
    {
        if (!s) return E_POINTER;
        const std::lock_guard c(m_mu);
        *s = m_fuente;
        if (!m_fuente) return MF_E_SHUTDOWN;
        m_fuente->AddRef();
        return S_OK;
    }
    STDMETHODIMP GetStreamDescriptor(IMFStreamDescriptor **d) override { return d ? m_que.CopyTo(d) : E_POINTER; }
    STDMETHODIMP RequestSample(IUnknown *ficha) override
    {
        const std::lock_guard c(m_mu);
        if (!m_cola) return MF_E_SHUTDOWN;
        if (m_estado != MF_STREAM_STATE_RUNNING) return MF_E_INVALIDREQUEST;
        m_piden.emplace_back(ficha);
        m_hay.notify_all();
        return S_OK;
    }
    STDMETHODIMP SetStreamState(MF_STREAM_STATE e) override
    {
        if (e == estado()) return S_OK;
        return e == MF_STREAM_STATE_RUNNING ? empezar(nullptr) : e == MF_STREAM_STATE_STOPPED ? parar() : MF_E_INVALID_STATE_TRANSITION;
    }
    STDMETHODIMP GetStreamState(MF_STREAM_STATE *e) override { if (!e) return E_POINTER; *e = estado(); return S_OK; }
    STDMETHODIMP_(NTSTATUS) KsProperty(PKSPROPERTY, ULONG, LPVOID, ULONG, ULONG *) override { return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND); }
    STDMETHODIMP_(NTSTATUS) KsMethod(PKSMETHOD, ULONG, LPVOID, ULONG, ULONG *) override { return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND); }
    STDMETHODIMP_(NTSTATUS) KsEvent(PKSEVENT, ULONG, LPVOID, ULONG, ULONG *) override { return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND); }

private:
    MF_STREAM_STATE estado() { const std::lock_guard c(m_mu); return m_estado; }
    void trabajar()
    {
        Memoria mem;
        mem.abrir();
        auto toca = std::chrono::steady_clock::now();
        for (;;) {
            ComPtr<IUnknown> ficha;
            ComPtr<IMFVideoSampleAllocatorEx> reparte;
            ComPtr<IMFMediaEventQueue> cola;
            GUID f;
            {
                std::unique_lock c(m_mu);
                m_hay.wait(c, [&] { return m_estado != MF_STREAM_STATE_RUNNING || !m_piden.empty(); });
                // Treinta por segundo, aunque pidan más deprisa
                m_hay.wait_until(c, toca, [&] { return m_estado != MF_STREAM_STATE_RUNNING; });
                if (m_estado != MF_STREAM_STATE_RUNNING) return;
                ficha = m_piden.front();
                m_piden.pop_front();
                reparte = m_reparte;
                cola = m_cola;
                f = m_formato;
            }
            toca = std::max(toca + std::chrono::microseconds(33333), std::chrono::steady_clock::now());
            ComPtr<IMFSample> s;
            if (FAILED(nueva(reparte.Get(), f, mem.ultima(), &s))) { const std::lock_guard c(m_mu); m_piden.push_front(ficha); toca = std::chrono::steady_clock::now() + std::chrono::milliseconds(10); continue; }
            if (ficha) s->SetUnknown(MFSampleExtension_Token, ficha.Get());
            if (cola) cola->QueueEventParamUnk(MEMediaSample, GUID_NULL, S_OK, s.Get());
        }
    }
    static HRESULT nueva(IMFVideoSampleAllocatorEx *r, const GUID &f, const BYTE *nv, IMFSample **sale)
    {
        const bool es = f == MFVideoFormat_NV12;
        ComPtr<IMFSample> s;
        ComPtr<IMFMediaBuffer> b;
        if (r) { VA(r->AllocateSample(&s)); VA(s->GetBufferByIndex(0, &b)); }
        else {
            VA(MFCreateSample(&s));
            VA(MFCreate2DMediaBuffer(An, Al, f.Data1, FALSE, &b));
            VA(s->AddBuffer(b.Get()));
        }
        ComPtr<IMF2DBuffer2> d;
        VA(b.As(&d));
        BYTE *p, *ini;
        LONG paso;
        DWORD largo;
        VA(d->Lock2DSize(MF2DBuffer_LockFlags_Write, &p, &paso, &ini, &largo));
        for (int y = 0; y < Al; ++y) {
            BYTE *q = p + LONG_PTR(paso) * y;
            const BYTE *l = nv ? nv + y * An : nullptr, *c = nv ? nv + An * Al + y / 2 * An : nullptr;
            if (es) { if (l) memcpy(q, l, An); else memset(q, 16, An); }
            else for (int x = 0; x < An; ++x) { q[x * 2] = l ? l[x] : 16; q[x * 2 + 1] = c ? c[x] : 128; }
            if (es && y % 2 == 0) { BYTE *u = p + LONG_PTR(paso) * (Al + y / 2); if (c) memcpy(u, c, An); else memset(u, 128, An); }
        }
        d->Unlock2D();
        DWORD n = 0;
        if (SUCCEEDED(d->GetContiguousLength(&n))) b->SetCurrentLength(n);
        s->SetSampleTime(MFGetSystemTime());
        s->SetSampleDuration(333333);
        *sale = s.Detach();
        return S_OK;
    }

    std::mutex m_mu;
    std::condition_variable m_hay;
    std::deque<ComPtr<IUnknown>> m_piden;
    std::thread m_hilo;
    MF_STREAM_STATE m_estado = MF_STREAM_STATE_STOPPED;
    GUID m_formato = MFVideoFormat_NV12;
    IMFMediaSource *m_fuente = nullptr; // ella nos tiene a nosotros
    ComPtr<IMFMediaEventQueue> m_cola;
    ComPtr<IMFStreamDescriptor> m_que;
    ComPtr<IMFVideoSampleAllocatorEx> m_reparte;
};

class Fuente : public RuntimeClass<RuntimeClassFlags<ClassicCom>, Atributos<Implements<RuntimeClassFlags<ClassicCom>, ChainInterfaces<IMFMediaSourceEx, IMFMediaSource, IMFMediaEventGenerator>, IMFAttributes, IMFGetService, IKsControl, IMFSampleAllocatorControl>>>
{
public:
    ~Fuente() override { Shutdown(); }
    HRESULT nacer(IMFAttributes *a)
    {
        VA(Atributos::nacer());
        if (a) VA(a->CopyAllItems(this));
        ComPtr<IMFSensorProfileCollection> l;
        ComPtr<IMFSensorProfile> p;
        VA(MFCreateSensorProfileCollection(&l));
        VA(MFCreateSensorProfile(KSCAMERAPROFILE_Legacy, 0, nullptr, &p));
        VA(p->AddProfileFilter(0, L"((RES==;FRT<=30,1;SUT==))"));
        VA(l->AddProfile(p.Get()));
        VA(SetUnknown(MF_DEVICEMFT_SENSORPROFILE_COLLECTION, l.Get()));
        m_flujo = Make<Flujo>();
        if (!m_flujo) return E_OUTOFMEMORY;
        VA(m_flujo->nacer(this));
        ComPtr<IMFStreamDescriptor> d;
        VA(m_flujo->GetStreamDescriptor(&d));
        VA(MFCreatePresentationDescriptor(1, d.GetAddressOf(), &m_que));
        VA(m_que->SelectStream(0));
        return MFCreateEventQueue(&m_cola);
    }
    ComPtr<IMFMediaEventQueue> cola() { const std::lock_guard c(m_mu); return m_cola; }
    STDMETHODIMP BeginGetEvent(IMFAsyncCallback *a, IUnknown *b) override { const auto q = cola(); return q ? q->BeginGetEvent(a, b) : MF_E_SHUTDOWN; }
    STDMETHODIMP EndGetEvent(IMFAsyncResult *a, IMFMediaEvent **b) override { const auto q = cola(); return q ? q->EndGetEvent(a, b) : MF_E_SHUTDOWN; }
    STDMETHODIMP GetEvent(DWORD f, IMFMediaEvent **b) override { const auto q = cola(); return q ? q->GetEvent(f, b) : MF_E_SHUTDOWN; }
    STDMETHODIMP QueueEvent(MediaEventType t, REFGUID g, HRESULT h, const PROPVARIANT *v) override { const auto q = cola(); return q ? q->QueueEventParamVar(t, g, h, v) : MF_E_SHUTDOWN; }

    STDMETHODIMP GetCharacteristics(DWORD *c) override { if (!c) return E_POINTER; *c = MFMEDIASOURCE_IS_LIVE; return cola() ? S_OK : MF_E_SHUTDOWN; }
    STDMETHODIMP CreatePresentationDescriptor(IMFPresentationDescriptor **d) override { return !d ? E_POINTER : cola() ? m_que->Clone(d) : MF_E_SHUTDOWN; }
    STDMETHODIMP Start(IMFPresentationDescriptor *d, const GUID *g, const PROPVARIANT *v) override
    {
        if (!d || !v) return E_POINTER;
        if (g && *g != GUID_NULL) return MF_E_UNSUPPORTED_TIME_FORMAT;
        const auto q = cola();
        if (!q) return MF_E_SHUTDOWN;
        BOOL si = FALSE;
        ComPtr<IMFStreamDescriptor> s;
        VA(d->GetStreamDescriptorByIndex(0, &si, &s));
        PROPVARIANT ya{};
        ya.vt = VT_I8;
        ya.hVal.QuadPart = MFGetSystemTime();
        if (si) {
            ComPtr<IMFMediaTypeHandler> h;
            ComPtr<IMFMediaType> t;
            VA(s->GetMediaTypeHandler(&h));
            VA(h->GetCurrentMediaType(&t));
            VA(q->QueueEventParamUnk(m_vista ? MEUpdatedStream : MENewStream, GUID_NULL, S_OK, static_cast<IMFMediaStream2 *>(m_flujo.Get())));
            m_vista = true;
            VA(m_flujo->empezar(t.Get()));
        } else m_flujo->parar();
        return q->QueueEventParamVar(MESourceStarted, GUID_NULL, S_OK, &ya);
    }
    STDMETHODIMP Stop() override
    {
        const auto q = cola();
        if (!q) return MF_E_SHUTDOWN;
        m_flujo->parar();
        return q->QueueEventParamVar(MESourceStopped, GUID_NULL, S_OK, nullptr);
    }
    STDMETHODIMP Pause() override { return MF_E_INVALID_STATE_TRANSITION; }
    STDMETHODIMP Shutdown() override
    {
        ComPtr<IMFMediaEventQueue> q;
        { const std::lock_guard c(m_mu); q.Swap(m_cola); }
        if (!q) return S_OK;
        q->Shutdown();
        if (m_flujo) m_flujo->apagar();
        return S_OK;
    }
    STDMETHODIMP GetSourceAttributes(IMFAttributes **a) override { return a ? QueryInterface(IID_PPV_ARGS(a)) : E_POINTER; }
    STDMETHODIMP GetStreamAttributes(DWORD n, IMFAttributes **a) override { return !a ? E_POINTER : n ? MF_E_INVALIDSTREAMNUMBER : m_flujo.CopyTo(a); }
    STDMETHODIMP SetD3DManager(IUnknown *) override { return S_OK; } // las imágenes van siempre en memoria
    STDMETHODIMP GetService(REFGUID, REFIID, LPVOID *p) override { if (p) *p = nullptr; return MF_E_UNSUPPORTED_SERVICE; }
    STDMETHODIMP SetDefaultAllocator(DWORD n, IUnknown *r) override { return !r ? E_POINTER : n ? MF_E_INVALIDSTREAMNUMBER : m_flujo->repartidor(r); }
    STDMETHODIMP GetAllocatorUsage(DWORD n, DWORD *e, MFSampleAllocatorUsage *u) override
    {
        if (!e || !u) return E_POINTER;
        if (n) return MF_E_INVALIDSTREAMNUMBER;
        *e = 0;
        *u = MFSampleAllocatorUsage_UsesProvidedAllocator;
        return S_OK;
    }
    STDMETHODIMP_(NTSTATUS) KsProperty(PKSPROPERTY, ULONG, LPVOID, ULONG, ULONG *) override { return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND); }
    STDMETHODIMP_(NTSTATUS) KsMethod(PKSMETHOD, ULONG, LPVOID, ULONG, ULONG *) override { return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND); }
    STDMETHODIMP_(NTSTATUS) KsEvent(PKSEVENT, ULONG, LPVOID, ULONG, ULONG *) override { return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND); }

private:
    std::mutex m_mu;
    bool m_vista = false;
    ComPtr<IMFMediaEventQueue> m_cola;
    ComPtr<IMFPresentationDescriptor> m_que;
    ComPtr<Flujo> m_flujo;
};

class Activador : public RuntimeClass<RuntimeClassFlags<ClassicCom>, Atributos<Implements<RuntimeClassFlags<ClassicCom>, ChainInterfaces<IMFActivate, IMFAttributes>>>>
{
public:
    HRESULT RuntimeClassInitialize()
    {
        VA(nacer());
        VA(SetUINT32(MF_VIRTUALCAMERA_PROVIDE_ASSOCIATED_CAMERA_SOURCES, 1));
        return SetGUID(MFT_TRANSFORM_CLSID_Attribute, ClsidCamara);
    }
    STDMETHODIMP ActivateObject(REFIID i, void **p) override
    {
        if (!p) return E_POINTER;
        *p = nullptr;
        if (!m_f || !m_f->cola()) { // Windows la apaga y la vuelve a pedir
            auto f = Make<Fuente>();
            if (!f) return E_OUTOFMEMORY;
            VA(f->nacer(this));
            m_f = f;
        }
        return m_f.CopyTo(i, p);
    }
    STDMETHODIMP ShutdownObject() override { if (m_f) m_f->Shutdown(); m_f.Reset(); return S_OK; }
    STDMETHODIMP DetachObject() override { m_f.Reset(); return S_OK; }
private:
    ComPtr<Fuente> m_f;
};

class Fabrica : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IClassFactory>
{
public:
    STDMETHODIMP CreateInstance(IUnknown *fuera, REFIID i, void **p) override
    {
        if (!p) return E_POINTER;
        *p = nullptr;
        if (fuera) return CLASS_E_NOAGGREGATION;
        ComPtr<Activador> a;
        VA(MakeAndInitialize<Activador>(&a));
        return a.CopyTo(i, p);
    }
    STDMETHODIMP LockServer(BOOL) override { return S_OK; }
};
}

STDAPI DllGetClassObject(REFCLSID c, REFIID i, LPVOID *p)
{
    if (!p) return E_POINTER;
    *p = nullptr;
    if (c != ClsidCamara) return CLASS_E_CLASSNOTAVAILABLE;
    const auto f = Make<Fabrica>();
    return f ? f.CopyTo(i, p) : E_OUTOFMEMORY;
}
STDAPI DllCanUnloadNow() { return Module<InProc>::GetModule().GetObjectCount() ? S_FALSE : S_OK; }
