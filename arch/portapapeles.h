#pragma once
// Un solo portapapeles para los dos equipos: texto, imágenes y archivos copiados
#include <QObject>
#include <QTimer>
class QMimeData;
class Portapapeles : public QObject
{
    Q_OBJECT
public:
    explicit Portapapeles(QObject *padre = nullptr);
    void compartir(bool si) { m_activo = si; }
    void recibir(const QByteArray &d); // lo copiado en el PC
Q_SIGNALS:
    void copiado(const QByteArray &d); // lo copiado aquí
private:
    void leer();
    bool m_activo = false;
    QTimer m_espera;
    QByteArray m_ultimo; // huella de lo último que ha pasado, para que no rebote
};
