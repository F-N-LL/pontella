#pragma once
// Un solo portapapeles para los dos equipos: texto e imágenes. Los archivos van por su cuenta (archivos.h). El formato está en ../PROTOCOLO.md
#include <QElapsedTimer>
#include <QMimeData>
#include <QObject>
#include <QTimer>
#include <QPointer>
#include <functional>
#include <memory>

// El portapapeles del sistema, cuando el de Qt no sirve
class SistemaCopias : public QObject
{
    Q_OBJECT
public:
    using QObject::QObject;
    virtual void poner(std::unique_ptr<QMimeData> m) = 0;
    virtual void leer(std::function<void(const QMimeData *)> listo) = 0; // nulo si no hay nada o lo ha puesto Pontella
Q_SIGNALS:
    void cambia();
};

class Portapapeles : public QObject
{
    Q_OBJECT
public:
    explicit Portapapeles(SistemaCopias *sistema = nullptr, QObject *padre = nullptr);
    void leer(); // manda lo que haya copiado ahora
    void reenviar(); // conexión nueva: lo mandado por la anterior pudo no llegar
    void callar(bool si) { m_callado = si; } // lo que se copie mientras tanto no saldrá nunca, tampoco después
    void recibir(const QByteArray &d); // lo copiado en el otro equipo
    void ponerArchivos(const QStringList &rutas);
    int cambios() const { return m_cambios; } // cuántas veces se ha copiado algo distinto, aquí o allí
    static constexpr qint64 Tope = 100 << 20;

    struct Parte { QString tipo; QByteArray datos; };
    struct Copia { bool secreto = false; QList<Parte> partes; };
    static QByteArray juntar(const Copia &c);
    static bool separar(const QByteArray &d, Copia *c);
    static std::unique_ptr<QMimeData> aMime(const Copia &c, const QStringList &rutas = {});
Q_SIGNALS:
    void copiado(const QByteArray &d);
    void archivos(const QStringList &rutas); // archivos y carpetas
    void otraCosa(); // lo copiado no son archivos
private:
    void mandar(const QMimeData *m);
    bool nuevo(const QByteArray &huella);
    void pon(std::unique_ptr<QMimeData> m);
    const bool m_aparte;
    QPointer<SistemaCopias> m_sistema;
    QTimer m_espera;
    QByteArray m_ultimo; // huella de lo último que ha pasado, para que no rebote
    QByteArray m_archivos, m_secreta; // la de los últimos archivos, y la de lo copiado estando callado
    QElapsedTimer m_desde;
    int m_vez = 0, m_cambios = 0;
    bool m_callado = false, m_deNuevo = false;
};
