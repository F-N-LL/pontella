#include "pantalla.h"
#include "ventana.h"
#include <QApplication>
#include <QCheckBox>
#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QPushButton>
#include <QSignalSpy>
#include <QStackedWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QtEndian>
#include <QScopeGuard>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
extern "C" {
#include <libavutil/frame.h>
}

// Dos equipos en la misma máquina, cada uno con su carpeta y solo por 127.0.0.1
struct Lado {
    QTemporaryDir carpeta;
    Identidad yo{carpeta.path()};
    Red red{&yo};
    QString codigo;
    bool peticion = false, abierta = false, emparejado = false;
    QList<Enlace::Fin> fines;
    Lado()
    {
        QString e;
        if (!yo.preparar(&e) || !red.escuchar(0, true)) qFatal("%s", qPrintable(e));
        QObject::connect(&red, &Red::codigo, [this](const QString &n) { codigo = n; });
        QObject::connect(&red, &Red::peticion, [this] { peticion = true; });
        QObject::connect(&red, &Red::abierta, [this] { abierta = true; });
        QObject::connect(&red, &Red::emparejado, [this] { emparejado = true; });
        QObject::connect(&red, &Red::cerrada, [this](Enlace::Fin f) { fines << f; });
    }
};

// Sistema de mentira: apunta lo que le piden
struct DestinoFalso : Destino {
    QStringList *hecho;
    explicit DestinoFalso(QStringList *h) : hecho(h) {}
    bool permiso() override { return true; }
    bool abrir(const QList<Monitor> &l, QString *e) override { *hecho << QString("abrir %1").arg(l.size()); *e = "no quiero"; return l[0].w != 666; }
    void cerrar() override { *hecho << "cerrar"; }
    void ver(int n) override
    {
        *hecho << QString("ver %1").arg(n);
        QFile f(QFINDTESTDATA("color.h264"));
        // Solo la primera imagen: hasta el segundo trozo que empieza una
        if (f.open(QIODevice::ReadOnly)) { const auto d = f.readAll(); Q_EMIT paquete(n, true, d.left(d.indexOf(QByteArray("\0\0\1\x41", 4)))); }
    }
    void parar(int n) override { *hecho << QString("parar %1").arg(n); }
    void pausar(int n, bool si) override { *hecho << QString("pausar %1 %2").arg(n).arg(si); }
    void mover(int x, int y) override { *hecho << QString("mover %1 %2").arg(x).arg(y); }
    void boton(quint16 c, bool si) override { *hecho << QString("boton %1 %2").arg(c).arg(si); }
    void rueda(int v, int h) override { *hecho << QString("rueda %1 %2").arg(v).arg(h); }
    void tecla(quint16 c, bool si) override { *hecho << QString("tecla %1 %2").arg(c).arg(si); }
    void mando(bool a) override { *hecho << QString("mando %1").arg(a); }
};

static void casar(Lado &a, Lado &b)
{
    a.red.emparejar("127.0.0.1", b.red.puerto());
    QTRY_VERIFY(!a.codigo.isEmpty() && !b.codigo.isEmpty());
    QCOMPARE(a.codigo, b.codigo);
    a.red.enlace()->codigoIgual();
    b.red.enlace()->codigoIgual();
    QTRY_VERIFY(a.emparejado && b.emparejado);
}

class Pruebas : public QObject
{
    Q_OBJECT
    // Cliente que habla el protocolo a mano, para portarse mal
    struct Bruto {
        QTemporaryDir carpeta;
        Identidad yo{carpeta.path()};
        QSslSocket s;
        QByteArray resto;
        void entrar(quint16 puerto, bool certificado = true)
        {
            QString e;
            QVERIFY(yo.preparar(&e));
            auto c = Enlace::cifrado(yo);
            if (!certificado) { c.setLocalCertificateChain({}); c.setPrivateKey({}); }
            s.setSslConfiguration(c);
            QSignalSpy cifrada(&s, &QSslSocket::encrypted); // sin certificado, el servidor corta enseguida
            s.connectToHostEncrypted("127.0.0.1", puerto);
            QTRY_COMPARE(cifrada.size(), 1);
        }
        void mandar(char t, const QByteArray &d)
        {
            QByteArray c(5, t);
            qToLittleEndian(quint32(d.size()), c.data() + 1);
            s.write(c + d);
        }
        QByteArray todo() { resto += s.readAll(); return resto; }
    };
    static QByteArray hola(const char *quiere) { return QJsonDocument(QJsonObject{{"version", 1}, {"nombre", "malo"}, {"sistema", "linux"}, {"puerto", 1}, {"quiere", quiere}, {"papel", "prestar"}}).toJson(); }

#ifdef Q_OS_WIN
    static void pulsarDos(bool ordenado)
    {
        INPUT i[4]{};
        for (auto &k : i) k.type = INPUT_KEYBOARD;
        i[0].ki = {VK_LCONTROL, 0x1D, 0, 0, 0};
        i[1].ki = {VK_RCONTROL, 0x1D, KEYEVENTF_EXTENDEDKEY, 0, 0};
        if (!ordenado) std::swap(i[0], i[1]);
        i[2] = i[0]; i[2].ki.dwFlags |= KEYEVENTF_KEYUP;
        i[3] = i[1]; i[3].ki.dwFlags |= KEYEVENTF_KEYUP;
        SendInput(4, i, sizeof(INPUT));
    }
    static void entra(DWORD tipo, INPUT i) { i.type = tipo; SendInput(1, &i, sizeof(INPUT)); }
    static bool flecha() { CURSORINFO c{}; c.cbSize = sizeof c; GetCursorInfo(&c); return (c.flags & CURSOR_SHOWING) && c.hCursor; }
    static QRgb punto(int x, int y) { HDC d = GetDC(nullptr); const COLORREF c = GetPixel(d, x, y); ReleaseDC(nullptr, d); return qRgb(GetRValue(c), GetGValue(c), GetBValue(c)); }
    static bool rojo(QRgb c) { return qAbs(qRed(c) - 0xc0) < 8 && qAbs(qGreen(c) - 0x40) < 8 && qAbs(qBlue(c) - 0x20) < 8; }
    // Con las ventanas a la vista y los ganchos de verdad. Lo que se teclea es inventado y solo cuando ya va al otro equipo.
    void probarVisible(Sesion &s, int segundos)
    {
        const HWND delante = GetForegroundWindow();
        POINT raton;
        GetCursorPos(&raton);
        const auto l = Captura::monitores();
        const auto dejar = qScopeGuard([&] { s.cambiar(false); QTest::qWait(150); SetForegroundWindow(delante); SetCursorPos(raton.x, raton.y); });
        QTRY_VERIFY_WITH_TIMEOUT(s.alla(), 15000);
        for (int i = 0; i < l.size(); ++i) QTRY_VERIFY2_WITH_TIMEOUT(rojo(punto(l[i].x + l[i].w / 4, l[i].y + l[i].h / 4)), qPrintable(QString("monitor %1: #%2").arg(i + 1).arg(punto(l[i].x + l[i].w / 4, l[i].y + l[i].h / 4) & 0xffffff, 6, 16)), 12000);
        qInfo("los %lld monitores enseñan el otro equipo", (long long)l.size());
        QTRY_VERIFY2(!flecha(), "la flecha de Windows se queda encima");
        qInfo("la flecha de Windows no se ve");
        for (auto *v : s.pantallas()) v->medida();
        for (int i = 0; i < segundos * 100; ++i) { INPUT m{}; m.mi.dx = i % 100 < 50 ? 6 : -6; m.mi.dwFlags = MOUSEEVENTF_MOVE; entra(INPUT_MOUSE, m); QTest::qWait(10); }
        for (auto *v : s.pantallas()) { const auto m = v->medida(); qInfo("%s: %d img/s, %.1f ms", qPrintable(v->title()), m.imagenes / qMax(1, segundos), m.ms); }
        QVERIFY(s.alla());
        for (const DWORD f : {MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_LEFTUP}) { INPUT m{}; m.mi.dwFlags = f; entra(INPUT_MOUSE, m); }
        QTest::qWait(400);
        QVERIFY(s.alla());
        for (const DWORD f : {DWORD(0), DWORD(KEYEVENTF_KEYUP)}) { INPUT k{}; k.ki = {'A', 0x1E, f, 0, 0}; entra(INPUT_KEYBOARD, k); }
        { INPUT m{}; m.mi.dwFlags = MOUSEEVENTF_WHEEL; m.mi.mouseData = DWORD(-120); entra(INPUT_MOUSE, m); }
        QTest::qWait(300);
        for (int vez = 0; vez < 3; ++vez) {
            pulsarDos(vez % 2);
            QTRY_VERIFY(!s.alla());
            QTest::qWait(250);
            for (auto *v : s.pantallas()) QVERIFY(!v->isVisible());
            QVERIFY2(flecha(), "no vuelve la flecha de Windows");
            pulsarDos(!(vez % 2));
            QTRY_VERIFY(s.alla());
            for (const auto &m : l) QTRY_VERIFY(rojo(punto(m.x + m.w / 4, m.y + m.h / 4)));
            QTRY_VERIFY2(!flecha(), "la flecha se queda encima al volver");
        }
        qInfo("los dos Ctrl cambian de equipo, seis veces seguidas");
        for (const int c : {VK_LCONTROL, VK_RCONTROL, int('A'), VK_LBUTTON}) QVERIFY2(!(GetAsyncKeyState(c) & 0x8000), "ha quedado algo pulsado");
    }
#else
    void probarVisible(Sesion &, int) {}
#endif

private Q_SLOTS:
    void identidadSeConserva()
    {
        QTemporaryDir d;
        QString e;
        Identidad a(d.path()), b(d.path());
        QVERIFY(a.preparar(&e) && b.preparar(&e));
        QCOMPARE(a.huella().size(), 32);
        QCOMPARE(a.huella(), b.huella());
#ifndef Q_OS_WIN
        QCOMPARE(int(QFile::permissions(d.path() + "/identidad.pem") & (QFile::ReadGroup | QFile::ReadOther | QFile::WriteGroup | QFile::WriteOther)), 0);
#endif
    }
    void identidadRotaNoSePisa()
    {
        QTemporaryDir d;
        QFile f(d.path() + "/identidad.pem");
        QVERIFY(f.open(QIODevice::WriteOnly) && f.write("roto") == 4);
        f.close();
        QString e;
        QVERIFY(!Identidad(d.path()).preparar(&e));
        QVERIFY(!e.isEmpty());
        QVERIFY(f.open(QIODevice::ReadOnly));
        QCOMPARE(f.readAll(), QByteArray("roto"));
    }
    void nombresAjenos()
    {
        QCOMPARE(Identidad::limpio(QString::fromUtf8(" a\n\u202Eb\x01 ")), QString("ab"));
        QCOMPARE(Identidad::limpio(QString(500, 'x')).size(), 40);
    }
    void emparejaYConecta()
    {
        Lado a, b;
        casar(a, b);
        QCOMPARE(a.yo.equipos().size(), 1);
        QCOMPARE(b.yo.equipos()[0].huella, a.yo.huella());
        QCOMPARE(b.yo.equipos()[0].puerto, a.red.puerto());
        // Quien fue llamado también puede llamar
        QSignalSpy ms(&b.red, &Red::retardo);
        b.red.conectar(a.yo.huella(), Papel::Prestar);
        QTRY_VERIFY(a.peticion);
        QVERIFY(!a.abierta && !b.abierta);
        QCOMPARE(a.red.enlace()->papel(), Papel::Usar);
        a.red.enlace()->responder(true);
        QTRY_VERIFY(a.abierta && b.abierta);
        QTRY_VERIFY(ms.size() >= 1);
        b.red.terminar();
        QTRY_COMPARE(a.fines, QList{Enlace::Fin::Usuario});
        QCOMPARE(b.fines, QList{Enlace::Fin::Usuario});
        QVERIFY(!a.red.enlace() && !b.red.enlace());
    }
    void unSoloSiNoBasta()
    {
        Lado a, b;
        a.red.emparejar("127.0.0.1", b.red.puerto());
        QTRY_VERIFY(!a.codigo.isEmpty() && !b.codigo.isEmpty());
        a.red.enlace()->codigoIgual();
        QTest::qWait(200);
        QVERIFY(!a.emparejado && !b.emparejado);
        b.red.terminar();
        QTRY_COMPARE(a.fines.size(), 1);
        QVERIFY(a.yo.equipos().isEmpty() && b.yo.equipos().isEmpty());
    }
    void rechazar()
    {
        Lado a, b;
        casar(a, b);
        a.red.conectar(b.yo.huella(), Papel::Usar);
        QTRY_VERIFY(b.peticion);
        b.red.enlace()->responder(false);
        QTRY_COMPARE(a.fines, QList{Enlace::Fin::Rechazado});
        QVERIFY(!a.abierta && !b.abierta);
    }
    void automaticoSoloSiSeElige()
    {
        Lado a, b;
        casar(a, b);
        auto e = b.yo.equipos()[0];
        QVERIFY(!e.automatico);
        e.automatico = true;
        b.yo.guardar(e);
        a.red.conectar(b.yo.huella(), Papel::Usar);
        QTRY_VERIFY(a.abierta && b.abierta);
        QVERIFY(!b.peticion);
        QVERIFY(b.yo.equipos()[0].automatico);
    }
    void olvidadoNoEntra()
    {
        Lado a, b;
        casar(a, b);
        b.yo.olvidar(a.yo.huella());
        a.red.conectar(b.yo.huella(), Papel::Usar);
        QTRY_COMPARE(a.fines, QList{Enlace::Fin::NoEmparejado});
        QVERIFY(!b.peticion);
    }
    void otroEnSuDireccion()
    {
        Lado a, b, c;
        casar(a, b);
        auto e = a.yo.equipos()[0];
        e.puerto = c.red.puerto();
        a.yo.guardar(e);
        a.red.conectar(b.yo.huella(), Papel::Usar);
        QTRY_COMPARE(a.fines, QList{Enlace::Fin::OtroEquipo});
        QVERIFY(!c.peticion && !a.abierta);
    }
    void conmigoMismoNo()
    {
        Lado a;
        a.red.emparejar("127.0.0.1", a.red.puerto());
        QTRY_VERIFY(a.fines.contains(Enlace::Fin::YoMismo));
        QVERIFY(a.codigo.isEmpty());
    }
    void nadieContesta()
    {
        Lado a;
        a.red.emparejar("127.0.0.1", 1);
        QTRY_COMPARE_WITH_TIMEOUT(a.fines.size(), 1, 8000);
        QVERIFY(!a.red.enlace());
    }
    void ocupado()
    {
        Lado a, b, c;
        a.red.emparejar("127.0.0.1", b.red.puerto());
        QTRY_VERIFY(!b.codigo.isEmpty());
        c.red.emparejar("127.0.0.1", b.red.puerto());
        QTRY_COMPARE(c.fines, QList{Enlace::Fin::Ocupado});
        QVERIFY(b.red.enlace());
        QCOMPARE(b.red.enlace()->otro().huella, a.yo.huella());
    }
    void desconocidoNoAbreSesion()
    {
        Lado b;
        Bruto x;
        x.entrar(b.red.puerto());
        x.mandar('H', hola("sesion"));
        QTRY_VERIFY(x.todo().contains("no-emparejado"));
        QVERIFY(!b.peticion && !b.red.enlace());
    }
    void sinCertificadoNoSeHabla()
    {
        Lado b;
        Bruto x;
        x.entrar(b.red.puerto(), false);
        x.mandar('H', hola("emparejar"));
        QTRY_VERIFY(x.s.state() == QAbstractSocket::UnconnectedState);
        QVERIFY(b.codigo.isEmpty() && !b.red.enlace());
    }
    void numeroCambiadoSeCorta()
    {
        Lado b;
        Bruto x;
        x.entrar(b.red.puerto());
        x.mandar('H', hola("emparejar"));
        x.mandar('E', QByteArray(32, 'a'));
        x.mandar('N', QByteArray(32, 'b')); // no es el prometido
        QTRY_VERIFY(x.todo().contains("protocolo"));
        QVERIFY(b.codigo.isEmpty());
        QCOMPARE(b.fines, QList{Enlace::Fin::Protocolo});
    }
    void confirmarAntesDeTiempoSeCorta()
    {
        Lado b;
        Bruto x;
        x.entrar(b.red.puerto());
        x.mandar('H', hola("emparejar"));
        x.mandar('K', {});
        QTRY_VERIFY(x.todo().contains("protocolo"));
        QVERIFY(b.yo.equipos().isEmpty());
    }
    void mensajeEnormeSeCorta()
    {
        Lado b;
        Bruto x;
        x.entrar(b.red.puerto());
        x.s.write(QByteArray("H\xff\xff\xff\x7f", 5));
        QTRY_VERIFY(x.todo().contains("protocolo"));
    }
    void calladosNoBloquean()
    {
        Lado a, b;
        std::vector<std::unique_ptr<Bruto>> l;
        for (int i = 0; i < 5; ++i) { l.push_back(std::make_unique<Bruto>()); l.back()->entrar(b.red.puerto()); }
        a.red.emparejar("127.0.0.1", b.red.puerto());
        QTRY_VERIFY(!b.codigo.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(b.red.m_porSaludar == 0, 9000);
        QVERIFY(b.red.enlace());
    }
    void anuncios()
    {
        Lado a, b;
        const auto anuncio = [](const QString &id, const QString &n, int p) { return QJsonDocument(QJsonObject{{"puente", 1}, {"id", id}, {"nombre", n}, {"sistema", "linux"}, {"puerto", p}}).toJson(); };
        const QHostAddress de("192.168.1.9");
        a.red.anotar("basura", de);
        a.red.anotar(anuncio(Red::idDe(a.yo.huella()), "yo", 5), de);
        a.red.anotar(anuncio("0123456789abcdef", "x", 70000), de);
        QVERIFY(a.red.vistos().isEmpty());
        a.red.anotar(anuncio(Red::idDe(b.yo.huella()), "b", 5), de);
        QVERIFY(a.red.visto(b.yo.huella()));
        QVERIFY(a.red.anotar(b.red.tarjeta(false), de));
        QVERIFY(!a.red.anotar(b.red.tarjeta(true), de)); // a una respuesta no se contesta
        a.red.anotar(anuncio(Red::idDe(b.yo.huella()), "b", 5), de);
        QCOMPARE(a.red.visto(b.yo.huella())->direccion, QString("192.168.1.9"));
        for (int i = 0; i < 300; ++i) a.red.anotar(anuncio(QString("%1").arg(i, 16, 16, QChar('0')), "z", 5), de);
        QCOMPARE(a.red.vistos().size(), 64);
    }
    void monitoresAjenos()
    {
        const QList<Monitor> l{{0, 0, 1920, 1080}, {-1080, -200, 1080, 1920}};
        QCOMPARE(Monitor::deJson(Monitor::aJson(l)), l);
        QVERIFY(Monitor::deJson(Monitor::aJson({{0, 0, 99999, 1080}})).isEmpty());
        QVERIFY(Monitor::deJson(Monitor::aJson(QList<Monitor>(5, {0, 0, 640, 480}))).isEmpty());
    }
    void descomprime_data()
    {
        QTest::addColumn<bool>("grafica");
        QTest::newRow("procesador") << false;
        QTest::newRow("grafica") << true;
    }
    // Cada imagen que entra tiene que salir en el acto: si se guardara una, sería retraso en pantalla
    void descomprime()
    {
        QFETCH(bool, grafica);
        QFile f(QFINDTESTDATA("color.h264"));
        QVERIFY(f.open(QIODevice::ReadOnly));
        auto d = f.readAll();
        QList<QByteArray> l;
        for (qsizetype i = d.indexOf(QByteArray("\0\0\1\x41", 4)); !d.isEmpty(); i = d.indexOf(QByteArray("\0\0\1\x41", 4), 4)) { l << d.left(i < 0 ? d.size() : i); d.remove(0, l.last().size()); }
        QVERIFY(l.size() > 5);
        Descompresor x(grafica);
        for (const auto &t : l) {
            bool error;
            const auto *a = x.entra(t, &error);
            QVERIFY(!error);
            QVERIFY(a);
            QCOMPARE(a->width, 640);
            QCOMPARE(a->height, 480);
            QVERIFY(qAbs(a->data[0][0] - 92) < 6); // luz de #C04020
        }
        if (grafica && !x.grafica()) QSKIP("aquí no descomprime la gráfica");
        bool error;
        x.entra("basura", &error);
        x.entra(QByteArray(2000, 'z'), &error);
    }
    // Sesión entera con un sistema de mentira, llamando cada vez uno de los dos
    void comparte_data()
    {
        QTest::addColumn<bool>("llamaQuienPresta");
        QTest::newRow("llama quien presta") << true;
        QTest::newRow("llama quien usa") << false;
    }
    void comparte()
    {
        QFETCH(bool, llamaQuienPresta);
        Lado presta, usa;
        casar(presta, usa);
        QStringList hecho;
        CapturaNula *teclado = nullptr;
        std::unique_ptr<Sesion> sp, su;
        Sesion::Piezas pp, pu;
        pp.monitores = [] { return QList<Monitor>{{0, 0, 640, 480}, {640, 0, 640, 480}}; };
        pp.captura = [&] { auto c = std::make_unique<CapturaNula>(); teclado = c.get(); return c; };
        pp.oculta = true;
        pu.destino = [&] { return std::make_unique<DestinoFalso>(&hecho); };
        connect(&presta.red, &Red::abierta, this, [&] { sp = std::make_unique<Sesion>(&presta.red, pp); });
        connect(&usa.red, &Red::abierta, this, [&] { su = std::make_unique<Sesion>(&usa.red, pu); });
        auto &llama = llamaQuienPresta ? presta : usa, &otro = llamaQuienPresta ? usa : presta;
        llama.red.conectar(otro.yo.huella(), llamaQuienPresta ? Papel::Prestar : Papel::Usar);
        QTRY_VERIFY(otro.peticion);
        otro.red.enlace()->responder(true);
        QTRY_VERIFY(hecho.contains("ver 0") && hecho.contains("ver 1"));
        QCOMPARE(hecho[0], QString("abrir 2"));
        // Llega la imagen y solo entonces pasa el mando
        QTRY_VERIFY(sp->alla());
        QTRY_VERIFY(sp->pantallas()[1]->medida().tam == QSize(640, 480));
        QTRY_VERIFY(hecho.contains("mando 1"));
        hecho.clear();
        Q_EMIT teclado->mover(5, -7);
        Q_EMIT teclado->boton(272, true);
        Q_EMIT teclado->boton(272, false);
        Q_EMIT teclado->rueda(-120, 0);
        Q_EMIT teclado->tecla(30, true);
        Q_EMIT teclado->tecla(30, false);
        teclado->cambiar(false);
        QTRY_COMPARE(hecho.size(), 7);
        QCOMPARE(hecho, QStringList({"mover 5 -7", "boton 272 1", "boton 272 0", "rueda -120 0", "tecla 30 1", "tecla 30 0", "mando 0"}));
        // Si se corta el vídeo de un monitor, vuelve solo
        hecho.clear();
        for (auto *c : su->findChildren<Canal *>()) if (c->numero() == 1) c->findChild<QSslSocket *>()->abort();
        QTRY_VERIFY(hecho.contains("ver 1"));
        QVERIFY(!hecho.contains("ver 0"));
        // Quien usa no puede mandar teclas a quien presta
        usa.red.enlace()->mandar('k', QByteArray("\x1e\0\1", 3));
        QTest::qWait(100);
        QVERIFY(presta.red.enlace());
        usa.red.terminar();
        QTRY_VERIFY(!presta.red.enlace());
        sp.reset();
        su.reset();
        QCOMPARE(hecho.last(), QString("cerrar"));
    }
    void siNoPuedeLoDice()
    {
        Lado a, b;
        casar(a, b);
        b.red.puede(true, false);
        a.red.conectar(b.yo.huella(), Papel::Prestar); // b tendría que usar
        QTRY_COMPARE(a.fines, QList{Enlace::Fin::NoPuede});
        QVERIFY(!b.peticion);
    }
    void canalSinSesionNo()
    {
        Lado a, b;
        casar(a, b);
        QSignalSpy llega(&b.red, &Red::canal);
        Canal c(&a.yo, "127.0.0.1", b.red.puerto(), b.yo.huella(), "video", 0, nullptr);
        QSignalSpy cerrado(&c, &Canal::cerrado), listo(&c, &Canal::listo);
        c.empezar();
        QTRY_COMPARE(cerrado.size(), 1);
        QCOMPARE(listo.size() + llega.size(), 0);
    }
    void trasUnCorteNoPregunta()
    {
        Lado a, b;
        casar(a, b);
        a.red.conectar(b.yo.huella(), Papel::Usar);
        QTRY_VERIFY(b.peticion);
        b.red.enlace()->responder(true);
        QTRY_VERIFY(a.abierta && b.abierta);
        a.red.enlace()->m_s->abort(); // como si se fuera la red
        QTRY_VERIFY(!a.red.enlace() && !b.red.enlace());
        a.abierta = b.abierta = b.peticion = false;
        a.red.conectar(b.yo.huella(), Papel::Usar);
        QTRY_VERIFY(a.abierta && b.abierta);
        QVERIFY(!b.peticion);
        QVERIFY(!b.yo.equipos()[0].automatico);
        // Si se desconecta a propósito, la próxima vez sí pregunta
        b.red.terminar();
        QTRY_VERIFY(!a.red.enlace());
        a.red.conectar(b.yo.huella(), Papel::Usar);
        QTRY_VERIFY(b.peticion);
    }
    // Entre dos máquinas: PUENTE_SERVIR=puerto en una y PUENTE_CONTRA=puerto en la otra, unidas por un túnel SSH
    // o, sin túnel, con PUENTE_RED=1 en la que sirve y PUENTE_DIRECCION=ip en la otra
    void entreEquipos()
    {
        const int sirve = qEnvironmentVariableIntValue("PUENTE_SERVIR"), contra = qEnvironmentVariableIntValue("PUENTE_CONTRA");
        if (!sirve && !contra) QSKIP("solo a mano, con dos máquinas");
        Lado a;
        if (sirve) { a.red.m_server.close(); QVERIFY(a.red.escuchar(quint16(sirve), !qEnvironmentVariableIsSet("PUENTE_RED"))); }
        else a.red.emparejar(qEnvironmentVariable("PUENTE_DIRECCION", "127.0.0.1"), quint16(contra));
        QTRY_VERIFY_WITH_TIMEOUT(!a.codigo.isEmpty(), 25000);
        qInfo("código %s con %s (%s)", qPrintable(a.codigo), qPrintable(a.red.enlace()->otro().nombre), qPrintable(a.red.enlace()->otro().sistema));
        a.red.enlace()->codigoIgual();
        QTRY_VERIFY(a.emparejado);
        QSignalSpy ms(&a.red, &Red::retardo);
        if (sirve) { QTRY_VERIFY(a.peticion); a.red.enlace()->responder(true); }
        else {
            auto e = a.yo.equipos()[0]; // el puerto del túnel, no el que anuncia
            e.puerto = quint16(contra);
            a.yo.guardar(e);
            a.red.conectar(e.huella, Papel::Prestar);
        }
        QTRY_VERIFY(a.abierta);
        QCOMPARE(a.red.enlace()->papel(), sirve ? Papel::Usar : Papel::Prestar);
        // PUENTE_REAL=segundos: pantallas de verdad, con las ventanas fuera de la vista y sin tocar el teclado de quien presta
        if (const int real = qEnvironmentVariableIntValue("PUENTE_REAL")) {
            Sesion::Piezas p;
            QString fallo;
            CapturaNula *teclado = nullptr;
            const bool visible = qEnvironmentVariableIsSet("PUENTE_VISIBLE");
            if (!visible) p.captura = [&] { auto c = std::make_unique<CapturaNula>(); teclado = c.get(); return c; };
            p.destino = [&] { return Destino::crear(a.carpeta.path()); };
            p.oculta = !visible;
            Sesion s(&a.red, p);
            connect(&s, &Sesion::fallo, this, [&](const QString &t) { fallo = t; });
            if (sirve) { QTRY_VERIFY_WITH_TIMEOUT(!a.fines.isEmpty() || !fallo.isEmpty(), real * 1000 + 20000); QCOMPARE(fallo, QString()); }
            else if (visible) probarVisible(s, real);
            else {
                QTRY_VERIFY_WITH_TIMEOUT(s.alla(), 15000);
                for (int i = 0; i < real; ++i) {
                    // El ratón, en círculos, para que haya algo que enseñar
                    for (int j = 0; j < 100; ++j) { Q_EMIT teclado->mover(j < 50 ? 6 : -6, j % 50 < 25 ? 6 : -6); QTest::qWait(10); }
                    for (auto *v : s.pantallas()) { const auto m = v->medida(); qInfo("%s: %dx%d, %d img/s, %.1f ms, %s, centro #%06x", qPrintable(v->title()), m.tam.width(), m.tam.height(), m.imagenes, m.ms, m.grafica ? "gráfica" : "procesador", m.centro & 0xffffff); }
                }
                for (auto *v : s.pantallas()) QVERIFY(v->medida().tam.isValid());
                Q_EMIT teclado->boton(272, true);
                Q_EMIT teclado->boton(272, false);
                QTest::qWait(500);
                for (const quint16 c : {30, 39}) { Q_EMIT teclado->tecla(c, true); QTest::qWait(60); Q_EMIT teclado->tecla(c, false); } // la A y la Ñ
                Q_EMIT teclado->rueda(-120, 0);
                QTest::qWait(700);
            }
            if (!a.fines.isEmpty()) return;
        }
        QTRY_VERIFY(ms.size() >= 2);
        qInfo("retardo %.1f ms", ms.last()[0].toDouble());
        if (contra) a.red.terminar();
        QTRY_COMPARE(a.fines, QList{Enlace::Fin::Usuario});
    }
    // PUENTE_VISIBLE=segundos: ocupa de verdad las pantallas, el teclado y el ratón de este PC; el otro equipo es de mentira
    void visible()
    {
        const int segundos = qEnvironmentVariableIntValue("PUENTE_VISIBLE");
        if (!segundos || !Captura::hay()) QSKIP("solo a propósito: ocupa las pantallas");
        Lado presta, usa;
        casar(presta, usa);
        QStringList hecho;
        Sesion::Piezas pu;
        pu.destino = [&] { return std::make_unique<DestinoFalso>(&hecho); };
        std::unique_ptr<Sesion> su;
        connect(&usa.red, &Red::abierta, this, [&] { su = std::make_unique<Sesion>(&usa.red, pu); });
        presta.red.conectar(usa.yo.huella(), Papel::Prestar);
        QTRY_VERIFY(usa.peticion);
        usa.red.enlace()->responder(true);
        QTRY_VERIFY(presta.abierta);
        {
            Sesion s(&presta.red, {});
            probarVisible(s, segundos);
        }
        if (QTest::currentTestFailed()) return;
        presta.red.terminar();
        QTest::qWait(200);
        int dx = 0, dy = 0;
        for (const auto &h : hecho) if (h.startsWith("mover")) { dx += h.section(' ', 1, 1).toInt(); dy += h.section(' ', 2, 2).toInt(); }
        qInfo("movimiento: %lld avisos, suma %d,%d", (long long)hecho.filter("mover").size(), dx, dy);
        QVERIFY(hecho.filter("mover").size() > segundos * 30);
        QVERIFY(qAbs(dx) < 40 && qAbs(dy) < 40); // va y vuelve: no se pierde por el camino
        for (const char *q : {"boton 272 1", "boton 272 0", "tecla 30 1", "tecla 30 0", "rueda -120 0"}) QCOMPARE(hecho.count(QString(q)), 1);
        QCOMPARE(hecho.filter("mando 0").size(), 4); // tres vueltas y el final
        // Nada pulsado en el otro lado
        QHash<QString, int> abajo;
        for (const auto &h : hecho) if (h.startsWith("tecla") || h.startsWith("boton")) abajo[h.section(' ', 0, 1)] += h.endsWith('1') ? 1 : -1;
        for (const int n : abajo) QCOMPARE(n, 0);
    }
    // La aplicación retoma sola la sesión si se cae la red
    void ventanasTrasUnCorte()
    {
        Lado a, b;
        casar(a, b);
        QStringList hecho;
        Sesion::Piezas p;
        p.monitores = [] { return QList<Monitor>{{0, 0, 640, 480}}; };
        p.captura = [] { return std::make_unique<CapturaNula>(); };
        p.destino = [&] { return std::make_unique<DestinoFalso>(&hecho); };
        p.oculta = true;
        Ventana va(&a.yo, &a.red, p), vb(&b.yo, &b.red, p);
        va.llamar(b.yo.huella(), Papel::Prestar);
        QTRY_VERIFY(b.peticion);
        b.red.enlace()->responder(true);
        QTRY_VERIFY(va.m_sesion && va.m_sesion->alla());
        hecho.clear();
        b.peticion = false;
        a.red.enlace()->m_s->abort();
        QTRY_VERIFY(hecho.contains("cerrar") && hecho.contains("abrir 1"));
        QTRY_VERIFY(va.m_sesion && va.m_sesion->alla());
        QVERIFY(!b.peticion);
    }
    // El recorrido entero pulsando botones
    void ventanas()
    {
        Lado a, b;
        QStringList hecho;
        Sesion::Piezas piezas;
        piezas.monitores = [] { return QList<Monitor>{{0, 0, 640, 480}}; };
        piezas.captura = [] { return std::make_unique<CapturaNula>(); };
        piezas.destino = [&] { return std::make_unique<DestinoFalso>(&hecho); };
        piezas.oculta = true;
        Ventana va(&a.yo, &a.red, piezas), vb(&b.yo, &b.red, piezas);
        va.show();
        vb.show();
        const auto foto = [](Ventana &v, const char *n) { QTest::qWait(50); if (const auto d = qEnvironmentVariable("PUENTE_CAPTURAS"); !d.isEmpty()) { v.grab().save(d + '/' + n + ".png"); } };
        a.red.anotar(QJsonDocument(QJsonObject{{"puente", 1}, {"id", Red::idDe(b.yo.huella())}, {"nombre", "portatil-de-ana"}, {"sistema", "linux"}, {"puerto", b.red.puerto()}}).toJson(), QHostAddress("127.0.0.1"));
        foto(va, "1-inicio");
        const auto pulsar = [](Ventana &v, const QString &t) { for (auto *q : v.findChildren<QPushButton *>()) if (q->isVisible() && q->text() == t && (t != "Emparejar" || q->objectName() == "fuerte")) { q->click(); return true; } return false; };
        QVERIFY(pulsar(va, "Emparejar"));
        QTRY_VERIFY(!a.codigo.isEmpty() && !b.codigo.isEmpty());
        QCOMPARE(va.m_codigo->text(), vb.m_codigo->text());
        QVERIFY(!va.m_si->hasFocus());
        foto(va, "2-codigo");
        QVERIFY(pulsar(va, "Sí, es el mismo"));
        QVERIFY(pulsar(vb, "Sí, es el mismo"));
        QTRY_VERIFY(a.emparejado && b.emparejado);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        foto(va, "3-emparejado");
        QVERIFY(pulsar(va, "Usar sus monitores"));
        QTRY_VERIFY(b.peticion);
        foto(vb, "4-peticion");
        vb.m_siempre->setChecked(true);
        QVERIFY(pulsar(vb, "Aceptar"));
        QTRY_VERIFY(a.abierta && b.abierta);
        QVERIFY(b.yo.equipos()[0].automatico);
        QTRY_VERIFY(hecho.contains("ver 0"));
        foto(va, "5-usa");
        foto(vb, "6-presta");
        QVERIFY(pulsar(vb, "Desconectar"));
        QTRY_VERIFY(!a.red.enlace());
        QCOMPARE(va.m_hojas->currentIndex(), 0);
    }
};
QTEST_MAIN(Pruebas)
#include "pruebas.moc"
