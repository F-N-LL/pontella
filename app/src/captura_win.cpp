#include "captura.h"
#include <QHash>
#include <QMutex>
#include <QSet>
#include <QTimer>
#include <thread>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace {
// De la posición física de la tecla a evdev: la distribución (la ñ, los acentos) la pone el otro equipo
quint16 aEvdev(DWORD vk, DWORD scan, bool ext)
{
    static const QHash<DWORD, quint16> porVk{{0x13, 119}, {0x90, 69}, {0x2C, 99}, {0xAD, 113}, {0xAE, 114}, {0xAF, 115}, {0xB0, 163}, {0xB1, 165}, {0xB2, 166}, {0xB3, 164}};
    static const QHash<DWORD, quint16> extra{{0x1C, 96}, {0x1D, 97}, {0x35, 98}, {0x37, 99}, {0x38, 100}, {0x47, 102}, {0x48, 103}, {0x49, 104}, {0x4B, 105}, {0x4D, 106}, {0x4F, 107},
        {0x50, 108}, {0x51, 109}, {0x52, 110}, {0x53, 111}, {0x5B, 125}, {0x5C, 126}, {0x5D, 127}, {0x36, 54}, {0x45, 69}, {0x46, 119},
        {0x10, 165}, {0x19, 163}, {0x20, 113}, {0x21, 140}, {0x22, 164}, {0x24, 166}, {0x2E, 114}, {0x30, 115}};
    if (const auto c = porVk.value(vk)) return c;
    if (ext) return extra.value(scan);
    return scan >= 1 && scan <= 0x58 ? quint16(scan) : 0;
}

class CapturaWin;
CapturaWin *g_yo = nullptr; // los ganchos de Windows no llevan datos propios

class CapturaWin : public Captura
{
public:
    CapturaWin()
    {
        m_vigia.setInterval(300);
        // Con la sesión bloqueada o pidiendo permiso de administrador no llegan las teclas: se devuelve el mando
        connect(&m_vigia, &QTimer::timeout, this, [this] {
            if (HDESK d = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS)) CloseDesktop(d);
            else cambiar(false);
        });
    }
    ~CapturaWin() override { terminar(); }

    bool empezar(const Monitor &p) override
    {
        if (g_yo) return false;
        g_yo = this;
        m_centro = {p.x + p.w / 2, p.y + p.h / 2};
        HANDLE listo = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        bool bien = false;
        // En un hilo propio: que una ventana ocupada no retrase el ratón
        m_hilo = std::thread([&, this] {
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
            m_id = GetCurrentThreadId();
            HHOOK k = SetWindowsHookExW(WH_KEYBOARD_LL, [](int n, WPARAM w, LPARAM l) -> LRESULT { return n >= 0 && g_yo->alTeclear(*reinterpret_cast<KBDLLHOOKSTRUCT *>(l)) ? 1 : CallNextHookEx(nullptr, n, w, l); }, GetModuleHandleW(nullptr), 0);
            HHOOK r = SetWindowsHookExW(WH_MOUSE_LL, [](int n, WPARAM w, LPARAM l) -> LRESULT { return n >= 0 && g_yo->alMover(w, *reinterpret_cast<MSLLHOOKSTRUCT *>(l)) ? 1 : CallNextHookEx(nullptr, n, w, l); }, GetModuleHandleW(nullptr), 0);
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
        if (!bien) { m_hilo.join(); g_yo = nullptr; return false; }
        m_vigia.start();
        return true;
    }
    void terminar() override
    {
        if (g_yo != this) return;
        m_vigia.stop();
        PostThreadMessageW(m_id, WM_QUIT, 0, 0);
        m_hilo.join();
        g_yo = nullptr;
        const QMutexLocker c(&m_mu);
        m_alla = m_ctrlI = m_ctrlD = false;
        m_teclas.clear();
        m_botones.clear();
        m_cola.clear();
    }
    void cambiar(bool alla) override
    {
        const QMutexLocker c(&m_mu);
        if (g_yo == this) cambiarYa(alla);
    }
    // Windows solo quita la flecha cuando el ratón se mueve sobre la ventana: se mueve un píxel
    void esconderFlecha() override
    {
        const QMutexLocker c(&m_mu);
        if (!m_alla) return;
        POINT p;
        GetCursorPos(&p);
        SetCursorPos(m_centro.x + (p.x == m_centro.x), m_centro.y);
    }

private:
    struct Suceso { enum { Mover, Boton, Rueda, Tecla, Cambia } que; int a = 0, b = 0; };

    // Los movimientos seguidos se suman en vez de hacer cola; el orden con los clics se respeta
    void apuntar(Suceso s)
    {
        if (s.que == Suceso::Mover && !m_cola.isEmpty() && m_cola.last().que == Suceso::Mover) { m_cola.last().a += s.a; m_cola.last().b += s.b; }
        else m_cola << s;
        if (!std::exchange(m_avisado, true)) QMetaObject::invokeMethod(this, [this] { vaciar(); }, Qt::QueuedConnection);
    }
    void vaciar()
    {
        QList<Suceso> l;
        { const QMutexLocker c(&m_mu); m_avisado = false; l.swap(m_cola); }
        for (const auto &s : l) switch (s.que) {
            case Suceso::Mover: Q_EMIT mover(s.a, s.b); break;
            case Suceso::Boton: Q_EMIT boton(quint16(s.a), s.b); break;
            case Suceso::Rueda: Q_EMIT rueda(s.a, s.b); break;
            case Suceso::Tecla: Q_EMIT tecla(quint16(s.a), s.b); break;
            case Suceso::Cambia: Q_EMIT cambia(s.a); break;
        }
    }
    void cambiarYa(bool alla)
    {
        if (m_alla == alla) return;
        m_alla = alla;
        if (!alla) { // que no se quede nada pulsado en el otro equipo
            for (const auto c : std::exchange(m_teclas, {})) apuntar({Suceso::Tecla, c, 0});
            for (const auto c : std::exchange(m_botones, {})) apuntar({Suceso::Boton, c, 0});
        } else SetCursorPos(m_centro.x, m_centro.y);
        apuntar({Suceso::Cambia, alla});
    }
    bool alTeclear(const KBDLLHOOKSTRUCT &l)
    {
        const QMutexLocker cerrojo(&m_mu);
        if (l.scanCode == 0x21D) return m_alla; // el Ctrl de mentira que Windows añade a AltGr
        const bool si = !(l.flags & LLKHF_UP);
        const quint16 c = aEvdev(l.vkCode, l.scanCode & 0xff, l.flags & LLKHF_EXTENDED);
        if (c == 29) m_ctrlI = si;
        if (c == 97) m_ctrlD = si;
        if (si && (c == 29 || c == 97) && m_ctrlI && m_ctrlD) { cambiarYa(!m_alla); return true; }
        if (!si) {
            if (!m_teclas.remove(c)) return false; // se pulsó estando aquí: que Windows vea cómo se suelta
            apuntar({Suceso::Tecla, c, 0});
            return true;
        }
        if (!m_alla) return false;
        if (c && !m_teclas.contains(c)) { m_teclas << c; apuntar({Suceso::Tecla, c, 1}); } // las repeticiones las hace el otro
        return true;
    }
    bool alMover(WPARAM w, const MSLLHOOKSTRUCT &l)
    {
        const QMutexLocker cerrojo(&m_mu);
        quint16 b = 0;
        bool si = false;
        switch (w) {
        case WM_LBUTTONDOWN: case WM_LBUTTONUP: b = 272; si = w == WM_LBUTTONDOWN; break;
        case WM_RBUTTONDOWN: case WM_RBUTTONUP: b = 273; si = w == WM_RBUTTONDOWN; break;
        case WM_MBUTTONDOWN: case WM_MBUTTONUP: b = 274; si = w == WM_MBUTTONDOWN; break;
        case WM_XBUTTONDOWN: case WM_XBUTTONUP: b = quint16(274 + HIWORD(l.mouseData)); si = w == WM_XBUTTONDOWN; break;
        }
        if (b && !si) {
            if (!m_botones.remove(b)) return false;
            apuntar({Suceso::Boton, b, 0});
            return true;
        }
        if (!m_alla) return false;
        if (b) { m_botones << b; apuntar({Suceso::Boton, b, 1}); }
        else if (w == WM_MOUSEMOVE) {
            // La flecha está quieta; la diferencia es lo que se ha movido, con la velocidad que ya tenía puesta
            POINT p;
            GetCursorPos(&p);
            if (l.pt.x != p.x || l.pt.y != p.y) apuntar({Suceso::Mover, int(l.pt.x - p.x), int(l.pt.y - p.y)});
        } else if (w == WM_MOUSEWHEEL) apuntar({Suceso::Rueda, short(HIWORD(l.mouseData)), 0});
        else if (w == WM_MOUSEHWHEEL) apuntar({Suceso::Rueda, 0, short(HIWORD(l.mouseData))});
        return true;
    }

    QMutex m_mu;
    std::thread m_hilo;
    DWORD m_id = 0;
    QTimer m_vigia;
    POINT m_centro{};
    bool m_alla = false, m_ctrlI = false, m_ctrlD = false, m_avisado = false;
    QSet<quint16> m_teclas, m_botones;
    QList<Suceso> m_cola;
};
}

bool Captura::hay() { return true; }
bool Captura::avisaDosCtrl() { return true; }
std::unique_ptr<Captura> Captura::crear() { return std::make_unique<CapturaWin>(); }

QList<Monitor> Captura::monitores()
{
    QList<Monitor> l;
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR h, HDC, LPRECT, LPARAM p) -> BOOL {
        auto &l = *reinterpret_cast<QList<Monitor> *>(p);
        MONITORINFO i{};
        i.cbSize = sizeof i;
        if (!GetMonitorInfoW(h, &i)) return TRUE;
        const RECT &r = i.rcMonitor;
        const Monitor m{int(r.left), int(r.top), int(r.right - r.left), int(r.bottom - r.top)};
        if (i.dwFlags & MONITORINFOF_PRIMARY) l.prepend(m); else l << m;
        return TRUE;
    }, reinterpret_cast<LPARAM>(&l));
    return l.mid(0, Monitor::Max);
}
