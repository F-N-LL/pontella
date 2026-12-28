#include "portapapeles.h"
#include <QBuffer>
#include <QClipboard>
#include <QCryptographicHash>
#include <QDateTime>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QThreadPool>
#include <QUrl>
#include <QtEndian>
#ifdef PONTELLA_KDE
#include <KSystemClipboard>
#endif

static const QString Marca = QStringLiteral("application/x-pontella");
// Lo que ponen los gestores de contraseñas para que no quede en los historiales
static const QString SecretoKde = QStringLiteral("x-kde-passwordManagerHint");
static QString deWindows(const char *n) { return QStringLiteral("application/x-qt-windows-mime;value=\"%1\"").arg(QLatin1String(n)); }

// En Wayland, un programa que no está delante solo ve el portapapeles por la vía de KDE
#ifdef PONTELLA_KDE
static const QMimeData *mirar() { return KSystemClipboard::instance()->mimeData(QClipboard::Clipboard); }
static void poner(QMimeData *m) { KSystemClipboard::instance()->setMimeData(m, QClipboard::Clipboard); }
#else
static const QMimeData *mirar() { return QGuiApplication::clipboard()->mimeData(); }
static void poner(QMimeData *m) { QGuiApplication::clipboard()->setMimeData(m); }
#endif

static QByteArray huella(const Portapapeles::Copia &c)
{
    QCryptographicHash h(QCryptographicHash::Sha256);
    for (const auto &p : c.partes) { for (const auto &d : {p.tipo.toUtf8(), QByteArray::number(p.datos.size()), p.datos}) { h.addData(d); h.addData("\n"); } }
    return h.result();
}

Portapapeles::Portapapeles(SistemaCopias *sistema, QObject *padre) : QObject(padre), m_aparte(sistema), m_sistema(sistema)
{
    m_espera.setSingleShot(true);
    m_espera.setInterval(120); // algunos programas lo cambian varias veces seguidas
    connect(&m_espera, &QTimer::timeout, this, &Portapapeles::leer);
    if (sistema) { connect(sistema, &SistemaCopias::cambia, this, [this] { m_espera.start(); }); return; }
#ifdef PONTELLA_KDE
    connect(KSystemClipboard::instance(), &KSystemClipboard::changed, this, [this](QClipboard::Mode m) { if (m == QClipboard::Clipboard) m_espera.start(); });
#else
    connect(QGuiApplication::clipboard(), &QClipboard::dataChanged, this, [this] { m_espera.start(); });
#endif
}

QByteArray Portapapeles::juntar(const Copia &c)
{
    QJsonArray a;
    for (const auto &p : c.partes) a << QJsonObject{{"tipo", p.tipo}, {"largo", p.datos.size()}};
    const QByteArray j = QJsonDocument(QJsonObject{{"secreto", c.secreto}, {"partes", a}}).toJson(QJsonDocument::Compact);
    QByteArray d(4, 0);
    qToLittleEndian(quint32(j.size()), d.data());
    d += j;
    for (const auto &p : c.partes) d += p.datos;
    return d;
}

bool Portapapeles::separar(const QByteArray &d, Copia *c)
{
    const quint32 n = d.size() >= 4 ? qFromLittleEndian<quint32>(d.constData()) : 0;
    if (!n || n > d.size() - 4) return false;
    const auto o = QJsonDocument::fromJson(d.mid(4, n)).object();
    c->secreto = o["secreto"].toBool();
    qint64 i = 4 + qint64(n);
    for (const auto &q : o["partes"].toArray()) {
        const auto v = q.toObject();
        const qint64 k = v["largo"].toInteger(-1);
        if (k < 0 || k > d.size() - i) return false;
        c->partes << Parte{v["tipo"].toString(), d.mid(i, k)};
        i += k;
    }
    return !c->partes.isEmpty();
}

std::unique_ptr<QMimeData> Portapapeles::aMime(const Copia &c, const QStringList &rutas)
{
    auto m = std::make_unique<QMimeData>();
    bool algo = false;
    for (const auto &p : c.partes) {
        if (p.tipo == "texto") m->setText(QString::fromUtf8(p.datos));
        else if (p.tipo == "html") m->setHtml(QString::fromUtf8(p.datos));
        else if (p.tipo == "png") {
            QImage i;
            if (!i.loadFromData(p.datos, "PNG")) continue;
            m->setData("image/png", p.datos);
#ifdef Q_OS_WIN
            m->setImageData(i); // casi ningún programa de Windows entiende PNG
#endif
        } else continue;
        algo = true;
    }
    if (!rutas.isEmpty()) {
        QList<QUrl> u;
        for (const auto &r : rutas) u << QUrl::fromLocalFile(r);
        m->setUrls(u);
        algo = true;
    }
    if (!algo) return nullptr;
    m->setData(Marca, "1");
    if (c.secreto) {
#ifdef Q_OS_WIN
        m->setData(deWindows("ExcludeClipboardContentFromMonitorProcessing"), "1");
        for (const char *n : {"CanIncludeInClipboardHistory", "CanUploadToCloudClipboard"}) m->setData(deWindows(n), QByteArray(4, 0));
#else
        m->setData(SecretoKde, "secret");
#endif
    }
    return m;
}

void Portapapeles::leer()
{
    if (!m_aparte) { mandar(mirar()); return; }
    if (m_sistema) m_sistema->leer([yo = QPointer<Portapapeles>(this)](const QMimeData *m) { if (yo) yo->mandar(m); });
}

void Portapapeles::reenviar()
{
    if (m_ultimo != m_archivos) m_ultimo.clear(); // los archivos ya saben ellos si han llegado
    m_deNuevo = true;
    leer();
}

// Apunta lo copiado y dice si hay que mandarlo
bool Portapapeles::nuevo(const QByteArray &h)
{
    m_ultimo = h;
    ++m_cambios;
    if (m_callado) { m_secreta = h; return false; }
    if (h == m_secreta) return false;
    m_secreta.clear();
    return true;
}

void Portapapeles::mandar(const QMimeData *m)
{
    const bool deNuevo = std::exchange(m_deNuevo, false);
    if (!m || m->hasFormat(Marca)) return; // lo ha puesto Pontella
    const auto urls = m->hasUrls() ? m->urls() : QList<QUrl>();
    QStringList rutas;
    QCryptographicHash h(QCryptographicHash::Sha256);
    bool archivos = !urls.isEmpty(), carpeta = false;
    for (const auto &u : urls) {
        const QFileInfo f(u.toLocalFile());
        if (!(archivos = u.isLocalFile() && f.exists())) break;
        carpeta = carpeta || f.isDir();
        rutas << f.filePath();
        h.addData((f.filePath() + '\n' + QString::number(f.size()) + '\n' + QString::number(f.lastModified().toMSecsSinceEpoch()) + '\n').toUtf8());
    }
    if (archivos) {
        ++m_vez;
        // De una carpeta no se sabe si ha cambiado por dentro: copiarla otra vez la vuelve a mandar
        if (h.result() == m_ultimo && (deNuevo || !carpeta || m_desde.elapsed() < 2000)) return;
        m_desde.start();
        m_archivos = h.result();
        if (nuevo(m_archivos)) Q_EMIT this->archivos(rutas);
        return;
    }
    Copia c;
    c.secreto = m->data(SecretoKde) == "secret" || m->hasFormat(deWindows("ExcludeClipboardContentFromMonitorProcessing")) || m->hasFormat(deWindows("Clipboard Viewer Ignore"));
    QImage imagen;
    if (m->hasText() && !m->text().isEmpty()) {
        c.partes << Parte{"texto", m->text().toUtf8()};
        if (m->hasHtml()) c.partes << Parte{"html", m->html().toUtf8()};
    } else if (m->hasFormat("image/png")) c.partes << Parte{"png", m->data("image/png")};
    else if (m->hasImage()) imagen = qvariant_cast<QImage>(m->imageData());
    // Comprimir una imagen puede tardar: fuera del hilo de las ventanas
    QThreadPool::globalInstance()->start([yo = QPointer<Portapapeles>(this), vez = ++m_vez, c, imagen]() mutable {
        if (!imagen.isNull()) {
            QBuffer b;
            b.open(QIODevice::WriteOnly);
            if (imagen.save(&b, "PNG", 80)) c.partes << Parte{"png", b.data()};
        }
        if (c.partes.isEmpty() || c.partes[0].datos.isEmpty()) return;
        const auto h = huella(c), d = juntar(c);
        QMetaObject::invokeMethod(qApp, [yo, vez, h, d] {
            if (!yo || vez != yo->m_vez || h == yo->m_ultimo) return;
            const bool si = yo->nuevo(h);
            Q_EMIT yo->otraCosa();
            if (si && yo && d.size() <= Tope + (1 << 20)) Q_EMIT yo->copiado(d);
        }, Qt::QueuedConnection);
    });
}

void Portapapeles::pon(std::unique_ptr<QMimeData> m)
{
    ++m_cambios;
    m_secreta.clear();
    if (!m_aparte) poner(m.release()); else if (m_sistema) m_sistema->poner(std::move(m));
}

void Portapapeles::ponerArchivos(const QStringList &rutas)
{
    ++m_vez;
    m_ultimo.clear(); // lo de antes se puede volver a copiar
    pon(aMime({}, rutas));
}

void Portapapeles::recibir(const QByteArray &d)
{
    QThreadPool::globalInstance()->start([yo = QPointer<Portapapeles>(this), vez = ++m_vez, d] {
        Copia c;
        if (!separar(d, &c)) return;
        const auto h = huella(c);
        QMetaObject::invokeMethod(qApp, [yo, vez, c, h] {
            if (!yo || vez != yo->m_vez) return; // entretanto se ha copiado otra cosa
            auto m = aMime(c);
            if (!m) return;
            yo->m_ultimo = h;
            Q_EMIT yo->otraCosa();
            if (yo) yo->pon(std::move(m));
        }, Qt::QueuedConnection);
    });
}
