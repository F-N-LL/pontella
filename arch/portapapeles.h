#pragma once
// One shared clipboard for both computers: text, images and copied files
#include <QObject>
#include <QTimer>
class QMimeData;
class Portapapeles : public QObject
{
    Q_OBJECT
public:
    explicit Portapapeles(QObject *padre = nullptr);
    void compartir(bool si) { m_activo = si; }
    void recibir(const QByteArray &d); // copied on the PC
Q_SIGNALS:
    void copiado(const QByteArray &d); // copied here
private:
    void leer();
    bool m_activo = false;
    QTimer m_espera;
    QByteArray m_ultimo; // hash of the last transfer, to prevent bounce-back
};
