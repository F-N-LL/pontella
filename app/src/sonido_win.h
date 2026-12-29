#pragma once
// WASAPI, for lending (aparatos_win.cpp) and using (aparatos_win_usa.cpp)
#include <QString>
#include <atomic>
#include <functional>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <cguid.h> // before audio headers, which redefine GUID_NULL
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>
using Microsoft::WRL::ComPtr;

struct Com { // one per thread
    const HRESULT r = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ~Com() { if (SUCCEEDED(r)) CoUninitialize(); }
};
inline QString texto(LPCWSTR t) { return QString::fromWCharArray(t); }
QString porDefecto(EDataFlow que, ERole papel, ComPtr<IMMDevice> *cual = nullptr);
enum class ModoSonido { Suena, Micro, LoQueSuena };
// "buscar" returns the active device's ID (and device); empty if none. Returns when "fin" is set
void bucleSonido(const std::atomic<bool> &fin, ModoSonido modo, const std::function<QString(ComPtr<IMMDevice> *)> &buscar, WORD canales, bool flotante,
                 const std::function<bool(IUnknown *, UINT32)> &tanda, const std::function<bool(IAudioClient *)> &abierto, const std::function<void()> &aparte = {});
