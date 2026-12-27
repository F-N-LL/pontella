#include "ventana.h"
#include <QApplication>
#include <QCommandLineParser>
#include <QMessageBox>

int main(int c, char **v)
{
    QApplication a(c, v);
    QApplication::setApplicationName("Puente");
    QApplication::setApplicationVersion(PUENTE_VERSION);
    QCommandLineParser p;
    p.addHelpOption();
    p.addVersionOption();
    const QCommandLineOption carpeta("carpeta", "Pruebas: dónde guardar la identidad y los equipos.", "ruta"), puerto("puerto", "Pruebas: puerto en el que escuchar.", "n", QString::number(Red::Puerto));
    p.addOptions({carpeta, puerto});
    p.process(a);

    Identidad yo(p.value(carpeta));
    QString error;
    if (!yo.preparar(&error)) { QMessageBox::critical(nullptr, "Puente", error); return 1; }
    Red red(&yo);
    if (!red.escuchar(p.value(puerto).toUShort())) {
        QMessageBox::critical(nullptr, "Puente", QCoreApplication::translate("main", "Puente ya está abierto, u otro programa usa el puerto %1.").arg(p.value(puerto)));
        return 1;
    }
    red.anunciarse(true);
    Ventana w(&yo, &red);
    w.show();
    return a.exec();
}
