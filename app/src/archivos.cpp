#include "archivos.h"
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QThreadPool>
#include <QtEndian>

// Why the receiver rejects it
enum Motivo : char { PorUsuario = 1, PorSitio, PorDisco, PorCerrado };

QString Archivos::carpeta() { return QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + "/pontella/portapapeles"; }

void Archivos::limpiar(const QString &base)
{
    for (const auto &v : QDir(base).entryInfoList(QDir::Dirs | QDir::NoSymLinks | QDir::NoDotAndDotDot)) if (v.lastModified().secsTo(QDateTime::currentDateTime()) > 86400) QDir(v.filePath()).removeRecursively();
}

// Works for both systems: nothing escaping the folder or disallowed by Windows
QString Archivos::nombreValido(const QString &n)
{
    QString s;
    for (const QChar c : n) s += c.unicode() < 32 || QStringLiteral("<>:\"/\\|?*").contains(c) ? QChar('_') : c;
    while (s.endsWith('.') || s.endsWith(' ')) s.chop(1);
    if (s.size() > 200) s = s.left(150) + s.right(50);
    const QString raiz = s.section('.', 0, 0).trimmed().toUpper();
    static const QStringList reservados{"CON", "PRN", "AUX", "NUL"};
    if (reservados.contains(raiz) || (raiz.size() == 4 && (raiz.startsWith("COM") || raiz.startsWith("LPT")) && raiz[3].isDigit())) s.prepend('_');
    return s.isEmpty() ? QStringLiteral("_") : s;
}

// Symlinks inside are not followed: they could point outside what was copied, or loop
Archivos::Lista Archivos::recorrer(const QStringList &rutas, const std::atomic<bool> &parar)
{
    Lista r;
    QSet<QString> usados;
    QList<QPair<QFileInfo, QString>> quedan;
    const auto poner = [&](const QFileInfo &f, const QString &ruta) {
        if (f.isShortcut() || (!f.isDir() && !f.isFile()) || !f.isReadable()) { ++r.omitidos; return; }
        const bool dir = f.isDir();
        r.l << Entrada{ruta, f.filePath(), dir ? 0 : f.size(), f.lastModified().toMSecsSinceEpoch(), dir};
        if (dir) quedan << qMakePair(f, ruta); else r.bytes += f.size();
    };
    for (const auto &q : rutas) {
        const QFileInfo f(QDir::cleanPath(q));
        const QString n = nombreValido(f.fileName().isEmpty() ? f.filePath() : f.fileName()); // "C:/" has no name
        QString u = n;
        for (int i = 2; usados.contains(u.toLower()); ++i) u = QStringLiteral("%1 %2").arg(i).arg(n);
        const auto antes = r.l.size();
        poner(f, u);
        if (r.l.size() == antes) continue;
        usados << u.toLower();
        if (!r.n++) r.nombre = u;
    }
    while (!quedan.isEmpty() && !parar) {
        const auto [d, ruta] = quedan.takeLast();
        for (const auto &f : QDir(d.filePath()).entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot)) {
            if (f.isSymbolicLink() || f.isJunction()) ++r.omitidos; else poner(f, ruta + '/' + f.fileName());
            if (r.l.size() > MaxCuantos) { r.demasiados = true; return r; }
        }
    }
    return r;
}

// --- on the disk thread: outgoing. One after another: 4-byte length, JSON header and contents
void Disco::coger(quint32 id, std::shared_ptr<Archivos::Lista> l)
{
    m_f.close();
    m_lista = std::move(l);
    m_idSale = id;
    m_i = 0;
    m_falta = 0;
}

void Disco::leer(quint32 id)
{
    if (id != m_idSale || !m_lista) return;
    QByteArray d;
    const auto mal = [&] { coger(0, nullptr); Q_EMIT noLee(id); };
    while (d.size() < Archivos::Trozo) {
        if (m_falta) {
            const auto b = m_f.read(std::min<qint64>(m_falta, Archivos::Trozo - d.size()));
            if (b.isEmpty()) { mal(); return; } // shrank since it was copied, or is gone
            d += b;
            m_falta -= b.size();
            continue;
        }
        m_f.close();
        if (m_i == m_lista->l.size()) break;
        const auto &e = m_lista->l[m_i++];
        if (!e.carpeta) {
            m_f.setFileName(e.origen);
            if (!m_f.open(QIODevice::ReadOnly)) { mal(); return; }
            m_falta = e.largo;
        }
        const auto j = QJsonDocument(e.carpeta ? QJsonObject{{"ruta", e.ruta}, {"carpeta", true}} : QJsonObject{{"ruta", e.ruta}, {"largo", e.largo}, {"fecha", e.fecha}}).toJson(QJsonDocument::Compact);
        QByteArray n(4, 0);
        qToLittleEndian(quint32(j.size()), n.data());
        d += n + j;
    }
    const bool fin = !m_falta && m_i == m_lista->l.size();
    if (fin) coger(0, nullptr);
    Q_EMIT leido(id, d, fin);
}

// --- and incoming. Nothing the peer sends may escape the folder or exceed the announced size
void Disco::recibir(quint32 id, qint64 bytes)
{
    dejar(0);
    m_idLlega = id;
    m_bytes = bytes;
    Archivos::limpiar(m_base);
    QDir().mkpath(m_base);
    const QStorageInfo s(m_base);
    if (s.isValid() && s.bytesAvailable() - (200 << 20) < bytes) { dejar(id); Q_EMIT noEscribe(id, true); return; }
    auto t = QDateTime::currentMSecsSinceEpoch();
    while (!QDir().mkdir(m_carpeta = m_base + '/' + QString::number(t))) if (++t - QDateTime::currentMSecsSinceEpoch() > 1000) { m_carpeta.clear(); dejar(id); Q_EMIT noEscribe(id, false); return; }
    QFile::setPermissions(m_carpeta, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
}

void Disco::entra(quint32 id, const QByteArray &d)
{
    cola -= d.size();
    if (id != m_idLlega) return;
    m_b += d;
    if (!procesar()) {
        const bool sitio = QStorageInfo(m_base).bytesAvailable() < (4 << 20);
        dejar(id);
        Q_EMIT noEscribe(id, sitio);
        return;
    }
    Q_EMIT escrito(id, m_hecho);
}

bool Disco::procesar()
{
    qsizetype i = 0;
    for (;;) {
        if (m_dentro) {
            const auto n = std::min<qint64>(m_quedan, m_b.size() - i);
            if (n && m_g.write(m_b.constData() + i, n) != n) return false;
            i += n;
            m_hecho += n;
            m_quedan -= n;
            if (m_quedan) break;
            if (!cerrar()) return false;
            continue;
        }
        if (m_b.size() - i < 4) break;
        const auto n = qFromLittleEndian<quint32>(m_b.constData() + i);
        if (!n || n > 262144) return false;
        if (m_b.size() - i - 4 < qsizetype(n)) break;
        if (!abrir(m_b.mid(i + 4, n))) return false;
        i += 4 + n;
    }
    m_b.remove(0, i);
    return true;
}

bool Disco::abrir(const QByteArray &cabecera)
{
    const auto o = QJsonDocument::fromJson(cabecera).object();
    const QString ruta = o["ruta"].toString(), madre = ruta.section('/', 0, -2);
    if (ruta.isEmpty() || ++m_cuantos > Archivos::MaxCuantos + 1 || (ruta.contains('/') && !m_dirs.contains(madre))) return false;
    const QString d = ruta.contains('/') ? m_dirs[madre] : m_carpeta, n = Archivos::nombreValido(ruta.section('/', -1));
    QString r = d + '/' + n;
    for (int i = 2; QFileInfo::exists(r); ++i) r = d + QStringLiteral("/%1 %2").arg(i).arg(n); // two that end up with the same name here
    if (o["carpeta"].toBool()) {
        if (m_dirs.contains(ruta) || !QDir().mkdir(r)) return false;
        m_dirs[ruta] = r;
    } else {
        m_quedan = o["largo"].toInteger(-1);
        m_fecha = o["fecha"].toInteger();
        if (m_quedan < 0 || m_quedan > m_bytes - m_hecho) return false;
        m_g.setFileName(r);
        if (!m_g.open(QIODevice::WriteOnly | QIODevice::NewOnly)) return false;
        m_dentro = true;
    }
    if (!ruta.contains('/')) m_rutas << r;
    return true;
}

bool Disco::cerrar()
{
    m_dentro = false;
    const bool bien = m_g.flush();
    if (m_fecha > 0) m_g.setFileTime(QDateTime::fromMSecsSinceEpoch(m_fecha), QFile::FileModificationTime);
    m_g.close();
    return bien;
}

void Disco::acaba(quint32 id)
{
    if (id != m_idLlega) return;
    if (m_dentro || !m_b.isEmpty() || m_hecho != m_bytes || m_rutas.isEmpty()) { dejar(id); Q_EMIT noEscribe(id, false); return; }
    const auto r = m_rutas;
    m_carpeta.clear(); // now belongs to the user
    dejar(id);
    Q_EMIT llegado(id, r);
}

void Disco::dejar(quint32 id)
{
    if (id && id != m_idLlega) return;
    m_g.close();
    if (!m_carpeta.isEmpty()) QDir(m_carpeta).removeRecursively();
    m_carpeta.clear();
    m_dirs.clear();
    m_rutas.clear();
    m_b.clear();
    m_dentro = false;
    m_quedan = m_hecho = m_bytes = 0;
    m_cuantos = 0;
    m_idLlega = 0;
}

// --- on the main thread
Archivos::Archivos(const QString &base, QObject *padre) : QObject(padre), m_base(base), m_disco(new Disco(base))
{
    m_disco->moveToThread(&m_hilo);
    connect(&m_hilo, &QThread::finished, m_disco, &QObject::deleteLater);
    connect(m_disco, &Disco::leido, this, [this](quint32 id, const QByteArray &d, bool fin) {
        if (id != m_idSale) return;
        if (!d.isEmpty()) mandar('b', id, d);
        if (fin) mandar('z', id);
    });
    connect(m_disco, &Disco::noLee, this, [this](quint32 id) {
        if (id != m_idSale) return;
        const Que q = m_sale;
        m_lista.reset(); // no longer what was copied
        parar(true);
        avisar(Aviso::NoLee, q);
    });
    connect(m_disco, &Disco::escrito, this, [this](quint32 id, qint64 hecho) {
        if (id != m_idLlega) return;
        adelante(m_llega, hecho);
        QByteArray d(8, 0);
        qToLittleEndian(hecho, d.data());
        mandar('y', id, d);
    });
    connect(m_disco, &Disco::noEscribe, this, [this](quint32 id, bool sitio) {
        if (id != m_idLlega) return;
        const Que q = m_llega;
        mandar('n', id, QByteArray(1, sitio ? PorSitio : PorDisco));
        dejar();
        avisar(sitio ? Aviso::SinSitio : Aviso::NoEscribe, q);
    });
    connect(m_disco, &Disco::llegado, this, [this](quint32 id, const QStringList &rutas) {
        if (id != m_idLlega) return;
        const Que q = m_llega;
        mandar('l', id);
        m_largo = m_desdeLlega.elapsed() > 4000;
        m_llega = {};
        m_idLlega = 0;
        // If something else was copied meanwhile, don't overwrite it
        const bool mia = vez() == m_vezLlega;
        m_aparte = mia ? QStringList() : rutas;
        if (mia) Q_EMIT listos(rutas);
        avisar(mia ? Aviso::Listo : Aviso::ListoAparte, q);
    });
    m_pinta.setSingleShot(true);
    m_pinta.setInterval(150);
    connect(&m_pinta, &QTimer::timeout, this, &Archivos::cambia);
    m_hilo.setObjectName("archivos");
    m_hilo.start();
    QThreadPool::globalInstance()->start([base] { limpiar(base); });
}

Archivos::~Archivos()
{
    if (m_parar) *m_parar = true;
    m_disco->disconnect(this);
    m_hilo.quit();
    m_hilo.wait(); // and Disco deletes anything left half-written
}

QByteArray Archivos::numero(quint32 n)
{
    QByteArray d(4, 0);
    qToLittleEndian(n, d.data());
    return d;
}
void Archivos::mandar(char t, quint32 id, const QByteArray &d) const { if (m_canal) m_canal->enviar(t, numero(id) + d); }

void Archivos::avisar(Aviso a, const Que &q, bool alli)
{
    m_alli = alli;
    m_aviso = a;
    m_deQue = q;
    if (a != Aviso::Enviado) m_omitidos = 0;
    Q_EMIT cambia();
    Q_EMIT terminado();
}

void Archivos::adelante(Marcha &m, qint64 hecho)
{
    m.hecho = std::clamp<qint64>(hecho, m.hecho, m.bytes);
    const auto ms = (&m == &m_sale ? m_desdeSale : m_desdeLlega).elapsed();
    m.porSegundo = ms > 500 ? m.hecho * 1000 / ms : 0;
    if (!m_pinta.isActive()) m_pinta.start();
}

void Archivos::canal(Canal *c, bool listo)
{
    m_canal = c;
    m_listo = listo;
    if (c) {
        connect(c, &Canal::mensaje, this, [this, c](char t, const QByteArray &d) { if (c == m_canal) mensaje(t, d); });
        connect(c, &Canal::listo, this, [this, c] { if (c != m_canal) return; m_listo = true; if (m_solo) empezar(); });
        if (listo && m_solo) QMetaObject::invokeMethod(this, [this] { if (m_solo) empezar(); }, Qt::QueuedConnection);
        return;
    }
    if (!m_sale.hay && !m_llega.hay) return;
    const Que q = m_sale.hay ? m_sale : m_llega;
    parar(false); // what was being sent goes back to waiting
    dejar();
    avisar(Aviso::Cortado, q);
}

void Archivos::abrir(bool si)
{
    m_abierto = si;
    if (si) return;
    parar(true);
    if (m_llega.hay) mandar('n', m_idLlega, QByteArray(1, PorCerrado));
    dejar();
    olvidar();
    m_aviso = Aviso::Nada;
    Q_EMIT cambia();
}

void Archivos::olvidar()
{
    if (m_parar) *m_parar = true;
    m_parar.reset();
    m_luego.reset();
    m_solo = false;
    if (!m_sale.hay) m_lista.reset(); // and if it's already on the way, let it arrive
    if (m_aviso == Aviso::Listo || m_aviso == Aviso::Enviado) m_aviso = Aviso::Nada; // no longer what is on the clipboard
    Q_EMIT cambia();
}

void Archivos::ofrecer(const QStringList &rutas)
{
    if (!m_abierto) return;
    if (m_sale.hay && m_saleSolo) parar(true); // it was small and something else has already been copied
    olvidar();
    m_parar = std::make_shared<std::atomic<bool>>(false);
    QThreadPool::globalInstance()->start([yo = QPointer<Archivos>(this), rutas, parar = m_parar] {
        auto l = std::make_shared<Lista>(recorrer(rutas, *parar));
        QMetaObject::invokeMethod(qApp, [yo, l, parar] {
            if (!yo || *parar || yo->m_parar != parar) return;
            yo->m_parar.reset();
            if (l->demasiados || l->l.isEmpty()) {
                if (!yo->m_sale.hay) yo->m_lista.reset();
                yo->avisar(l->demasiados ? Aviso::Demasiados : Aviso::NoLee, *l);
                return;
            }
            if (yo->m_sale.hay) { yo->m_luego = l; return; }
            yo->m_lista = l;
            yo->m_solo = l->bytes <= Auto && l->l.size() <= AutoCuantos;
            if (yo->m_solo) yo->empezar(); else Q_EMIT yo->cambia();
        }, Qt::QueuedConnection);
    });
    Q_EMIT cambia();
}

void Archivos::enviar() { if (!espera()) return; m_solo = true; empezar(); m_saleSolo = false; } // what was requested isn't dropped when something else is copied

void Archivos::empezar()
{
    if (!m_canal || !m_listo || !m_abierto || !espera()) { Q_EMIT cambia(); return; }
    static quint32 ultimo = 0;
    m_idSale = ++ultimo;
    m_saleSolo = std::exchange(m_solo, false);
    m_sale = {};
    static_cast<Que &>(m_sale) = *m_lista;
    m_sale.hay = true;
    m_omitidos = m_lista->omitidos;
    m_aviso = Aviso::Nada;
    m_desdeSale.start();
    mandar('o', m_idSale, QJsonDocument(QJsonObject{{"n", m_lista->n}, {"nombre", m_lista->nombre}, {"bytes", m_lista->bytes}}).toJson(QJsonDocument::Compact));
    QMetaObject::invokeMethod(m_disco, [d = m_disco, id = m_idSale, l = m_lista] { d->coger(id, l); for (int i = 0; i < Delante; ++i) d->leer(id); });
    Q_EMIT cambia();
}

// Outgoing: copied items remain available in case they are sent again
void Archivos::parar(bool avisarle)
{
    if (!m_sale.hay) return;
    if (avisarle) mandar('x', m_idSale);
    QMetaObject::invokeMethod(m_disco, [d = m_disco] { d->coger(0, nullptr); });
    m_sale = {};
    m_idSale = 0;
    if (m_luego) m_lista = std::exchange(m_luego, nullptr);
}

void Archivos::dejar()
{
    if (!m_llega.hay) return;
    QMetaObject::invokeMethod(m_disco, [d = m_disco, id = m_idLlega] { d->dejar(id); });
    m_llega = {};
    m_idLlega = 0;
}

void Archivos::cancelarEnvio()
{
    if (!m_sale.hay) return;
    const Que q = m_sale;
    parar(true);
    avisar(Aviso::Cancelado, q);
}

void Archivos::cancelarLlegada()
{
    if (!m_llega.hay) return;
    const Que q = m_llega;
    mandar('n', m_idLlega, QByteArray(1, PorUsuario));
    dejar();
    avisar(Aviso::Cancelado, q);
}

void Archivos::ponerAparte()
{
    if (m_aparte.isEmpty()) return;
    Q_EMIT listos(std::exchange(m_aparte, {}));
    m_aviso = Aviso::Listo;
    Q_EMIT cambia();
}

void Archivos::mensaje(char t, const QByteArray &m)
{
    if (m.size() < 4) return;
    const auto id = qFromLittleEndian<quint32>(m.constData());
    const QByteArray d = m.mid(4);
    const auto alDisco = [this](auto f) { QMetaObject::invokeMethod(m_disco, f); };
    if (t == 'o') {
        if (!m_abierto) { mandar('n', id, QByteArray(1, PorCerrado)); return; }
        dejar();
        const auto o = QJsonDocument::fromJson(d).object();
        const qint64 bytes = o["bytes"].toInteger(-1);
        if (!id || bytes < 0 || o["n"].toInt() < 1) { mandar('n', id, QByteArray(1, PorDisco)); return; }
        m_idLlega = id;
        m_llega.hay = true;
        m_llega.n = o["n"].toInt();
        m_llega.nombre = nombreValido(o["nombre"].toString());
        m_llega.bytes = bytes;
        m_vezLlega = vez();
        m_aviso = Aviso::Nada;
        m_aparte.clear();
        m_desdeLlega.start();
        alDisco([k = m_disco, id, bytes] { k->recibir(id, bytes); });
        Q_EMIT cambia();
    } else if (id && id == m_idLlega) {
        if (t == 'b' && m_disco->cola + d.size() > MaxCola) { // sends without waiting for writes: would fill up memory
            const Que q = m_llega;
            mandar('n', id, QByteArray(1, PorDisco));
            dejar();
            avisar(Aviso::NoEscribe, q);
        } else if (t == 'b') { m_disco->cola += d.size(); alDisco([k = m_disco, id, d] { k->entra(id, d); }); }
        else if (t == 'z') alDisco([k = m_disco, id] { k->acaba(id); });
        else if (t == 'x') { const Que q = m_llega; dejar(); avisar(Aviso::Cancelado, q); }
    } else if (id && id == m_idSale) {
        if (t == 'y' && d.size() == 8) {
            adelante(m_sale, qFromLittleEndian<qint64>(d.constData()));
            alDisco([k = m_disco, id] { k->leer(id); });
        } else if (t == 'l') {
            const Que q = m_sale;
            m_sale = {};
            m_idSale = 0;
            m_lista = std::exchange(m_luego, nullptr);
            avisar(Aviso::Enviado, q);
            if (m_lista && m_lista->bytes <= Auto && m_lista->l.size() <= AutoCuantos) { m_solo = true; empezar(); }
        } else if (t == 'n' && !d.isEmpty()) {
            const Que q = m_sale;
            parar(false);
            avisar(d[0] == PorSitio ? Aviso::SinSitio : d[0] == PorDisco ? Aviso::NoEscribe : d[0] == PorCerrado ? Aviso::NoQuiere : Aviso::Cancelado, q, true);
        }
    }
}
