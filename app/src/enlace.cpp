#include "enlace.h"
#include "mensajes.h"
#include <QCryptographicHash>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRandomGenerator>
#include <QSslConfiguration>
#include <iterator>

static constexpr quint32 Tope = 16 * 1024; // por aquí solo va el control
static const char *const Motivos[] = {"usuario", "rechazado", "ocupado", "no-emparejado", "otro-equipo", "yo-mismo", "version", "caducado", "cortado", "protocolo", "no-puede"};

static QByteArray sha(std::initializer_list<QByteArray> l)
{
    QCryptographicHash h(QCryptographicHash::Sha256);
    for (const auto &d : l) h.addData(d); // todas las piezas tienen largo fijo: no hay dos listas que den lo mismo
    return h.result();
}

QSslConfiguration Enlace::cifrado(const Identidad &yo)
{
    auto c = QSslConfiguration::defaultConfiguration();
    c.setProtocol(QSsl::TlsV1_3OrLater);
    c.setCaCertificates({});
    c.setLocalCertificate(yo.certificado());
    c.setPrivateKey(yo.clave());
    // Los certificados se firman solos: TLS demuestra que el otro tiene la clave y la huella se comprueba en cifrada() y saludo()
    c.setPeerVerifyMode(QSslSocket::QueryPeer);
    return c;
}

Enlace::Enlace(Identidad *yo, QSslSocket *s, quint16 miPuerto, QObject *padre)
    : QObject(padre), m_yo(yo), m_s(s), m_entrante(true), m_miPuerto(miPuerto)
{
    s->setParent(this);
    preparar();
}

Enlace::Enlace(Identidad *yo, const QString &direccion, quint16 puerto, const QByteArray &esperado, Papel papel, Modo modo, quint16 miPuerto, QObject *padre)
    : QObject(padre), m_yo(yo), m_s(new QSslSocket(this)), m_entrante(false), m_sesion(!esperado.isEmpty()), m_papel(papel), m_modo(modo), m_esperado(esperado), m_direccion(direccion), m_puerto(puerto), m_miPuerto(miPuerto)
{
    m_s->setSslConfiguration(cifrado(*yo));
    preparar();
}

void Enlace::preparar()
{
    m_plazo.setSingleShot(true);
    connect(&m_plazo, &QTimer::timeout, this, [this] { terminar(Fin::Caducado); });
    m_pulso.setInterval(1000);
    connect(&m_pulso, &QTimer::timeout, this, [this] {
        if (m_oido.elapsed() > 5000) { terminar(Fin::Cortado); return; }
        QByteArray b(8, 0);
        qToLittleEndian<qint64>(m_reloj.nsecsElapsed(), b.data());
        enviar('P', b);
    });
    connect(m_s, &QSslSocket::readyRead, this, &Enlace::leer);
    connect(m_s, &QSslSocket::disconnected, this, [this] { leer(); cerrar(Fin::Cortado); });
    connect(m_s, &QSslSocket::errorOccurred, this, [this] { if (m_fase == Fase::Abriendo) cerrar(Fin::Cortado); });
    if (!m_entrante) connect(m_s, &QSslSocket::encrypted, this, &Enlace::cifrada);
}

void Enlace::empezar()
{
    m_plazo.start(6000);
    if (m_entrante) cifrada();
    else m_s->connectToHostEncrypted(m_direccion, m_puerto);
}

void Enlace::cifrada()
{
    const auto c = m_s->peerCertificate();
    if (c.isNull()) { terminar(Fin::Protocolo); return; }
    m_otro.huella = c.digest(QCryptographicHash::Sha256);
    if (m_otro.huella == m_yo->huella()) { terminar(Fin::YoMismo); return; }
    // Antes de decir nada: que sea el equipo de siempre y no otro que ha cogido su dirección
    if (m_sesion && m_otro.huella != m_esperado) { terminar(Fin::OtroEquipo); return; }
    m_s->setSocketOption(QAbstractSocket::LowDelayOption, 1);
    m_otro.direccion = m_s->peerAddress().toString();
    if (m_otro.direccion.startsWith("::ffff:")) m_otro.direccion.remove(0, 7);
    m_otro.puerto = m_puerto;
    m_fase = Fase::Saludo;
    if (!m_entrante) saludar();
    leer();
}

void Enlace::enviar(char t, const QByteArray &d) { if (m_s) mensajes::enviar(m_s, t, d); }

void Enlace::saludar()
{
    QJsonObject o{{"version", Version}, {"nombre", m_yo->nombre()}, {"sistema", Identidad::sistema()}, {"puerto", m_miPuerto}};
    if (!m_entrante) {
        o["quiere"] = m_sesion ? "sesion" : "emparejar";
        if (m_sesion) { o["papel"] = m_papel == Papel::Prestar ? "prestar" : "usar"; o["modo"] = Monitor::aTexto(m_modo); }
    }
    enviar('H', QJsonDocument(o).toJson(QJsonDocument::Compact));
}

void Enlace::leer()
{
    char t;
    QByteArray d;
    while (m_s && m_fase != Fase::Cerrada && m_fase != Fase::Abriendo) {
        const auto h = mensajes::leer(m_s, Tope, &t, &d);
        if (h == mensajes::Hay::Nada) return;
        if (h == mensajes::Hay::Enorme) { terminar(Fin::Protocolo); return; }
        mensaje(t, d);
    }
}

void Enlace::mensaje(char t, const QByteArray &d)
{
    if (t == 'X') {
        Fin f = Fin::Cortado;
        for (int i = 0; i < int(std::size(Motivos)); ++i) if (d == Motivos[i]) f = Fin(i);
        cerrar(f);
        return;
    }
    switch (m_fase) {
    case Fase::Saludo:
        if (t == 'H') { saludo(QJsonDocument::fromJson(d).object()); return; }
        break;
    case Fase::Numeros:
        if (d.size() != 32) break;
        if (m_entrante && t == 'E' && m_compromiso.isEmpty()) {
            m_compromiso = d;
            enviar('N', m_numero);
            return;
        }
        if (m_entrante && t == 'N' && !m_compromiso.isEmpty()) {
            // Si el número no es el prometido, alguien intenta forzar que los códigos coincidan
            if (sha({"pontella-compromiso", d}) != m_compromiso) break;
            calcular(d);
            return;
        }
        if (!m_entrante && t == 'N') {
            enviar('N', m_numero);
            calcular(d);
            return;
        }
        break;
    case Fase::Codigo:
        if (t == 'K' && !m_elSi) { m_elSi = true; quizaEmparejado(); return; }
        break;
    case Fase::Peticion:
        if (t == 'R' && !m_entrante) { abrir(); return; }
        break;
    case Fase::Abierta:
        m_oido.restart();
        if (t == 'P' && d.size() == 8) { enviar('Q', d); return; }
        if (t == 'Q' && d.size() == 8) { Q_EMIT retardo(double(m_reloj.nsecsElapsed() - qFromLittleEndian<qint64>(d.constData())) / 1e6); return; }
        if (t >= 'a' && t <= 'z') Q_EMIT datos(t, d);
        return; // un mensaje de una versión posterior no corta la sesión
    default: break;
    }
    terminar(Fin::Protocolo);
}

void Enlace::saludo(const QJsonObject &o)
{
    if (o["version"].toInt() != Version) { terminar(Fin::Version); return; }
    if (m_entrante && o["quiere"].toString() == "canal") {
        if (!m_yo->equipo(m_otro.huella)) { terminar(Fin::NoEmparejado); return; }
        Q_EMIT pideCanal(o["tipo"].toString(), o["n"].toInt(-1));
        terminar(Fin::Rechazado); // si nadie lo ha cogido
        return;
    }
    m_otro.nombre = Identidad::limpio(o["nombre"].toString());
    if (m_otro.nombre.isEmpty()) m_otro.nombre = tr("Equipo sin nombre");
    m_otro.sistema = o["sistema"].toString() == "windows" ? "windows" : "linux";
    if (const int p = o["puerto"].toInt(); m_entrante && p > 0 && p < 65536) m_otro.puerto = quint16(p);
    const Equipo *conocido = m_yo->equipo(m_otro.huella);
    if (m_entrante) {
        const auto q = o["quiere"].toString();
        if (q != "sesion" && q != "emparejar") { terminar(Fin::Protocolo); return; }
        m_sesion = q == "sesion";
        if (m_sesion && !conocido) { terminar(Fin::NoEmparejado); return; }
        if (m_sesion) m_papel = o["papel"].toString() == "prestar" ? Papel::Usar : Papel::Prestar;
        m_modo = Monitor::aModo(o["modo"].toString());
    }
    if (conocido) m_otro.automatico = conocido->automatico;
    m_fase = m_sesion ? Fase::Peticion : Fase::Numeros;
    m_plazo.start(m_sesion ? 60000 : 6000);
    if (m_entrante) {
        Q_EMIT presentado(); // aquí se rechaza si ya hay otra conexión
        if (m_fase == Fase::Cerrada) return;
        saludar();
    }
    if (m_sesion) {
        if (!m_entrante) return;
        if (m_otro.automatico) abrir();
        else Q_EMIT peticion();
        return;
    }
    m_numero.resize(32);
    QRandomGenerator::system()->fillRange(reinterpret_cast<quint32 *>(m_numero.data()), 8);
    if (!m_entrante) enviar('E', sha({"pontella-compromiso", m_numero}));
}

// Los dos lados calculan el mismo código solo si ven los mismos certificados. Quien se ponga en medio tiene
// una posibilidad entre un millón por intento: se compromete con su número antes de conocer el otro.
void Enlace::calcular(const QByteArray &suyo)
{
    const QByteArray yo = m_yo->huella(), el = m_otro.huella;
    const auto h = m_entrante ? sha({"pontella-codigo", el, yo, suyo, m_numero}) : sha({"pontella-codigo", yo, el, m_numero, suyo});
    m_fase = Fase::Codigo;
    m_plazo.start(120000);
    Q_EMIT codigo(QStringLiteral("%1").arg(qFromBigEndian<quint64>(h.constData()) % 1000000, 6, 10, QChar('0')));
}

void Enlace::codigoIgual()
{
    if (m_fase != Fase::Codigo || m_yoSi) return;
    m_yoSi = true;
    enviar('K');
    quizaEmparejado();
}

void Enlace::quizaEmparejado()
{
    if (!m_yoSi || !m_elSi) return;
    m_yo->guardar(m_otro);
    m_fase = Fase::Cerrada; // la sesión se abre después, con otra conexión
    m_plazo.stop();
    soltar();
    Q_EMIT emparejado();
}

void Enlace::responder(bool si)
{
    if (m_fase != Fase::Peticion || !m_entrante) return;
    if (si) abrir();
    else terminar(Fin::Rechazado);
}

void Enlace::abrir()
{
    // Se vuelve a mirar: han podido olvidarlo mientras se preguntaba
    const Equipo *conocido = m_yo->equipo(m_otro.huella);
    if (!conocido) { terminar(Fin::NoEmparejado); return; }
    m_otro.automatico = conocido->automatico; // lo de sinPreguntar() vale solo para esta vez
    m_otro.modo = conocido->modo; // y lo último elegido, que no se pierda
    m_otro.papel = conocido->papel;
    m_yo->guardar(m_otro); // recuerda el nombre y la última dirección
    if (m_entrante) enviar('R');
    m_fase = Fase::Abierta;
    m_plazo.stop();
    m_reloj.start();
    m_oido.start();
    m_pulso.start();
    Q_EMIT abierta();
}

void Enlace::terminar(Fin f)
{
    if (m_fase == Fase::Cerrada) return;
    if (m_s && m_s->isEncrypted()) enviar('X', Motivos[int(f)]);
    cerrar(f);
}

void Enlace::cerrar(Fin f)
{
    if (m_fase == Fase::Cerrada) return;
    m_fase = Fase::Cerrada;
    m_plazo.stop();
    m_pulso.stop();
    soltar();
    Q_EMIT cerrada(f);
}

void Enlace::soltar()
{
    auto *s = m_s.data();
    m_s = nullptr;
    if (s) mensajes::soltar(s, this);
}

QSslSocket *Enlace::ceder()
{
    auto *s = m_s.data();
    m_s = nullptr;
    m_fase = Fase::Cerrada;
    m_plazo.stop();
    s->disconnect(this);
    s->setParent(nullptr);
    return s;
}
