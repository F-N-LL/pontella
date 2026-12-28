#ifdef PUENTE_KDE
#include "wayland-fake-input-client-protocol.h"
#include <cstring>
#include <wayland-client.h>
#endif
#include "pantalla.h"
#include "ventana.h"
#include <QtGlobal>
#ifdef Q_OS_LINUX
#include "video_linux.h"
#endif
#include <QApplication>
#include <cmath>
#include <QClipboard>
#include <QRegularExpression>
#include <QElapsedTimer>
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
#include <QMimeData>
#include <QScopeGuard>
#include <QUrl>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "teclas_win.h"
#include "video_win.h"
#include "aparatos.h"
#include "camara_win.h"
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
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
    const bool seguido; // la misma imagen cien veces por segundo
    explicit DestinoFalso(QStringList *h, bool s = false) : hecho(h), seguido(s) {}
    bool permiso() override { return true; }
    bool abrir(const QList<Monitor> &l, QString *e) override { *hecho << QString("abrir %1").arg(l.size()); *e = "no quiero"; return l[0].w != 666; }
    void cerrar() override { *hecho << "cerrar"; }
    void ver(int n) override
    {
        *hecho << QString("ver %1").arg(n);
        QFile f(QFINDTESTDATA("color.h264"));
        // Solo la primera imagen: hasta el segundo trozo que empieza una
        if (f.open(QIODevice::ReadOnly)) {
            const auto d = f.readAll();
            const auto una = d.left(d.indexOf(QByteArray("\0\0\1\x41", 4)));
            Q_EMIT paquete(n, true, una);
            if (seguido) { auto *t = new QTimer(this); connect(t, &QTimer::timeout, this, [this, n, una] { Q_EMIT paquete(n, true, una); }); t->start(10); }
        }
    }
    void parar(int n) override { *hecho << QString("parar %1").arg(n); }
    void pausar(int n, bool si) override { *hecho << QString("pausar %1 %2").arg(n).arg(si); }
    void mover(int x, int y) override { *hecho << QString("mover %1 %2").arg(x).arg(y); }
    void boton(quint16 c, bool si) override { *hecho << QString("boton %1 %2").arg(c).arg(si); }
    void rueda(int v, int h) override { *hecho << QString("rueda %1 %2").arg(v).arg(h); }
    void tecla(quint16 c, bool si) override { *hecho << QString("tecla %1 %2").arg(c).arg(si); }
    void mando(bool a) override { *hecho << QString("mando %1").arg(a); }
};

struct AltavocesFalsos : Altavoces { QByteArray *sale; explicit AltavocesFalsos(QByteArray *s) : sale(s) {} void poner(const QByteArray &d) override { *sale += d; } };
struct MicrofonoFalso : Microfono { bool abierto = false; void abrir(bool si) override { abierto = si; if (si) Q_EMIT trozo("hola"); } };
struct CamaraFalsa : Camara {
    bool on = false;
    QJsonObject puesto;
    void encender(bool si) override { on = si; if (si) { Q_EMIT informe({{"nueva", true}}); Q_EMIT imagen(true, "foto"); } }
    void ajustar(const QJsonObject &o) override { puesto = o; }
    void pedirCompleta() override {}
};
struct SonidoFalso : SonidoVirtual { bool uso = false; QByteArray oye; bool abrir(const QString &) override { return true; } void voz(const QByteArray &d) override { oye += d; } bool microEnUso() const override { return uso; } };
struct CamaraVFalsa : CamaraVirtual { bool uso = false; QByteArray vista; QJsonObject sabe; bool abrir() override { return true; } void imagen(const QByteArray &d) override { vista += d; } void informe(const QJsonObject &o) override { sabe = o; } bool enUso() const override { return uso; } };

// Aparatos simulados que se notan al otro lado: tono en el micrófono y una imagen clara en la cámara
struct AltavozMedidor : Altavoces { double suma = 0, cuenta = 0; void poner(const QByteArray &d) override { const auto *m = reinterpret_cast<const qint16 *>(d.constData()); for (int i = 0; i < d.size() / 2; ++i) if (m[i]) { suma += double(m[i]) * m[i]; ++cuenta; } } };
struct MicrofonoTono : Microfono {
    QTimer t;
    int n = 0;
    MicrofonoTono() { t.setTimerType(Qt::PreciseTimer); connect(&t, &QTimer::timeout, this, [this] { QByteArray p(1920, 0); for (int i = 0; i < 960; ++i) reinterpret_cast<qint16 *>(p.data())[i] = qint16(4000 * std::sin(6.283185307 * 500 * (n++) / 48000.)); Q_EMIT trozo(p); }); }
    void abrir(bool si) override { if (si) t.start(20); else t.stop(); }
};
struct CamaraPatron : Camara {
    QTimer t;
    Compresor x{1280, 720, 30, 4000000};
    int n = 0;
    CamaraPatron() { connect(&t, &QTimer::timeout, this, [this] { std::vector<uint8_t> y(1280 * 720, uint8_t(150 + n % 20)), uv(1280 * 360, 128); for (const auto &k : x.entra(y.data(), 1280, uv.data(), 1280, n++ == 0)) Q_EMIT imagen(k.completa, k.datos); }); }
    void encender(bool si) override { n = 0; if (si) { Q_EMIT informe({{"nueva", true}, {"capacidades", QJsonObject{{"brightness", QJsonObject{{"min", 0}, {"max", 9}, {"step", 1}}}}}}); t.start(33); } else t.stop(); }
    void ajustar(const QJsonObject &o) override { qInfo("ajuste pedido: %s", QJsonDocument(o).toJson(QJsonDocument::Compact).constData()); }
    void pedirCompleta() override {}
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
    // ¿Se dibuja algo? Hay flechas transparentes: se pinta sobre negro y sobre blanco
    static bool flecha()
    {
        CURSORINFO c{};
        c.cbSize = sizeof c;
        GetCursorInfo(&c);
        if (!(c.flags & CURSOR_SHOWING) || !c.hCursor) return false;
        HDC p = GetDC(nullptr), d = CreateCompatibleDC(p);
        HBITMAP b = CreateCompatibleBitmap(p, 64, 64);
        const auto antes = SelectObject(d, b);
        bool hay = false;
        for (const int que : {BLACKNESS, WHITENESS}) {
            PatBlt(d, 0, 0, 64, 64, DWORD(que));
            DrawIconEx(d, 0, 0, c.hCursor, 0, 0, 0, nullptr, DI_NORMAL);
            const COLORREF fondo = que == int(BLACKNESS) ? 0 : 0xffffff;
            for (int i = 0; i < 64 * 64 && !hay; ++i) hay = GetPixel(d, i % 64, i / 64) != fondo;
        }
        SelectObject(d, antes);
        DeleteObject(b);
        DeleteDC(d);
        ReleaseDC(nullptr, p);
        return hay;
    }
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
    // En Wayland nadie puede teclear por otro: PUENTE_TECLEA es una tubería a un teclado y un ratón simulados (pruebas/teclea.py)
    // PUENTE_TECLEA=kwin: en un KWin de prueba, por fake_input
    static void teclear(int tipo, int codigo, int valor)
    {
#ifdef PUENTE_KDE
        if (qEnvironmentVariable("PUENTE_TECLEA") == "kwin") {
            static org_kde_kwin_fake_input *mano = nullptr;
            static auto *d = wl_display_connect(nullptr); // aparte de la de Qt, como si fuera otro programa
            if (!mano) {
                static const wl_registry_listener rl = {[](void *, wl_registry *r, uint32_t id, const char *i, uint32_t) { if (!std::strcmp(i, org_kde_kwin_fake_input_interface.name)) mano = static_cast<org_kde_kwin_fake_input *>(wl_registry_bind(r, id, &org_kde_kwin_fake_input_interface, 4)); }, [](void *, wl_registry *, uint32_t) {}};
                wl_registry_add_listener(wl_display_get_registry(d), &rl, nullptr);
                wl_display_roundtrip(d);
                if (!mano) return;
                org_kde_kwin_fake_input_authenticate(mano, "Puente", "pruebas");
            }
            if (tipo == 1 && codigo < 256) org_kde_kwin_fake_input_keyboard_key(mano, uint32_t(codigo), uint32_t(valor));
            else if (tipo == 1) org_kde_kwin_fake_input_button(mano, uint32_t(codigo), uint32_t(valor));
            else if (codigo == 0) org_kde_kwin_fake_input_pointer_motion(mano, wl_fixed_from_int(valor), 0);
            else org_kde_kwin_fake_input_axis(mano, 0, wl_fixed_from_int(-valor * 10));
            wl_display_flush(d);
            return;
        }
#endif
        static QFile f(qEnvironmentVariable("PUENTE_TECLEA")); if (!f.isOpen() && !f.open(QIODevice::WriteOnly | QIODevice::Unbuffered)) return; f.write(QByteArray::number(tipo) + ' ' + QByteArray::number(codigo) + ' ' + QByteArray::number(valor) + '\n');
    }
    static void pulsarDos(bool alReves) { const int a = alReves ? 97 : 29, b = alReves ? 29 : 97; for (const auto &[c, v] : {std::pair(a, 1), {b, 1}, {b, 0}, {a, 0}}) { teclear(1, c, v); QTest::qWait(30); } }
    void probarVisible(Sesion &s, int segundos)
    {
        QVERIFY2(qEnvironmentVariableIsSet("PUENTE_TECLEA"), "falta PUENTE_TECLEA");
        for (const auto &m : Captura::monitores()) qInfo("monitor %s: %dx%d en %d,%d", qPrintable(m.nombre), m.w, m.h, m.x, m.y);
        const auto dejar = qScopeGuard([&] { s.cambiar(false); QTest::qWait(150); });
        QTRY_VERIFY_WITH_TIMEOUT(s.alla(), 15000);
        for (auto *v : s.pantallas()) {
            QTRY_VERIFY_WITH_TIMEOUT(v->isExposed() && v->medida().tam.isValid(), 12000);
            QCOMPARE(v->visibility(), QWindow::FullScreen);
        }
        QTest::qWait(4500); // la pregunta de GNOME: más de lo que se espera sin ella
        if (!QGuiApplication::focusWindow()) { qInfo("el escritorio pregunta; se le dice que sí"); for (const int v : {1, 0}) { teclear(1, 28, v); QTest::qWait(30); } }
        QTRY_VERIFY(QGuiApplication::focusWindow());
        QTest::qWait(1000);
        const auto ms = Captura::monitores();
        for (int i = 0; i < ms.size(); ++i) {
            const auto *v = s.pantallas()[i];
            const auto t = QSizeF(v->size()) * v->devicePixelRatio();
            qInfo("%s en %s: %.0fx%.0f píxeles", qPrintable(v->title()), qPrintable(v->screen()->name()), t.width(), t.height());
            QCOMPARE(v->screen()->name(), ms[i].nombre);
            QVERIFY(qAbs(t.width() - ms[i].w) <= 2 && qAbs(t.height() - ms[i].h) <= 2);
        }
        for (auto *v : s.pantallas()) v->medida();
        for (int i = 0; i < segundos * 100; ++i) { teclear(2, 0, i % 100 < 50 ? 6 : -6); QTest::qWait(10); }
        for (auto *v : s.pantallas()) { const auto m = v->medida(); qInfo("%s: %d img/s, %.1f ms, %dx%d x%.2f", qPrintable(v->title()), m.imagenes / qMax(1, segundos), m.ms, v->width(), v->height(), v->devicePixelRatio()); }
        QVERIFY(s.alla());
        for (const int v : {1, 0}) { teclear(1, 272, v); QTest::qWait(30); }
        QTest::qWait(400);
        for (const int v : {1, 0}) { teclear(1, 30, v); QTest::qWait(30); }
        teclear(2, 8, -1);
        QTest::qWait(400);
        for (const int v : {1, 0}) { teclear(1, 125, v); QTest::qWait(30); } // la tecla Windows, que el escritorio se quedaría
        QTest::qWait(500);
        QVERIFY2(s.alla(), "la tecla Windows ha sacado del otro equipo");
        for (int vez = 0; vez < 3; ++vez) {
            pulsarDos(vez % 2);
            QTRY_VERIFY(!s.alla());
            QTest::qWait(700);
            QVERIFY2(!s.alla(), "vuelve solo");
            for (auto *v : s.pantallas()) QVERIFY(!v->isVisible());
            // fake_input no pasa por el núcleo, que es donde escucha puente-dosctrl: se vuelve como con el botón de la ventana
            if (qEnvironmentVariable("PUENTE_TECLEA") == "kwin") s.cambiar(true); else pulsarDos(!(vez % 2));
            QTRY_VERIFY2(s.alla(), "puente-dosctrl no avisa");
            for (auto *v : s.pantallas()) QTRY_VERIFY(v->isExposed());
            QTRY_VERIFY(QGuiApplication::focusWindow());
            QTest::qWait(700);
            QVERIFY2(s.alla(), "vuelve solo");
        }
        qInfo("los dos Ctrl cambian de equipo, seis veces seguidas");
    }
#endif

private Q_SLOTS:
    void initTestCase()
    {
        if (!qEnvironmentVariableIsSet("PUENTE_VISIBLE")) return;
        qunsetenv("QT_QTESTLIB_RUNNING"); // con ella, Qt pone un fondo suyo en la ventana mientras pinta el otro hilo, y Mesa se queda sin búferes
        QGuiApplication::setDesktopFileName("org.puente.Puente"); // GNOME recuerda la respuesta por programa
    }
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
    void canalGrande()
    {
        Lado a, b;
        casar(a, b);
        auto e = b.yo.equipos()[0];
        e.automatico = true;
        b.yo.guardar(e);
        a.red.conectar(b.yo.huella(), Papel::Usar);
        QTRY_VERIFY(a.abierta && b.abierta);
        QByteArray llega;
        char ultimo = 0;
        connect(&b.red, &Red::canal, this, [&](Canal *c) { connect(c, &Canal::mensaje, this, [&](char t, const QByteArray &d) { ultimo = t; if (t == 'p') llega = d; }); c->empezar(); });
        auto *c = a.red.abrirCanal("portapapeles", 0);
        QSignalSpy listo(c, &Canal::listo);
        c->empezar();
        QTRY_COMPARE(listo.size(), 1);
        QByteArray g(60 << 20, 0);
        for (qsizetype i = 0; i < g.size(); i += 997) g[i] = char(i);
        // Mientras sale, el resto del programa no puede pararse
        qint64 peor = 0;
        QElapsedTimer t;
        QTimer pulso;
        connect(&pulso, &QTimer::timeout, this, [&] { peor = qMax(peor, t.restart()); });
        c->enviar('p', g);
        c->enviar('z', "fin");
        t.start();
        pulso.start(1);
        QTRY_VERIFY_WITH_TIMEOUT(ultimo == 'z', 20000);
        QVERIFY(llega == g);
        qInfo("60 MB; la espera más larga, %lld ms", (long long)peor);
        QVERIFY(peor < 120);
    }
    void copias()
    {
        using P = Portapapeles;
        P::Copia c{true, {{"texto", {}, "ñ\n2"}, {"html", {}, "<b>ñ</b>"}, {"archivo", "../a:b.txt", "1"}, {"archivo", "../a:b.txt", "2"}, {"archivo", "nul.txt", "3"}}}, s;
        const auto d = P::juntar(c);
        QVERIFY(P::separar(d, &s));
        QVERIFY(s.secreto);
        QCOMPARE(s.partes.size(), 5);
        QCOMPARE(s.partes[4].datos, QByteArray("3"));
        for (qsizetype i = 0; i < d.size(); i += 7) { P::Copia x; P::separar(d.left(i), &x); }
        QByteArray malo = d;
        malo.replace("\"largo\":1", "\"largo\":-");
        P::Copia x;
        QVERIFY(!P::separar(malo, &x));
        QTemporaryDir t;
        const auto r = P::dejarArchivos(s, t.path() + "/copias");
        QCOMPARE(r.size(), 3);
        for (const auto &f : r) QCOMPARE(QFileInfo(f).absolutePath(), QFileInfo(t.path() + "/copias").absoluteFilePath());
        QCOMPARE(QFileInfo(r[0]).fileName(), QString(".._a_b.txt"));
        QCOMPARE(QFileInfo(r[2]).fileName(), QString("_nul.txt"));
        const auto m = P::aMime(s, r);
        QCOMPARE(m->text(), QString::fromUtf8("ñ\n2"));
        QCOMPARE(m->urls().size(), 3);
        QVERIFY(m->formats().join(' ').contains(QRegularExpression("passwordManagerHint|ExcludeClipboard")));
    }
    // Con el portapapeles de la plataforma offscreen, que vive solo dentro de este programa
    void copiaYPega()
    {
        if (QGuiApplication::platformName() != "offscreen") QSKIP("usaría el portapapeles de verdad");
        Portapapeles p;
        QSignalSpy sale(&p, &Portapapeles::copiado);
        auto *cb = QGuiApplication::clipboard();
        cb->setText("uno");
        QTRY_COMPARE(sale.size(), 1);
        cb->setText("uno"); // lo mismo no se manda dos veces
        QTest::qWait(300);
        QCOMPARE(sale.size(), 1);
        p.reenviar(); // salvo que se haya vuelto a conectar
        QTRY_COMPARE(sale.size(), 2);
        sale.clear();
        sale << QVariantList{};
        p.recibir(Portapapeles::juntar({false, {{"texto", {}, "dos"}}}));
        QTRY_COMPARE(cb->text(), QString("dos"));
        QTest::qWait(300);
        QCOMPARE(sale.size(), 1); // lo que llega no rebota
        QImage i(300, 200, QImage::Format_RGB32);
        i.fill(Qt::red);
        cb->setImage(i);
        QTRY_COMPARE(sale.size(), 2);
        Portapapeles::Copia c;
        QVERIFY(Portapapeles::separar(sale.last()[0].toByteArray(), &c));
        QCOMPARE(c.partes[0].tipo, QString("png"));
        QCOMPARE(QImage::fromData(c.partes[0].datos).pixelColor(5, 5), QColor(Qt::red));
    }
    void colchon()
    {
        Colchon c;
        QByteArray t(480 * 4, 0);
        for (int i = 0; i < 960; ++i) reinterpret_cast<qint16 *>(t.data())[i] = 8192;
        std::vector<float> s(960);
        c.sacar(s.data(), 480);
        QCOMPARE(s[0], 0.f);
        for (int i = 0; i < 5; ++i) c.meter(t); // 50 ms: ya puede sonar
        c.sacar(s.data(), 480);
        QCOMPARE(s[0], .25f);
        for (int i = 0; i < 1000; ++i) { c.meter(t); c.sacar(s.data(), 480); QCOMPARE(s[959], .25f); }
        QCOMPARE(c.medida().cortes, 0);
        for (int i = 0; i < 8; ++i) c.sacar(s.data(), 480); // un tirón
        for (int i = 0; i < 12; ++i) { c.meter(t); c.sacar(s.data(), 480); }
        QCOMPARE(c.medida().cortes, 1);
        QVERIFY(c.medida().meta > 60);
        for (int i = 0; i < 60; ++i) c.meter(t); // de golpe: no se queda con el retraso
        c.sacar(s.data(), 480);
        c.sacar(s.data(), 480);
        QVERIFY(c.medida().ms < 260);
    }
    void comprime_data()
    {
        QTest::addColumn<QString>("cual");
        for (const char *n : {"", "h264_mf", "libopenh264", "libx264"}) QTest::newRow(*n ? n : "el que toque") << QString(n);
    }
    void comprime()
    {
        QFETCH(QString, cual);
        Compresor x(1280, 720, 30, 6000000, cual);
        if (!x.vale() && !cual.isEmpty()) QSKIP("no está en este equipo");
        QVERIFY(x.vale());
        std::vector<uint8_t> y(1280 * 720), uv(1280 * 360, 128);
        Descompresor d(false);
        int salen = 0, entran = 0, peor = 0;
        for (int i = 0; i < 60; ++i) {
            for (size_t k = 0; k < y.size(); ++k) y[k] = uint8_t(60 + (k / 1280 + size_t(i) * 4) % 100);
            const auto l = x.entra(y.data(), 1280, uv.data(), 1280, i == 40);
            ++entran;
            for (const auto &t : l) {
                if (!salen) QVERIFY(t.completa);
                if (salen == 40) QVERIFY(t.completa); // la que se pidió
                bool error;
                const auto *a = d.entra(t.datos, &error);
                QVERIFY(!error && a);
                QVERIFY(qAbs(a->data[0][700 * a->linesize[0] + 5] - (60 + (700 + salen * 4) % 100)) < 25);
                ++salen;
            }
            peor = qMax(peor, entran - salen);
            QTest::qWait(5);
        }
        qInfo("%s: retiene %d imágenes", qPrintable(x.nombre()), peor);
        QVERIFY(peor <= 1);
    }
#ifdef Q_OS_LINUX
    void puntero()
    {
        VideoPw::Puntero p;
        p.hay = true;
        p.w = p.h = 2;
        p.dx = p.dy = 1;
        p.dibujo = {255, 0, 0, 255, 0, 0, 0, 0, 0, 0, 0, 128, 0, 0, 200, 255}; // rojo; nada; negro a medias; azul
        const QSize t(4, 3);
        const auto en = [&](int x, int y) { p.x = x; p.y = y; std::vector<uint8_t> q(4 * 3 * 4, 100); VideoPw::dibujar(q, t, p); return q; };
        auto q = en(1, 1);
        QVERIFY(q[0] == 0 && q[2] == 255 && q[4] == 100 && q[16] == 49 && q[20] == 200 && q[22] == 0);
        q = en(0, 0); // solo asoma la esquina
        QVERIFY(q[0] == 200 && q[4] == 100 && q[16] == 100);
        for (const auto &f : {QPoint(3, 2), QPoint(4, 3), QPoint(-1, -1), QPoint(90, -90)}) en(f.x(), f.y());
    }
#endif
#ifdef Q_OS_WIN
    void teclasWin()
    {
        // Lo que Windows cuenta de cada tecla y lo que hay que decirle para pulsarla son la misma
        QSet<quint16> todas;
        for (quint16 c = 1; c < 250; ++c) {
            const auto t = deEvdev(c);
            if (!t.vk && !t.scan) continue;
            todas << c;
            QCOMPARE(aEvdev(t.vk, t.scan, t.ext), c);
        }
        for (const quint16 c : {1, 16, 28, 29, 39, 42, 54, 57, 58, 69, 70, 86, 88, 96, 97, 98, 99, 100, 102, 103, 104, 105, 106, 107, 108, 109, 110, 111, 113, 114, 115, 119, 125, 126, 127, 163, 164, 165}) QVERIFY2(todas.contains(c), qPrintable(QString::number(c)));
    }
    void camaraVirtualWin_data()
    {
        QTest::addColumn<bool>("yuy2");
        QTest::newRow("NV12") << false;
        QTest::newRow("YUY2") << true;
    }
    void camaraVirtualWin()
    {
        // La misma DLL que carga Windows, leída directamente: ni se registra ni aparece ninguna cámara
        QFETCH(bool, yuy2);
        using Microsoft::WRL::ComPtr;
        const HMODULE m = LoadLibraryW(L"puente-camara.dll");
        QVERIFY(m);
        const auto dame = reinterpret_cast<HRESULT(STDAPICALLTYPE *)(REFCLSID, REFIID, LPVOID *)>(GetProcAddress(m, "DllGetClassObject"));
        QVERIFY(dame);
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        QVERIFY(SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE)));
        qputenv("PUENTE_CAMARA", "prueba");
        const auto cam = CamaraVirtual::crear({});
        QVERIFY(cam && cam->abrir());
        QSignalSpy falta(cam.get(), &CamaraVirtual::hacefalta);
        QTest::qWait(700);
        QVERIFY(falta.isEmpty() && !cam->enUso());
        for (int vez = 0; vez < 2; ++vez) {
            ComPtr<IClassFactory> f;
            ComPtr<IMFActivate> a;
            ComPtr<IMFMediaSource> s;
            ComPtr<IMFSourceReader> r;
            ComPtr<IMFMediaType> t;
            QVERIFY(SUCCEEDED(dame(ClsidCamara, IID_PPV_ARGS(&f))) && SUCCEEDED(f->CreateInstance(nullptr, IID_PPV_ARGS(&a))) && SUCCEEDED(a->ActivateObject(IID_PPV_ARGS(&s))));
            QCOMPARE(MFCreateSourceReaderFromMediaSource(s.Get(), nullptr, &r), S_OK);
            QCOMPARE(r->GetNativeMediaType(0, yuy2, &t), S_OK);
            QCOMPARE(r->SetCurrentMediaType(0, nullptr, t.Get()), S_OK);
            std::atomic<bool> fin = false;
            std::atomic<int> van = 0, luz = -1, color = -1;
            std::thread lee([&] {
                while (!fin) {
                    DWORD q = 0;
                    LONGLONG h = 0;
                    ComPtr<IMFSample> x;
                    ComPtr<IMFMediaBuffer> b;
                    BYTE *p = nullptr;
                    DWORD n = 0;
                    if (FAILED(r->ReadSample(0, 0, nullptr, &q, &h, &x))) break;
                    if (!x || FAILED(x->ConvertToContiguousBuffer(&b)) || FAILED(b->Lock(&p, nullptr, &n))) continue;
                    if (n == DWORD(1280 * 720 * (yuy2 ? 4 : 3) / 2)) { luz = yuy2 ? p[(300 * 1280 + 640) * 2] : p[300 * 1280 + 640]; color = yuy2 ? p[(300 * 1280 + 640) * 2 + 1] : p[1280 * 720 + 150 * 1280 + 640]; ++van; }
                    b->Unlock();
                }
            });
            const auto cierra = qScopeGuard([&] { fin = true; if (lee.joinable()) lee.join(); });
            QTRY_VERIFY_WITH_TIMEOUT(cam->enUso() && van > 0, 5000);
            QCOMPARE(int(luz), 16); // sin nada que enseñar, negro
            Compresor c(1280, 720, 30, 6000000, "libopenh264"); // el de Windows usa las mismas colas de trabajo que el lector, y lo para
            QVERIFY(c.vale());
            const std::vector<uint8_t> y(1280 * 720, 180), uv(1280 * 360, 90);
            const int antes = van;
            QElapsedTimer reloj;
            reloj.start();
            for (int i = 0; i < 40; ++i) { for (const auto &z : c.entra(y.data(), 1280, uv.data(), 1280, i == 0)) cam->imagen(z.datos); QTest::qWait(25); }
            QTRY_VERIFY(qAbs(luz - 180) < 4 && qAbs(color - 90) < 4);
            qInfo("%.0f imágenes por segundo", (van - antes) * 1000. / double(reloj.elapsed()));
            fin = true;
            lee.join();
            QCOMPARE(falta.size(), vez * 2 + 1);
            r.Reset();
            s->Shutdown();
            QTRY_VERIFY_WITH_TIMEOUT(!cam->enUso(), 3500);
            QCOMPARE(falta.size(), vez * 2 + 2);
        }
        qunsetenv("PUENTE_CAMARA");
        MFShutdown();
    }
    void capturaWin()
    {
        // Lo que se ve de verdad en el primer monitor sin girar: se comprime y se mide, sin guardarlo
        DISPLAY_DEVICEW d{};
        d.cb = sizeof d;
        QString n;
        QSize t;
        for (DWORD i = 0; n.isEmpty() && EnumDisplayDevicesW(nullptr, i, &d, 0); ++i) {
            DEVMODEW m{};
            m.dmSize = sizeof m;
            if ((d.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) && EnumDisplaySettingsExW(d.DeviceName, ENUM_CURRENT_SETTINGS, &m, 0) && m.dmDisplayOrientation == DMDO_DEFAULT) { n = QString::fromWCharArray(d.DeviceName); t = QSize(int(m.dmPelsWidth), int(m.dmPelsHeight)); }
        }
        if (n.isEmpty()) QSKIP("sin monitor");
        VideoWin v(n, t);
        int completas = 0, otras = 0, malas = 0, vistas = 0;
        Descompresor x(false);
        connect(&v, &VideoWin::paquete, this, [&](bool c, const QByteArray &h) {
            ++(c ? completas : otras);
            bool error;
            if (const auto *a = x.entra(h, &error)) { ++vistas; QCOMPARE(QSize(a->width, a->height), t); }
            malas += error;
        });
        v.ver(true);
        for (int i = 0; i < 100 && !completas; ++i) QTest::qWait(50);
        if (!completas) QSKIP("Windows no deja copiar la pantalla ahora");
        const int antes = completas;
        v.ver(true); // lo que se pide al perderse algo
        QTRY_VERIFY_WITH_TIMEOUT(completas > antes, 3000);
        QTest::qWait(1000);
        v.pausar(true);
        QTest::qWait(200);
        const int van = completas + otras;
        QTest::qWait(500);
        QCOMPARE(completas + otras, van);
        QVERIFY(!malas && vistas);
        qInfo("%dx%d: %d completas y %d parciales", t.width(), t.height(), completas, otras);
    }
#endif
    void comprimePantalla_data()
    {
        QTest::addColumn<QString>("cual");
        for (const char *n : {"", "h264_vaapi", "libx264", "h264_nvenc", "h264_amf", "h264_qsv", "h264_mf", "libopenh264"}) QTest::newRow(*n ? n : "el que toque") << QString(n);
    }
    void comprimePantalla()
    {
        QFETCH(QString, cual);
        Compresor x(1920, 1080, Compresor::Pantalla{}, cual);
        if (!x.vale() && !cual.isEmpty()) QSKIP("no está en este equipo");
        QVERIFY(x.vale());
        std::vector<uint32_t> p(1920 * 1080);
        Descompresor d(false);
        qint64 total = 0, peor = 0, bytes = 0;
        for (int i = 0; i < 40; ++i) {
            for (int y = 0; y < 1080; ++y) for (int c = 0; c < 1920; ++c) p[size_t(y * 1920 + c)] = y < 200 ? 0xffc04020 : ((c + i * 8) / 24 + y / 24) % 2 ? 0xffffffff : 0xff202020;
            QElapsedTimer t;
            t.start();
            const auto l = x.entraBgrx(reinterpret_cast<const uint8_t *>(p.data()), 1920 * 4, i == 20);
            total += t.nsecsElapsed();
            peor = qMax(peor, t.nsecsElapsed());
            QCOMPARE(l.size(), 1); // ninguna se queda dentro
            if (i == 20) QVERIFY(l[0].completa);
            bytes += l[0].datos.size();
            bool error;
            const auto *a = d.entra(l[0].datos, &error);
            QVERIFY(!error);
            if (!a) continue;
            // #c04020 en BT.601 limitado
            QVERIFY(qAbs(a->data[0][100 * a->linesize[0] + 900] - 101) < 4);
            QVERIFY(qAbs(a->data[1][50 * a->linesize[1] + 450] - 95) < 4 && qAbs(a->data[2][50 * a->linesize[2] + 450] - 186) < 4);
        }
        qInfo("%s: %.1f ms por imagen, la peor %.1f, %lld KB de media", qPrintable(x.nombre()), total / 40e6, peor / 1e6, (long long)bytes / 40960);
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
        QByteArray altavoz;
        MicrofonoFalso *mic = nullptr;
        CamaraFalsa *cam = nullptr;
        SonidoFalso *son = nullptr;
        CamaraVFalsa *camv = nullptr;
        pp.altavoces = [&] { return std::make_unique<AltavocesFalsos>(&altavoz); };
        pp.microfono = [&] { auto c = std::make_unique<MicrofonoFalso>(); mic = c.get(); return c; };
        pp.camara = [&] { auto c = std::make_unique<CamaraFalsa>(); cam = c.get(); return c; };
        pu.sonidoVirtual = [&] { auto c = std::make_unique<SonidoFalso>(); son = c.get(); return c; };
        pu.camaraVirtual = [&] { auto c = std::make_unique<CamaraVFalsa>(); camv = c.get(); return c; };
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
        // Sonido y cámara: apagados hasta que hacen falta
        QTRY_VERIFY(mic && cam && son && camv);
        QVERIFY(!mic->abierto && !cam->on);
        QTRY_VERIFY(([&] { Q_EMIT son->suena("musica"); QTest::qWait(20); return altavoz.contains("musica"); })());
        son->uso = true;
        Q_EMIT son->micro(true);
        QTRY_COMPARE(son->oye, QByteArray("hola"));
        QVERIFY(sp->microAbierto());
        camv->uso = true;
        Q_EMIT camv->hacefalta(true);
        QTRY_COMPARE(camv->vista, QByteArray("foto"));
        QVERIFY(camv->sabe["nueva"].toBool() && sp->camaraEncendida());
        Q_EMIT camv->poner({{"zoom", 2}});
        QTRY_COMPARE(cam->puesto["zoom"].toInt(), 2);
        Q_EMIT son->micro(false);
        QTRY_VERIFY(!mic->abierto);
        // Si se corta la conexión de la cámara, se apaga; al volver, sigue haciendo falta y se enciende
        for (auto *c : su->findChildren<Canal *>()) if (c->tipo() == "camara") c->findChild<QSslSocket *>()->abort();
        QTRY_VERIFY(!cam->on);
        QTRY_VERIFY(cam->on);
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
            // PUENTE_FOTO=archivo.png: guarda, en grises, lo que se ve en la primera pantalla a los 4 s
            Descompresor foto(false);
            QElapsedTimer cuando;
            cuando.start();
            p.destino = [&] {
                auto d = Destino::crear(a.carpeta.path());
                if (d && qEnvironmentVariableIsSet("PUENTE_FOTO")) connect(d.get(), &Destino::paquete, this, [&, hecha = false](int n, bool, const QByteArray &h) mutable {
                    bool error;
                    const auto *f = n || hecha ? nullptr : foto.entra(h, &error);
                    if (f && cuando.elapsed() > 8000) hecha = QImage(f->data[0], f->width, f->height, f->linesize[0], QImage::Format_Grayscale8).save(qEnvironmentVariable("PUENTE_FOTO"));
                });
                return d;
            };
            p.oculta = !visible;
            // PUENTE_TODO=falso: aparatos simulados, y con QT_QPA_PLATFORM=offscreen tampoco se toca el portapapeles de verdad
            // PUENTE_TODO=1: además, cámara, micrófono, altavoces y portapapeles de verdad. Solo se mide; no se guarda nada
            const bool todo = qEnvironmentVariableIsSet("PUENTE_TODO");
            AltavozMedidor *medidor = nullptr;
            std::unique_ptr<QMimeData> antes; // lo que tenía copiado el usuario, para devolvérselo
            const auto devolver = qScopeGuard([&] { if (antes) { QGuiApplication::clipboard()->setMimeData(antes.release()); QTest::qWait(200); } });
            if (todo) {
                QFile marca(a.carpeta.path() + "/sonido-elegido"); // que no cambie los aparatos por defecto
                QVERIFY(marca.open(QIODevice::WriteOnly));
                QString id;
                for (const auto &c : Camara::lista()) if (c.nombre.contains("HD 2MP")) id = c.id;
                p.altavoces = &Altavoces::crear;
                p.microfono = &Microfono::crear;
                p.camara = [id] { return id.isEmpty() ? nullptr : Camara::crear(id); };
                p.sonidoVirtual = [&] { return SonidoVirtual::crear(a.carpeta.path()); };
                p.camaraVirtual = [&] { return CamaraVirtual::crear(a.carpeta.path()); };
                if (qEnvironmentVariable("PUENTE_TODO") == "falso") {
                    p.altavoces = [&] { auto c = std::make_unique<AltavozMedidor>(); medidor = c.get(); return c; };
                    p.microfono = [] { return std::make_unique<MicrofonoTono>(); };
                    p.camara = [] { return std::make_unique<CamaraPatron>(); };
                }
                p.portapapeles = true;
                if (contra) {
                    antes = std::make_unique<QMimeData>();
                    const auto *m = QGuiApplication::clipboard()->mimeData();
                    if (m && m->hasImage()) antes->setImageData(m->imageData());
                    if (m) for (const auto &f : m->formats()) antes->setData(f, m->data(f));
                    QGuiApplication::clipboard()->setText(QString::fromUtf8("desde el PC: ñ €"));
                }
            }
            // PUENTE_SITIO=archivo: colocación guardada que se usa y se actualiza
            const QString sitio = qEnvironmentVariable("PUENTE_SITIO"), suyo = a.carpeta.path() + "/sitio.json";
            if (!sitio.isEmpty()) QFile::copy(sitio, suyo);
            const auto guardar = qScopeGuard([&] { if (!sitio.isEmpty() && QFile::exists(suyo)) { QFile::remove(sitio); QFile::copy(suyo, sitio); } });
            Sesion s(&a.red, p);
            connect(&s, &Sesion::fallo, this, [&](const QString &t) { fallo = t; });
            if (sirve) { QTRY_VERIFY_WITH_TIMEOUT(!a.fines.isEmpty() || !fallo.isEmpty(), real * 1000 + 20000); QCOMPARE(fallo, QString()); }
            else if (qEnvironmentVariableIsSet("PUENTE_QUIETO")) { // con la captura de verdad, pero con el mando aquí: para probar desde fuera los aparatos y el portapapeles
                QTRY_VERIFY_WITH_TIMEOUT(s.alla(), 15000);
                s.cambiar(false);
                QTest::qWait(real * 1000);
            }
            else if (visible) probarVisible(s, real);
            else {
                QTRY_VERIFY_WITH_TIMEOUT(s.alla(), 15000);
                for (int i = 0; i < real; ++i) {
                    // El ratón, en círculos, para que haya algo que enseñar
                    for (int j = 0; j < 100; ++j) { Q_EMIT teclado->mover(j < 50 ? 6 : -6, j % 50 < 25 ? 6 : -6); QTest::qWait(10); }
                    for (auto *v : s.pantallas()) { const auto m = v->medida(); qInfo("%s: %dx%d, %d img/s, %.1f ms, %s, centro #%06x", qPrintable(v->title()), m.tam.width(), m.tam.height(), m.imagenes, m.ms, m.grafica ? "gráfica" : "procesador", m.centro & 0xffffff); }
                }
                if (QGuiApplication::platformName() != "offscreen") for (auto *v : s.pantallas()) QVERIFY(v->medida().tam.isValid());
                if (medidor) qInfo("altavoz: %.1f s de sonido, fuerza %.0f", medidor->cuenta / 96000, std::sqrt(medidor->suma / qMax(1., medidor->cuenta)));
                if (todo) {
                    auto *cb = QGuiApplication::clipboard();
                    qInfo("cámara encendida: %d, micrófono abierto: %d", s.camaraEncendida(), s.microAbierto()); // ya deberían estar apagados
                    QTRY_COMPARE_WITH_TIMEOUT(cb->text(), QString::fromUtf8("desde el portátil: ñ €"), 5000);
                    QTemporaryDir t;
                    QFile f(t.path() + "/copia de prueba.bin");
                    QVERIFY(f.open(QIODevice::WriteOnly));
                    f.write(QByteArray(3000000, 'x'));
                    f.close();
                    auto *m = new QMimeData;
                    m->setUrls({QUrl::fromLocalFile(f.fileName())});
                    cb->setMimeData(m);
                    QTest::qWait(3000);
                }
                Q_EMIT teclado->boton(272, true);
                Q_EMIT teclado->boton(272, false);
                QTest::qWait(500);
                for (const quint16 c : {30, 39}) { Q_EMIT teclado->tecla(c, true); QTest::qWait(60); Q_EMIT teclado->tecla(c, false); } // la A y la Ñ
                Q_EMIT teclado->rueda(-120, 0);
                QTest::qWait(700);
                teclado->cambiar(false); // el puntero tiene que volver a una pantalla del otro equipo
                QTest::qWait(1000);
            }
            if (!a.fines.isEmpty()) return;
        }
        QTRY_VERIFY(ms.size() >= 2);
        qInfo("retardo %.1f ms", ms.last()[0].toDouble());
        if (contra) a.red.terminar();
        QTRY_COMPARE(a.fines, QList{Enlace::Fin::Usuario});
    }
    // PUENTE_APARATOS=1: enciende de verdad la cámara y el micrófono unos segundos y da un tono suave. Solo mide: no guarda nada
    void aparatos()
    {
        const auto que = qEnvironmentVariable("PUENTE_APARATOS"); // camara, sonido, virtual
        if (que.isEmpty()) QSKIP("solo a propósito: enciende la cámara y el micrófono");
        if (que == "virtual") { // la cámara virtual, sesión tras sesión: hay versiones de v4l2loopback que no la sueltan bien
            for (int i = 0; i < 5; ++i) {
                QTemporaryDir t;
                QVERIFY2(CamaraVirtual::crear(t.path()), qPrintable(QString("a la %1.ª").arg(i + 1)));
                QTest::qWait(300);
            }
            return;
        }
        if (que == "camara") {
        QString id;
        for (const auto &c : Camara::lista()) {
            qInfo("cámara disponible: %s", qPrintable(c.nombre));
            if (c.nombre.contains(qEnvironmentVariable("PUENTE_CUAL", "HD 2MP"))) id = c.id;
        }
        QVERIFY(!id.isEmpty());
        auto cam = Camara::crear(id);
        Descompresor d(false);
        QJsonObject informe;
        int imagenes = 0, malas = 0, luz = 0;
        qint64 primera = 0, ultima = 0, hueco = 0;
        QSize tam;
        QElapsedTimer t;
        connect(cam.get(), &Camara::informe, this, [&](const QJsonObject &o) { informe = o; });
        connect(cam.get(), &Camara::imagen, this, [&](bool, const QByteArray &h) {
            bool error = false;
            const auto *a = d.entra(h, &error);
            if (error || !a) { ++malas; return; }
            if (!imagenes++) primera = t.elapsed(); else hueco = qMax(hueco, t.elapsed() - ultima);
            ultima = t.elapsed();
            tam = {a->width, a->height};
            luz = a->data[0][a->height / 2 * a->linesize[0] + a->width / 2];
        });
        t.start();
        cam->encender(true);
        QTest::qWait(5000);
        cam->encender(false);
        const int fin = imagenes;
        qInfo("cámara: %dx%d, primera a los %lld ms, %d imágenes (%.1f/s), %d malas, hueco mayor %lld ms, luz %d", tam.width(), tam.height(), (long long)primera, imagenes, (imagenes - 1) * 1000. / qMax<qint64>(1, ultima - primera), malas, (long long)hueco, luz);
        qInfo("ajustes: %s", QJsonDocument(informe).toJson(QJsonDocument::Compact).constData());
        QTest::qWait(700);
        QCOMPARE(imagenes, fin);
        QVERIFY(imagenes > 40 && !malas);
        return;
        }
        auto mic = Microfono::crear();
        auto alt = Altavoces::crear();
        // Micrófono, con el tono sonando la segunda mitad
        int trozos = 0;
        double fuerza[2] = {}, suma = 0;
        int cuenta = 0;
        connect(mic.get(), &Microfono::trozo, this, [&](const QByteArray &p) {
            ++trozos;
            const auto *m = reinterpret_cast<const qint16 *>(p.constData());
            for (int i = 0; i < p.size() / 2; ++i) suma += double(m[i]) * m[i];
            cuenta += int(p.size() / 2);
        });
        mic->abrir(true);
        QTest::qWait(2500);
        fuerza[0] = cuenta ? std::sqrt(suma / cuenta) : 0;
        suma = cuenta = 0;
        QElapsedTimer tono;
        tono.start();
        for (int k = 0; k < 150; ++k) { // 1,5 s
            QByteArray p(480 * 4, 0);
            auto *m = reinterpret_cast<qint16 *>(p.data());
            for (int i = 0; i < 480; ++i) {
                const double seg = (k * 480 + i) / 48000.;
                m[i * 2] = m[i * 2 + 1] = qint16(1600 * std::sin(6.283185307 * 440 * seg) * std::min({1., seg * 10, (1.5 - seg) * 10}));
            }
            alt->poner(p);
            while (tono.elapsed() < (k + 1) * 10) QTest::qWait(1);
        }
        QTest::qWait(300);
        fuerza[1] = cuenta ? std::sqrt(suma / cuenta) : 0;
        mic->abrir(false);
        const int abierto = trozos;
        qInfo("micrófono: %d trozos de 20 ms, fuerza en silencio %.1f y con el tono %.1f (de 32768)", trozos, fuerza[0], fuerza[1]);
        QTest::qWait(300);
        QCOMPARE(trozos, abierto);
        QVERIFY(trozos > 150);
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
        pu.destino = [&] { return std::make_unique<DestinoFalso>(&hecho, true); };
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
int main(int c, char **v)
{
    QApplication a(c, v);
    Pruebas p;
    const int r = QTest::qExec(&p, c, v);
    fflush(nullptr);
    _Exit(r); // por lo mismo que en main.cpp
}
#include "pruebas.moc"
