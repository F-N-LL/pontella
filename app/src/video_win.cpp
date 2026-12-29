#include "video_win.h"
#include "aparatos.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d11.h>
#include <dxgi1_2.h>
#include <windows.h>
#include <wrl/client.h>
using Microsoft::WRL::ComPtr;

namespace {
// Windows delivers the cursor separately from the image
struct Flecha {
    DXGI_OUTDUPL_POINTER_SHAPE_INFO f{};
    std::vector<uint8_t> d;
    POINT sitio{};
    bool visible = false;
    int alto() const { return int(f.Type == DXGI_OUTDUPL_POINTER_SHAPE_TYPE_MONOCHROME ? f.Height / 2 : f.Height); }
    void pintar(uint8_t *p, int paso, QSize t) const
    {
        for (int y = 0; y < alto(); ++y) for (int x = 0; x < int(f.Width); ++x) {
            const int px = sitio.x + x, py = sitio.y + y;
            if (px < 0 || py < 0 || px >= t.width() || py >= t.height()) continue;
            uint8_t *q = p + py * paso + px * 4;
            if (f.Type == DXGI_OUTDUPL_POINTER_SHAPE_TYPE_MONOCHROME) { // one bit preserves or clears underneath, the other inverts it
                const int b = 0x80 >> (x % 8);
                const bool deja = d[size_t(y) * f.Pitch + size_t(x / 8)] & b, gira = d[size_t(y + alto()) * f.Pitch + size_t(x / 8)] & b;
                for (int i = 0; i < 3; ++i) q[i] = uint8_t((deja ? q[i] : 0) ^ (gira ? 255 : 0));
                continue;
            }
            const uint8_t *s = d.data() + size_t(y) * f.Pitch + size_t(x) * 4;
            if (f.Type == DXGI_OUTDUPL_POINTER_SHAPE_TYPE_MASKED_COLOR) for (int i = 0; i < 3; ++i) q[i] = s[3] ? uint8_t(q[i] ^ s[i]) : s[i];
            else for (int i = 0; i < 3; ++i) q[i] = uint8_t((s[i] * s[3] + q[i] * (255 - s[3])) / 255);
        }
    }
};

// Capture of one monitor. Windows drops it often (resolution change, UAC prompt): reopen it
struct Copia {
    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<IDXGIOutputDuplication> dup;
    ComPtr<ID3D11Texture2D> mem; // latest frame, without cursor
    QSize t;                     // as seen on the desktop
    DXGI_MODE_ROTATION giro = DXGI_MODE_ROTATION_IDENTITY;
    // On a rotated monitor, Windows gives the unrotated image
    void enderezar(const uint8_t *p, size_t paso, std::vector<uint8_t> *a) const
    {
        const size_t w = size_t(t.width()), h = size_t(t.height());
        a->resize(w * h * 4);
        auto *q = reinterpret_cast<uint32_t *>(a->data());
        const auto de = [&](size_t x, size_t y) { return reinterpret_cast<const uint32_t *>(p + y * paso)[x]; };
        for (size_t y = 0; y < h; ++y) for (size_t x = 0; x < w; ++x)
            *q++ = giro == DXGI_MODE_ROTATION_ROTATE90 ? de(y, w - 1 - x) : giro == DXGI_MODE_ROTATION_ROTATE180 ? de(w - 1 - x, h - 1 - y) : de(h - 1 - y, x);
    }
    bool abrir(const QString &nombre, QSize tam)
    {
        ComPtr<IDXGIFactory1> fab;
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&fab)))) return false;
        ComPtr<IDXGIAdapter1> a;
        for (UINT i = 0; fab->EnumAdapters1(i, a.ReleaseAndGetAddressOf()) == S_OK; ++i) {
            ComPtr<IDXGIOutput> o;
            for (UINT j = 0; a->EnumOutputs(j, o.ReleaseAndGetAddressOf()) == S_OK; ++j) {
                DXGI_OUTPUT_DESC od;
                ComPtr<IDXGIOutput1> o1;
                if (FAILED(o->GetDesc(&od)) || QString::fromWCharArray(od.DeviceName) != nombre || FAILED(o.As(&o1))) continue;
                if (FAILED(D3D11CreateDevice(a.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx)) || FAILED(o1->DuplicateOutput(dev.Get(), &dup))) return false;
                DXGI_OUTDUPL_DESC d;
                dup->GetDesc(&d);
                t = QSize(int(d.ModeDesc.Width), int(d.ModeDesc.Height));
                giro = std::max(d.Rotation, DXGI_MODE_ROTATION_IDENTITY);
                if (!tam.isEmpty() && (t != tam || giro != DXGI_MODE_ROTATION_IDENTITY)) return false; // doesn't have its size yet
                const bool tumbada = giro == DXGI_MODE_ROTATION_ROTATE90 || giro == DXGI_MODE_ROTATION_ROTATE270;
                D3D11_TEXTURE2D_DESC x{};
                x.Width = UINT(tumbada ? t.height() : t.width());
                x.Height = UINT(tumbada ? t.width() : t.height());
                x.MipLevels = x.ArraySize = x.SampleDesc.Count = 1;
                x.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
                x.Usage = D3D11_USAGE_STAGING;
                x.CPUAccessFlags = D3D11_CPU_ACCESS_READ | D3D11_CPU_ACCESS_WRITE;
                return SUCCEEDED(dev->CreateTexture2D(&x, nullptr, &mem));
            }
        }
        return false;
    }
};
}

VideoWin::VideoWin(const QString &monitor, QSize tam) : m_monitor(monitor), m_tam(tam) { m_hilo = std::thread([this] { trabajar(); }); }
VideoWin::~VideoWin()
{
    m_fin = true;
    m_hilo.join();
}

void VideoWin::trabajar()
{
    std::unique_ptr<Compresor> x;
    std::unique_ptr<Copia> c;
    Flecha flecha;
    bool hay = false, falta = false; // have a frame; have unsent changes
    int vacias = 0;
    std::vector<uint8_t> debajo, derecha;
    QSize tam; // x's
    while (!m_fin) {
        if (!m_ver) { c.reset(); hay = false; Sleep(20); continue; }
        if (!c) {
            c = std::make_unique<Copia>();
            hay = false;
            if (!c->abrir(m_monitor, m_tam)) { c.reset(); Sleep(200); continue; }
            m_completa = true;
            if (c->t != tam) { x.reset(); tam = c->t; }
        }
        DXGI_OUTDUPL_FRAME_INFO i{};
        ComPtr<IDXGIResource> r;
        const HRESULT q = c->dup->AcquireNextFrame(falta && !m_pausa ? 0 : 30, &i, &r);
        if (q != S_OK && q != DXGI_ERROR_WAIT_TIMEOUT) { c.reset(); continue; }
        if (q == S_OK) {
            ComPtr<ID3D11Texture2D> t;
            if (i.LastPresentTime.QuadPart && SUCCEEDED(r.As(&t))) { c->ctx->CopyResource(c->mem.Get(), t.Get()); hay = falta = true; }
            if (i.LastMouseUpdateTime.QuadPart) {
                falta = falta || flecha.visible || i.PointerPosition.Visible;
                flecha.visible = i.PointerPosition.Visible;
                if (flecha.visible) flecha.sitio = i.PointerPosition.Position;
            }
            if (i.PointerShapeBufferSize) {
                UINT n;
                flecha.d.resize(i.PointerShapeBufferSize);
                if (FAILED(c->dup->GetFramePointerShape(i.PointerShapeBufferSize, flecha.d.data(), &n, &flecha.f))) flecha.visible = false;
                falta = true;
            }
            c->dup->ReleaseFrame();
        }
        if (!hay || m_pausa || (!falta && !m_completa)) continue;
        if (!x) {
            x = std::make_unique<Compresor>(tam.width() & ~1, tam.height() & ~1, Compresor::Pantalla{});
            if (!x->vale()) { qWarning("pantalla: no hay con qué comprimir"); return; }
            qInfo("pantalla de %dx%d: %s", tam.width(), tam.height(), qPrintable(x->nombre()));
        }
        D3D11_MAPPED_SUBRESOURCE m;
        if (FAILED(c->ctx->Map(c->mem.Get(), 0, D3D11_MAP_READ_WRITE, 0, &m))) { c.reset(); continue; }
        auto *p = static_cast<uint8_t *>(m.pData);
        size_t paso = m.RowPitch;
        if (c->giro != DXGI_MODE_ROTATION_IDENTITY) { c->enderezar(p, paso, &derecha); p = derecha.data(); paso = size_t(tam.width()) * 4; }
        // Paint cursor, encode, then restore what was underneath for next time
        const bool pinta = flecha.visible && !flecha.d.empty();
        const int a = std::clamp(int(flecha.sitio.y), 0, tam.height()), b = pinta ? std::clamp(int(flecha.sitio.y) + flecha.alto(), a, tam.height()) : a;
        debajo.assign(p + size_t(a) * paso, p + size_t(b) * paso);
        if (pinta) flecha.pintar(p, int(paso), tam);
        const auto l = x->entraBgrx(p, int(paso), m_completa.exchange(false));
        if (!debajo.empty()) memcpy(p + size_t(a) * paso, debajo.data(), debajo.size());
        c->ctx->Unmap(c->mem.Get(), 0);
        falta = false;
        // The GPU may have reset: start over with whatever is available
        if (l.isEmpty()) { if (++vacias > 5) { x.reset(); vacias = 0; } m_completa = true; }
        else vacias = 0;
        for (const auto &t : l) Q_EMIT paquete(t.completa, t.datos);
    }
}
