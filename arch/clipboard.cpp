#include "clipboard.h"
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

// Format: 4-byte header length, JSON header {secreto, partes:[{tipo, nombre, largo}]}, followed by the parts
static constexpr qint64 MaxSize = 100 << 20;
// Legacy MIME marker kept for compatibility
static const QString Marker = QStringLiteral("application/x-tahoe-puente"), SecretHint = QStringLiteral("x-kde-passwordManagerHint");
struct Part { QString type, name; QByteArray data; };

// Wire JSON keys kept in Spanish for compatibility with the Windows client
static QByteArray pack(const QList<Part> &l, bool secret)
{
    QJsonArray a;
    for (const auto &p : l) a << QJsonObject{{"tipo", p.type}, {"nombre", p.name}, {"largo", p.data.size()}};
    const QByteArray c = QJsonDocument(QJsonObject{{"secreto", secret}, {"partes", a}}).toJson(QJsonDocument::Compact);
    QByteArray d(4, 0);
    qToLittleEndian(quint32(c.size()), d.data());
    d += c;
    for (const auto &p : l) d += p.data;
    return d;
}
static QByteArray hashParts(const QList<Part> &l)
{
    QCryptographicHash h(QCryptographicHash::Sha256);
    for (const auto &p : l) { h.addData(p.type.toUtf8()); h.addData(p.data); }
    return h.result();
}

Clipboard::Clipboard(QObject *parent) : QObject(parent)
{
    m_debounce.setSingleShot(true);
    m_debounce.setInterval(120); // some apps update it several times in a row
    connect(&m_debounce, &QTimer::timeout, this, &Clipboard::read);
    connect(KSystemClipboard::instance(), &KSystemClipboard::changed, this, [this](QClipboard::Mode m) { if (m == QClipboard::Clipboard) m_debounce.start(); });
}

void Clipboard::read()
{
    if (!m_active) return;
    const auto *m = KSystemClipboard::instance()->mimeData(QClipboard::Clipboard);
    if (!m || m->hasFormat(Marker)) return;
    QList<Part> l;
    qint64 total = 0;
    const auto urls = m->hasUrls() ? m->urls() : QList<QUrl>();
    bool hasFiles = !urls.isEmpty();
    for (const auto &u : urls) { const QFileInfo f(u.toLocalFile()); hasFiles = hasFiles && u.isLocalFile() && f.isFile() && f.isReadable(); total += f.size(); }
    if (hasFiles) {
        if (total > MaxSize) return;
        for (const auto &u : urls) { QFile f(u.toLocalFile()); if (f.open(QIODevice::ReadOnly)) l << Part{QStringLiteral("archivo"), QFileInfo(f).fileName(), f.readAll()}; }
    } else if (m->hasText() && !m->text().isEmpty()) {
        l << Part{QStringLiteral("texto"), QString(), m->text().toUtf8()};
        if (m->hasHtml()) l << Part{QStringLiteral("html"), QString(), m->html().toUtf8()};
    } else if (m->hasFormat("image/png")) {
        l << Part{QStringLiteral("png"), QString(), m->data("image/png")};
    } else if (m->hasImage()) {
        QBuffer b;
        b.open(QIODevice::WriteOnly);
        if (qvariant_cast<QImage>(m->imageData()).save(&b, "PNG", 80)) l << Part{QStringLiteral("png"), QString(), b.data()};
    }
    if (l.isEmpty() || l.first().data.isEmpty()) return;
    const auto h = hashParts(l);
    if (h == m_lastHash) return;
    m_lastHash = h;
    const auto d = pack(l, m->data(SecretHint) == "secret");
    if (d.size() <= MaxSize + (1 << 20)) Q_EMIT copied(d);
}

void Clipboard::receive(const QByteArray &d)
{
    const quint32 n = d.size() >= 4 ? qFromLittleEndian<quint32>(d.constData()) : 0;
    if (!n || n > d.size() - 4) return;
    const auto c = QJsonDocument::fromJson(d.mid(4, n)).object();
    QList<Part> l;
    qint64 i = 4 + n;
    for (const auto &q : c["partes"].toArray()) {
        const auto v = q.toObject();
        const qint64 k = v["largo"].toInteger();
        if (k < 0 || k > d.size() - i) return;
        l << Part{v["tipo"].toString(), v["nombre"].toString(), d.mid(i, k)};
        i += k;
    }
    if (l.isEmpty()) return;
    m_lastHash = hashParts(l);
    auto *m = new QMimeData;
    QList<QUrl> urls;
    // Files go into our own folder; folders older than a day are deleted
    const QDir base(QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + "/tahoe-puente/portapapeles");
    for (const auto &v : base.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) if (v.lastModified().daysTo(QDateTime::currentDateTime()) > 1) QDir(v.filePath()).removeRecursively();
    const QDir here(base.filePath(QString::number(QDateTime::currentMSecsSinceEpoch())));
    for (const auto &p : l) {
        if (p.type == "texto") m->setText(QString::fromUtf8(p.data));
        else if (p.type == "html") m->setHtml(QString::fromUtf8(p.data));
        else if (p.type == "png") m->setData("image/png", p.data);
        else if (p.type == "archivo") {
            const auto name = QFileInfo(p.name).fileName(); // never outside the folder
            if (name.isEmpty() || name == ".." || name == "." || !here.mkpath(".")) continue;
            QFile f(here.filePath(name));
            if (f.open(QIODevice::WriteOnly) && f.write(p.data) == p.data.size()) urls << QUrl::fromLocalFile(f.fileName());
        }
    }
    if (!urls.isEmpty()) m->setUrls(urls);
    m->setData(Marker, "1");
    if (c["secreto"].toBool()) m->setData(SecretHint, "secret"); // KDE clipboard history won't save it
    KSystemClipboard::instance()->setMimeData(m, QClipboard::Clipboard);
}
