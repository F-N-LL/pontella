#include "ventana.h"
#include <QApplication>
#include <QCommandLineParser>
#include <QMessageBox>
#include <QTextStream>

int main(int c, char **v)
{
    QApplication a(c, v);
    QApplication::setApplicationName("Puente");
    QGuiApplication::setDesktopFileName("org.puente.Puente");
    QApplication::setApplicationVersion(PUENTE_VERSION);
    QCommandLineParser p;
    p.addHelpOption();
    p.addVersionOption();
    const QCommandLineOption carpeta("carpeta", "Pruebas: dónde guardar la identidad y los equipos.", "ruta"), puerto("puerto", "Pruebas: puerto en el que escuchar.", "n", QString::number(Red::Puerto));
    const QCommandLineOption oculto("oculto", "Pruebas: ventanas fuera de la vista y sin tocar el teclado ni el ratón.");
    const QCommandLineOption comprobar("comprobar", "Dice qué puede hacer este equipo y termina.");
    p.addOptions({carpeta, puerto, oculto, comprobar});
    p.process(a);

    Identidad yo(p.value(carpeta));
    if (p.isSet(comprobar)) {
        QSslSocket::setActiveBackend("openssl");
        QTextStream dice(stdout);
        dice << "cifrado: " << (QSslSocket::supportsSsl() ? QSslSocket::activeBackend() + ", " + QSslSocket::sslLibraryVersionString() : QString("no")) << "\nprestar monitores: " << (Captura::hay() ? "sí" : "no");
        const bool usa = Destino::hay();
        dice << "\nusar los de otro: " << (!usa ? "no" : Destino::crear(yo.carpeta())->permiso() ? "sí" : "falta el permiso de KDE: hay que instalarlo con instalar-kde.sh") << Qt::endl;
        return 0;
    }
    QString error;
    if (!yo.preparar(&error)) { QMessageBox::critical(nullptr, "Puente", error); return 1; }
    Red red(&yo);
    if (!red.escuchar(p.value(puerto).toUShort())) {
        QMessageBox::critical(nullptr, "Puente", QCoreApplication::translate("main", "Puente ya está abierto, u otro programa usa el puerto %1.").arg(p.value(puerto)));
        return 1;
    }
    red.puede(Captura::hay(), Destino::hay());
    red.anunciarse(true);
    Sesion::Piezas piezas;
    piezas.destino = [&yo] { return Destino::crear(yo.carpeta()); };
    piezas.oculta = p.isSet(oculto);
    if (piezas.oculta) piezas.captura = [] { return std::make_unique<CapturaNula>(); };
    Ventana w(&yo, &red, piezas);
    w.show();
    return a.exec();
}
