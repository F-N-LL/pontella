#pragma once
// A lent monitor: a window covering it completely and displaying incoming video. Decodes and renders on its own thread.
#include "monitor.h"
#include <QMutex>
#include <QSize>
#include <QWaitCondition>
#include <QWindow>
#include <atomic>
#include <deque>
#include <memory>
#include <thread>
struct AVFrame;
struct wl_callback;

// H.264 to frames, using hardware if available. Never buffers ahead: one frame in, that same frame out.
class Decoder
{
public:
    explicit Decoder(bool tryHardware = true);
    ~Decoder();
    // The frame (NV12 or YUV420P, in memory) stays valid until the next call; null if none came out
    const AVFrame *decode(const QByteArray &h264, bool *error);
    bool usesHardware() const { return m_hw; }
private:
    struct Impl;
    std::unique_ptr<Impl> d;
    bool m_hw = false;
};

class DisplayWindow : public QWindow
{
    Q_OBJECT
public:
    DisplayWindow(int n, const Monitor &m, bool hidden);
    ~DisplayWindow() override;
    void pushFrame(bool keyframe, const QByteArray &h264);
    void setShown(bool on);
    QSize videoSize() const { return {m_vw, m_vh}; } // size of the incoming video; empty if nothing has arrived yet
    struct Stats { int frames = 0; double ms = 0; bool hw = false; QRgb center = 0; QSize size; };
    Stats stats(); // since last time
Q_SIGNALS:
    void firstFrame();     // there is something to show
    void keyframeNeeded(); // incoming stream isn't understood: need a keyframe
protected:
    void exposeEvent(QExposeEvent *) override;
    bool nativeEvent(const QByteArray &type, void *message, qintptr *result) override;
private:
    void run();
    void requestFrame();
    void moveToMonitor();
    struct Packet { bool keyframe; QByteArray data; };
    const int m_n;
    const Monitor m_mon;
    const bool m_hidden;
    std::atomic<int> m_vw = 0, m_vh = 0;
    std::atomic<bool> m_shown = false, m_stop = false;
    bool m_repaint = false, m_free = false, m_pendingFrame = false, m_waiting = true;
    QMutex m_mu, m_painting; // the second: prevent the window from disappearing mid-paint
    QWaitCondition m_cond;
    wl_callback *m_frameCb = nullptr; // on Wayland, the next frame to be requested by the compositor
    std::deque<Packet> m_queue;
    Stats m_stats;
    std::unique_ptr<class QOpenGLContext> m_gl;
    std::thread m_thread;
};
