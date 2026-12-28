#include "portapapeles.h"
#include <QBuffer>
#include <QClipboard>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QStandardPaths>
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
    for (const auto &p : c.partes) { for (const auto &d : {p.tipo.toUtf8(), p.nombre.toUtf8(), QByteArray::number(p.datos.size()), p.datos}) { h.addData(d); h.addData("\n"); } }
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
    for (const auto &p : c.partes) a << QJsonObject{{"tipo", p.tipo}, {"nombre", p.nombre}, {"largo", p.datos.size()}};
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
        c->partes << Parte{v["tipo"].toString(), v["nombre"].toString(), d.mid(i, k)};
        i += k;
    }
    return !c->partes.isEmpty();
}

// Sirve para los dos sistemas: nada que salga de la carpeta ni que Windows no admita
QString Portapapeles::nombreValido(const QString &n)
{
    QString s;
    for (const QChar c : n) s += c.unicode() < 32 || QStringLiteral("<>:\"/\\|?*").contains(c) ? QChar('_') : c;
    while (s.endsWith('.') || s.endsWith(' ')) s.chop(1);
    if (s.size() > 200) s = s.left(150) + s.right(50);
    const QString raiz = s.section('.', 0, 0).trimmed().toUpper();
    static const QStringList reservados{"CON", "PRN", "AUX", "NUL"};
    if (reservados.contains(raiz) || (raiz.size() == 4 && (raiz.startsWith("COM") || raiz.startsWith("LPT")) && raiz[3].isDigit())) s.prepend('_');
    return s;
}

QStringList Portapapeles::dejarArchivos(const Copia &c, const QString &carpeta)
{
    QStringList l;
    for (const auto &p : c.partes) {
        if (p.tipo != "archivo") continue;
        const QDir d(carpeta);
        const QString n = nombreValido(p.nombre);
        if (n.isEmpty() || !d.mkpath(".")) continue;
        QString r = d.filePath(n);
        for (int i = 2; QFile::exists(r); ++i) r = d.filePath(QStringLiteral("%1 %2").arg(i).arg(n));
        QFile f(r);
        if (f.open(QIODevice::WriteOnly | QIODevice::NewOnly) && f.write(p.datos) == p.datos.size()) l << r;
    }
    return l;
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

void Portapapeles::mandar(const QMimeData *m)
{
    if (!m || m->hasFormat(Marca)) return; // lo ha puesto Pontella
    Copia c;
    c.secreto = m->data(SecretoKde) == "secret" || m->hasFormat(deWindows("ExcludeClipboardContentFromMonitorProcessing")) || m->hasFormat(deWindows("Clipboard Viewer Ignore"));
    QStringList rutas;
    QImage imagen;
    const auto urls = m->hasUrls() ? m->urls() : QList<QUrl>();
    qint64 total = 0;
    bool archivos = !urls.isEmpty();
    for (const auto &u : urls) { const QFileInfo f(u.toLocalFile()); archivos = archivos && u.isLocalFile() && f.isFile() && f.isReadable(); total += f.size(); rutas << f.filePath(); }
    if (archivos) { if (total > Tope) { qInfo("portapapeles: más de 100 MB, no se comparte"); return; } }
    else {
        rutas.clear();
        if (m->hasText() && !m->text().isEmpty()) {
            c.partes << Parte{"texto", {}, m->text().toUtf8()};
            if (m->hasHtml()) c.partes << Parte{"html", {}, m->html().toUtf8()};
        } else if (m->hasFormat("image/png")) c.partes << Parte{"png", {}, m->data("image/png")};
        else if (m->hasImage()) imagen = qvariant_cast<QImage>(m->imageData());
    }
    // Leer archivos y comprimir puede tardar: fuera del hilo de las ventanas
    QThreadPool::globalInstance()->start([yo = QPointer<Portapapeles>(this), vez = ++m_vez, c, rutas, imagen]() mutable {
        for (const auto &r : rutas) {
            QFile f(r);
            if (!f.open(QIODevice::ReadOnly)) return;
            c.partes << Parte{"archivo", QFileInfo(r).fileName(), f.readAll()};
        }
        if (!imagen.isNull()) {
            QBuffer b;
            b.open(QIODevice::WriteOnly);
            if (imagen.save(&b, "PNG", 80)) c.partes << Parte{"png", {}, b.data()};
        }
        if (c.partes.isEmpty() || (c.partes[0].tipo != "archivo" && c.partes[0].datos.isEmpty())) return;
        const auto h = huella(c), d = juntar(c);
        QMetaObject::invokeMethod(qApp, [yo, vez, h, d] {
            if (!yo || vez != yo->m_vez || h == yo->m_ultimo || d.size() > Tope + (1 << 20)) return;
            yo->m_ultimo = h;
            Q_EMIT yo->copiado(d);
        }, Qt::QueuedConnection);
    });
}

void Portapapeles::recibir(const QByteArray &d)
{
    const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + "/pontella/portapapeles";
    QThreadPool::globalInstance()->start([yo = QPointer<Portapapeles>(this), vez = ++m_vez, d, base] {
        Copia c;
        if (!separar(d, &c)) return;
        // Lo de hace más de un día se borra
        for (const auto &v : QDir(base).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) if (v.lastModified().secsTo(QDateTime::currentDateTime()) > 86400) QDir(v.filePath()).removeRecursively();
        const auto rutas = dejarArchivos(c, base + '/' + QString::number(QDateTime::currentMSecsSinceEpoch()));
        const auto h = huella(c);
        QMetaObject::invokeMethod(qApp, [yo, vez, c, rutas, h] {
            if (!yo || vez != yo->m_vez) return; // entretanto se ha copiado otra cosa
            auto m = aMime(c, rutas);
            if (!m) return;
            yo->m_ultimo = h;
            if (!yo->m_aparte) poner(m.release()); else if (yo->m_sistema) yo->m_sistema->poner(std::move(m));
        }, Qt::QueuedConnection);
    });
}
