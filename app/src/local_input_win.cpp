// Windows flags injected input, including what we inject for the peer: unflagged input comes from a local device
#include "local_input.h"
#include <cstdlib>
#include <thread>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace {
class WinLocalInput;
WinLocalInput *g_localInput = nullptr; // Windows hooks don't take user data

class WinLocalInput : public LocalInput
{
public:
    bool start()
    {
        if (g_localInput) return false;
        g_localInput = this;
        HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        bool ok = false;
        m_thread = std::thread([&, this] {
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
            m_tid = GetCurrentThreadId();
            HHOOK kb = SetWindowsHookExW(WH_KEYBOARD_LL, [](int n, WPARAM w, LPARAM l) -> LRESULT {
                if (n >= 0 && (w == WM_KEYDOWN || w == WM_SYSKEYDOWN) && !(reinterpret_cast<KBDLLHOOKSTRUCT *>(l)->flags & LLKHF_INJECTED)) g_localInput->notify();
                return CallNextHookEx(nullptr, n, w, l); }, GetModuleHandleW(nullptr), 0);
            HHOOK mouse = SetWindowsHookExW(WH_MOUSE_LL, [](int n, WPARAM w, LPARAM l) -> LRESULT {
                const auto &m = *reinterpret_cast<MSLLHOOKSTRUCT *>(l);
                if (n >= 0 && !(m.flags & LLMHF_INJECTED)) g_localInput->onMouse(w, m);
                return CallNextHookEx(nullptr, n, w, l); }, GetModuleHandleW(nullptr), 0);
            MSG m;
            PeekMessageW(&m, nullptr, 0, 0, PM_NOREMOVE); // creates the thread's message queue
            const bool installed = kb && mouse;
            ok = installed;
            SetEvent(ready); // nothing from this function is touched past this point
            while (installed && GetMessageW(&m, nullptr, 0, 0) > 0) {}
            if (kb) UnhookWindowsHookEx(kb);
            if (mouse) UnhookWindowsHookEx(mouse);
        });
        WaitForSingleObject(ready, INFINITE);
        CloseHandle(ready);
        if (!ok) { m_thread.join(); g_localInput = nullptr; }
        return ok;
    }
    ~WinLocalInput() override
    {
        if (g_localInput != this) return;
        PostThreadMessageW(m_tid, WM_QUIT, 0, 0);
        m_thread.join();
        g_localInput = nullptr;
    }
private:
    // All of this runs on the hook thread
    void onMouse(WPARAM w, const MSLLHOOKSTRUCT &m)
    {
        if (w != WM_MOUSEMOVE) { notify(); return; }
        // Bumping the desk doesn't count as using it
        POINT p;
        GetCursorPos(&p);
        if (m.time - m_since > 400) { m_since = m.time; m_accum = 0; }
        m_accum += std::abs(m.pt.x - p.x) + std::abs(m.pt.y - p.y);
        if (m_accum >= 8) notify();
    }
    void notify()
    {
        const auto t = GetTickCount64();
        if (t - m_last < 200) return;
        m_last = t;
        QMetaObject::invokeMethod(this, [this] { Q_EMIT used(); }, Qt::QueuedConnection);
    }
    std::thread m_thread;
    DWORD m_tid = 0, m_since = 0;
    LONG m_accum = 0;
    ULONGLONG m_last = 0;
};
}

std::unique_ptr<LocalInput> LocalInput::create()
{
    auto m = std::make_unique<WinLocalInput>();
    if (!m->start()) return nullptr;
    return m;
}
