#pragma once
// Copia lo que se ve en un monitor de este Windows y lo comprime, en su propio hilo
#include <QMutex>
#include <QObject>
#include <QSize>
#include <atomic>
#include <thread>

class VideoWin : public QObject
{
    Q_OBJECT
public:
    VideoWin(const QString &monitor, QSize tam = {}); // «\\.\DISPLAY5»; sin tamaño, el que tenga en cada momento
    ~VideoWin() override;
    void ver(bool si) { m_completa = si; m_ver = si; }
    void pausar(bool si) { m_pausa = si; }
Q_SIGNALS:
    void paquete(bool completa, const QByteArray &h264); // desde el otro hilo
private:
    void trabajar();
    const QString m_monitor;
    const QSize m_tam;
    std::atomic<bool> m_fin = false, m_ver = false, m_pausa = false, m_completa = false;
    std::thread m_hilo;
};
