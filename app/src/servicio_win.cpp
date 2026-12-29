// Windows service (and installer helper, along with the virtual camera) that creates and removes virtual monitors (needs admin, so it's only asked at install time).
// Pontella writes "1920x1080 1080x1920" to it and the monitors exist while connected: if Pontella closes or crashes, they disappear.
// Provided by Virtual Display Driver (MIT), which reads resolutions from a file only when its device starts.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cfgmgr32.h>
#include <sddl.h>
#include <swdevice.h>
#include <wincrypt.h>
#include <cstdio>
#include <string>
#include <vector>
#include "camara_win.h"
#include "servicio_win.h"

namespace {
const wchar_t *Clave = L"SOFTWARE\\MikeTheTech\\VirtualDisplayDriver";
SERVICE_STATUS_HANDLE estado = nullptr;
HANDLE fin = nullptr;

std::wstring carpeta()
{
    wchar_t p[MAX_PATH * 4];
    const DWORD n = GetModuleFileNameW(nullptr, p, ARRAYSIZE(p));
    std::wstring s(p, n);
    return s.substr(0, s.find_last_of(L'\\'));
}

// Reasonable sizes only: requested by an unprivileged process
std::vector<SIZE> leer(const char *t)
{
    std::vector<SIZE> l;
    int n = 0, w = 0, h = 0;
    while (sscanf_s(t, " %5dx%5d%n", &w, &h, &n) == 2) {
        if (w < 320 || h < 320 || w > 8192 || h > 8192 || l.size() == 4) return {};
        l.push_back({w, h});
        t += n;
    }
    return *t ? std::vector<SIZE>{} : l;
}
bool escribir(const std::wstring &donde, const std::vector<SIZE> &l)
{
    std::string x = "<?xml version='1.0' encoding='utf-8'?>\r\n<vdd_settings>\r\n<monitors><count>" + std::to_string(l.size()) + "</count></monitors>\r\n<gpu><friendlyname>default</friendlyname></gpu>\r\n<resolutions>\r\n";
    for (const auto &s : l) for (const int hz : {60, 120}) {
        const auto r = "<resolution><width>" + std::to_string(s.cx) + "</width><height>" + std::to_string(s.cy) + "</height><refresh_rate>" + std::to_string(hz) + "</refresh_rate></resolution>\r\n";
        if (x.find(r) == std::string::npos) x += r;
    }
    x += "</resolutions>\r\n</vdd_settings>\r\n";
    const HANDLE f = CreateFileW((donde + L"\\vdd_settings.xml").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD n = 0;
    const bool bien = WriteFile(f, x.data(), DWORD(x.size()), &n, nullptr) && n == x.size();
    CloseHandle(f);
    return bien;
}

// A session's monitors. Closing the handle makes Windows remove the device
class Pantallas
{
public:
    ~Pantallas()
    {
        if (m_dev) SwDeviceClose(m_dev);
        // Whatever was in the registry, in case the user installed the same driver themselves
        if (m_puesta) {
            if (m_antes.empty()) RegDeleteKeyValueW(HKEY_LOCAL_MACHINE, Clave, L"VDDPATH");
            else RegSetKeyValueW(HKEY_LOCAL_MACHINE, Clave, L"VDDPATH", REG_SZ, m_antes.c_str(), DWORD((m_antes.size() + 1) * sizeof(wchar_t)));
        }
        if (m_listo) CloseHandle(m_listo);
    }
    HRESULT poner(const std::vector<SIZE> &l)
    {
        const auto donde = carpeta() + L"\\pantallas";
        CreateDirectoryW(donde.c_str(), nullptr);
        if (!escribir(donde, l)) return HRESULT_FROM_WIN32(GetLastError());
        wchar_t v[MAX_PATH * 4];
        DWORD n = sizeof v;
        if (RegGetValueW(HKEY_LOCAL_MACHINE, Clave, L"VDDPATH", RRF_RT_REG_SZ, nullptr, v, &n) == ERROR_SUCCESS && donde != v) m_antes = v;
        if (const auto e = RegSetKeyValueW(HKEY_LOCAL_MACHINE, Clave, L"VDDPATH", REG_SZ, donde.c_str(), DWORD((donde.size() + 1) * sizeof(wchar_t)))) return HRESULT_FROM_WIN32(e);
        m_puesta = true;
        m_listo = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        SW_DEVICE_CREATE_INFO c{};
        c.cbSize = sizeof c;
        c.pszInstanceId = L"Pantallas";
        c.pszzHardwareIds = c.pszzCompatibleIds = PONTELLA_CONTROLADOR L"\0";
        c.pszDeviceDescription = L"Pantallas de Pontella";
        c.CapabilityFlags = SWDeviceCapabilitiesRemovable | SWDeviceCapabilitiesSilentInstall | SWDeviceCapabilitiesDriverRequired;
        HRESULT r = SwDeviceCreate(L"Pontella", L"HTREE\\ROOT\\0", &c, 0, nullptr, &creado, this, &m_dev);
        if (FAILED(r)) return r;
        const HANDLE q[] = {m_listo, fin};
        return WaitForMultipleObjects(2, q, FALSE, 20000) == WAIT_OBJECT_0 ? m_como : HRESULT_FROM_WIN32(ERROR_TIMEOUT);
    }

private:
    static void WINAPI creado(HSWDEVICE, HRESULT r, PVOID yo, PCWSTR)
    {
        static_cast<Pantallas *>(yo)->m_como = r;
        SetEvent(static_cast<Pantallas *>(yo)->m_listo);
    }
    HSWDEVICE m_dev = nullptr;
    HANDLE m_listo = nullptr;
    HRESULT m_como = E_FAIL;
    std::wstring m_antes;
    bool m_puesta = false;
};

// Waits until the operation completes, times out or shutdown is requested
bool esperar(HANDLE t, OVERLAPPED &o, BOOL ya, DWORD ms, DWORD *n)
{
    if (!ya && GetLastError() == ERROR_PIPE_CONNECTED) return true;
    if (!ya && GetLastError() != ERROR_IO_PENDING) return false;
    const HANDLE q[] = {o.hEvent, fin};
    if (WaitForMultipleObjects(2, q, FALSE, ms) != WAIT_OBJECT_0) { CancelIoEx(t, &o); GetOverlappedResult(t, &o, n, TRUE); return false; }
    return GetOverlappedResult(t, &o, n, FALSE);
}

DWORD atender()
{
    // Only interactive local session users, never over the network
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, FALSE};
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GRGW;;;IU)", SDDL_REVISION_1, &sa.lpSecurityDescriptor, nullptr)) return GetLastError();
    const HANDLE t = CreateNamedPipeW(PONTELLA_TUBO, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE, PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_REJECT_REMOTE_CLIENTS, 1, 256, 256, 0, &sa);
    LocalFree(sa.lpSecurityDescriptor);
    if (t == INVALID_HANDLE_VALUE) return GetLastError();
    OVERLAPPED o{};
    o.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    DWORD n = 0;
    // Idle for a while, shut down: Pontella starts it again when needed
    while (esperar(t, o, ConnectNamedPipe(t, &o), 60000, &n)) {
        char b[128]{};
        if (esperar(t, o, ReadFile(t, b, sizeof b - 1, nullptr, &o), 5000, &n)) {
            b[std::min<DWORD>(n, sizeof b - 1)] = 0;
            Pantallas p;
            const auto l = leer(b);
            const HRESULT r = l.empty() ? E_INVALIDARG : p.poner(l);
            const int k = sprintf_s(b, "%08lx", static_cast<unsigned long>(r));
            if (esperar(t, o, WriteFile(t, b, DWORD(k), nullptr, &o), 5000, &n) && SUCCEEDED(r)) esperar(t, o, ReadFile(t, b, sizeof b, nullptr, &o), INFINITE, &n); // until disconnect
        }
        DisconnectNamedPipe(t);
        if (WaitForSingleObject(fin, 0) == WAIT_OBJECT_0) break;
    }
    CloseHandle(o.hEvent);
    CloseHandle(t);
    return 0;
}

void decir(DWORD como, DWORD error = 0)
{
    SERVICE_STATUS s{SERVICE_WIN32_OWN_PROCESS, como, DWORD(como == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN : 0), error, 0, 0, DWORD(como == SERVICE_STOP_PENDING ? 10000 : 0)};
    SetServiceStatus(estado, &s);
}
DWORD WINAPI manda(DWORD c, DWORD, LPVOID, LPVOID)
{
    if (c == SERVICE_CONTROL_STOP || c == SERVICE_CONTROL_SHUTDOWN) { decir(SERVICE_STOP_PENDING); SetEvent(fin); }
    return c == SERVICE_CONTROL_STOP || c == SERVICE_CONTROL_SHUTDOWN || c == SERVICE_CONTROL_INTERROGATE ? NO_ERROR : ERROR_CALL_NOT_IMPLEMENTED;
}
void WINAPI servicio(DWORD, LPWSTR *)
{
    estado = RegisterServiceCtrlHandlerExW(PONTELLA_SERVICIO, &manda, nullptr);
    if (!estado) return;
    decir(SERVICE_RUNNING);
    decir(SERVICE_STOPPED, atender());
}

int falla(const wchar_t *que, DWORD e = GetLastError())
{
    fwprintf(stderr, L"%s: error 0x%08lx\n", que, e);
    return 1;
}
DWORD correr(std::wstring orden)
{
    wchar_t s[MAX_PATH];
    GetSystemDirectoryW(s, MAX_PATH);
    orden = L"\"" + std::wstring(s) + L"\\pnputil.exe\" " + orden;
    STARTUPINFOW i{};
    i.cb = sizeof i;
    PROCESS_INFORMATION p{};
    if (!CreateProcessW((std::wstring(s) + L"\\pnputil.exe").c_str(), orden.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &i, &p)) return GetLastError();
    WaitForSingleObject(p.hProcess, INFINITE);
    DWORD r = 0;
    GetExitCodeProcess(p.hProcess, &r);
    CloseHandle(p.hProcess);
    CloseHandle(p.hThread);
    return r;
}

// So Windows doesn't prompt whether to trust the driver's signer: trust it only while installing
class Confianza
{
public:
    explicit Confianza(const std::wstring &cat)
    {
        HCERTSTORE dentro = nullptr;
        HCRYPTMSG m = nullptr;
        if (!CryptQueryObject(CERT_QUERY_OBJECT_FILE, cat.c_str(), CERT_QUERY_CONTENT_FLAG_PKCS7_SIGNED, CERT_QUERY_FORMAT_FLAG_ALL, 0, nullptr, nullptr, nullptr, &dentro, &m, nullptr)) return;
        DWORD n = 0;
        if (CryptMsgGetParam(m, CMSG_SIGNER_CERT_INFO_PARAM, 0, nullptr, &n)) {
            std::vector<BYTE> b(n);
            CryptMsgGetParam(m, CMSG_SIGNER_CERT_INFO_PARAM, 0, b.data(), &n);
            const auto c = CertGetSubjectCertificateFromStore(dentro, X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, reinterpret_cast<CERT_INFO *>(b.data()));
            m_en = CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0, CERT_SYSTEM_STORE_LOCAL_MACHINE, L"TrustedPublisher");
            if (c && m_en) CertAddCertificateContextToStore(m_en, c, CERT_STORE_ADD_NEW, &m_c); // fails if already present: then it isn't ours
            if (c) CertFreeCertificateContext(c);
        }
        CryptMsgClose(m);
        CertCloseStore(dentro, 0);
    }
    ~Confianza() { if (m_c) CertDeleteCertificateFromStore(m_c); if (m_en) CertCloseStore(m_en, 0); }
private:
    HCERTSTORE m_en = nullptr;
    PCCERT_CONTEXT m_c = nullptr;
};

void parar(SC_HANDLE s)
{
    SERVICE_STATUS e{};
    ControlService(s, SERVICE_CONTROL_STOP, &e);
    for (int i = 0; i < 100 && QueryServiceStatus(s, &e) && e.dwCurrentState != SERVICE_STOPPED; ++i) Sleep(100);
}

const wchar_t *Camara = L"SOFTWARE\\Classes\\CLSID\\" PONTELLA_CAMARA;

int instalar()
{
    // The virtual camera needs no more than this: Pontella creates it on connect (Windows 11 only)
    const auto dll = carpeta() + L"\\pontella-camara.dll", en = std::wstring(Camara) + L"\\InprocServer32";
    if (RegSetKeyValueW(HKEY_LOCAL_MACHINE, en.c_str(), nullptr, REG_SZ, dll.c_str(), DWORD((dll.size() + 1) * sizeof(wchar_t))) || RegSetKeyValueW(HKEY_LOCAL_MACHINE, en.c_str(), L"ThreadingModel", REG_SZ, L"Both", 10)) fwprintf(stderr, L"La cámara virtual no se ha podido registrar.\n");
    const auto c = carpeta() + L"\\controlador\\";
    {
        const Confianza vale(c + L"MttVDD.cat");
        const DWORD e = correr(L"/add-driver \"" + c + L"MttVDD.inf\"");
        if (e && e != ERROR_NO_MORE_ITEMS && e != ERROR_SUCCESS_REBOOT_REQUIRED) return falla(L"El controlador de pantallas", e); // 259: already installed
    }
    const SC_HANDLE m = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CREATE_SERVICE);
    if (!m) return falla(L"Los servicios");
    const auto ruta = L"\"" + carpeta() + L"\\pontella-pantallas.exe\"";
    SC_HANDLE s = OpenServiceW(m, PONTELLA_SERVICIO, SERVICE_ALL_ACCESS);
    if (s) { parar(s); ChangeServiceConfigW(s, SERVICE_NO_CHANGE, SERVICE_DEMAND_START, SERVICE_NO_CHANGE, ruta.c_str(), nullptr, nullptr, nullptr, nullptr, nullptr, nullptr); }
    else s = CreateServiceW(m, PONTELLA_SERVICIO, L"Pantallas de Pontella", SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS, SERVICE_DEMAND_START, SERVICE_ERROR_NORMAL, ruta.c_str(), nullptr, nullptr, nullptr, nullptr, nullptr);
    if (!s) return falla(L"El servicio");
    wchar_t d[] = L"Crea los monitores virtuales de Pontella mientras se usan los de otro equipo.";
    SERVICE_DESCRIPTIONW t{d};
    ChangeServiceConfig2W(s, SERVICE_CONFIG_DESCRIPTION, &t);
    // Like any other service, plus interactive users can start it
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;;CCLCSWRPWPDTLOCRRC;;;SY)(A;;CCDCLCSWRPWPDTLOCRSDRCWDWO;;;BA)(A;;CCLCSWRPLOCRRC;;;IU)(A;;CCLCSWLOCRRC;;;SU)", SDDL_REVISION_1, &sd, nullptr) || !SetServiceObjectSecurity(s, DACL_SECURITY_INFORMATION, sd)) return falla(L"Los permisos del servicio");
    LocalFree(sd);
    CloseServiceHandle(s);
    CloseServiceHandle(m);
    return 0;
}
int quitar()
{
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, Camara);
    const SC_HANDLE m = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!m) return falla(L"Los servicios");
    if (const SC_HANDLE s = OpenServiceW(m, PONTELLA_SERVICIO, SERVICE_ALL_ACCESS)) {
        parar(s);
        DeleteService(s);
        CloseServiceHandle(s);
    }
    CloseServiceHandle(m);
    // Leave the driver behind: it is third-party and another program may use it. Without the service it does nothing
    return 0;
}
}

int wmain(int n, wchar_t **v)
{
    const std::wstring que = n > 1 ? v[1] : L"";
    if (que == L"--instalar") return instalar();
    if (que == L"--quitar") return quitar();
    fin = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    wchar_t nombre[] = PONTELLA_SERVICIO;
    const SERVICE_TABLE_ENTRYW t[] = {{nombre, &servicio}, {nullptr, nullptr}};
    if (StartServiceCtrlDispatcherW(t)) return 0;
    fwprintf(stderr, L"Es el servicio de pantallas de Pontella. Uso: pontella-pantallas --instalar | --quitar\n");
    return 1;
}
