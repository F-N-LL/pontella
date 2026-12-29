#pragma once
// Windows virtual monitors are provided by a separate driver. This is the only file that depends on which one.
#include "monitor.h"
#include <QStringList>
#include <memory>

class Virtuales
{
public:
    virtual ~Virtuales() = default; // removes them
    static bool hay();
    static std::unique_ptr<Virtuales> crear();
    // Requests them; they take a moment to appear
    virtual bool poner(const QList<Monitor> &l, QString *error) = 0;
    // Their names (\\.\DISPLAY5), in the same order; empty while any is still missing
    virtual QStringList nombres() const = 0;
};
