// Requests monitors from our service (service_win.cpp) and checks which ones appear. They exist until disconnect
#include "virtual_displays_win.h"
#include "service_win.h"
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
class ServiceDisplays : public VirtualDisplays
{
public:
    ~ServiceDisplays() override
    {
        m_stop = true;
        if (m_thread.joinable()) m_thread.join();
        if (m_pipe != INVALID_HANDLE_VALUE) CloseHandle(m_pipe);
    }
    bool request(const QList<Monitor> &l, QString *) override
    {
        QByteArray q;
        for (const auto &m : l) q += QByteArray::number(m.w) + 'x' + QByteArray::number(m.h) + ' ';
        m_count = l.size();
        m_thread = std::thread([this, q = q.trimmed()] { connectService(q); });
        return true;
    }
    QStringList names() const override
    {
        if (!m_ready) return {};
        QStringList l;
        DISPLAY_DEVICEW d{};
        d.cb = sizeof d;
        for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &d, 0); ++i)
            if ((d.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) && !QString::fromWCharArray(d.DeviceID).compare(QString::fromWCharArray(PONTELLA_DRIVER), Qt::CaseInsensitive)) l << QString::fromWCharArray(d.DeviceName);
        if (l.size() == m_count) return l;
        // If Windows was in "duplicate" or "PC screen only", new monitors won't extend: switch to extend
        if (++m_polls == 12) SetDisplayConfig(0, nullptr, 0, nullptr, SDC_APPLY | SDC_TOPOLOGY_EXTEND);
        return {};
    }

private:
    void connectService(const QByteArray &q)
    {
        for (int i = 0; i < 100 && !m_stop; ++i, Sleep(100)) {
            m_pipe = CreateFileW(PONTELLA_PIPE, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
            if (m_pipe != INVALID_HANDLE_VALUE) break;
            if (GetLastError() == ERROR_FILE_NOT_FOUND) startService();
        }
        if (m_pipe == INVALID_HANDLE_VALUE) { if (!m_stop) qWarning("displays: service did not respond (%lu)", GetLastError()); return; }
        char b[32]{};
        DWORD n = 0, avail = 0;
        if (!WriteFile(m_pipe, q.constData(), DWORD(q.size()), &n, nullptr)) { qWarning("displays: service disconnected"); return; }
        while (!m_stop && PeekNamedPipe(m_pipe, nullptr, 0, nullptr, &avail, nullptr) && !avail) Sleep(20);
        if (!avail || !ReadFile(m_pipe, b, sizeof b - 1, &n, nullptr)) return;
        if (strcmp(b, "00000000")) { qWarning("displays: service returned error 0x%s", b); return; }
        m_ready = true;
    }
    static void startService()
    {
        if (const SC_HANDLE m = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT)) {
            if (const SC_HANDLE s = OpenServiceW(m, PONTELLA_SERVICE, SERVICE_START)) { StartServiceW(s, 0, nullptr); CloseServiceHandle(s); }
            CloseServiceHandle(m);
        }
    }
    HANDLE m_pipe = INVALID_HANDLE_VALUE;
    qsizetype m_count = 0;
    mutable int m_polls = 0;
    std::atomic<bool> m_stop = false, m_ready = false;
    std::thread m_thread;
};
}

bool VirtualDisplays::available()
{
    bool ok = false;
    if (const SC_HANDLE m = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT)) {
        if (const SC_HANDLE s = OpenServiceW(m, PONTELLA_SERVICE, SERVICE_START)) { ok = true; CloseServiceHandle(s); }
        CloseServiceHandle(m);
    }
    return ok;
}
std::unique_ptr<VirtualDisplays> VirtualDisplays::create() { return available() ? std::make_unique<ServiceDisplays>() : nullptr; }
