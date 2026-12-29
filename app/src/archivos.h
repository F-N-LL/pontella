#pragma once
// Copied files and folders, from one peer to another. Sent on a separate channel in chunks, staying only slightly ahead of what
// the peer has written to disk: never loaded whole into memory and never stalls the mouse. Format in ../PROTOCOLO.md
#include "canal.h"
#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QHash>
#include <QThread>
#include <atomic>
#include <functional>
#include <memory>

class Disco;

class Archivos : public QObject
{
    Q_OBJECT
public:
    static constexpr qint64 Auto = 100 << 20;   // up to this size it's sent automatically; larger transfers wait for confirmation
    static constexpr int AutoCuantos = 1000, MaxCuantos = 1000000, Trozo = 128 << 10, Delante = 4, MaxCola = 8 << 20;
    struct Entrada { QString ruta, origen; qint64 largo = 0, fecha = 0; bool carpeta = false; };
    struct Que { int n = 0; QString nombre; qint64 bytes = 0; }; // how many were copied, and the name of the first
    struct Lista : Que { QList<Entrada> l; int omitidos = 0; bool demasiados = false; };
    struct Marcha : Que { bool hay = false; qint64 hecho = 0, porSegundo = 0; };
    enum class Aviso { Nada, Enviado, Listo, ListoAparte, Cancelado, SinSitio, NoEscribe, NoLee, Cortado, NoQuiere, Demasiados };

    explicit Archivos(const QString &base = carpeta(), QObject *padre = nullptr);
    ~Archivos() override;
    void canal(Canal *c, bool listo = false); // null on disconnect
    void abrir(bool si);    // otherwise neither sends nor receives
    void ofrecer(const QStringList &rutas); // copied here
    void olvidar();         // something else was copied here
    void enviar();          // what is waiting
    void cancelarEnvio();
    void cancelarLlegada();
    void ponerAparte();     // what arrived after something else was copied here

    bool espera() const { return m_lista && !m_lista->l.isEmpty() && !m_sale.hay; }
    bool contando() const { return bool(m_parar); }
    Que pendiente() const { return m_lista ? static_cast<Que>(*m_lista) : Que(); }
    const Marcha &sale() const { return m_sale; }
    const Marcha &llega() const { return m_llega; }
    Aviso aviso() const { return m_aviso; }
    const Que &deQue() const { return m_deQue; }
    bool alli() const { return m_alli; }   // the error came from the peer's disk
    int omitidos() const { return m_omitidos; }
    bool largo() const { return m_largo; } // the last arrival took a while: worth a system notification

    static QString carpeta();
    static void limpiar(const QString &base); // older than a day
    static QString nombreValido(const QString &n);
    static Lista recorrer(const QStringList &rutas, const std::atomic<bool> &parar);
    std::function<int()> vez = [] { return 0; }; // changes every time something is copied
Q_SIGNALS:
    void cambia();
    void listos(const QStringList &rutas); // for the clipboard
    void terminado(); // there is a new notification
private:
    void mensaje(char t, const QByteArray &d);
    void empezar();
    void parar(bool avisarle);                 // outgoing
    void dejar();                              // incoming
    void avisar(Aviso a, const Que &q, bool alli = false);
    void adelante(Marcha &m, qint64 hecho);
    void mandar(char t, quint32 id, const QByteArray &d = {}) const;
    static QByteArray numero(quint32 n);

    const QString m_base;
    QPointer<Canal> m_canal;
    QThread m_hilo;
    Disco *m_disco;
    std::shared_ptr<Lista> m_lista;            // last copied, while not yet sent
    std::shared_ptr<Lista> m_luego;            // copied while something else that was requested is being sent
    std::shared_ptr<std::atomic<bool>> m_parar; // walk in progress
    Marcha m_sale, m_llega;
    QElapsedTimer m_desdeSale, m_desdeLlega;
    QTimer m_pinta;
    Aviso m_aviso = Aviso::Nada;
    Que m_deQue;
    QStringList m_aparte;
    quint32 m_idSale = 0, m_idLlega = 0;
    int m_vezLlega = 0, m_omitidos = 0;
    bool m_listo = false, m_solo = false, m_saleSolo = false, m_abierto = true, m_largo = false, m_alli = false;
    friend class Pruebas;
};

// Reads and writes on its own thread: a slow disk won't stall anything else
class Disco : public QObject
{
    Q_OBJECT
public:
    explicit Disco(const QString &base) : m_base(base) {}
    ~Disco() override { dejar(0); }
    std::atomic<qint64> cola = 0; // received bytes not yet started writing
    void coger(quint32 id, std::shared_ptr<Archivos::Lista> l);
    void leer(quint32 id);
    void recibir(quint32 id, qint64 bytes);
    void entra(quint32 id, const QByteArray &d);
    void acaba(quint32 id);
    void dejar(quint32 id); // 0: whatever is available
Q_SIGNALS:
    void leido(quint32 id, const QByteArray &d, bool fin);
    void noLee(quint32 id);
    void escrito(quint32 id, qint64 hecho);
    void llegado(quint32 id, const QStringList &rutas);
    void noEscribe(quint32 id, bool sitio);
private:
    bool procesar();
    bool abrir(const QByteArray &cabecera);
    bool cerrar();
    const QString m_base;
    // Outgoing
    std::shared_ptr<Archivos::Lista> m_lista;
    quint32 m_idSale = 0;
    qsizetype m_i = 0;
    QFile m_f;
    qint64 m_falta = 0;
    // Incoming
    quint32 m_idLlega = 0;
    QString m_carpeta;
    QHash<QString, QString> m_dirs; // its name on the peer, and its path here
    QStringList m_rutas;
    QByteArray m_b;
    QFile m_g;
    qint64 m_quedan = 0, m_fecha = 0, m_hecho = 0, m_bytes = 0;
    int m_cuantos = 0;
    bool m_dentro = false;
};
