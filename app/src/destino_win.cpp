// Windows using another computer's monitors. Monitors are created by a driver (virtuales_win.*); here we arrange them,
// send their video and drive keyboard and mouse. Does not reach elevated windows or the lock screen.
#include "destino.h"
#include "sitios.h"
#include "teclas_win.h"
#include "video_win.h"
#include "virtuales_win.h"
#include <QRect>
#include <QTimer>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace {
struct Propio { QString nombre, id; QRect r; bool principal; };

// Monitors currently forming the desktop. "id" stays stable when others are unplugged; the name does not
QList<Propio> puestos()
{
    QList<Propio> l;
    DISPLAY_DEVICEW d{};
    d.cb = sizeof d;
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &d, 0); ++i) {
        DEVMODEW m{};
        m.dmSize = sizeof m;
        if (!(d.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) || !EnumDisplaySettingsExW(d.DeviceName, ENUM_CURRENT_SETTINGS, &m, 0)) continue;
        DISPLAY_DEVICEW n{};
        n.cb = sizeof n;
        EnumDisplayDevicesW(d.DeviceName, 0, &n, EDD_GET_DEVICE_INTERFACE_NAME);
        l << Propio{QString::fromWCharArray(d.DeviceName), QString::fromWCharArray(n.DeviceID), QRect(m.dmPosition.x, m.dmPosition.y, int(m.dmPelsWidth), int(m.dmPelsHeight)), bool(d.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE)};
    }
    return l;
}

class DestinoWin : public Destino
{
    Q_OBJECT
public:
    explicit DestinoWin(const QString &carpeta) : m_sitios(carpeta)
    {
        m_colocar.setInterval(250);
        connect(&m_colocar, &QTimer::timeout, this, [this] { colocar(); });
        m_mira.setInterval(2000); // in case they move or change resolution
        connect(&m_mira, &QTimer::timeout, this, [this] { acorralar(); });
        m_repite.setTimerType(Qt::PreciseTimer);
        connect(&m_repite, &QTimer::timeout, this, [this] {
            DWORD v = 31;
            SystemParametersInfoW(SPI_GETKEYBOARDSPEED, 0, &v, 0);
            m_repite.setInterval(int(1000 / (2.5 + std::min<DWORD>(v, 31) * 27.5 / 31)));
            teclear(m_ultima, true);
        });
    }
    ~DestinoWin() override { cerrar(); }
    bool permiso() override { return true; } // mirroring needs nothing; creating displays requires the service

    bool abrir(const QList<Monitor> &l, QString *error) override
    {
        cerrar();
        QList<Monitor> nuevos;
        for (const auto &m : l) if (m.nombre.isEmpty()) nuevos << m;
        m_rep = l.size() - nuevos.size();
        if (m_rep < l.size()) m_virtuales = Virtuales::crear();
        if (m_rep < l.size() && (!m_virtuales || !m_virtuales->poner(nuevos, error))) { m_virtuales.reset(); if (error->isEmpty()) *error = tr("Falta el controlador de pantallas virtuales. Vuelve a instalar Pontella, o elige replicar."); return false; }
        for (const auto &m : l) m_l.emplace_back(new Virtual{m, m.nombre, nullptr, false});
        SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED);
        m_aqui = m_colocado = false;
        m_corral.clear();
        if (m_rep) m_mira.start();
        m_intentos = 0;
        m_colocar.start();
        return true;
    }
    void cerrar() override
    {
        if (m_l.empty()) return;
        recordar();
        m_colocar.stop();
        m_mira.stop();
        m_repite.stop();
        for (const auto c : std::exchange(m_teclas, {})) teclear(c, false);
        for (const auto c : std::exchange(m_botones, {})) pinchar(c, false);
        if (std::exchange(m_aqui, false)) centrar();
        m_l.clear();
        m_virtuales.reset();
        SetThreadExecutionState(ES_CONTINUOUS);
    }
    void ver(int n) override { if (auto *p = de(n)) { p->ver = true; if (p->video) p->video->ver(true); } }
    void parar(int n) override { if (auto *p = de(n)) { p->ver = false; if (p->video) p->video->ver(false); } }
    void pausar(int n, bool si) override { if (auto *p = de(n); p && p->video) p->video->pausar(si); }

    void mover(int dx, int dy) override
    {
        if (!m_colocado) return;
        POINT p;
        if (GetCursorPos(&p)) poner(p.x + dx, p.y + dy); // pointer speed was already applied by the other computer
    }
    void boton(quint16 c, bool si) override { if (m_l.empty()) return; m_botones.removeAll(c); if (si) m_botones << c; pinchar(c, si); }
    void rueda(int v, int h) override
    {
        if (m_l.empty()) return;
        INPUT i{};
        i.type = INPUT_MOUSE;
        i.mi.dwFlags = MOUSEEVENTF_WHEEL;
        i.mi.mouseData = DWORD(v);
        if (v) SendInput(1, &i, sizeof i);
        i.mi.dwFlags = MOUSEEVENTF_HWHEEL;
        i.mi.mouseData = DWORD(h);
        if (h) SendInput(1, &i, sizeof i);
    }
    void tecla(quint16 c, bool si) override
    {
        if (m_l.empty()) return;
        m_teclas.removeAll(c);
        if (si) m_teclas << c;
        teclear(c, si);
        // Windows does not auto-repeat keys injected by a program
        static const QList<quint16> sinRepetir{29, 97, 42, 54, 56, 100, 125, 126, 58, 69, 70, 99, 119, 113, 163, 164, 165, 166};
        if (si && !sinRepetir.contains(c)) {
            DWORD e = 1;
            SystemParametersInfoW(SPI_GETKEYBOARDDELAY, 0, &e, 0);
            m_ultima = c;
            m_repite.start(int(250 * (std::min<DWORD>(e, 3) + 1)));
        } else if (si || c == m_ultima) m_repite.stop();
    }
    void mando(bool aqui) override
    {
        if (m_l.empty() || m_aqui == aqui) return;
        m_aqui = aqui;
        if (!aqui) m_repite.stop();
        centrar();
    }

private:
    struct Virtual { Monitor m; QString nombre; std::unique_ptr<VideoWin> video; bool ver; };
    Virtual *de(int n) { return n >= 0 && n < int(m_l.size()) ? m_l[size_t(n)].get() : nullptr; }
    QString firma() const { QList<Monitor> l; for (const auto &p : m_l) l << p->m; return Sitios::firma(l); }

    void poner(LONG x, LONG y)
    {
        const LONG vx = GetSystemMetrics(SM_XVIRTUALSCREEN), vy = GetSystemMetrics(SM_YVIRTUALSCREEN), w = GetSystemMetrics(SM_CXVIRTUALSCREEN), h = GetSystemMetrics(SM_CYVIRTUALSCREEN);
        // Where there is no monitor, clamp to the nearest edge
        const HMONITOR q = MonitorFromPoint({x, y}, MONITOR_DEFAULTTONEAREST);
        MONITORINFO i{};
        i.cbSize = sizeof i;
        if (GetMonitorInfoW(q, &i)) { x = std::clamp(x, i.rcMonitor.left, i.rcMonitor.right - 1); y = std::clamp(y, i.rcMonitor.top, i.rcMonitor.bottom - 1); }
        if (!m_corral.isEmpty()) { // some monitors aren't shown on the other computer: the pointer would get lost there
            POINT p{x, y};
            GetCursorPos(&p);
            int cual;
            const auto r = Corral::dentro(m_corral, QPointF(p.x, p.y), QPointF(x, y), &cual);
            x = LONG(r.x());
            y = LONG(r.y());
        }
        INPUT e{};
        e.type = INPUT_MOUSE;
        e.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
        // 0 to 65535 across the whole desktop; half-pixel lands on the exact pixel
        e.mi.dx = LONG(((x - vx) * 65536LL + 32768) / std::max(1L, w));
        e.mi.dy = LONG(((y - vy) * 65536LL + 32768) / std::max(1L, h));
        SendInput(1, &e, sizeof e);
    }
    static void pinchar(quint16 c, bool si)
    {
        INPUT i{};
        i.type = INPUT_MOUSE;
        // evdev reports which physical button was pressed; Windows expects primary, and swaps it for left-handed users
        const bool zurdo = GetSystemMetrics(SM_SWAPBUTTON);
        if (zurdo && (c == 272 || c == 273)) c = quint16(545 - c);
        switch (c) {
        case 272: i.mi.dwFlags = si ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP; break;
        case 273: i.mi.dwFlags = si ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_RIGHTUP; break;
        case 274: i.mi.dwFlags = si ? MOUSEEVENTF_MIDDLEDOWN : MOUSEEVENTF_MIDDLEUP; break;
        case 275: case 276: i.mi.dwFlags = si ? MOUSEEVENTF_XDOWN : MOUSEEVENTF_XUP; i.mi.mouseData = c == 275 ? XBUTTON1 : XBUTTON2; break;
        default: return;
        }
        SendInput(1, &i, sizeof i);
    }
    static void teclear(quint16 c, bool si)
    {
        const auto t = deEvdev(c);
        if (!t.vk && !t.scan) return;
        INPUT i{};
        i.type = INPUT_KEYBOARD;
        i.ki.wVk = t.vk;
        i.ki.wScan = t.vk ? WORD(MapVirtualKeyW(t.vk, MAPVK_VK_TO_VSC)) : t.scan;
        i.ki.dwFlags = (t.vk ? 0 : KEYEVENTF_SCANCODE) | (t.ext ? KEYEVENTF_EXTENDEDKEY : 0) | (si ? 0 : KEYEVENTF_KEYUP);
        SendInput(1, &i, sizeof i);
    }
    // On arrival, to the peer's primary monitor; on leaving, to a local one where it's visible
    void centrar()
    {
        if (!m_colocado) return;
        for (const auto &p : puestos()) if (m_aqui || m_rep ? p.nombre == m_l[0]->nombre : p.principal) { const auto c = p.r.center(); poner(c.x(), c.y()); }
    }

    // As arranged on the desk, to the right of local ones aligned with the bottom edge; or where the user left them
    void colocar()
    {
        if (m_rep == qsizetype(m_l.size())) { colocadas(); return; }
        const auto n = m_virtuales->nombres();
        if (n.size() != qsizetype(m_l.size()) - m_rep) {
            if (++m_intentos > 120) { m_colocar.stop(); Q_EMIT perdido(tr("Windows no ha creado las pantallas.")); }
            return;
        }
        for (qsizetype i = 0; i < n.size(); ++i) m_l[size_t(i + m_rep)]->nombre = n[i];
        const auto ahora = puestos();
        QRect propias, suyas;
        QRect replica;
        QList<QRect> todas;
        QList<Monitor> pedidos;
        QHash<QString, QPoint> donde;
        for (const auto &p : ahora) if (!n.contains(p.nombre)) { todas << p.r; if (p.nombre == m_l[0]->nombre) replica = p.r; propias |= p.r; donde[p.nombre] = p.r.topLeft(); }
        for (const auto &p : m_l) suyas |= QRect(p->m.x, p->m.y, p->m.w, p->m.h);
        for (const auto &p : m_l) pedidos << p->m;
        const auto junto = m_rep ? Sitios::alLado(pedidos, replica, todas) : QList<QPoint>();
        const auto g = m_sitios.de(firma());
        for (size_t i = size_t(m_rep); i < m_l.size(); ++i) {
            const auto &m = m_l[i]->m;
            const auto q = g[QString::number(i)].toObject();
            donde[m_l[i]->nombre] = q.isEmpty() && m_rep ? junto[qsizetype(i) - m_rep] : q.isEmpty() ? QPoint(propias.right() + 1 + m.x - suyas.left(), propias.bottom() + 1 - m_l[0]->m.h + m.y) : QPoint(q["x"].toInt(), q["y"].toInt());
        }
        bool bien = true;
        for (const auto &p : m_l) {
            if (!p->m.nombre.isEmpty()) continue; // this computer's own aren't touched
            const auto w = reinterpret_cast<const wchar_t *>(p->nombre.utf16());
            DEVMODEW m{}, e{};
            m.dmSize = e.dmSize = sizeof m;
            m.dmFields = DM_POSITION | DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL | DM_DISPLAYFREQUENCY | DM_DISPLAYORIENTATION;
            m.dmPosition = {donde[p->nombre].x(), donde[p->nombre].y()};
            m.dmPelsWidth = DWORD(p->m.w);
            m.dmPelsHeight = DWORD(p->m.h);
            m.dmBitsPerPel = 32;
            for (DWORD i = 0; EnumDisplaySettingsExW(w, i, &e, 0); ++i) if (e.dmPelsWidth == m.dmPelsWidth && e.dmPelsHeight == m.dmPelsHeight) m.dmDisplayFrequency = std::max(m.dmDisplayFrequency, std::min(e.dmDisplayFrequency, DWORD(120)));
            const auto r = m.dmDisplayFrequency ? ChangeDisplaySettingsExW(w, &m, nullptr, CDS_UPDATEREGISTRY | CDS_NORESET, nullptr) : DISP_CHANGE_BADMODE;
            if (r != DISP_CHANGE_SUCCESSFUL) { bien = false; if (m_intentos == 20) qWarning("pantallas: Windows no deja poner %s a %dx%d (%ld)", qPrintable(p->nombre), p->m.w, p->m.h, r); }
        }
        if (!bien || ChangeDisplaySettingsExW(nullptr, nullptr, nullptr, 0, nullptr) != DISP_CHANGE_SUCCESSFUL) {
            if (++m_intentos > 120) { m_colocar.stop(); Q_EMIT perdido(tr("Windows no deja colocar las pantallas.")); }
            return;
        }
        colocadas();
    }
    void acorralar()
    {
        if (!m_colocado) return;
        m_corral.clear();
        const auto ahora = puestos();
        if (m_rep && ahora.size() > qsizetype(m_l.size())) for (const auto &p : m_l) for (const auto &q : ahora) if (q.nombre == p->nombre) m_corral << QRectF(q.r);
    }
    void colocadas()
    {
        m_colocar.stop();
        m_colocado = true;
        acorralar();
        for (size_t i = 0; i < m_l.size(); ++i) {
            auto &p = *m_l[i];
            p.video = std::make_unique<VideoWin>(p.nombre, p.m.nombre.isEmpty() ? QSize(p.m.w, p.m.h) : QSize());
            connect(p.video.get(), &VideoWin::paquete, this, [this, k = int(i)](bool c, const QByteArray &d) { Q_EMIT paquete(k, c, d); });
            if (p.ver) p.video->ver(true);
        }
        centrar();
    }
    void recordar()
    {
        if (!std::exchange(m_colocado, false) || m_rep == qsizetype(m_l.size())) return;
        QJsonObject o;
        const auto ahora = puestos();
        for (size_t i = size_t(m_rep); i < m_l.size(); ++i) for (const auto &p : ahora) if (p.nombre == m_l[i]->nombre) o[QString::number(i)] = QJsonObject{{"x", p.r.x()}, {"y", p.r.y()}};
        if (o.size() == qsizetype(m_l.size()) - m_rep) m_sitios.guardar(firma(), o);
    }

    const Sitios m_sitios;
    std::unique_ptr<Virtuales> m_virtuales;
    std::vector<std::unique_ptr<Virtual>> m_l;
    QList<quint16> m_teclas, m_botones;
    QTimer m_colocar, m_repite, m_mira;
    quint16 m_ultima = 0;
    qsizetype m_rep = 0; // how many are mirrors; they go first
    QList<QRectF> m_corral;
    int m_intentos = 0;
    bool m_aqui = false, m_colocado = false;
};
}

bool Destino::hay() { return true; }
std::unique_ptr<Destino> Destino::crear(const QString &carpeta) { return std::make_unique<DestinoWin>(carpeta); }
#include "destino_win.moc"
