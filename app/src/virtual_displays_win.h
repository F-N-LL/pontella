#pragma once
// Windows virtual monitors are provided by a separate driver. This is the only file that depends on which one.
#include "monitor.h"
#include <QStringList>
#include <memory>

class VirtualDisplays
{
public:
    virtual ~VirtualDisplays() = default; // removes them
    static bool available();
    static std::unique_ptr<VirtualDisplays> create();
    // Requests them; they take a moment to appear
    virtual bool request(const QList<Monitor> &l, QString *error) = 0;
    // Their names (\\.\DISPLAY5), in the same order; empty while any is still missing
    virtual QStringList names() const = 0;
};
