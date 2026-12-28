#include "destino_linux.h"
bool Destino::hay()
{
#ifdef PUENTE_KDE
    if (hayKwin()) return true;
#endif
    return hayGnome();
}
std::unique_ptr<Destino> Destino::crear(const QString &carpeta)
{
#ifdef PUENTE_KDE
    if (hayKwin()) return destinoKwin(carpeta);
#endif
    if (hayGnome()) return destinoGnome(carpeta);
    return nullptr;
}
