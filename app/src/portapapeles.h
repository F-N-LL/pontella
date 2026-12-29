#pragma once
// One shared clipboard for both computers: text and images. Files go separately (archivos.h). Format in ../PROTOCOLO.md
#include <QElapsedTimer>
#include <QMimeData>
#include <QObject>
#include <QTimer>
#include <QPointer>
#include <functional>
#include <memory>

// System clipboard backend, when Qt's isn't enough
class SistemaCopias : public QObject
{
    Q_OBJECT
public:
    using QObject::QObject;
    virtual void poner(std::unique_ptr<QMimeData> m) = 0;
    virtual void leer(std::function<void(const QMimeData *)> listo) = 0; // null if empty or placed by Pontella
Q_SIGNALS:
    void cambia();
};

class Portapapeles : public QObject
{
    Q_OBJECT
public:
    explicit Portapapeles(SistemaCopias *sistema = nullptr, QObject *padre = nullptr);
    void leer(); // sends whatever is currently copied
    void reenviar(); // fresh connection: what was sent on the previous one may not have arrived
    void callar(bool si) { m_callado = si; } // anything copied meanwhile will never be sent, not even later
    void recibir(const QByteArray &d); // copied on the other peer
    void ponerArchivos(const QStringList &rutas);
    int cambios() const { return m_cambios; } // how many times distinct content was copied, here or there
    static constexpr qint64 Tope = 100 << 20;

    struct Parte { QString tipo; QByteArray datos; };
    struct Copia { bool secreto = false; QList<Parte> partes; };
    static QByteArray juntar(const Copia &c);
    static bool separar(const QByteArray &d, Copia *c);
    static std::unique_ptr<QMimeData> aMime(const Copia &c, const QStringList &rutas = {});
Q_SIGNALS:
    void copiado(const QByteArray &d);
    void archivos(const QStringList &rutas); // files and folders
    void otraCosa(); // copied content is not files
private:
    void mandar(const QMimeData *m);
    bool nuevo(const QByteArray &huella);
    void pon(std::unique_ptr<QMimeData> m);
    const bool m_aparte;
    QPointer<SistemaCopias> m_sistema;
    QTimer m_espera;
    QByteArray m_ultimo; // hash of the last transfer, to prevent bounce-back
    QByteArray m_archivos, m_secreta; // hash of the last files, and of what was copied while muted
    QElapsedTimer m_desde;
    int m_vez = 0, m_cambios = 0;
    bool m_callado = false, m_deNuevo = false;
};
