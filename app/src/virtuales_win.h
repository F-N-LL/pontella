#pragma once
// Los monitores virtuales de Windows los pone un controlador aparte. Esto es lo único que depende de cuál sea.
#include "monitor.h"
#include <QStringList>
#include <memory>

class Virtuales
{
public:
    virtual ~Virtuales() = default; // los quita
    static bool hay();
    static std::unique_ptr<Virtuales> crear();
    // Los pide; tardan un momento en aparecer
    virtual bool poner(const QList<Monitor> &l, QString *error) = 0;
    // Sus nombres (\\.\DISPLAY5), en el mismo orden; vacío mientras falte alguno
    virtual QStringList nombres() const = 0;
};
