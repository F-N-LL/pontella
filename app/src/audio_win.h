#pragma once
// WASAPI, for lending (devices_win.cpp) and using (devices_win_use.cpp)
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
inline QString fromWide(LPCWSTR t) { return QString::fromWCharArray(t); }
QString defaultDevice(EDataFlow flow, ERole role, ComPtr<IMMDevice> *out = nullptr);
enum class AudioMode { Render, Capture, Loopback };
// "find" returns the active device's ID (and device); empty if none. Returns when "stop" is set
void audioLoop(const std::atomic<bool> &stop, AudioMode mode, const std::function<QString(ComPtr<IMMDevice> *)> &find, WORD channels, bool isFloat,
               const std::function<bool(IUnknown *, UINT32)> &chunk, const std::function<bool(IAudioClient *)> &onOpen, const std::function<void()> &onClose = {});
