// Requests monitors from our service (servicio_win.cpp) and checks which ones appear. They exist until disconnect
#include "virtuales_win.h"
#include "servicio_win.h"
#include <QCoreApplication>
#include <QHash>
#include <QMutex>
#include <algorithm>
#include <atomic>
#include <thread>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace {
class DelServicio : public Virtuales
{
public:
    ~DelServicio() override
    {
        m_fin = true;
        if (m_hilo.joinable()) m_hilo.join();
        if (m_tubo != INVALID_HANDLE_VALUE) CloseHandle(m_tubo);
    }
    bool poner(const QList<Monitor> &l, QString *) override
    {
        QByteArray q;
        for (const auto &m : l) q += QByteArray::number(m.w) + 'x' + QByteArray::number(m.h) + ' ';
        m_cuantos = l.size();
        m_hilo = std::thread([this, q = q.trimmed()] { pedir(q); });
        return true;
    }
    QStringList nombres() const override
    {
        if (!m_puestos) return {};
        QStringList l;
        DISPLAY_DEVICEW d{};
        d.cb = sizeof d;
        for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &d, 0); ++i)
            if ((d.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) && !QString::fromWCharArray(d.DeviceID).compare(QString::fromWCharArray(PONTELLA_CONTROLADOR), Qt::CaseInsensitive)) l << QString::fromWCharArray(d.DeviceName);
        if (l.size() == m_cuantos) return l;
        // If Windows was in "duplicate" or "PC screen only", new monitors won't extend: switch to extend
        if (++m_mirado == 12) SetDisplayConfig(0, nullptr, 0, nullptr, SDC_APPLY | SDC_TOPOLOGY_EXTEND);
        return {};
    }

private:
    void pedir(const QByteArray &q)
    {
        for (int i = 0; i < 100 && !m_fin; ++i, Sleep(100)) {
            m_tubo = CreateFileW(PONTELLA_TUBO, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
            if (m_tubo != INVALID_HANDLE_VALUE) break;
            if (GetLastError() == ERROR_FILE_NOT_FOUND) arrancar();
        }
        if (m_tubo == INVALID_HANDLE_VALUE) { if (!m_fin) qWarning("pantallas: el servicio no contesta (%lu)", GetLastError()); return; }
        char b[32]{};
        DWORD n = 0, hay = 0;
        if (!WriteFile(m_tubo, q.constData(), DWORD(q.size()), &n, nullptr)) { qWarning("pantallas: el servicio ha colgado"); return; }
        while (!m_fin && PeekNamedPipe(m_tubo, nullptr, 0, nullptr, &hay, nullptr) && !hay) Sleep(20);
        if (!hay || !ReadFile(m_tubo, b, sizeof b - 1, &n, nullptr)) return;
        if (strcmp(b, "00000000")) { qWarning("pantallas: el servicio da el error 0x%s", b); return; }
        m_puestos = true;
    }
    static void arrancar()
    {
        if (const SC_HANDLE m = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT)) {
            if (const SC_HANDLE s = OpenServiceW(m, PONTELLA_SERVICIO, SERVICE_START)) { StartServiceW(s, 0, nullptr); CloseServiceHandle(s); }
            CloseServiceHandle(m);
        }
    }
    HANDLE m_tubo = INVALID_HANDLE_VALUE;
    qsizetype m_cuantos = 0;
    mutable int m_mirado = 0;
    std::atomic<bool> m_fin = false, m_puestos = false;
    std::thread m_hilo;
};
}

bool Virtuales::hay()
{
    bool si = false;
    if (const SC_HANDLE m = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT)) {
        if (const SC_HANDLE s = OpenServiceW(m, PONTELLA_SERVICIO, SERVICE_START)) { si = true; CloseServiceHandle(s); }
        CloseServiceHandle(m);
    }
    return si;
}
std::unique_ptr<Virtuales> Virtuales::crear() { return hay() ? std::make_unique<DelServicio>() : nullptr; }
