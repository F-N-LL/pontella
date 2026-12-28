#include "ventana.h"
#ifdef Q_OS_WIN
#include "virtuales_win.h"
#endif
#include <QApplication>
#include <cstdio>
#include <cstdlib>
#include <QCommandLineParser>
#include <QMessageBox>
#include <QTextStream>

static int puente(QApplication &a)
{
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
        if (QSslSocket::activeBackend() != "openssl") QSslSocket::setActiveBackend("openssl");
        QTextStream dice(stdout);
        dice << "cifrado: " << (QSslSocket::supportsSsl() ? QSslSocket::activeBackend() + ", " + QSslSocket::sslLibraryVersionString() : QString("no")) << "\nprestar monitores: " << (Captura::hay() ? "sí" : "no");
        const bool usa = Destino::hay();
        dice << "\nusar los de otro: " << (!usa ? "no" : Destino::crear(yo.carpeta())->permiso() ? "sí" : "falta el permiso del sistema: hay que instalarlo, no solo abrirlo") << Qt::endl;
#ifdef Q_OS_WIN
        dice << "crear pantallas nuevas: " << (Virtuales::hay() ? "sí" : "no, falta el servicio; solo replicar") << Qt::endl;
#endif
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
    if (!piezas.oculta) {
        piezas.altavoces = &Altavoces::crear;
        piezas.microfono = &Microfono::crear;
        piezas.camara = [&yo] { return Camara::crear(yo.camara()); };
        piezas.sonidoVirtual = [&yo] { return SonidoVirtual::crear(yo.carpeta()); };
        piezas.camaraVirtual = [&yo] { return CamaraVirtual::crear(yo.carpeta()); };
        piezas.portapapeles = piezas.wifiRapido = true;
    }
    if (piezas.oculta) piezas.captura = [] { return std::make_unique<CapturaNula>(); };
    Ventana w(&yo, &red, piezas);
    w.show();
    return a.exec();
}

int main(int c, char **v)
{
    QApplication a(c, v);
    const int r = puente(a);
#ifdef PUENTE_KDE
    // Todo lo nuestro ya está cerrado. KGuiAddons (6.33) se queda colgado al destruir su portapapeles: no se le deja
    fflush(nullptr);
    _Exit(r);
#endif
    return r;
}
