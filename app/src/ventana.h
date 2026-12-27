#pragma once
#include "sesion.h"
#include <QElapsedTimer>
#include <QWidget>
#include <functional>
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QStackedWidget;
class QVBoxLayout;

class Ventana : public QWidget
{
    Q_OBJECT
public:
    Ventana(Identidad *yo, Red *red, const Sesion::Piezas &piezas);


private:
    void rehacerListas();
    void inicio(const QString &aviso = {});
    void esperar(const QString &titulo, const QString &texto);
    void preguntarCodigo(const QString &n);
    void preguntarPeticion();
    void abierta();
    void conectados();
    void cerrada(Enlace::Fin f);
    void llamar(const QByteArray &huella, Papel papel);
    void aMano();
    static QString porque(Enlace::Fin f, const QString &nombre);
    QString nombreOtro() const;
    // Una página de mensaje: título, texto, código si lo hay y dos botones
    void mostrar(const QString &titulo, const QString &texto, const QString &si, const QString &no, const QString &codigo = {});

    Identidad *m_yo;
    Red *m_red;
    QStackedWidget *m_hojas;
    QLabel *m_aviso, *m_titulo, *m_texto, *m_codigo;
    QVBoxLayout *m_mios, *m_otros;
    QLineEdit *m_direccion;
    QCheckBox *m_siempre;
    QPushButton *m_si, *m_no;
    std::function<void()> m_alSi;
    QString m_llamando, m_fallo;
    Sesion::Piezas m_piezas;
    std::unique_ptr<Sesion> m_sesion;
    // Si se corta sin querer, quien llamó lo intenta de nuevo durante medio minuto
    QByteArray m_ultimo;
    Papel m_ultimoPapel = Papel::Usar;
    QElapsedTimer m_corte;
    bool m_estabaAlla = false;
    QTimer m_otraVez;
    friend class Pruebas;
};
