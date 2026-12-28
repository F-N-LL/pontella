#include "ventana.h"
#include "captura.h"
#include <QCheckBox>
#include <QComboBox>
#include <QEvent>
#include <QHBoxLayout>
#include <QHostAddress>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QStackedWidget>
#include <QVBoxLayout>

static const char *const Estilo = R"(
Ventana, QScrollArea, #lista { background: #161616; }
QWidget { color: #ededed; font-size: 14px; }
QLabel#marca, QLabel#titulo { font-size: 25px; font-weight: 500; }
QLabel#seccion { color: #a2a2a2; font-size: 13px; font-weight: 600; padding-top: 10px; }
QLabel#suave { color: #adadad; }
QLabel#aviso { background: #3a2a12; color: #ffd9a0; border-radius: 10px; padding: 10px 12px; }
QLabel#codigo { font-size: 46px; font-weight: 600; letter-spacing: 6px; padding: 14px 0; }
QFrame#ficha { background: #242424; border-radius: 14px; }
QLabel#nombre { font-size: 15px; font-weight: 600; }
QPushButton { background: #333; border: 2px solid transparent; border-radius: 17px; padding: 6px 16px; font-weight: 600; min-height: 18px; }
QPushButton:hover { background: #404040; }
QPushButton:focus { border-color: #fff; }
QPushButton#fuerte { background: #f2f2f2; color: #111; }
QPushButton#fuerte:hover { background: #fff; }
QPushButton#fuerte:focus { border-color: #6aa8ff; }
QPushButton#plano { background: transparent; color: #adadad; padding: 6px 8px; font-weight: 400; }
QPushButton#plano:hover { color: #fff; text-decoration: underline; }
QComboBox { background: #242424; border: 2px solid #3a3a3a; border-radius: 10px; padding: 7px 10px; }
QComboBox:focus { border-color: #fff; }
QComboBox QAbstractItemView { background: #242424; selection-background-color: #404040; }
QLineEdit { background: #242424; border: 2px solid #3a3a3a; border-radius: 10px; padding: 7px 10px; }
QLineEdit:focus { border-color: #fff; }
QScrollBar:vertical { background: transparent; width: 8px; }
QScrollBar::handle:vertical { background: #4a4a4a; border-radius: 4px; min-height: 30px; }
QScrollBar::add-line, QScrollBar::sub-line { height: 0; }
)";

// Los nombres los manda el otro equipo: siempre como texto, nunca como HTML
static QLabel *letrero(const QString &t, const char *clase)
{
    auto *l = new QLabel(t);
    l->setObjectName(clase);
    l->setTextFormat(Qt::PlainText);
    l->setWordWrap(true);
    l->setIndent(0);
    return l;
}
static QPushButton *boton(const QString &t, const char *clase = "")
{
    auto *b = new QPushButton(t);
    b->setObjectName(clase);
    b->setAutoDefault(true);
    b->setCursor(Qt::PointingHandCursor);
    return b;
}
static void vaciar(QLayout *l)
{
    while (auto *i = l->takeAt(0)) {
        if (auto *w = i->widget()) { w->hide(); w->deleteLater(); }
        delete i;
    }
}
static QString delSistema(const QString &s) { return s == "windows" ? QStringLiteral("Windows") : QStringLiteral("Linux"); }

Ventana::Ventana(Identidad *yo, Red *red, const Sesion::Piezas &piezas) : m_yo(yo), m_red(red), m_piezas(piezas)
{
    setWindowTitle("Puente");
    setAttribute(Qt::WA_StyledBackground);
    setStyleSheet(Estilo);
    setMinimumSize(480, 480);
    resize(500, 640);
    m_hojas = new QStackedWidget;
    auto *raiz = new QVBoxLayout(this);
    raiz->setContentsMargins(0, 0, 0, 0);
    raiz->addWidget(m_hojas);

    // Inicio: mis equipos, los que hay cerca y una dirección a mano
    auto *lista = new QWidget;
    lista->setObjectName("lista");
    auto *v = new QVBoxLayout(lista);
    v->setContentsMargins(24, 22, 24, 22);
    v->setSpacing(8);
    v->addWidget(letrero("Puente", "marca"));
    v->addWidget(letrero(tr("Este equipo se llama «%1».").arg(yo->nombre()), "suave"));
    v->addWidget(m_aviso = letrero({}, "aviso"));
    m_aviso->hide();
    v->addWidget(letrero(tr("Mis equipos"), "seccion"));
    v->addLayout(m_mios = new QVBoxLayout);
    v->addWidget(letrero(tr("En esta red"), "seccion"));
    v->addLayout(m_otros = new QVBoxLayout);
    v->addWidget(letrero(tr("¿No aparece? Escribe su dirección IP"), "seccion"));
    auto *f = new QHBoxLayout;
    f->addWidget(m_direccion = new QLineEdit);
    m_direccion->setPlaceholderText("192.168.1.20");
    m_direccion->setAccessibleName(tr("Dirección IP del otro equipo"));
    auto *ir = boton(tr("Emparejar"));
    f->addWidget(ir);
    v->addLayout(f);
    if (const auto l = red->puede(Papel::Prestar) && piezas.camara ? Camara::lista() : QList<Camara::Una>(); l.size() > 1) {
        v->addWidget(letrero(tr("Cámara que se presta"), "seccion"));
        auto *c = new QComboBox;
        c->setAccessibleName(tr("Cámara que se presta"));
        for (const auto &u : l) c->addItem(u.nombre, u.id);
        c->setCurrentIndex(qMax(0, c->findData(yo->camara())));
        connect(c, &QComboBox::activated, this, [this, c] { m_yo->elegirCamara(c->currentData().toString()); });
        v->addWidget(c);
    }
    v->addStretch();
    connect(ir, &QPushButton::clicked, this, &Ventana::aMano);
    connect(m_direccion, &QLineEdit::returnPressed, this, &Ventana::aMano);
    auto *rollo = new QScrollArea;
    rollo->setWidget(lista);
    rollo->setWidgetResizable(true);
    rollo->setFrameShape(QFrame::NoFrame);
    rollo->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_hojas->addWidget(rollo);

    // Mensaje
    auto *hoja = new QWidget;
    v = new QVBoxLayout(hoja);
    v->setContentsMargins(34, 34, 34, 28);
    v->setSpacing(10);
    v->addStretch();
    v->addWidget(m_titulo = letrero({}, "titulo"));
    v->addWidget(m_codigo = letrero({}, "codigo"));
    v->addWidget(m_texto = letrero({}, "suave"));
    for (auto *l : {m_titulo, m_codigo, m_texto}) l->setAlignment(Qt::AlignCenter);
    m_codigo->setTextInteractionFlags(Qt::TextSelectableByMouse);
    v->addStretch();
    v->addWidget(m_siempre = new QCheckBox(tr("No volver a preguntar para este equipo")), 0, Qt::AlignCenter);
    v->addWidget(m_si = boton({}, "fuerte"));
    v->addWidget(m_no = boton({}));
    connect(m_si, &QPushButton::clicked, this, [this] { if (m_alSi) m_alSi(); });
    connect(m_no, &QPushButton::clicked, this, [this] { m_corte.invalidate(); m_otraVez.stop(); if (m_red->enlace()) m_red->terminar(); else inicio(); });
    m_hojas->addWidget(hoja);

    connect(yo, &Identidad::cambia, this, &Ventana::rehacerListas);
    connect(red, &Red::cambianVistos, this, &Ventana::rehacerListas);
    connect(red, &Red::codigo, this, &Ventana::preguntarCodigo);
    connect(red, &Red::peticion, this, &Ventana::preguntarPeticion);
    connect(red, &Red::abierta, this, &Ventana::abierta);
    connect(red, &Red::emparejado, this, [this](const QString &n) { inicio(tr("Ya puedes usar «%1» desde Mis equipos.").arg(n)); });
    connect(red, &Red::cerrada, this, &Ventana::cerrada);
    m_otraVez.setSingleShot(true);
    m_otraVez.setInterval(700);
    connect(&m_otraVez, &QTimer::timeout, this, [this] { m_red->conectar(m_ultimo, m_ultimoPapel); });
    rehacerListas();
}


void Ventana::rehacerListas()
{
    vaciar(m_mios);
    vaciar(m_otros);
    const auto ficha = [](QVBoxLayout *en, const QString &nombre, const QString &detalle) {
        auto *q = new QFrame;
        q->setObjectName("ficha");
        auto *v = new QVBoxLayout(q);
        v->setContentsMargins(16, 12, 16, 12);
        v->addWidget(letrero(nombre, "nombre"));
        v->addWidget(letrero(detalle, "suave"));
        auto *f = new QHBoxLayout;
        v->addLayout(f);
        en->addWidget(q);
        return f;
    };
    for (const auto &e : m_yo->equipos()) {
        auto *f = ficha(m_mios, e.nombre, delSistema(e.sistema) + " · " + (m_red->visto(e.huella) ? tr("en la red") : tr("no se ve ahora")));
        for (const Papel p : {Papel::Usar, Papel::Prestar}) {
            if (!m_red->puede(p)) continue;
            auto *b = boton(p == Papel::Usar ? tr("Usar sus monitores") : tr("Prestarle los míos"), p == Papel::Usar ? "fuerte" : "");
            connect(b, &QPushButton::clicked, this, [this, h = e.huella, p] { llamar(h, p); });
            f->addWidget(b);
        }
        auto *o = boton(tr("Olvidar"), "plano");
        connect(o, &QPushButton::clicked, this, [this, e] {
            mostrar(tr("¿Olvidar «%1»?").arg(e.nombre), tr("Para volver a conectarlos habrá que emparejarlos otra vez."), tr("Olvidar"), tr("Cancelar"));
            m_alSi = [this, h = e.huella] { m_yo->olvidar(h); inicio(); };
        });
        f->addWidget(o);
        f->addStretch();
    }
    if (m_yo->equipos().isEmpty()) m_mios->addWidget(letrero(tr("Todavía no hay ninguno. Abre Puente en el otro equipo y emparéjalos una vez."), "suave"));
    bool alguno = false;
    for (const auto &v : m_red->vistos()) {
        bool mio = false;
        for (const auto &e : m_yo->equipos()) mio = mio || Red::idDe(e.huella) == v.id;
        if (mio) continue;
        alguno = true;
        auto *f = ficha(m_otros, v.nombre, delSistema(v.sistema) + " · " + v.direccion);
        auto *b = boton(tr("Emparejar"), "fuerte");
        connect(b, &QPushButton::clicked, this, [this, v] {
            m_llamando = v.nombre;
            esperar(tr("Llamando a «%1»…").arg(v.nombre), {});
            m_red->emparejar(v.direccion, v.puerto);
        });
        f->addWidget(b);
        f->addStretch();
    }
    if (!alguno) m_otros->addWidget(letrero(tr("Buscando… Puente tiene que estar abierto en el otro equipo."), "suave"));
}

void Ventana::aMano()
{
    // Dirección, con el puerto detrás si no es el normal
    const auto partes = m_direccion->text().trimmed().split(':');
    const QHostAddress d(partes[0]);
    bool bien = true;
    const auto puerto = partes.size() > 1 ? partes[1].toUShort(&bien) : Red::Puerto;
    if (d.protocol() != QAbstractSocket::IPv4Protocol || partes.size() > 2 || !bien || !puerto) { inicio(tr("Esa dirección no es válida. Tiene que ser como 192.168.1.20.")); return; }
    m_llamando = d.toString();
    esperar(tr("Llamando a %1…").arg(m_llamando), {});
    m_red->emparejar(m_llamando, puerto);
}

void Ventana::inicio(const QString &aviso)
{
    m_llamando.clear();
    m_aviso->setText(aviso);
    m_aviso->setVisible(!aviso.isEmpty());
    m_hojas->setCurrentIndex(0);
}

void Ventana::mostrar(const QString &titulo, const QString &texto, const QString &si, const QString &no, const QString &codigo)
{
    m_alSi = nullptr;
    m_titulo->setText(titulo);
    m_texto->setText(texto);
    m_codigo->setText(codigo);
    m_codigo->setVisible(!codigo.isEmpty());
    m_si->setText(si);
    m_si->setVisible(!si.isEmpty());
    m_si->setEnabled(true);
    m_no->setText(no);
    m_siempre->hide();
    m_hojas->setCurrentIndex(1);
    m_no->setFocus(); // lo que da acceso nunca se acepta con un Intro perdido
}

void Ventana::esperar(const QString &titulo, const QString &texto) { mostrar(titulo, texto, {}, tr("Cancelar")); }

QString Ventana::nombreOtro() const { return m_red->enlace() ? m_red->enlace()->otro().nombre : QString(); }

void Ventana::preguntarCodigo(const QString &n)
{
    m_llamando = nombreOtro();
    mostrar(tr("Emparejar con «%1»").arg(m_llamando), tr("¿Aparece este mismo número en la pantalla del otro equipo? Acepta en los dos solo si es idéntico."), tr("Sí, es el mismo"), tr("No, cancelar"), n.left(3) + ' ' + n.mid(3));
    m_alSi = [this] {
        m_si->setEnabled(false);
        m_si->setText(tr("Esperando al otro equipo…"));
        if (auto *e = m_red->enlace()) e->codigoIgual();
    };
    raise();
    activateWindow();
}

void Ventana::preguntarPeticion()
{
    m_llamando = nombreOtro();
    const bool presto = m_red->enlace()->papel() == Papel::Prestar;
    mostrar(presto ? tr("«%1» quiere usar tus monitores").arg(m_llamando) : tr("«%1» quiere prestarte sus monitores").arg(m_llamando),
        presto ? tr("También el teclado, el ratón, la cámara, el sonido y el portapapeles de este equipo.") : tr("También su teclado y su ratón, que controlarán este equipo, y su cámara, su sonido y su portapapeles."), tr("Aceptar"), tr("Rechazar"));
    m_siempre->setChecked(false);
    m_siempre->show();
    m_alSi = [this] {
        auto *e = m_red->enlace();
        if (!e) return;
        if (const auto *q = m_yo->equipo(e->otro().huella); q && m_siempre->isChecked()) { auto c = *q; c.automatico = true; m_yo->guardar(c); }
        e->responder(true);
    };
    raise();
    activateWindow();
}

void Ventana::llamar(const QByteArray &huella, Papel papel)
{
    const auto *q = m_yo->equipo(huella);
    if (!q || m_red->enlace()) return;
    m_ultimo = huella;
    m_ultimoPapel = papel;
    m_llamando = q->nombre;
    esperar(tr("Llamando a «%1»…").arg(m_llamando), tr("Si pregunta, acepta en el otro equipo."));
    m_red->conectar(huella, papel);
}

void Ventana::abierta()
{
    m_corte.invalidate();
    m_fallo.clear();
    m_llamando = nombreOtro();
    m_sesion = std::make_unique<Sesion>(m_red, m_piezas);
    connect(m_sesion.get(), &Sesion::fallo, this, [this](const QString &t) { m_fallo = t; });
    connect(m_sesion.get(), &Sesion::cambia, this, [this] {
        conectados();
        if (std::exchange(m_estabaAlla, m_sesion->alla()) == m_sesion->alla()) return; // la cámara o el micrófono
        if (m_sesion->papel() == Papel::Prestar && !m_sesion->alla() && !m_piezas.oculta) { raise(); activateWindow(); }
    });
    m_estabaAlla = false;
    conectados();
}

void Ventana::conectados()
{
    const bool presto = m_sesion->papel() == Papel::Prestar, alla = m_sesion->alla();
    const int n = m_sesion->cuantos();
    QString t = !n ? tr("Preparando los monitores…") : presto ? tr("Este equipo presta %n monitor(es).", nullptr, n) : tr("Este equipo usa %n monitor(es) del otro.", nullptr, n);
    if (m_sesion->camaraEncendida()) t += "\n" + tr("Cámara encendida.");
    if (m_sesion->microAbierto()) t += "\n" + tr("Micrófono abierto.");
    if (n && presto) t += "\n" + (alla || Captura::avisaDosCtrl() ? tr("Pulsa a la vez Ctrl izquierdo y Ctrl derecho para cambiar de equipo.") : tr("Para volver, pulsa a la vez Ctrl izquierdo y Ctrl derecho."));
    mostrar(tr("Conectado a «%1»").arg(m_llamando), t, n && presto && !alla ? tr("Pasar a «%1»").arg(m_llamando) : QString(), tr("Desconectar"));
    m_alSi = [this] { if (m_sesion) m_sesion->cambiar(true); };
}

void Ventana::cerrada(Enlace::Fin f)
{
    const bool llame = m_sesion && m_ultimo.size() && m_red->ultimaSaliente();
    m_sesion.reset();
    if (f == Enlace::Fin::Cortado && llame) m_corte.start();
    // Mientras el otro no se entera del corte, contesta que está ocupado
    if (m_corte.isValid() && m_corte.elapsed() < 30000 && (f == Enlace::Fin::Cortado || f == Enlace::Fin::Ocupado || f == Enlace::Fin::Caducado)) {
        esperar(tr("Se ha cortado"), tr("Volviendo a conectar con «%1»…").arg(m_llamando));
        m_otraVez.start();
        return;
    }
    m_corte.invalidate();
    const auto aviso = std::exchange(m_fallo, {});
    inicio(aviso.isEmpty() ? porque(f, m_llamando) : aviso);
}

QString Ventana::porque(Enlace::Fin f, const QString &nombre)
{
    const QString n = nombre.isEmpty() ? tr("el otro equipo") : QStringLiteral("«%1»").arg(nombre);
    switch (f) {
    case Enlace::Fin::Usuario: return {};
    case Enlace::Fin::Rechazado: return tr("No se ha aceptado la conexión en %1.").arg(n);
    case Enlace::Fin::Ocupado: return tr("%1 ya está conectado con otro equipo.").arg(n);
    case Enlace::Fin::NoEmparejado: return tr("%1 ya no recuerda este equipo. Olvídalo aquí y emparéjalos otra vez.").arg(n);
    case Enlace::Fin::OtroEquipo: return tr("En la dirección de %1 ha contestado un equipo distinto. No se ha conectado.").arg(n);
    case Enlace::Fin::YoMismo: return tr("Esa es la dirección de este mismo equipo.");
    case Enlace::Fin::Version: return tr("Las versiones de Puente no coinciden. Actualiza los dos equipos.");
    case Enlace::Fin::Caducado: return tr("%1 no ha contestado a tiempo.").arg(n);
    case Enlace::Fin::Cortado: return tr("No hay conexión con %1. Comprueba que Puente está abierto y que el cortafuegos lo permite.").arg(n);
    case Enlace::Fin::NoPuede: return tr("%1 todavía no puede hacer esa parte en su sistema.").arg(n);
    case Enlace::Fin::Protocolo: return tr("La conexión con %1 ha fallado: se ha recibido algo que no se esperaba.").arg(n);
    }
    return {};
}
