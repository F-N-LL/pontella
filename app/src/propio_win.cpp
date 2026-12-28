// Windows marca lo que mete un programa, también lo que mete este por el otro equipo: lo que no lleva la marca viene de un aparato de aquí
#include "propio.h"
#include <cstdlib>
#include <thread>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace {
class ManoWin;
ManoWin *g_mano = nullptr; // los ganchos de Windows no llevan datos propios

class ManoWin : public ManoPropia
{
public:
    bool empezar()
    {
        if (g_mano) return false;
        g_mano = this;
        HANDLE listo = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        bool bien = false;
        m_hilo = std::thread([&, this] {
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
            m_id = GetCurrentThreadId();
            HHOOK k = SetWindowsHookExW(WH_KEYBOARD_LL, [](int n, WPARAM w, LPARAM l) -> LRESULT {
                if (n >= 0 && (w == WM_KEYDOWN || w == WM_SYSKEYDOWN) && !(reinterpret_cast<KBDLLHOOKSTRUCT *>(l)->flags & LLKHF_INJECTED)) g_mano->avisar();
                return CallNextHookEx(nullptr, n, w, l); }, GetModuleHandleW(nullptr), 0);
            HHOOK r = SetWindowsHookExW(WH_MOUSE_LL, [](int n, WPARAM w, LPARAM l) -> LRESULT {
                const auto &m = *reinterpret_cast<MSLLHOOKSTRUCT *>(l);
                if (n >= 0 && !(m.flags & LLMHF_INJECTED)) g_mano->raton(w, m);
                return CallNextHookEx(nullptr, n, w, l); }, GetModuleHandleW(nullptr), 0);
            MSG m;
            PeekMessageW(&m, nullptr, 0, 0, PM_NOREMOVE); // crea la cola de mensajes del hilo
            const bool si = k && r;
            bien = si;
            SetEvent(listo); // desde aquí ya no se toca nada de la función
            while (si && GetMessageW(&m, nullptr, 0, 0) > 0) {}
            if (k) UnhookWindowsHookEx(k);
            if (r) UnhookWindowsHookEx(r);
        });
        WaitForSingleObject(listo, INFINITE);
        CloseHandle(listo);
        if (!bien) { m_hilo.join(); g_mano = nullptr; }
        return bien;
    }
    ~ManoWin() override
    {
        if (g_mano != this) return;
        PostThreadMessageW(m_id, WM_QUIT, 0, 0);
        m_hilo.join();
        g_mano = nullptr;
    }
private:
    // Todo esto, en el hilo de los ganchos
    void raton(WPARAM w, const MSLLHOOKSTRUCT &m)
    {
        if (w != WM_MOUSEMOVE) { avisar(); return; }
        // Un golpe a la mesa no es usarlo
        POINT p;
        GetCursorPos(&p);
        if (m.time - m_desde > 400) { m_desde = m.time; m_suma = 0; }
        m_suma += std::abs(m.pt.x - p.x) + std::abs(m.pt.y - p.y);
        if (m_suma >= 8) avisar();
    }
    void avisar()
    {
        const auto t = GetTickCount64();
        if (t - m_ultimo < 200) return;
        m_ultimo = t;
        QMetaObject::invokeMethod(this, [this] { Q_EMIT usada(); }, Qt::QueuedConnection);
    }
    std::thread m_hilo;
    DWORD m_id = 0, m_desde = 0;
    LONG m_suma = 0;
    ULONGLONG m_ultimo = 0;
};
}

std::unique_ptr<ManoPropia> ManoPropia::crear()
{
    auto m = std::make_unique<ManoWin>();
    if (!m->empezar()) return nullptr;
    return m;
}
