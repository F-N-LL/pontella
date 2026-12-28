#pragma once
// Un solo portapapeles para los dos equipos: texto, imágenes y archivos. El formato está en ../PROTOCOLO.md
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
    void reenviar() { m_ultimo.clear(); leer(); } // conexión nueva: lo mandado por la anterior pudo no llegar
    void recibir(const QByteArray &d); // lo copiado en el otro equipo
    static constexpr qint64 Tope = 100 << 20;

    struct Parte { QString tipo, nombre; QByteArray datos; };
    struct Copia { bool secreto = false; QList<Parte> partes; };
    static QByteArray juntar(const Copia &c);
    static bool separar(const QByteArray &d, Copia *c);
    static QString nombreValido(const QString &n);
    // Crea los archivos en «carpeta» y devuelve sus rutas
    static QStringList dejarArchivos(const Copia &c, const QString &carpeta);
    static std::unique_ptr<QMimeData> aMime(const Copia &c, const QStringList &rutas);
Q_SIGNALS:
    void copiado(const QByteArray &d);
private:
    void mandar(const QMimeData *m);
    const bool m_aparte;
    QPointer<SistemaCopias> m_sistema;
    QTimer m_espera;
    QByteArray m_ultimo; // huella de lo último que ha pasado, para que no rebote
    int m_vez = 0;
};
