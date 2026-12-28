#pragma once
// Lo que comparten Pontella y la DLL de la cámara virtual, que Windows carga en un servicio suyo
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#define PONTELLA_CAMARA L"{5DB3B444-10B5-4BE2-88B4-774156B90866}"
constexpr CLSID ClsidCamara = {0x5db3b444, 0x10b5, 0x4be2, {0x88, 0xb4, 0x77, 0x41, 0x56, 0xb9, 0x08, 0x66}};
// La crea la DLL mientras un programa usa la cámara; Pontella escribe en ella. «Local» solo es para las pruebas
constexpr const wchar_t *MemoriaCamara[] = {L"Global\\PontellaCamara", L"Local\\PontellaCamara"};
struct Fotogramas {
    static constexpr int An = 1280, Al = 720, Bytes = An * Al * 3 / 2;
    volatile LONG64 pide;  // cuándo ha pedido imagen la DLL por última vez (GetTickCount64)
    volatile LONG64 llega; // cuándo ha escrito Pontella
    volatile LONG cual;    // la que está entera
    BYTE nv12[3][Bytes];
};
