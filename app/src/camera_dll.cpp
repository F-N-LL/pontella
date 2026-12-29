// The Windows 11 virtual camera: a Media Foundation source showing what Pontella writes to shared memory.
// Loaded by the Windows camera service (session 0, low privileges), and only produces frames while an app uses it.
#include "camera_win.h"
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
#define CHECK_HR(x) if (const HRESULT hr_ = (x); FAILED(hr_)) return hr_

namespace {
constexpr int Width = CameraFrames::Width, Height = CameraFrames::Height;

// Media Foundation objects are also attribute stores: delegate everything to one of its own
template<class B> class Attributes : public B
{
public:
    HRESULT initAttributes() { return MFCreateAttributes(&m_attrs, 8); }
    STDMETHODIMP GetItem(REFGUID k, PROPVARIANT *v) override { return m_attrs->GetItem(k, v); }
    STDMETHODIMP GetItemType(REFGUID k, MF_ATTRIBUTE_TYPE *t) override { return m_attrs->GetItemType(k, t); }
    STDMETHODIMP CompareItem(REFGUID k, REFPROPVARIANT v, BOOL *r) override { return m_attrs->CompareItem(k, v, r); }
    STDMETHODIMP Compare(IMFAttributes *a, MF_ATTRIBUTES_MATCH_TYPE t, BOOL *r) override { return m_attrs->Compare(a, t, r); }
    STDMETHODIMP GetUINT32(REFGUID k, UINT32 *v) override { return m_attrs->GetUINT32(k, v); }
    STDMETHODIMP GetUINT64(REFGUID k, UINT64 *v) override { return m_attrs->GetUINT64(k, v); }
    STDMETHODIMP GetDouble(REFGUID k, double *v) override { return m_attrs->GetDouble(k, v); }
    STDMETHODIMP GetGUID(REFGUID k, GUID *v) override { return m_attrs->GetGUID(k, v); }
    STDMETHODIMP GetStringLength(REFGUID k, UINT32 *n) override { return m_attrs->GetStringLength(k, n); }
    STDMETHODIMP GetString(REFGUID k, LPWSTR s, UINT32 n, UINT32 *m) override { return m_attrs->GetString(k, s, n, m); }
    STDMETHODIMP GetAllocatedString(REFGUID k, LPWSTR *s, UINT32 *n) override { return m_attrs->GetAllocatedString(k, s, n); }
    STDMETHODIMP GetBlobSize(REFGUID k, UINT32 *n) override { return m_attrs->GetBlobSize(k, n); }
    STDMETHODIMP GetBlob(REFGUID k, UINT8 *b, UINT32 n, UINT32 *m) override { return m_attrs->GetBlob(k, b, n, m); }
    STDMETHODIMP GetAllocatedBlob(REFGUID k, UINT8 **b, UINT32 *n) override { return m_attrs->GetAllocatedBlob(k, b, n); }
    STDMETHODIMP GetUnknown(REFGUID k, REFIID i, LPVOID *v) override { return m_attrs->GetUnknown(k, i, v); }
    STDMETHODIMP SetItem(REFGUID k, REFPROPVARIANT v) override { return m_attrs->SetItem(k, v); }
    STDMETHODIMP DeleteItem(REFGUID k) override { return m_attrs->DeleteItem(k); }
    STDMETHODIMP DeleteAllItems() override { return m_attrs->DeleteAllItems(); }
    STDMETHODIMP SetUINT32(REFGUID k, UINT32 v) override { return m_attrs->SetUINT32(k, v); }
    STDMETHODIMP SetUINT64(REFGUID k, UINT64 v) override { return m_attrs->SetUINT64(k, v); }
    STDMETHODIMP SetDouble(REFGUID k, double v) override { return m_attrs->SetDouble(k, v); }
    STDMETHODIMP SetGUID(REFGUID k, REFGUID v) override { return m_attrs->SetGUID(k, v); }
    STDMETHODIMP SetString(REFGUID k, LPCWSTR s) override { return m_attrs->SetString(k, s); }
    STDMETHODIMP SetBlob(REFGUID k, const UINT8 *b, UINT32 n) override { return m_attrs->SetBlob(k, b, n); }
    STDMETHODIMP SetUnknown(REFGUID k, IUnknown *v) override { return m_attrs->SetUnknown(k, v); }
    STDMETHODIMP LockStore() override { return m_attrs->LockStore(); }
    STDMETHODIMP UnlockStore() override { return m_attrs->UnlockStore(); }
    STDMETHODIMP GetCount(UINT32 *n) override { return m_attrs->GetCount(n); }
    STDMETHODIMP GetItemByIndex(UINT32 i, GUID *k, PROPVARIANT *v) override { return m_attrs->GetItemByIndex(i, k, v); }
    STDMETHODIMP CopyAllItems(IMFAttributes *a) override { return m_attrs->CopyAllItems(a); }
protected:
    ComPtr<IMFAttributes> m_attrs;
};

// What Pontella writes and what the camera consumer sees
class SharedFrames
{
public:
    ~SharedFrames() { close(); }
    void open()
    {
        if (m_frames) return;
        SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, FALSE};
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;GA;;;SY)(A;;GA;;;LS)(A;;GA;;;OW)(A;;GRGW;;;IU)", SDDL_REVISION_1, &sa.lpSecurityDescriptor, nullptr)) return;
        for (const auto *n : CameraSharedMem) if (!m_map) m_map = CreateFileMappingW(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, 0, sizeof(CameraFrames), n);
        LocalFree(sa.lpSecurityDescriptor);
        if (m_map) m_frames = static_cast<CameraFrames *>(MapViewOfFile(m_map, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(CameraFrames)));
        if (m_frames) InterlockedExchange64(&m_frames->requested, LONG64(GetTickCount64()));
    }
    void close()
    {
        if (m_frames) { InterlockedExchange64(&m_frames->requested, 0); UnmapViewOfFile(m_frames); }
        if (m_map) CloseHandle(m_map);
        m_frames = nullptr;
        m_map = nullptr;
    }
    // Null: nothing has arrived yet, or nothing has arrived for a while
    const BYTE *latest()
    {
        if (!m_frames) return nullptr;
        const auto now = LONG64(GetTickCount64());
        InterlockedExchange64(&m_frames->requested, now);
        const LONG64 t = InterlockedCompareExchange64(&m_frames->written, 0, 0);
        const LONG idx = InterlockedCompareExchange(&m_frames->ready, 0, 0);
        return t && now - t < 3000 && idx >= 0 && idx < 3 ? m_frames->nv12[idx] : nullptr;
    }
private:
    HANDLE m_map = nullptr;
    CameraFrames *m_frames = nullptr;
};

HRESULT makeMediaType(const GUID &subtype, IMFMediaType **out)
{
    ComPtr<IMFMediaType> t;
    CHECK_HR(MFCreateMediaType(&t));
    const bool nv = subtype == MFVideoFormat_NV12;
    const UINT32 bytes = UINT32(nv ? Width * Height * 3 / 2 : Width * Height * 2);
    t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    t->SetGUID(MF_MT_SUBTYPE, subtype);
    MFSetAttributeSize(t.Get(), MF_MT_FRAME_SIZE, Width, Height);
    MFSetAttributeRatio(t.Get(), MF_MT_FRAME_RATE, 30, 1);
    MFSetAttributeRatio(t.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    t->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    t->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
    t->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES, TRUE);
    t->SetUINT32(MF_MT_DEFAULT_STRIDE, UINT32(nv ? Width : Width * 2));
    t->SetUINT32(MF_MT_SAMPLE_SIZE, bytes);
    t->SetUINT32(MF_MT_AVG_BITRATE, bytes * 8 * 30);
    t->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT601);
    t->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
    *out = t.Detach();
    return S_OK;
}

class Stream : public RuntimeClass<RuntimeClassFlags<ClassicCom>, Attributes<Implements<RuntimeClassFlags<ClassicCom>, ChainInterfaces<IMFMediaStream2, IMFMediaStream, IMFMediaEventGenerator>, IMFAttributes, IKsControl>>>
{
public:
    ~Stream() override { stop(false); }
    HRESULT init(IMFMediaSource *source)
    {
        CHECK_HR(initAttributes());
        m_source = source;
        SetGUID(MF_DEVICESTREAM_STREAM_CATEGORY, PINNAME_VIDEO_CAPTURE);
        SetUINT32(MF_DEVICESTREAM_STREAM_ID, 0);
        SetUINT32(MF_DEVICESTREAM_FRAMESERVER_SHARED, 1);
        SetUINT32(MF_DEVICESTREAM_ATTRIBUTE_FRAMESOURCE_TYPES, MFFrameSourceTypes_Color);
        CHECK_HR(MFCreateEventQueue(&m_events));
        ComPtr<IMFMediaType> a, b;
        CHECK_HR(makeMediaType(MFVideoFormat_NV12, &a));
        CHECK_HR(makeMediaType(MFVideoFormat_YUY2, &b));
        IMFMediaType *l[] = {a.Get(), b.Get()};
        CHECK_HR(MFCreateStreamDescriptor(0, 2, l, &m_desc));
        ComPtr<IMFMediaTypeHandler> h;
        CHECK_HR(m_desc->GetMediaTypeHandler(&h));
        return h->SetCurrentMediaType(a.Get());
    }
    HRESULT start(IMFMediaType *t)
    {
        stop(false);
        const std::lock_guard lock(m_mu);
        if (!m_events) return MF_E_SHUTDOWN;
        if (t) CHECK_HR(t->GetGUID(MF_MT_SUBTYPE, &m_format));
        if (m_alloc && t) { m_alloc->UninitializeSampleAllocator(); CHECK_HR(m_alloc->InitializeSampleAllocator(10, t)); }
        m_state = MF_STREAM_STATE_RUNNING;
        m_thread = std::thread([this] { run(); });
        return m_events->QueueEventParamVar(MEStreamStarted, GUID_NULL, S_OK, nullptr);
    }
    HRESULT stop(bool notify = true)
    {
        std::thread t;
        {
            const std::lock_guard lock(m_mu);
            m_state = MF_STREAM_STATE_STOPPED;
            m_tokens.clear();
            t.swap(m_thread);
        }
        m_cond.notify_all();
        if (t.joinable()) t.join();
        const std::lock_guard lock(m_mu);
        if (m_alloc) m_alloc->UninitializeSampleAllocator();
        if (!m_events) return MF_E_SHUTDOWN;
        return notify ? m_events->QueueEventParamVar(MEStreamStopped, GUID_NULL, S_OK, nullptr) : S_OK;
    }
    void shutdown()
    {
        stop(false);
        const std::lock_guard lock(m_mu);
        if (m_events) m_events->Shutdown();
        m_events.Reset();
        m_source = nullptr;
        m_alloc.Reset();
    }
    HRESULT setAllocator(IUnknown *r) { const std::lock_guard lock(m_mu); m_alloc.Reset(); return r->QueryInterface(IID_PPV_ARGS(&m_alloc)); }

    ComPtr<IMFMediaEventQueue> events() { const std::lock_guard lock(m_mu); return m_events; }
    STDMETHODIMP BeginGetEvent(IMFAsyncCallback *a, IUnknown *b) override { const auto q = events(); return q ? q->BeginGetEvent(a, b) : MF_E_SHUTDOWN; }
    STDMETHODIMP EndGetEvent(IMFAsyncResult *a, IMFMediaEvent **b) override { const auto q = events(); return q ? q->EndGetEvent(a, b) : MF_E_SHUTDOWN; }
    STDMETHODIMP GetEvent(DWORD f, IMFMediaEvent **b) override { const auto q = events(); return q ? q->GetEvent(f, b) : MF_E_SHUTDOWN; }
    STDMETHODIMP QueueEvent(MediaEventType t, REFGUID g, HRESULT h, const PROPVARIANT *v) override { const auto q = events(); return q ? q->QueueEventParamVar(t, g, h, v) : MF_E_SHUTDOWN; }
    STDMETHODIMP GetMediaSource(IMFMediaSource **s) override
    {
        if (!s) return E_POINTER;
        const std::lock_guard lock(m_mu);
        *s = m_source;
        if (!m_source) return MF_E_SHUTDOWN;
        m_source->AddRef();
        return S_OK;
    }
    STDMETHODIMP GetStreamDescriptor(IMFStreamDescriptor **d) override { return d ? m_desc.CopyTo(d) : E_POINTER; }
    STDMETHODIMP RequestSample(IUnknown *token) override
    {
        const std::lock_guard lock(m_mu);
        if (!m_events) return MF_E_SHUTDOWN;
        if (m_state != MF_STREAM_STATE_RUNNING) return MF_E_INVALIDREQUEST;
        m_tokens.emplace_back(token);
        m_cond.notify_all();
        return S_OK;
    }
    STDMETHODIMP SetStreamState(MF_STREAM_STATE e) override
    {
        if (e == state()) return S_OK;
        return e == MF_STREAM_STATE_RUNNING ? start(nullptr) : e == MF_STREAM_STATE_STOPPED ? stop() : MF_E_INVALID_STATE_TRANSITION;
    }
    STDMETHODIMP GetStreamState(MF_STREAM_STATE *e) override { if (!e) return E_POINTER; *e = state(); return S_OK; }
    STDMETHODIMP_(NTSTATUS) KsProperty(PKSPROPERTY, ULONG, LPVOID, ULONG, ULONG *) override { return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND); }
    STDMETHODIMP_(NTSTATUS) KsMethod(PKSMETHOD, ULONG, LPVOID, ULONG, ULONG *) override { return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND); }
    STDMETHODIMP_(NTSTATUS) KsEvent(PKSEVENT, ULONG, LPVOID, ULONG, ULONG *) override { return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND); }

private:
    MF_STREAM_STATE state() { const std::lock_guard lock(m_mu); return m_state; }
    void run()
    {
        SharedFrames mem;
        mem.open();
        auto nextTick = std::chrono::steady_clock::now();
        for (;;) {
            ComPtr<IUnknown> token;
            ComPtr<IMFVideoSampleAllocatorEx> alloc;
            ComPtr<IMFMediaEventQueue> evq;
            GUID fmt;
            {
                std::unique_lock lock(m_mu);
                m_cond.wait(lock, [&] { return m_state != MF_STREAM_STATE_RUNNING || !m_tokens.empty(); });
                // Thirty per second, even if requested faster
                m_cond.wait_until(lock, nextTick, [&] { return m_state != MF_STREAM_STATE_RUNNING; });
                if (m_state != MF_STREAM_STATE_RUNNING) return;
                token = m_tokens.front();
                m_tokens.pop_front();
                alloc = m_alloc;
                evq = m_events;
                fmt = m_format;
            }
            nextTick = std::max(nextTick + std::chrono::microseconds(33333), std::chrono::steady_clock::now());
            ComPtr<IMFSample> s;
            if (FAILED(makeSample(alloc.Get(), fmt, mem.latest(), &s))) { const std::lock_guard lock(m_mu); m_tokens.push_front(token); nextTick = std::chrono::steady_clock::now() + std::chrono::milliseconds(10); continue; }
            if (token) s->SetUnknown(MFSampleExtension_Token, token.Get());
            if (evq) evq->QueueEventParamUnk(MEMediaSample, GUID_NULL, S_OK, s.Get());
        }
    }
    static HRESULT makeSample(IMFVideoSampleAllocatorEx *r, const GUID &fmt, const BYTE *nv, IMFSample **out)
    {
        const bool isNv12 = fmt == MFVideoFormat_NV12;
        ComPtr<IMFSample> s;
        ComPtr<IMFMediaBuffer> b;
        if (r) { CHECK_HR(r->AllocateSample(&s)); CHECK_HR(s->GetBufferByIndex(0, &b)); }
        else {
            CHECK_HR(MFCreateSample(&s));
            CHECK_HR(MFCreate2DMediaBuffer(Width, Height, fmt.Data1, FALSE, &b));
            CHECK_HR(s->AddBuffer(b.Get()));
        }
        ComPtr<IMF2DBuffer2> d;
        CHECK_HR(b.As(&d));
        BYTE *p, *scan0;
        LONG stride;
        DWORD len;
        CHECK_HR(d->Lock2DSize(MF2DBuffer_LockFlags_Write, &p, &stride, &scan0, &len));
        for (int y = 0; y < Height; ++y) {
            BYTE *q = p + LONG_PTR(stride) * y;
            const BYTE *l = nv ? nv + y * Width : nullptr, *c = nv ? nv + Width * Height + y / 2 * Width : nullptr;
            if (isNv12) { if (l) memcpy(q, l, Width); else memset(q, 16, Width); }
            else for (int x = 0; x < Width; ++x) { q[x * 2] = l ? l[x] : 16; q[x * 2 + 1] = c ? c[x] : 128; }
            if (isNv12 && y % 2 == 0) { BYTE *u = p + LONG_PTR(stride) * (Height + y / 2); if (c) memcpy(u, c, Width); else memset(u, 128, Width); }
        }
        d->Unlock2D();
        DWORD n = 0;
        if (SUCCEEDED(d->GetContiguousLength(&n))) b->SetCurrentLength(n);
        s->SetSampleTime(MFGetSystemTime());
        s->SetSampleDuration(333333);
        *out = s.Detach();
        return S_OK;
    }

    std::mutex m_mu;
    std::condition_variable m_cond;
    std::deque<ComPtr<IUnknown>> m_tokens;
    std::thread m_thread;
    MF_STREAM_STATE m_state = MF_STREAM_STATE_STOPPED;
    GUID m_format = MFVideoFormat_NV12;
    IMFMediaSource *m_source = nullptr; // it holds a reference to us
    ComPtr<IMFMediaEventQueue> m_events;
    ComPtr<IMFStreamDescriptor> m_desc;
    ComPtr<IMFVideoSampleAllocatorEx> m_alloc;
};

class Source : public RuntimeClass<RuntimeClassFlags<ClassicCom>, Attributes<Implements<RuntimeClassFlags<ClassicCom>, ChainInterfaces<IMFMediaSourceEx, IMFMediaSource, IMFMediaEventGenerator>, IMFAttributes, IMFGetService, IKsControl, IMFSampleAllocatorControl>>>
{
public:
    ~Source() override { Shutdown(); }
    HRESULT init(IMFAttributes *a)
    {
        CHECK_HR(initAttributes());
        if (a) CHECK_HR(a->CopyAllItems(this));
        ComPtr<IMFSensorProfileCollection> l;
        ComPtr<IMFSensorProfile> p;
        CHECK_HR(MFCreateSensorProfileCollection(&l));
        CHECK_HR(MFCreateSensorProfile(KSCAMERAPROFILE_Legacy, 0, nullptr, &p));
        CHECK_HR(p->AddProfileFilter(0, L"((RES==;FRT<=30,1;SUT==))"));
        CHECK_HR(l->AddProfile(p.Get()));
        CHECK_HR(SetUnknown(MF_DEVICEMFT_SENSORPROFILE_COLLECTION, l.Get()));
        m_stream = Make<Stream>();
        if (!m_stream) return E_OUTOFMEMORY;
        CHECK_HR(m_stream->init(this));
        ComPtr<IMFStreamDescriptor> d;
        CHECK_HR(m_stream->GetStreamDescriptor(&d));
        CHECK_HR(MFCreatePresentationDescriptor(1, d.GetAddressOf(), &m_desc));
        CHECK_HR(m_desc->SelectStream(0));
        return MFCreateEventQueue(&m_events);
    }
    ComPtr<IMFMediaEventQueue> events() { const std::lock_guard lock(m_mu); return m_events; }
    STDMETHODIMP BeginGetEvent(IMFAsyncCallback *a, IUnknown *b) override { const auto q = events(); return q ? q->BeginGetEvent(a, b) : MF_E_SHUTDOWN; }
    STDMETHODIMP EndGetEvent(IMFAsyncResult *a, IMFMediaEvent **b) override { const auto q = events(); return q ? q->EndGetEvent(a, b) : MF_E_SHUTDOWN; }
    STDMETHODIMP GetEvent(DWORD f, IMFMediaEvent **b) override { const auto q = events(); return q ? q->GetEvent(f, b) : MF_E_SHUTDOWN; }
    STDMETHODIMP QueueEvent(MediaEventType t, REFGUID g, HRESULT h, const PROPVARIANT *v) override { const auto q = events(); return q ? q->QueueEventParamVar(t, g, h, v) : MF_E_SHUTDOWN; }

    STDMETHODIMP GetCharacteristics(DWORD *c) override { if (!c) return E_POINTER; *c = MFMEDIASOURCE_IS_LIVE; return events() ? S_OK : MF_E_SHUTDOWN; }
    STDMETHODIMP CreatePresentationDescriptor(IMFPresentationDescriptor **d) override { return !d ? E_POINTER : events() ? m_desc->Clone(d) : MF_E_SHUTDOWN; }
    STDMETHODIMP Start(IMFPresentationDescriptor *d, const GUID *g, const PROPVARIANT *v) override
    {
        if (!d || !v) return E_POINTER;
        if (g && *g != GUID_NULL) return MF_E_UNSUPPORTED_TIME_FORMAT;
        const auto q = events();
        if (!q) return MF_E_SHUTDOWN;
        BOOL selected = FALSE;
        ComPtr<IMFStreamDescriptor> s;
        CHECK_HR(d->GetStreamDescriptorByIndex(0, &selected, &s));
        PROPVARIANT now{};
        now.vt = VT_I8;
        now.hVal.QuadPart = MFGetSystemTime();
        if (selected) {
            ComPtr<IMFMediaTypeHandler> h;
            ComPtr<IMFMediaType> t;
            CHECK_HR(s->GetMediaTypeHandler(&h));
            CHECK_HR(h->GetCurrentMediaType(&t));
            CHECK_HR(q->QueueEventParamUnk(m_startedBefore ? MEUpdatedStream : MENewStream, GUID_NULL, S_OK, static_cast<IMFMediaStream2 *>(m_stream.Get())));
            m_startedBefore = true;
            CHECK_HR(m_stream->start(t.Get()));
        } else m_stream->stop();
        return q->QueueEventParamVar(MESourceStarted, GUID_NULL, S_OK, &now);
    }
    STDMETHODIMP Stop() override
    {
        const auto q = events();
        if (!q) return MF_E_SHUTDOWN;
        m_stream->stop();
        return q->QueueEventParamVar(MESourceStopped, GUID_NULL, S_OK, nullptr);
    }
    STDMETHODIMP Pause() override { return MF_E_INVALID_STATE_TRANSITION; }
    STDMETHODIMP Shutdown() override
    {
        ComPtr<IMFMediaEventQueue> q;
        { const std::lock_guard lock(m_mu); q.Swap(m_events); }
        if (!q) return S_OK;
        q->Shutdown();
        if (m_stream) m_stream->shutdown();
        return S_OK;
    }
    STDMETHODIMP GetSourceAttributes(IMFAttributes **a) override { return a ? QueryInterface(IID_PPV_ARGS(a)) : E_POINTER; }
    STDMETHODIMP GetStreamAttributes(DWORD n, IMFAttributes **a) override { return !a ? E_POINTER : n ? MF_E_INVALIDSTREAMNUMBER : m_stream.CopyTo(a); }
    STDMETHODIMP SetD3DManager(IUnknown *) override { return S_OK; } // frames are always in system memory
    STDMETHODIMP GetService(REFGUID, REFIID, LPVOID *p) override { if (p) *p = nullptr; return MF_E_UNSUPPORTED_SERVICE; }
    STDMETHODIMP SetDefaultAllocator(DWORD n, IUnknown *r) override { return !r ? E_POINTER : n ? MF_E_INVALIDSTREAMNUMBER : m_stream->setAllocator(r); }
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
    bool m_startedBefore = false;
    ComPtr<IMFMediaEventQueue> m_events;
    ComPtr<IMFPresentationDescriptor> m_desc;
    ComPtr<Stream> m_stream;
};

class Activator : public RuntimeClass<RuntimeClassFlags<ClassicCom>, Attributes<Implements<RuntimeClassFlags<ClassicCom>, ChainInterfaces<IMFActivate, IMFAttributes>>>>
{
public:
    HRESULT RuntimeClassInitialize()
    {
        CHECK_HR(initAttributes());
        CHECK_HR(SetUINT32(MF_VIRTUALCAMERA_PROVIDE_ASSOCIATED_CAMERA_SOURCES, 1));
        return SetGUID(MFT_TRANSFORM_CLSID_Attribute, CameraClsid);
    }
    STDMETHODIMP ActivateObject(REFIID i, void **p) override
    {
        if (!p) return E_POINTER;
        *p = nullptr;
        if (!m_source || !m_source->events()) { // Windows shuts it down and requests it again
            auto f = Make<Source>();
            if (!f) return E_OUTOFMEMORY;
            CHECK_HR(f->init(this));
            m_source = f;
        }
        return m_source.CopyTo(i, p);
    }
    STDMETHODIMP ShutdownObject() override { if (m_source) m_source->Shutdown(); m_source.Reset(); return S_OK; }
    STDMETHODIMP DetachObject() override { m_source.Reset(); return S_OK; }
private:
    ComPtr<Source> m_source;
};

class Factory : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IClassFactory>
{
public:
    STDMETHODIMP CreateInstance(IUnknown *outer, REFIID i, void **p) override
    {
        if (!p) return E_POINTER;
        *p = nullptr;
        if (outer) return CLASS_E_NOAGGREGATION;
        ComPtr<Activator> a;
        CHECK_HR(MakeAndInitialize<Activator>(&a));
        return a.CopyTo(i, p);
    }
    STDMETHODIMP LockServer(BOOL) override { return S_OK; }
};
}

STDAPI DllGetClassObject(REFCLSID c, REFIID i, LPVOID *p)
{
    if (!p) return E_POINTER;
    *p = nullptr;
    if (c != CameraClsid) return CLASS_E_CLASSNOTAVAILABLE;
    const auto f = Make<Factory>();
    return f ? f.CopyTo(i, p) : E_OUTOFMEMORY;
}
STDAPI DllCanUnloadNow() { return Module<InProc>::GetModule().GetObjectCount() ? S_FALSE : S_OK; }
