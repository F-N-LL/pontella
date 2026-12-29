// On Wayland no app sees input outside its windows: pontella-dosctrl reads the real devices and reports it.
// Input from the peer enters through the compositor and bypasses them.
#include "propio.h"
#include <QFile>
#include <QProcess>

// From the package or from instalar-sistema.sh
QString dosCtrl()
{
    for (const char *p : {"/usr/lib/pontella/pontella-dosctrl", "/usr/local/bin/pontella-dosctrl"}) if (QFile::exists(p)) return p;
    return {};
}

namespace {
class ManoLinux : public ManoPropia
{
public:
    ManoLinux()
    {
        connect(&m_p, &QProcess::readyReadStandardOutput, this, [this] { m_p.readAllStandardOutput(); Q_EMIT usada(); });
        m_p.start(dosCtrl(), {"actividad"});
    }
    ~ManoLinux() override
    {
        m_p.disconnect(this);
        m_p.closeWriteChannel();
        if (m_p.state() != QProcess::NotRunning && !m_p.waitForFinished(500)) m_p.kill();
    }
    bool vale() { return m_p.waitForStarted(1000); }
private:
    QProcess m_p;
};
}

std::unique_ptr<ManoPropia> ManoPropia::crear()
{
    if (dosCtrl().isEmpty()) return nullptr;
    auto m = std::make_unique<ManoLinux>();
    if (!m->vale()) return nullptr;
    return m;
}
