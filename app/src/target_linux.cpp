#include "target_linux.h"
bool Target::available()
{
#ifdef PONTELLA_KDE
    if (hasKwin()) return true;
#endif
    return hasGnome();
}
std::unique_ptr<Target> Target::create(const QString &dir)
{
#ifdef PONTELLA_KDE
    if (hasKwin()) return createKwinTarget(dir);
#endif
    if (hasGnome()) return createGnomeTarget(dir);
    return nullptr;
}
