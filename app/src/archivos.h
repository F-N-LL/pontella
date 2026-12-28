#pragma once
// Archivos y carpetas copiados, de un equipo a otro. Van en un canal aparte, a trozos y con poco por delante de lo que el otro ya ha
// escrito en su disco: ni se cargan enteros en memoria ni retrasan el ratón. El formato está en ../PROTOCOLO.md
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
    static constexpr qint64 Auto = 100 << 20;   // hasta aquí se manda solo; lo que pase de esto espera a que se pida
    static constexpr int AutoCuantos = 1000, MaxCuantos = 1000000, Trozo = 128 << 10, Delante = 4, MaxCola = 8 << 20;
    struct Entrada { QString ruta, origen; qint64 largo = 0, fecha = 0; bool carpeta = false; };
    struct Que { int n = 0; QString nombre; qint64 bytes = 0; }; // cuántos se copiaron, y cómo se llama el primero
    struct Lista : Que { QList<Entrada> l; int omitidos = 0; bool demasiados = false; };
    struct Marcha : Que { bool hay = false; qint64 hecho = 0, porSegundo = 0; };
    enum class Aviso { Nada, Enviado, Listo, ListoAparte, Cancelado, SinSitio, NoEscribe, NoLee, Cortado, NoQuiere, Demasiados };

    explicit Archivos(const QString &base = carpeta(), QObject *padre = nullptr);
    ~Archivos() override;
    void canal(Canal *c, bool listo = false); // nulo al cortarse
    void abrir(bool si);    // si no, ni se manda ni se recibe
    void ofrecer(const QStringList &rutas); // se han copiado aquí
    void olvidar();         // aquí se ha copiado otra cosa
    void enviar();          // lo que espera
    void cancelarEnvio();
    void cancelarLlegada();
    void ponerAparte();     // lo que llegó cuando aquí ya se había copiado otra cosa

    bool espera() const { return m_lista && !m_lista->l.isEmpty() && !m_sale.hay; }
    bool contando() const { return bool(m_parar); }
    Que pendiente() const { return m_lista ? static_cast<Que>(*m_lista) : Que(); }
    const Marcha &sale() const { return m_sale; }
    const Marcha &llega() const { return m_llega; }
    Aviso aviso() const { return m_aviso; }
    const Que &deQue() const { return m_deQue; }
    bool alli() const { return m_alli; }   // el aviso es de lo que ha pasado en el disco del otro
    int omitidos() const { return m_omitidos; }
    bool largo() const { return m_largo; } // lo último que ha llegado ha tardado: merece un aviso del sistema

    static QString carpeta();
    static void limpiar(const QString &base); // lo de hace más de un día
    static QString nombreValido(const QString &n);
    static Lista recorrer(const QStringList &rutas, const std::atomic<bool> &parar);
    std::function<int()> vez = [] { return 0; }; // cambia cada vez que se copia algo
Q_SIGNALS:
    void cambia();
    void listos(const QStringList &rutas); // para el portapapeles
    void terminado(); // hay un aviso nuevo
private:
    void mensaje(char t, const QByteArray &d);
    void empezar();
    void parar(bool avisarle);                 // el envío
    void dejar();                              // la llegada
    void avisar(Aviso a, const Que &q, bool alli = false);
    void adelante(Marcha &m, qint64 hecho);
    void mandar(char t, quint32 id, const QByteArray &d = {}) const;
    static QByteArray numero(quint32 n);

    const QString m_base;
    QPointer<Canal> m_canal;
    QThread m_hilo;
    Disco *m_disco;
    std::shared_ptr<Lista> m_lista;            // lo último copiado, mientras no se haya mandado
    std::shared_ptr<Lista> m_luego;            // copiado mientras sale otra cosa que se pidió
    std::shared_ptr<std::atomic<bool>> m_parar; // el recorrido en marcha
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

// Lee y escribe, en su hilo: un disco lento no para nada más
class Disco : public QObject
{
    Q_OBJECT
public:
    explicit Disco(const QString &base) : m_base(base) {}
    ~Disco() override { dejar(0); }
    std::atomic<qint64> cola = 0; // lo recibido que aún no se ha empezado a escribir
    void coger(quint32 id, std::shared_ptr<Archivos::Lista> l);
    void leer(quint32 id);
    void recibir(quint32 id, qint64 bytes);
    void entra(quint32 id, const QByteArray &d);
    void acaba(quint32 id);
    void dejar(quint32 id); // 0: lo que haya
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
    // Lo que sale
    std::shared_ptr<Archivos::Lista> m_lista;
    quint32 m_idSale = 0;
    qsizetype m_i = 0;
    QFile m_f;
    qint64 m_falta = 0;
    // Lo que llega
    quint32 m_idLlega = 0;
    QString m_carpeta;
    QHash<QString, QString> m_dirs; // cómo se llama en el otro, y dónde está aquí
    QStringList m_rutas;
    QByteArray m_b;
    QFile m_g;
    qint64 m_quedan = 0, m_fecha = 0, m_hecho = 0, m_bytes = 0;
    int m_cuantos = 0;
    bool m_dentro = false;
};
