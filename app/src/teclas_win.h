#pragma once
// La posición física de cada tecla, entre Windows y evdev. La distribución (la ñ, los acentos) la pone el equipo que se usa
#include <QHash>

// Las que Windows no distingue bien por su posición, por código virtual
inline const QHash<quint32, quint16> &teclasPorVk()
{
    static const QHash<quint32, quint16> t{{0x13, 119}, {0x90, 69}, {0x2C, 99}, {0xAD, 113}, {0xAE, 114}, {0xAF, 115}, {0xB0, 163}, {0xB1, 165}, {0xB2, 166}, {0xB3, 164}};
    return t;
}
// Las que llevan E0 delante
inline const QHash<quint32, quint16> &teclasExtra()
{
    static const QHash<quint32, quint16> t{{0x1C, 96}, {0x1D, 97}, {0x35, 98}, {0x37, 99}, {0x38, 100}, {0x47, 102}, {0x48, 103}, {0x49, 104}, {0x4B, 105}, {0x4D, 106}, {0x4F, 107},
        {0x50, 108}, {0x51, 109}, {0x52, 110}, {0x53, 111}, {0x5B, 125}, {0x5C, 126}, {0x5D, 127}, {0x36, 54}, {0x45, 69}, {0x46, 119},
        {0x10, 165}, {0x19, 163}, {0x20, 113}, {0x21, 140}, {0x22, 164}, {0x24, 166}, {0x2E, 114}, {0x30, 115}};
    return t;
}
inline quint16 aEvdev(quint32 vk, quint32 scan, bool ext)
{
    if (const auto c = teclasPorVk().value(vk)) return c;
    if (ext) return teclasExtra().value(scan);
    return scan >= 1 && scan <= 0x58 ? quint16(scan) : 0;
}
struct TeclaWin { quint16 vk = 0, scan = 0; bool ext = false; }; // con vk, manda el código virtual
inline TeclaWin deEvdev(quint16 c)
{
    for (auto i = teclasPorVk().begin(); i != teclasPorVk().end(); ++i) if (i.value() == c) return {quint16(i.key()), 0, i.key() != 0x13 && i.key() != 0x90};
    if (c == 54) return {0, 0x36, false}; // el Mayús derecho, con o sin E0, es el mismo
    for (auto i = teclasExtra().begin(); i != teclasExtra().end(); ++i) if (i.value() == c) return {0, quint16(i.key()), true};
    if (c >= 1 && c <= 0x58) return {0, c, false};
    return {};
}
