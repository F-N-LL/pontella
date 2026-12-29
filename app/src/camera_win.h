#pragma once
// Shared between Pontella and the virtual camera DLL, which Windows loads in its own service
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#define PONTELLA_CAMERA_CLSID L"{5DB3B444-10B5-4BE2-88B4-774156B90866}"
constexpr CLSID CameraClsid = {0x5db3b444, 0x10b5, 0x4be2, {0x88, 0xb4, 0x77, 0x41, 0x56, 0xb9, 0x08, 0x66}};
// Created by the DLL while an app uses the camera; Pontella writes to it. "Local" is for tests only
// Shared memory names kept for compatibility with installed virtual camera DLL
constexpr const wchar_t *CameraSharedMem[] = {L"Global\\PontellaCamara", L"Local\\PontellaCamara"};
struct CameraFrames {
    static constexpr int Width = 1280, Height = 720, Bytes = Width * Height * 3 / 2;
    volatile LONG64 requested; // when the DLL last requested a frame (GetTickCount64)
    volatile LONG64 written;   // when Pontella last wrote
    volatile LONG ready;       // which buffer is complete
    BYTE nv12[3][Bytes];
};
