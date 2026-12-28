#pragma once
// WASAPI, para prestar (aparatos_win.cpp) y para usar (aparatos_win_usa.cpp)
#include <QString>
#include <atomic>
#include <functional>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <cguid.h> // antes que los de sonido, que redefinen GUID_NULL
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>
using Microsoft::WRL::ComPtr;

struct Com { // cada hilo, el suyo
    const HRESULT r = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ~Com() { if (SUCCEEDED(r)) CoUninitialize(); }
};
inline QString texto(LPCWSTR t) { return QString::fromWCharArray(t); }
QString porDefecto(EDataFlow que, ERole papel, ComPtr<IMMDevice> *cual = nullptr);
enum class ModoSonido { Suena, Micro, LoQueSuena };
// «buscar» da el identificador del aparato que toca ahora (y el aparato); vacío si no hay. Vuelve cuando «fin»
void bucleSonido(const std::atomic<bool> &fin, ModoSonido modo, const std::function<QString(ComPtr<IMMDevice> *)> &buscar, WORD canales, bool flotante,
                 const std::function<bool(IUnknown *, UINT32)> &tanda, const std::function<bool(IAudioClient *)> &abierto, const std::function<void()> &aparte = {});
