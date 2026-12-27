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
        QCOMPARE(a.red.visto(b.yo.huella())->direccion, QString("192.168.1.9"));
        for (int i = 0; i < 300; ++i) a.red.anotar(anuncio(QString("%1").arg(i, 16, 16, QChar('0')), "z", 5), de);
        QCOMPARE(a.red.vistos().size(), 64);
    }
    // Entre dos máquinas: PUENTE_SERVIR=puerto en una y PUENTE_CONTRA=puerto en la otra, unidas por un túnel SSH
    void entreEquipos()
    {
        const int sirve = qEnvironmentVariableIntValue("PUENTE_SERVIR"), contra = qEnvironmentVariableIntValue("PUENTE_CONTRA");
        if (!sirve && !contra) QSKIP("solo a mano, con dos máquinas");
        Lado a;
        if (sirve) { a.red.m_server.close(); QVERIFY(a.red.escuchar(quint16(sirve), true)); }
        else a.red.emparejar("127.0.0.1", quint16(contra));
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
        QTRY_VERIFY(ms.size() >= 2);
        qInfo("retardo %.1f ms", ms.last()[0].toDouble());
        if (contra) a.red.terminar();
        QTRY_COMPARE(a.fines, QList{Enlace::Fin::Usuario});
    }
    // El recorrido entero pulsando botones
    void ventanas()
    {
        Lado a, b;
        Ventana va(&a.yo, &a.red), vb(&b.yo, &b.red);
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
        foto(va, "5-conectado");
        QVERIFY(pulsar(vb, "Desconectar"));
        QTRY_VERIFY(!a.red.enlace());
        QCOMPARE(va.m_hojas->currentIndex(), 0);
    }
};
QTEST_MAIN(Pruebas)
#include "pruebas.moc"
