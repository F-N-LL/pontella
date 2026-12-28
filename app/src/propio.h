#pragma once
// En quien usa: avisa de que su dueño ha tocado su propio ratón, trackpad o teclado. Lo que manda el otro equipo no cuenta.
// Solo dice que ha pasado: ni qué tecla ni adónde va el puntero.
#include <QObject>
#include <memory>

class ManoPropia : public QObject
{
    Q_OBJECT
public:
    using QObject::QObject;
    static std::unique_ptr<ManoPropia> crear(); // nulo si el sistema no lo permite
Q_SIGNALS:
    void usada(); // al empezar, y varias veces por segundo mientras siga
};
#ifdef Q_OS_LINUX
QString dosCtrl(); // dónde está pontella-dosctrl; vacío si no está
#endif
