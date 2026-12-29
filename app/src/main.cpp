#include "language.h"
#include "notify.h"
#include "window.h"
#ifdef Q_OS_WIN
#include "virtual_displays_win.h"
#endif
#include <QApplication>
#include <QCommandLineParser>
#include <QMessageBox>
#include <QProcess>
#include <QTextStream>
#include <cstdio>
#include <cstdlib>

struct Strings { Q_DECLARE_TR_FUNCTIONS(Strings) };

static int runPontella(QApplication &a)
{
    QApplication::setApplicationName("Pontella");
    QGuiApplication::setDesktopFileName("io.github.paell0.Pontella");
    QApplication::setApplicationVersion(PONTELLA_VERSION);
    // Language goes first: help text is translated too
    const auto args = QCoreApplication::arguments();
    QString lang;
    // Spanish CLI flag aliases kept alongside English ones for compatibility
    for (int i = 1; i < args.size(); ++i) for (const QString o : {"--lang", "--idioma"}) {
        if (args[i] == o) lang = args.value(i + 1);
        else if (args[i].startsWith(o + '=')) lang = args[i].mid(o.size() + 1);
    }
    Language::apply(lang);
    QCommandLineParser p;
    p.addHelpOption();
    p.addVersionOption();
    const QCommandLineOption dirOpt({"dir", "carpeta"}, Strings::tr("Pruebas: dónde guardar la identidad y los equipos."), Strings::tr("ruta"));
    const QCommandLineOption portOpt({"port", "puerto"}, Strings::tr("Pruebas: puerto en el que escuchar."), "n", QString::number(Network::Port));
    const QCommandLineOption hiddenOpt({"hidden", "oculto"}, Strings::tr("Pruebas: ventanas fuera de la vista y sin tocar el teclado ni el ratón."));
    const QCommandLineOption checkOpt({"check", "comprobar"}, Strings::tr("Dice qué puede hacer este equipo y termina."));
    const QCommandLineOption langOpt({"lang", "idioma"}, Strings::tr("Idioma de la aplicación, en vez del idioma del sistema: es o en."), "es|en");
    p.addOptions({dirOpt, portOpt, hiddenOpt, checkOpt, langOpt});
    p.process(a);

    Identity self(p.value(dirOpt));
    if (p.isSet(checkOpt)) {
        if (QSslSocket::activeBackend() != "openssl") QSslSocket::setActiveBackend("openssl");
        QTextStream out(stdout);
        out << Strings::tr("cifrado: ") << (QSslSocket::supportsSsl() ? QSslSocket::activeBackend() + ", " + QSslSocket::sslLibraryVersionString() : Strings::tr("no")) << "\n" << Strings::tr("prestar monitores: ") << (Capture::available() ? Strings::tr("sí") : Strings::tr("no"));
        const bool canUse = Target::available();
        out << "\n" << Strings::tr("usar los de otro: ") << (!canUse ? Strings::tr("no") : Target::create(self.dir())->hasPermission() ? Strings::tr("sí") : Strings::tr("falta el permiso del sistema: hay que instalarlo, no solo abrirlo")) << Qt::endl;
#ifdef Q_OS_WIN
        out << Strings::tr("crear pantallas nuevas: ") << (VirtualDisplays::available() ? Strings::tr("sí") : Strings::tr("no, falta el servicio; solo replicar")) << Qt::endl;
#endif
        return 0;
    }
    QString error;
    if (!self.prepare(&error)) { QMessageBox::critical(nullptr, "Pontella", error); return 1; }
    Network net(&self);
    if (!net.listen(p.value(portOpt).toUShort())) {
        QMessageBox::critical(nullptr, "Pontella", Strings::tr("Pontella ya está abierto, u otro programa usa el puerto %1.").arg(p.value(portOpt)));
        return 1;
    }
    net.setCapabilities(Capture::available(), Target::available());
    net.announce(true);
    Session::Parts parts;
    parts.target = [&self] { return Target::create(self.dir()); };
    parts.hidden = p.isSet(hiddenOpt);
    if (!parts.hidden) {
        parts.speakers = &AudioOutput::create;
        parts.microphone = &AudioInput::create;
        parts.camera = [&self] { return Camera::create(self.camera()); };
        parts.virtualAudio = [&self] { return VirtualAudio::create(self.dir()); };
        parts.virtualCamera = [&self] { return VirtualCamera::create(self.dir()); };
        parts.localInput = &LocalInput::create;
        parts.clipboard = parts.fastWifi = true;
        parts.notify = &notifySystem;
    }
    if (parts.hidden) parts.capture = [] { return std::make_unique<NullCapture>(); };
    Updater updater(parts.hidden ? QString() : Updater::installedPackage());
    Window w(&self, &net, parts, &updater);
    updater.setEnabled(self.checkUpdates());
    w.show();
    return a.exec();
}

int main(int argc, char **argv)
{
    QApplication a(argc, argv);
    const QString exe = QCoreApplication::applicationFilePath(); // beforehand: when updating, the running executable has already been replaced
    const int r = runPontella(a);
    if (r == Updater::RestartExitCode) QProcess::startDetached(exe, QCoreApplication::arguments().mid(1)); // the new one is in place
#ifdef PONTELLA_KDE
    // Everything of ours is already closed. KGuiAddons (6.33) hangs while destroying its clipboard: skip cleanup
    fflush(nullptr);
    _Exit(r);
#endif
    return r;
}
