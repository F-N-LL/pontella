#include "portapapeles.h"
#include <KSystemClipboard>
#include <QBuffer>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMimeData>
#include <QStandardPaths>
#include <QUrl>
#include <QtEndian>

// Formato: 4 bytes con lo que ocupa la cabecera, la cabecera en JSON {secreto, partes:[{tipo, nombre, largo}]} y las partes seguidas
static constexpr qint64 Tope = 100 << 20;
static const QString Marca = QStringLiteral("application/x-tahoe-puente"), Clave = QStringLiteral("x-kde-passwordManagerHint");
struct Parte { QString tipo, nombre; QByteArray datos; };

static QByteArray juntar(const QList<Parte> &l, bool secreto)
{
    QJsonArray a;
    for (const auto &p : l) a << QJsonObject{{"tipo", p.tipo}, {"nombre", p.nombre}, {"largo", p.datos.size()}};
    const QByteArray c = QJsonDocument(QJsonObject{{"secreto", secreto}, {"partes", a}}).toJson(QJsonDocument::Compact);
    QByteArray d(4, 0);
    qToLittleEndian(quint32(c.size()), d.data());
    d += c;
    for (const auto &p : l) d += p.datos;
    return d;
}
static QByteArray huella(const QList<Parte> &l)
{
    QCryptographicHash h(QCryptographicHash::Sha256);
    for (const auto &p : l) { h.addData(p.tipo.toUtf8()); h.addData(p.datos); }
    return h.result();
}

Portapapeles::Portapapeles(QObject *padre) : QObject(padre)
{
    m_espera.setSingleShot(true);
    m_espera.setInterval(120); // algunos programas lo cambian varias veces seguidas
    connect(&m_espera, &QTimer::timeout, this, &Portapapeles::leer);
    connect(KSystemClipboard::instance(), &KSystemClipboard::changed, this, [this](QClipboard::Mode m) { if (m == QClipboard::Clipboard) m_espera.start(); });
}

void Portapapeles::leer()
{
    if (!m_activo) return;
    const auto *m = KSystemClipboard::instance()->mimeData(QClipboard::Clipboard);
    if (!m || m->hasFormat(Marca)) return;
    QList<Parte> l;
    qint64 total = 0;
    const auto urls = m->hasUrls() ? m->urls() : QList<QUrl>();
    bool archivos = !urls.isEmpty();
    for (const auto &u : urls) { const QFileInfo f(u.toLocalFile()); archivos = archivos && u.isLocalFile() && f.isFile() && f.isReadable(); total += f.size(); }
    if (archivos) {
        if (total > Tope) return;
        for (const auto &u : urls) { QFile f(u.toLocalFile()); if (f.open(QIODevice::ReadOnly)) l << Parte{QStringLiteral("archivo"), QFileInfo(f).fileName(), f.readAll()}; }
    } else if (m->hasText() && !m->text().isEmpty()) {
        l << Parte{QStringLiteral("texto"), QString(), m->text().toUtf8()};
        if (m->hasHtml()) l << Parte{QStringLiteral("html"), QString(), m->html().toUtf8()};
    } else if (m->hasFormat("image/png")) {
        l << Parte{QStringLiteral("png"), QString(), m->data("image/png")};
    } else if (m->hasImage()) {
        QBuffer b;
        b.open(QIODevice::WriteOnly);
        if (qvariant_cast<QImage>(m->imageData()).save(&b, "PNG", 80)) l << Parte{QStringLiteral("png"), QString(), b.data()};
    }
    if (l.isEmpty() || l.first().datos.isEmpty()) return;
    const auto h = huella(l);
    if (h == m_ultimo) return;
    m_ultimo = h;
    const auto d = juntar(l, m->data(Clave) == "secret");
    if (d.size() <= Tope + (1 << 20)) Q_EMIT copiado(d);
}

void Portapapeles::recibir(const QByteArray &d)
{
    const quint32 n = d.size() >= 4 ? qFromLittleEndian<quint32>(d.constData()) : 0;
    if (!n || n > d.size() - 4) return;
    const auto c = QJsonDocument::fromJson(d.mid(4, n)).object();
    QList<Parte> l;
    qint64 i = 4 + n;
    for (const auto &q : c["partes"].toArray()) {
        const auto v = q.toObject();
        const qint64 k = v["largo"].toInteger();
        if (k < 0 || k > d.size() - i) return;
        l << Parte{v["tipo"].toString(), v["nombre"].toString(), d.mid(i, k)};
        i += k;
    }
    if (l.isEmpty()) return;
    m_ultimo = huella(l);
    auto *m = new QMimeData;
    QList<QUrl> urls;
    // Los archivos se dejan en una carpeta propia; las de hace más de un día se borran
    const QDir base(QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + "/tahoe-puente/portapapeles");
    for (const auto &v : base.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) if (v.lastModified().daysTo(QDateTime::currentDateTime()) > 1) QDir(v.filePath()).removeRecursively();
    const QDir aqui(base.filePath(QString::number(QDateTime::currentMSecsSinceEpoch())));
    for (const auto &p : l) {
        if (p.tipo == "texto") m->setText(QString::fromUtf8(p.datos));
        else if (p.tipo == "html") m->setHtml(QString::fromUtf8(p.datos));
        else if (p.tipo == "png") m->setData("image/png", p.datos);
        else if (p.tipo == "archivo") {
            const auto nombre = QFileInfo(p.nombre).fileName(); // nunca fuera de la carpeta
            if (nombre.isEmpty() || nombre == ".." || nombre == "." || !aqui.mkpath(".")) continue;
            QFile f(aqui.filePath(nombre));
            if (f.open(QIODevice::WriteOnly) && f.write(p.datos) == p.datos.size()) urls << QUrl::fromLocalFile(f.fileName());
        }
    }
    if (!urls.isEmpty()) m->setUrls(urls);
    m->setData(Marca, "1");
    if (c["secreto"].toBool()) m->setData(Clave, "secret"); // el historial de KDE no lo guarda
    KSystemClipboard::instance()->setMimeData(m, QClipboard::Clipboard);
}
