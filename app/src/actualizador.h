#pragma once
// Checks for new versions and installs them. Trusts the package signature, not its host: see firma.h and ../../docs/building.md
#include <QCryptographicHash>
#include <QFile>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <functional>
class QNetworkReply;

class Actualizador : public QObject
{
    Q_OBJECT
public:
    enum class Estado { Nada, Hay, Bajando, Poniendo };
    enum class Fallo { Ninguno, Red, Firma, Instalar };
    static constexpr int Reabrir = 85; // exit code so main relaunches the app
    static constexpr qint64 Tope = 500 << 20;
    explicit Actualizador(const QString &sistema = instalado(), QObject *padre = nullptr);
    static QString instalado(); // package kind: windows, ubuntu24.04, ubuntu26.04, arch; empty if not installed from a package
    bool vale() const { return !m_sistema.isEmpty(); }
    void buscar(bool si);  // now and daily
    void poner();          // downloads the available one, verifies and installs it
    void parar();          // the download
    Estado estado() const { return m_estado; }
    Fallo fallo() const { return m_fallo; }
    QString version() const { return m_version; }
    qint64 hecho() const { return m_hecho; }
    qint64 bytes() const { return m_bytes; }
Q_SIGNALS:
    void cambia();
private:
    void mirar();
    void mirado(const QByteArray &d);
    void bajado();
    void instalar();
    void instalada(bool bien);
    void fallar(Fallo f);
    void pasar(Estado e) { m_estado = e; Q_EMIT cambia(); }
    QNetworkReply *pedir(const QString &que);
    static QString carpeta();

    const QString m_sistema;
    QString m_base = QStringLiteral(PONTELLA_NOVEDADES), m_actual = QStringLiteral(PONTELLA_VERSION);
    QNetworkAccessManager m_web;
    QPointer<QNetworkReply> m_baja;
    QFile m_f;
    QCryptographicHash m_suma{QCryptographicHash::Sha256};
    QTimer m_cada, m_otra; // daily, and retry sooner if it failed
    int m_fallidas = 0;
    Estado m_estado = Estado::Nada;
    Fallo m_fallo = Fallo::Ninguno;
    QString m_version, m_nombre, m_sha, m_firma;
    qint64 m_bytes = 0, m_hecho = 0;
    std::function<void(const QString &ruta)> m_instala; // tests
    friend class Pruebas;
};
