#pragma once
// What the LENDING computer does: grabs its keyboard and mouse while working on the other one.
// One implementation per system: capture_win.cpp and capture_linux.cpp.
#include "monitor.h"
#include <QObject>
#include <memory>
#include <utility>
class QWindow;
class ClipboardBackend;

class Capture : public QObject
{
    Q_OBJECT
public:
    using QObject::QObject;
    static bool available();
    static bool supportsBothCtrl(); // can both Ctrl keys also switch over, or only switch back?
    static std::unique_ptr<Capture> create();
    static QList<Monitor> monitors();
    virtual bool start(const Monitor &primary) = 0;
    virtual void stop() = 0;
    virtual void switchControl(bool remote) = 0; // to the other peer, or back
    virtual void hideCursor() {}
    virtual void setWindows(const QList<QWindow *> &) {}     // the windows covering the monitors
    virtual ClipboardBackend *clipboardBackend() { return nullptr; } // if the clipboard runs on its own; valid until stop()
Q_SIGNALS:
    void mouseMoved(int dx, int dy);
    void mouseButton(quint16 evdev, bool pressed);
    void mouseWheel(int v, int h);
    void keyEvent(quint16 evdev, bool pressed);
    void controlChanged(bool remote);
};

// For tests: switches peer, touches nothing
class NullCapture : public Capture
{
public:
    bool start(const Monitor &) override { return true; }
    void stop() override {}
    void switchControl(bool remote) override { if (std::exchange(m_remote, remote) != remote) Q_EMIT controlChanged(remote); }
private:
    bool m_remote = false;
};
