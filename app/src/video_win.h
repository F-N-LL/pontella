#pragma once
// Captures what is shown on a local Windows monitor and encodes it, on its own thread
#include <QMutex>
#include <QObject>
#include <QSize>
#include <atomic>
#include <thread>

class VideoWin : public QObject
{
    Q_OBJECT
public:
    VideoWin(const QString &monitor, QSize tam = {}); // "\\.\DISPLAY5"; without size, uses whatever it has at the moment
    ~VideoWin() override;
    void ver(bool si) { m_completa = si; m_ver = si; }
    void pausar(bool si) { m_pausa = si; }
Q_SIGNALS:
    void paquete(bool completa, const QByteArray &h264); // from the other thread
private:
    void trabajar();
    const QString m_monitor;
    const QSize m_tam;
    std::atomic<bool> m_fin = false, m_ver = false, m_pausa = false, m_completa = false;
    std::thread m_hilo;
};
