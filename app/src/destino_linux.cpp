#include "destino_linux.h"
bool Destino::hay()
{
#ifdef PONTELLA_KDE
    if (hayKwin()) return true;
#endif
    return hayGnome();
}
std::unique_ptr<Destino> Destino::crear(const QString &carpeta)
{
#ifdef PONTELLA_KDE
    if (hayKwin()) return destinoKwin(carpeta);
#endif
    if (hayGnome()) return destinoGnome(carpeta);
    return nullptr;
}
