#include "window.h"
#include "desk.h"
#include <QCheckBox>
#include <QComboBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHostAddress>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPainter>
#include <QProgressBar>
#include <QPushButton>
#include <QRadioButton>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QStackedWidget>
#include <QStyleHints>
#include <QTextLayout>
#include <QVBoxLayout>
#include <cmath>
#include <type_traits>

// Almost everything is painted manually with colors(); only Qt built-ins here
static QString stylesheet()
{
    const auto &c = colors();
    QString s = QStringLiteral(R"(
QLineEdit { background: @bg; color: @text; border: 2px solid @field; border-radius: 7px; padding: 5px 8px; selection-background-color: @fill; selection-color: @onFill; }
QLineEdit:focus { border-color: @focus; }
QLabel#code { color: @accentText; selection-background-color: @fill; selection-color: @onFill; }
QComboBox QAbstractItemView { background: @card; color: @text; border: 1px solid @field; outline: 0; selection-background-color: @fill; selection-color: @onFill; }
QProgressBar { background: @bg; border: 1px solid @field; border-radius: 4px; }
QProgressBar::chunk { background: @warn; border-radius: 3px; }
QProgressBar#files::chunk { background: @fill; }
QScrollArea { background: transparent; border: none; }
QScrollBar:vertical { background: transparent; width: 10px; margin: 2px; }
QScrollBar::handle:vertical { background: @field; border-radius: 3px; min-height: 30px; }
QScrollBar::add-line, QScrollBar::sub-line { height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }
)");
    // Longer names first: "@accent" would be a prefix of "@accentText"
    const std::pair<const char *, QColor> l[] = {{"@accentText", c.accentText}, {"@fill", c.fill}, {"@onFill", c.onFill}, {"@card", c.card}, {"@bg", c.bg}, {"@text", c.text}, {"@field", c.field}, {"@warn", c.warn}, {"@focus", c.focus}};
    for (const auto &[n, q] : l) s.replace(QLatin1String(n), q.name());
    return s;
}

// Text that always fits: wraps wherever needed, even mid-word for very long words.
// Peer names come from the other computer: always plain text, never HTML. Text inside «» is highlighted
class Label : public QLabel
{
public:
    Label(const QString &t, int px, bool bold, ColorMember color = &Colors::text) : QLabel(t), m_color(color), m_px(px)
    {
        setTextFormat(Qt::PlainText);
        setWordWrap(true);
        setFont(makeFont(font(), px, bold));
    }
    void setColor(ColorMember c) { m_color = c; update(); }
    QSize sizeHint() const override { return {measure(1e6).width(), measure(1e6).height()}; }
    QSize minimumSizeHint() const override { return {qMin(60, sizeHint().width()), QFontMetrics(font()).height()}; }
    int heightForWidth(int w) const override { return measure(w).height(); }
protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setPen(colors().*m_color);
        QTextLayout l;
        const qreal h = layoutText(l, width());
        l.draw(&p, {0, qMax(0., (height() - h) / 2)});
    }
private:
    QSize measure(qreal w) const
    {
        QTextLayout l;
        const qreal h = layoutText(l, w);
        qreal width = 0;
        for (int i = 0; i < l.lineCount(); ++i) width = qMax(width, l.lineAt(i).naturalTextWidth());
        return {int(std::ceil(width)) + 1, int(std::ceil(h))};
    }
    qreal layoutText(QTextLayout &l, qreal width) const
    {
        QString t = text();
        l.setFont(font());
        l.setText(t.replace('\n', QChar::LineSeparator));
        QTextOption o(width > 1e5 ? Qt::AlignLeft : alignment() & Qt::AlignHorizontal_Mask);
        o.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        l.setTextOption(o);
        QList<QTextLayout::FormatRange> f;
        for (qsizetype a = t.indexOf(QChar(0xab)), b; a >= 0 && (b = t.indexOf(QChar(0xbb), a)) > 0; a = t.indexOf(QChar(0xab), b)) {
            QTextCharFormat q;
            q.setFontWeight(QFont::Bold);
            if (m_color == &Colors::muted) q.setForeground(colors().text);
            f << QTextLayout::FormatRange{int(a), int(b - a + 1), q};
        }
        l.setFormats(f);
        const qreal leading = m_px < 16 ? 1.05 : 1;
        qreal y = 0;
        l.beginLayout();
        for (auto r = l.createLine(); r.isValid(); r = l.createLine()) {
            r.setLineWidth(width);
            r.setPosition({0, y});
            y += r.height() * leading;
        }
        l.endLayout();
        return y;
    }
    ColorMember m_color;
    int m_px;
};

class Badge : public QLabel
{
public:
    Badge(const QString &t, ColorMember color, ColorMember bg, bool dot, ColorMember border = nullptr) : QLabel(t), m_color(color), m_bg(bg), m_border(border), m_dot(dot)
    {
        setTextFormat(Qt::PlainText);
        setFont(makeFont(font(), 13, true));
        setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    }
    void set(const QString &t, ColorMember color, ColorMember bg) { m_color = color; m_bg = bg; setText(t); update(); }
    QSize sizeHint() const override { return {fontMetrics().horizontalAdvance(text()) + 18 + (m_dot ? 12 : 0), fontMetrics().height() + 4}; }
    QSize minimumSizeHint() const override { return {qMin(50, sizeHint().width()), sizeHint().height()}; }
protected:
    void paintEvent(QPaintEvent *) override
    {
        const auto &c = colors();
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(m_border ? QPen(c.*m_border, 1) : QPen(Qt::NoPen));
        p.setBrush(c.*m_bg);
        const qreal r = m_border ? 5 : height() / 2.;
        p.drawRoundedRect(QRectF(rect()).adjusted(.5, .5, -.5, -.5), r, r);
        auto t = rect().adjusted(8, 0, -8, 0);
        if (m_dot) { p.setPen(Qt::NoPen); p.setBrush(c.*m_color); p.drawEllipse(QRectF(9, height() / 2. - 3.5, 7, 7)); t.setLeft(21); }
        p.setPen(c.*m_color);
        p.drawText(t, Qt::AlignVCenter | Qt::AlignLeft, fontMetrics().elidedText(text(), Qt::ElideRight, t.width()));
    }
private:
    ColorMember m_color, m_bg, m_border;
    bool m_dot;
};

// A keycap, for displaying a shortcut
class Keycap : public QLabel
{
public:
    explicit Keycap(const QString &t) : QLabel(t) { setFont(makeFont(font(), 13, true)); setAlignment(Qt::AlignCenter); setFixedSize(fontMetrics().horizontalAdvance(t) + 22, 30); }
protected:
    void paintEvent(QPaintEvent *) override
    {
        const auto &c = colors();
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(c.field, 1));
        p.setBrush(c.field);
        p.drawRoundedRect(QRectF(rect()).adjusted(.5, .5, -.5, -.5), 5, 5);
        p.setBrush(c.bg);
        p.drawRoundedRect(QRectF(rect()).adjusted(.5, .5, -.5, -2.5), 5, 5);
        p.setPen(c.text);
        p.drawText(rect().adjusted(0, 0, 0, -2), Qt::AlignCenter, text());
    }
};

class CardBox : public QWidget
{
public:
    explicit CardBox(ColorMember bg = &Colors::card, ColorMember border = &Colors::border, ColorMember stripe = nullptr, bool dashed = false, qreal penWidth = 1) : m_bg(bg), m_border(border), m_stripe(stripe), m_dashed(dashed), m_penWidth(penWidth) {}
    void set(ColorMember bg, ColorMember border) { m_bg = bg; m_border = border; update(); }
protected:
    void paintEvent(QPaintEvent *) override
    {
        const auto &c = colors();
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const qreal g = m_penWidth / 2;
        const QRectF r = QRectF(rect()).adjusted(g, g, -g, -g);
        p.setPen(QPen(c.*m_border, m_penWidth, m_dashed ? Qt::DashLine : Qt::SolidLine));
        p.setBrush(c.*m_bg);
        p.drawRoundedRect(r, 8, 8);
        if (!m_stripe) return;
        p.setClipRect(0, 0, 4, height());
        p.setPen(Qt::NoPen);
        p.setBrush(c.*m_stripe);
        p.drawRoundedRect(rect(), 8, 8);
    }
private:
    ColorMember m_bg, m_border, m_stripe;
    bool m_dashed;
    qreal m_penWidth;
};

// When focused, draw an outer ring and inset the rest so size doesn't change and it stays visible on any background
static QRectF focusRing(QPainter &p, const QWidget *w)
{
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF r(w->rect());
    if (!w->hasFocus()) return r.adjusted(.5, .5, -.5, -.5);
    p.setPen(QPen(colors().focus, 2.5));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(r.adjusted(1.25, 1.25, -1.25, -1.25), 8, 8);
    return r.adjusted(4.5, 4.5, -4.5, -4.5);
}
static QColor blend(const QColor &a, const QColor &b, qreal t) { return QColor::fromRgbF(float(a.redF() * (1 - t) + b.redF() * t), float(a.greenF() * (1 - t) + b.greenF() * t), float(a.blueF() * (1 - t) + b.blueF() * t)); }

class Button : public QPushButton
{
public:
    enum Kind { Normal, Primary, Flat, Danger };
    explicit Button(const QString &t, Kind k = Normal, bool wide = false) : QPushButton(t), m_kind(k)
    {
        setFont(makeFont(font(), wide ? 14 : 13, true));
        setAutoDefault(true); // Enter activates the focused button
        setCursor(Qt::PointingHandCursor);
        setSizePolicy(wide ? QSizePolicy::Expanding : QSizePolicy::Preferred, QSizePolicy::Fixed);
        setAttribute(Qt::WA_Hover);
    }
    QSize sizeHint() const override { return {fontMetrics().size(Qt::TextShowMnemonic, text()).width() + (m_kind == Flat ? 20 : 30), fontMetrics().height() + 20}; }
    QSize minimumSizeHint() const override { return {qMin(200, sizeHint().width()), sizeHint().height()}; } // only elide if it contains a long name
protected:
    void paintEvent(QPaintEvent *) override
    {
        const auto &c = colors();
        QPainter p(this);
        const QRectF r = focusRing(p, this);
        QColor bg = m_kind == Primary ? c.fill : m_kind == Danger ? c.dangerSoft : m_kind == Flat ? Qt::transparent : c.raised;
        QColor border = m_kind == Primary ? c.fill : m_kind == Danger ? c.dangerBorder : m_kind == Flat ? Qt::transparent : c.borderStrong, fg = m_kind == Primary ? c.onFill : m_kind == Danger ? c.dangerText : m_kind == Flat ? c.muted : c.text;
        if (!isEnabled()) { bg = c.card; border = c.border; fg = c.muted; }
        else if (isDown() || underMouse()) { bg = m_kind == Flat ? c.raised : blend(bg, m_kind == Primary ? c.onFill : c.text, isDown() ? .16 : .08); if (m_kind == Flat) fg = c.text; }
        p.setPen(QPen(border, 1));
        p.setBrush(bg);
        p.drawRoundedRect(r, hasFocus() ? 5 : 7, hasFocus() ? 5 : 7);
        p.setPen(fg);
        p.drawText(rect().adjusted(8, 0, -8, 0), Qt::AlignCenter | Qt::TextShowMnemonic, fontMetrics().elidedText(text(), Qt::ElideRight, width() - 16, Qt::TextShowMnemonic));
    }
private:
    Kind m_kind;
};

// Chip-style radio or checkbox. No indicator, just centered text
template<class T> class Option : public T
{
public:
    explicit Option(const QString &t, bool indicator = true) : T(t), m_indicator(indicator)
    {
        this->setFont(makeFont(this->font(), 13, true));
        this->setCursor(Qt::PointingHandCursor);
        this->setAttribute(Qt::WA_Hover);
        this->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    }
    QSize sizeHint() const override { return {LeftPad + 12 + this->fontMetrics().horizontalAdvance(this->text()), m_indicator ? 36 : 46}; }
    QSize minimumSizeHint() const override { return {90, sizeHint().height()}; }
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int w) const override { return qMax(sizeHint().height(), this->fontMetrics().boundingRect(QRect(0, 0, qMax(1, w - margin()), 1000), Qt::TextWordWrap, this->text()).height() + 14); }
protected:
    bool hitButton(const QPoint &pt) const override { return this->rect().contains(pt); }
    void paintEvent(QPaintEvent *) override
    {
        const auto &c = colors();
        constexpr bool isCheck = std::is_same_v<T, QCheckBox>;
        const bool checked = this->isChecked(), selected = checked && !isCheck;
        QPainter p(this);
        QRectF r = focusRing(p, this);
        if (selected) r.adjust(.5, .5, -.5, -.5);
        p.setPen(QPen(selected ? c.accent : this->underMouse() ? c.field : c.border, selected ? 2 : 1));
        p.setBrush(selected ? c.accentSoft : c.card);
        p.drawRoundedRect(r, this->hasFocus() ? 5 : 7, this->hasFocus() ? 5 : 7);
        if (m_indicator) {
            const QRectF m(11.5, this->height() / 2. - 7.5, 15, 15);
            p.setPen(QPen(checked ? c.accent : c.field, 2));
            p.setBrush(isCheck ? checked ? c.fill : c.bg : QColor(Qt::transparent));
            if constexpr (isCheck) {
                p.drawRoundedRect(m, 3, 3);
                p.setPen(QPen(c.onFill, 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                if (checked) p.drawPolyline(QPolygonF({m.topLeft() + QPointF(3.5, 7.5), m.topLeft() + QPointF(6.5, 10.5), m.topLeft() + QPointF(11.5, 4.5)}));
            } else {
                p.drawEllipse(m);
                p.setPen(Qt::NoPen);
                p.setBrush(c.accent);
                if (checked) p.drawEllipse(m.center(), 3.5, 3.5);
            }
        }
        p.setPen(checked || m_indicator ? c.text : c.muted);
        p.drawText(m_indicator ? this->rect().adjusted(LeftPad, 0, -8, 0) : this->rect().adjusted(8, 0, -8, 0), Qt::AlignVCenter | Qt::TextWordWrap | (m_indicator ? Qt::AlignLeft : Qt::AlignHCenter), this->text());
    }
private:
    static constexpr int LeftPad = 34;
    int margin() const { return m_indicator ? LeftPad + 8 : 16; }
    bool m_indicator;
};

class ComboBox : public QComboBox
{
public:
    ComboBox()
    {
        setFont(makeFont(font(), 13, true));
        setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        setMinimumContentsLength(6);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setFixedHeight(36);
    }
protected:
    void paintEvent(QPaintEvent *) override
    {
        const auto &c = colors();
        QPainter p(this);
        const QRectF r = focusRing(p, this);
        p.setPen(QPen(c.field, 1));
        p.setBrush(c.bg);
        p.drawRoundedRect(r, 7, 7);
        p.setPen(c.text);
        p.drawText(rect().adjusted(11, 0, -30, 0), Qt::AlignVCenter | Qt::AlignLeft, fontMetrics().elidedText(currentText(), Qt::ElideRight, width() - 41));
        p.setPen(QPen(c.muted, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        const QPointF m(width() - 18, height() / 2. + 1);
        p.drawPolyline(QPolygonF({m + QPointF(-4, -2), m + QPointF(0, 2), m + QPointF(4, -2)}));
    }
};

static void clearLayout(QLayout *l)
{
    while (auto *i = l->takeAt(0)) {
        if (auto *w = i->widget()) { w->hide(); w->deleteLater(); }
        delete i;
    }
}
static QBoxLayout *boxLayout(QWidget *w, QBoxLayout::Direction d, int spacing, QMargins m = {})
{
    auto *l = new QBoxLayout(d, w);
    l->setContentsMargins(m);
    l->setSpacing(spacing);
    return l;
}

// Two panes: left stays constant; right is the current screen. On narrow windows, a single
// column: "top", "body" and "bottom", which can pin to the bottom so buttons stay within reach
class Sheet : public QWidget
{
public:
    QWidget *top = new QWidget, *body = new QWidget, *bottom = new QWidget;
    QBoxLayout *topLayout = boxLayout(top, QBoxLayout::TopToBottom, 14), *bodyLayout = boxLayout(body, QBoxLayout::TopToBottom, 14), *bottomLayout = boxLayout(bottom, QBoxLayout::TopToBottom, 8);
    std::function<void(bool)> onResizeMode;
    Sheet(int sideWidth, bool stickyFooter) : m_stickyFooter(stickyFooter)
    {
        auto *side = new QWidget, *inner = new QWidget;
        m_side = boxLayout(side, QBoxLayout::TopToBottom, 14, {14, 14, 14, 14});
        m_side->addStretch();
        m_side->addStretch(1);
        m_inner = boxLayout(inner, QBoxLayout::TopToBottom, 14, {18, 16, 18, 16});
        m_inner->addWidget(body, 1);
        m_base = boxLayout(this, QBoxLayout::TopToBottom, 0);
        auto *row = new QHBoxLayout;
        row->setSpacing(0);
        m_base->addLayout(row, 1);
        for (auto [r, w] : {std::pair{&m_sideScroll, side}, std::pair{&m_mainScroll, inner}}) {
            row->addWidget(*r = new QScrollArea);
            (*r)->setWidget(w);
            (*r)->setWidgetResizable(true);
            (*r)->setFrameShape(QFrame::NoFrame);
            (*r)->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
            (*r)->setFocusPolicy(Qt::NoFocus);
            (*r)->viewport()->setAutoFillBackground(false);
            w->setAutoFillBackground(false);
        }
        m_sideScroll->setFixedWidth(sideWidth);
    }
    void setCentered(bool on) { m_side->setStretch(0, on ? 1 : 0); }
    void scrollTop() { m_mainScroll->verticalScrollBar()->setValue(0); m_sideScroll->verticalScrollBar()->setValue(0); }
    bool isNarrow() const { return m_narrow == 1; }
    void setNarrow(bool narrow)
    {
        if (m_narrow == int(narrow)) return;
        m_narrow = narrow;
        auto *focused = window()->focusWidget();
        const bool mine = focused && isAncestorOf(focused);
        if (narrow) {
            m_inner->insertWidget(0, top);
            if (m_stickyFooter) m_base->addWidget(bottom);
            else m_inner->addWidget(bottom);
        } else {
            m_side->insertWidget(1, top);
            m_side->addWidget(bottom);
        }
        bottomLayout->setContentsMargins(narrow && m_stickyFooter ? QMargins(18, 12, 18, 12) : QMargins());
        bottomLayout->setDirection(narrow && m_stickyFooter ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
        top->show();
        bottom->show();
        m_sideScroll->setVisible(!narrow);
        if (onResizeMode) onResizeMode(narrow);
        if (mine) focused->setFocus(); // lost it when reparented
        update();
    }
protected:
    void paintEvent(QPaintEvent *) override
    {
        const auto &k = colors();
        QPainter p(this);
        p.fillRect(rect(), k.bg);
        if (!isNarrow()) {
            p.fillRect(0, 0, m_sideScroll->width(), height(), k.side);
            p.fillRect(m_sideScroll->width() - 1, 0, 1, height(), k.border);
        } else if (m_stickyFooter) {
            p.fillRect(bottom->geometry(), k.side);
            p.fillRect(0, bottom->y(), width(), 1, k.border);
        }
    }
private:
    QBoxLayout *m_side, *m_inner, *m_base;
    QScrollArea *m_sideScroll, *m_mainScroll;
    bool m_stickyFooter;
    int m_narrow = -1;
};

static QString systemLabel(const QString &s) { return s.isEmpty() ? QString() : s == "windows" ? QStringLiteral("Windows") : QStringLiteral("Linux"); }
static QString localSystem() { const auto s = QSysInfo::prettyProductName(); return s.left(s.indexOf(" Version ")); } // "Windows 11 Version 25H2"
static QString quote(const QString &n) { return Window::tr("«%1»").arg(n); }
static QString monitorCountText(qsizetype n) { return n == 1 ? Window::tr("1 monitor") : Window::tr("%1 monitores").arg(n); }
static QString modeName(Mode m) { return m == Mode::Extend ? Window::tr("Extender") : m == Mode::Mirror ? Window::tr("Replicar") : Window::tr("Replicar y extender"); }
// On a button, "&" marks the mnemonic
static QString escapeMnemonic(QString s) { return s.replace('&', "&&"); }

Window::Card Window::makeCard(const QString &label, const QString &name, const QString &detail)
{
    Card c;
    c.box = new CardBox;
    auto *v = boxLayout(c.box, QBoxLayout::TopToBottom, 4, {12, 11, 12, 11});
    v->addWidget(c.label = new Label(label, 13, true, &Colors::muted));
    v->addWidget(c.name = new Label(name, 15, true));
    v->addWidget(c.detail = new Label(detail, 13, false, &Colors::muted));
    v->addStretch();
    return c;
}

static QWidget *buildStatusRow(Window::StatusRow &q, Button *b)
{
    auto *row = boxLayout(q.box = new QWidget, QBoxLayout::LeftToRight, 12);
    auto *t = new QVBoxLayout;
    t->setSpacing(5);
    t->addWidget(q.text = new Label({}, 14, false));
    t->addWidget(q.bar = new QProgressBar);
    t->addWidget(q.detail = new Label({}, 13, false, &Colors::muted));
    q.bar->setObjectName("files");
    q.bar->setTextVisible(false);
    q.bar->setFixedHeight(8);
    q.bar->setRange(0, 1000);
    row->addLayout(t, 1);
    row->addWidget(q.button = b, 0, Qt::AlignVCenter);
    return q.box;
}

Window::Window(Identity *self, Network *net, const Session::Parts &parts, Updater *updater) : m_self(self), m_net(net), m_parts(parts), m_updater(updater)
{
    setWindowTitle("Pontella");
    m_pages = new QStackedWidget;
    boxLayout(this, QBoxLayout::TopToBottom, 0)->addWidget(m_pages);
    buildHome();
    buildSetup();
    buildMessage();
    buildConnected();
    for (auto *h : m_sheets) { m_pages->addWidget(h); h->setNarrow(false); }
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this, [this](Qt::ColorScheme s) { applyTheme(s != Qt::ColorScheme::Light); });
    applyTheme(QGuiApplication::styleHints()->colorScheme() != Qt::ColorScheme::Light);
#else
    applyTheme(true);
#endif

    connect(self, &Identity::changed, this, &Window::rebuildLists);
    connect(net, &Network::discoveredChanged, this, &Window::rebuildLists);
    connect(net, &Network::code, this, &Window::promptCode);
    connect(net, &Network::requested, this, &Window::promptRequest);
    connect(net, &Network::opened, this, &Window::onOpened);
    connect(net, &Network::paired, this, [this](const QString &n) { showHome(tr("Ya puedes conectar con «%1» desde Mis equipos.").arg(n)); });
    connect(net, &Network::closed, this, &Window::onClosed);
    m_retryTimer.setSingleShot(true);
    m_retryTimer.setInterval(700);
    connect(&m_retryTimer, &QTimer::timeout, this, [this] { m_net->connectTo(m_lastPeer, m_lastRole, m_lastMode); });
    m_progressTimer.setInterval(200);
    connect(&m_progressTimer, &QTimer::timeout, this, [this] {
        if (!m_dropClock.isValid() || m_kind != Kind::Dropped || m_pages->currentIndex() != Message) { m_progressTimer.stop(); return; }
        m_retryBar->setValue(int(qMin<qint64>(m_dropClock.elapsed(), RetryMs)));
    });
    // If a monitor is plugged or unplugged while choosing, update the diagram
    const auto screens = [this] { if (m_pages->currentIndex() == Setup) refreshDesk(); };
    connect(qGuiApp, &QGuiApplication::screenAdded, this, screens, Qt::QueuedConnection);
    connect(qGuiApp, &QGuiApplication::screenRemoved, this, screens, Qt::QueuedConnection);
    rebuildLists();
    setMinimumSize(480, 480);
    resize(QSize(960, 600).boundedTo(screen()->availableSize() - QSize(40, 80))); // fit on small screens too
}

void Window::applyTheme(bool dark)
{
    setColors(dark);
    setStyleSheet(stylesheet());
    for (auto *w : findChildren<QWidget *>()) w->update();
}

void Window::resizeEvent(QResizeEvent *e)
{
    QWidget::resizeEvent(e);
    for (auto *h : m_sheets) h->setNarrow(width() < 600);
    updateTabOrder();
}

// --- the pages
void Window::buildHome()
{
    auto *h = new Sheet(226, false);
    m_sheets << h;
    // This computer
    auto *selfCard = new CardBox;
    auto *vy = boxLayout(selfCard, QBoxLayout::TopToBottom, 4, {12, 11, 12, 11});
    vy->addWidget(new Label(tr("Este equipo"), 13, true, &Colors::muted));
    vy->addWidget(new Label(m_self->name(), 15, true), 1);
    auto *badge = new Badge(localSystem(), &Colors::accentText, &Colors::accentSoft, false, &Colors::accentBorder);
    vy->addWidget(badge);
    h->topLayout->addWidget(selfCard);
    // Camera
    auto *vc = boxLayout(m_camBox = new QWidget, QBoxLayout::TopToBottom, 6);
    vc->addWidget(new Label(tr("Cámara que prestas"), 13, true, &Colors::muted));
    vc->addWidget(m_camCombo = new ComboBox, 1);
    m_camCombo->setAccessibleName(tr("Cámara que prestas"));
    if (m_net->canDo(Role::Lend) && m_parts.camera) for (const auto &u : Camera::list()) m_camCombo->addItem(u.name, u.id);
    m_camCombo->setCurrentIndex(m_camCombo->count() ? qMax(0, m_camCombo->findData(m_self->camera())) : -1);
    m_camBox->setVisible(m_camCombo->count() > 1);
    connect(m_camCombo, &QComboBox::activated, this, [this] { m_self->selectCamera(m_camCombo->currentData().toString()); });
    h->topLayout->addWidget(m_camBox);
    // Lists
    auto *vb = boxLayout(m_banner = new CardBox, QBoxLayout::LeftToRight, 10, {12, 10, 12, 10});
    vb->addWidget(m_bannerText = new Label({}, 13, false));
    m_banner->hide();
    h->bodyLayout->addWidget(m_banner);
    // New version
    if (m_updater && m_updater->available()) {
        auto *t = new CardBox(&Colors::accentSoft, &Colors::accentBorder);
        boxLayout(t, QBoxLayout::TopToBottom, 0, {12, 12, 12, 12})->addWidget(buildStatusRow(m_updateRow, new Button({}, Button::Primary)));
        h->bodyLayout->addWidget(t);
        m_autoCheck = new Option<QCheckBox>(tr("Buscar versiones nuevas"));
        m_autoCheck->setChecked(m_self->checkUpdates());
        connect(m_autoCheck, &QCheckBox::toggled, this, [this](bool on) { m_self->setCheckUpdates(on); m_updater->setEnabled(on); });
        h->bottomLayout->addWidget(m_autoCheck);
        connect(m_updateRow.button, &QPushButton::clicked, this, [this] { if (m_updater->state() == Updater::State::Downloading) m_updater->cancel(); else if (!m_net->link()) m_updater->install(); });
        connect(m_updater, &Updater::changed, this, &Window::refreshUpdate);
        connect(m_net, &Network::opened, m_updater, &Updater::cancel); // never during a session
        refreshUpdate();
    }
    const auto addSection = [h](QWidget *&box, const QString &t, QLabel *&count, QVBoxLayout *&list) {
        auto *v = boxLayout(box = new QWidget, QBoxLayout::TopToBottom, 8);
        auto *f = new QHBoxLayout;
        f->addWidget(new Label(t, 14, true), 1);
        f->addWidget(count = new Label({}, 13, false, &Colors::muted));
        v->addLayout(f);
        v->addLayout(list = new QVBoxLayout);
        list->setSpacing(8);
        h->bodyLayout->addWidget(box);
    };
    addSection(m_pairedBox, tr("Mis equipos"), m_pairedCount, m_pairedList);
    addSection(m_nearbyBox, tr("En esta red"), m_nearbyCount, m_nearbyList);
    // None yet
    auto *ve = boxLayout(m_empty = new QWidget, QBoxLayout::TopToBottom, 12, {10, 10, 10, 10});
    ve->addStretch();
    ve->addWidget(new Icon(Icon::Empty, {84, 44}), 0, Qt::AlignCenter);
    for (auto *l : {new Label(tr("Aún no hay equipos en tu lista"), 18, true), new Label(tr("Abre Pontella en el otro equipo, en esta misma red, y aparecerá aquí para emparejarlos una vez. Si no aparece, escribe su dirección IP."), 14, false, &Colors::muted)}) { l->setAlignment(Qt::AlignCenter); ve->addWidget(l); }
    ve->addStretch();
    h->bodyLayout->addWidget(m_empty, 1);
    h->bodyLayout->addStretch();
    // Manual address
    auto *sep = new CardBox(&Colors::border, &Colors::border);
    sep->setFixedHeight(1);
    h->bottomLayout->addWidget(sep);
    h->bottomLayout->addWidget(new Label(tr("Emparejar por IP"), 13, true, &Colors::muted));
    auto *vi = new QBoxLayout(QBoxLayout::TopToBottom);
    vi->setSpacing(7);
    vi->addWidget(m_addrEdit = new QLineEdit, 1);
    QFont mono(m_addrEdit->font());
    mono.setFamilies({"Cascadia Mono", "Consolas", "Ubuntu Mono", "Noto Sans Mono", "monospace"});
    m_addrEdit->setFont(makeFont(mono, 13, false));
    m_addrEdit->setPlaceholderText("192.168.1.20");
    m_addrEdit->setAccessibleName(tr("Dirección IP del otro equipo"));
    m_addrEdit->setFixedHeight(36);
    vi->addWidget(m_pairBtn = new Button(tr("Emparejar")));
    m_pairBtn->setAccessibleName(tr("Emparejar con esa dirección IP"));
    h->bottomLayout->addLayout(vi);
    connect(m_pairBtn, &QPushButton::clicked, this, &Window::pairManual);
    connect(m_addrEdit, &QLineEdit::returnPressed, this, &Window::pairManual);
    h->onResizeMode = [=](bool narrow) {
        for (auto *l : {vy, vc, vi}) l->setDirection(narrow ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
        for (auto *l : {vy, vc}) l->setSpacing(narrow ? 12 : l == vy ? 4 : 6);
        vy->setAlignment(badge, narrow ? Qt::AlignVCenter : Qt::AlignLeft);
        h->topLayout->setSpacing(narrow ? 10 : 14);
    };
}

void Window::buildSetup()
{
    auto *h = new Sheet(274, true);
    m_sheets << h;
    h->topLayout->setSpacing(11);
    auto *f = new QHBoxLayout;
    auto *back = new Button(tr("← Volver"), Button::Flat);
    back->setAccessibleName(tr("Volver"));
    f->addWidget(back);
    f->addStretch();
    f->addWidget(m_lastUsed = new Badge(tr("Última usada"), &Colors::accentText, &Colors::accentSoft, false, &Colors::accentBorder));
    h->topLayout->addLayout(f);
    auto *v = new QVBoxLayout;
    v->setSpacing(1);
    v->addWidget(new Label(tr("Conectar con"), 13, false, &Colors::muted));
    v->addWidget(m_setupPeer = new Label({}, 16, true));
    h->topLayout->addLayout(v);
    // Each group in its own container so radios in one don't uncheck the other
    const auto addGroup = [h](const QString &t, QBoxLayout::Direction d) {
        auto *v = new QVBoxLayout;
        v->setSpacing(6);
        v->addWidget(new Label(t, 13, true, &Colors::muted));
        auto *w = new QWidget;
        w->setAccessibleName(t);
        auto *l = boxLayout(w, d, 6);
        v->addWidget(w);
        h->topLayout->addLayout(v);
        return l;
    };
    auto *gd = addGroup(tr("Dirección"), QBoxLayout::LeftToRight);
    gd->addWidget(m_dirRadio[0] = new Option<QRadioButton>(tr("Usar sus monitores"), false), 1);
    gd->addWidget(m_dirRadio[1] = new Option<QRadioButton>(tr("Prestarle los míos"), false), 1);
    auto *gm = addGroup(tr("Modo de pantalla"), QBoxLayout::TopToBottom);
    for (int i = 0; i < 3; ++i) gm->addWidget(m_modeRadio[i] = new Option<QRadioButton>(modeName(Mode(i))), 1);
    h->bottomLayout->addWidget(m_connectBtn = new Button(tr("Conectar ahora"), Button::Primary, true));

    h->bodyLayout->setSpacing(10);
    f = new QHBoxLayout;
    f->addWidget(new Label(tr("Así quedará tu mesa"), 14, true), 1);
    f->addWidget(new Label(tr("Vista previa"), 13, true, &Colors::accentText));
    h->bodyLayout->addLayout(f);
    auto *stage = new CardBox;
    v = new QVBoxLayout(stage);
    v->setContentsMargins(14, 14, 14, 14);
    v->setSpacing(12);
    v->addWidget(m_desk = new Desk);
    auto *note = new CardBox(&Colors::bg, &Colors::border, &Colors::accent);
    boxLayout(note, QBoxLayout::TopToBottom, 0, {13, 10, 12, 10})->addWidget(m_explain = new Label({}, 13, false, &Colors::muted));
    v->addWidget(note);
    v->addStretch();
    h->bodyLayout->addWidget(stage, 1);

    h->onResizeMode = [gm](bool narrow) { gm->setDirection(narrow ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom); };
    connect(back, &QPushButton::clicked, this, [this] { showHome(); });
    for (auto *r : {m_dirRadio[0], m_dirRadio[1], m_modeRadio[0], m_modeRadio[1], m_modeRadio[2]}) connect(r, &QRadioButton::toggled, this, [this](bool on) { if (on) refreshDesk(); });
    connect(m_connectBtn, &QPushButton::clicked, this, [this] {
        const auto *q = m_self->peer(m_selected);
        if (!q) { showHome(); return; }
        auto e = *q;
        const auto role = chosenRole();
        e.mode = chosenMode();
        e.role = toText(role);
        m_self->save(e);
        dialPeer(e.fingerprint, role, e.mode);
    });
}

void Window::buildMessage()
{
    auto *h = new Sheet(226, false);
    m_sheets << h;
    h->topLayout->setSpacing(12);
    m_statusCard = makeCard(tr("Estado"), {}, {});
    static_cast<CardBox *>(m_statusCard.box)->set(&Colors::warnSoft, &Colors::warnBorder);
    static_cast<Label *>(m_statusCard.label)->setColor(&Colors::warnText);
    m_selfCard = makeCard(tr("Este equipo"), m_self->name(), localSystem());
    m_peerCard = makeCard({}, {}, {});
    m_selfBottomCard = makeCard(tr("Este equipo"), m_self->name(), localSystem());
    h->topLayout->addWidget(m_statusCard.box, 1);
    h->topLayout->addWidget(m_selfCard.box, 1);
    h->topLayout->addWidget(m_arrowIcon = new Icon(Icon::Arrow, {20, 20}), 0, Qt::AlignCenter);
    h->topLayout->addWidget(m_peerCard.box, 1);
    h->bottomLayout->addWidget(m_selfBottomCard.box);
    // Just the other computer, large
    auto *vq = boxLayout(m_whoBox = new QWidget, QBoxLayout::TopToBottom, 14);
    vq->addWidget(new Icon(Icon::Computer, {60, 60}), 0, Qt::AlignCenter);
    vq->addWidget(m_whoName = new Label({}, 16, true), 1);
    vq->addWidget(m_whoSystem = new Label({}, 13, false, &Colors::muted));
    vq->addWidget(m_pairedBadge = new Badge(tr("Emparejado"), &Colors::onlineText, &Colors::onlineSoft, true), 0, Qt::AlignCenter);
    h->topLayout->addWidget(m_whoBox, 1);

    h->bodyLayout->addStretch();
    h->bodyLayout->addWidget(m_kicker = new Label(tr("Petición entrante"), 13, true, &Colors::accentText));
    auto *f = new QHBoxLayout;
    f->setSpacing(10);
    f->addWidget(m_warnIcon = new Icon(Icon::Warning, {26, 26}, &Colors::warn), 0, Qt::AlignTop);
    f->addWidget(m_msgTitle = new Label({}, 18, true), 1);
    h->bodyLayout->addLayout(f);
    auto *vc = boxLayout(m_codeBox = new CardBox(&Colors::card, &Colors::accent, nullptr, false, 2), QBoxLayout::TopToBottom, 0, {14, 18, 14, 18});
    vc->addWidget(m_codeLabel = new QLabel);
    m_codeLabel->setObjectName("code");
    m_codeLabel->setTextFormat(Qt::PlainText);
    m_codeLabel->setAlignment(Qt::AlignCenter);
    QFont mono(m_codeLabel->font());
    mono.setFamilies({"Cascadia Mono", "Consolas", "Ubuntu Mono", "Noto Sans Mono", "monospace"});
    mono.setLetterSpacing(QFont::AbsoluteSpacing, 6);
    m_codeLabel->setFont(makeFont(mono, 40, true));
    m_codeLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    h->bodyLayout->addWidget(m_codeBox);
    h->bodyLayout->addWidget(m_msgText = new Label({}, 14, false, &Colors::muted));
    h->bodyLayout->addWidget(m_retryBar = new QProgressBar);
    m_retryBar->setRange(0, RetryMs);
    m_retryBar->setTextVisible(false);
    m_retryBar->setFixedHeight(10);
    m_retryBar->setAccessibleName(tr("Tiempo que lleva intentando volver a conectar"));
    h->bodyLayout->addWidget(m_hintLabel = new Label(tr("Comprueba que sigue encendido, sin suspender y en la misma red."), 13, false, &Colors::muted));
    h->bodyLayout->addWidget(m_rememberCheck = new Option<QCheckBox>(QString()));
    f = new QHBoxLayout;
    f->setSpacing(10);
    f->addStretch();
    f->addWidget(m_noBtn = new Button({}));
    f->addWidget(m_yesBtn = new Button({}, Button::Primary));
    h->bodyLayout->addLayout(f);
    h->bodyLayout->addStretch();
    m_acceptDelay.setSingleShot(true);
    m_acceptDelay.setInterval(800);
    connect(&m_acceptDelay, &QTimer::timeout, this, [this] { m_yesBtn->setEnabled(true); });
    connect(m_yesBtn, &QPushButton::clicked, this, [this] { if (const auto f = m_onYes) f(); });
    connect(m_noBtn, &QPushButton::clicked, this, [this] { m_dropClock.invalidate(); m_retryTimer.stop(); if (m_net->link()) m_net->closeLink(); else showHome(); });
    h->onResizeMode = [=, this](bool narrow) {
        for (auto *l : {h->topLayout, vq}) l->setDirection(narrow ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
        m_arrowIcon->setHorizontal(narrow);
        for (auto *l : {m_whoName, m_whoSystem}) l->setAlignment(narrow ? Qt::AlignLeft | Qt::AlignVCenter : Qt::AlignCenter);
        h->bottom->setVisible(!narrow && m_kind == Kind::Dropped); // redundant in single-column layout: it's this same computer
    };
}

void Window::buildConnected()
{
    auto *h = new Sheet(238, true);
    m_sheets << h;
    auto *v = boxLayout(m_inUseBox = new CardBox(&Colors::danger, &Colors::danger), QBoxLayout::TopToBottom, 8, {12, 12, 12, 12});
    v->addWidget(new Label(tr("En uso ahora"), 13, true, &Colors::white));
    const auto addUsage = [v](QWidget *&box, Icon::Kind k, QLabel *&t) {
        auto *f = boxLayout(box = new QWidget, QBoxLayout::LeftToRight, 8);
        f->addWidget(new Icon(k, {16, 16}, &Colors::white), 0, Qt::AlignTop);
        f->addWidget(t = new Label({}, 13, true, &Colors::white), 1);
        v->addWidget(box);
    };
    addUsage(m_camRow, Icon::Camera, m_camText);
    v->addWidget(m_camWhich = new Label({}, 13, false, &Colors::white));
    addUsage(m_micRow, Icon::Mic, m_micText);
    h->topLayout->addWidget(m_inUseBox);
    v = boxLayout(m_controlBox = new CardBox, QBoxLayout::TopToBottom, 8, {12, 12, 12, 12});
    v->addWidget(m_controlTitle = new Label({}, 13, true, &Colors::muted));
    v->addWidget(m_mouseCheck = new Option<QCheckBox>(tr("Ratón")));
    v->addWidget(m_keyboardCheck = new Option<QCheckBox>(tr("Teclado")));
    v->addWidget(m_controlNote = new Label({}, 13, false, &Colors::muted));
    v->addWidget(m_clipCheck = new Option<QCheckBox>(tr("Portapapeles")));
    v->addWidget(m_clipNote = new Label({}, 13, false, &Colors::muted));
    h->topLayout->addWidget(m_controlBox);
    h->bottomLayout->addWidget(m_switchBtn = new Button({}, Button::Primary, true), 1);
    h->bottomLayout->addWidget(m_disconnectBtn = new Button(tr("Desconectar"), Button::Danger, true), 1);

    auto *f = new QHBoxLayout;
    auto *vn = new QVBoxLayout;
    vn->setSpacing(0);
    vn->addWidget(new Label(tr("Conectado con"), 13, false, &Colors::muted));
    vn->addWidget(m_connectedPeer = new Label({}, 18, true));
    f->addLayout(vn, 1);
    f->addWidget(m_stateLabel = new Badge({}, &Colors::onlineText, &Colors::onlineSoft, true));
    h->bodyLayout->addLayout(f);
    v = boxLayout(m_filesBox = new CardBox(&Colors::card, &Colors::accentBorder), QBoxLayout::TopToBottom, 12, {12, 12, 12, 12});
    const auto addRow = [v](StatusRow &q, Button *b) { v->addWidget(buildStatusRow(q, b)); };
    addRow(m_recvRow, new Button(tr("Cancelar")));
    addRow(m_sendingRow, new Button(tr("Cancelar")));
    addRow(m_pendingRow, new Button(tr("Enviar"), Button::Primary));
    addRow(m_noticeRow, new Button(tr("Ponerlo para pegar")));
    m_pendingRow.bar->hide();
    m_noticeRow.bar->hide();
    h->bodyLayout->addWidget(m_filesBox);
    const auto bindFileAction = [this](const StatusRow &q, void (FileTransfer::*fn)()) { connect(q.button, &QPushButton::clicked, this, [this, fn] { if (m_session && m_session->fileTransfer()) (m_session->fileTransfer()->*fn)(); }); };
    bindFileAction(m_recvRow, &FileTransfer::cancelReceive);
    bindFileAction(m_sendingRow, &FileTransfer::cancelSend);
    bindFileAction(m_pendingRow, &FileTransfer::sendPending);
    bindFileAction(m_noticeRow, &FileTransfer::pasteAside);
    connect(m_clipCheck, &QCheckBox::clicked, this, [this](bool on) { if (m_session) m_session->setShareClipboard(on); });
    f = new QHBoxLayout;
    f->setSpacing(10);
    m_modeCard = makeCard(tr("Modo y dirección"), {}, {});
    static_cast<Label *>(m_modeCard.detail)->setColor(&Colors::accentText);
    m_displaysCard = makeCard(tr("Pantallas activas"), {}, {});
    f->addWidget(m_modeCard.box, 1);
    f->addWidget(m_displaysCard.box, 1);
    h->bodyLayout->addLayout(f);
    v = boxLayout(m_layoutBox = new CardBox, QBoxLayout::TopToBottom, 8, {12, 12, 12, 12});
    v->addWidget(new Label(tr("Qué se ve en cada monitor"), 13, true, &Colors::muted));
    v->addWidget(m_activeDesk = new Desk);
    v->addWidget(m_summaryLabel = new Label({}, 13, false, &Colors::muted));
    h->bodyLayout->addWidget(m_layoutBox);
    h->bodyLayout->addStretch();
    v = boxLayout(m_shortcutBox = new CardBox(&Colors::card, &Colors::borderStrong), QBoxLayout::TopToBottom, 8, {14, 12, 14, 12});
    auto *ft = boxLayout(m_keysBox = new QWidget, QBoxLayout::LeftToRight, 8);
    ft->addWidget(new Keycap(tr("Ctrl izquierdo")));
    ft->addWidget(new Label("+", 13, true, &Colors::accentText));
    ft->addWidget(new Keycap(tr("Ctrl derecho")));
    ft->addStretch();
    v->addWidget(m_keysBox);
    v->addWidget(m_switchHint = new Label({}, 14, true));
    v->addWidget(m_controlLabel = new Label({}, 13, false, &Colors::muted));
    h->bodyLayout->addWidget(m_shortcutBox);
    for (auto *q : {m_mouseCheck, m_keyboardCheck}) connect(q, &QCheckBox::clicked, this, [this] { if (m_session) m_session->allowInput(m_mouseCheck->isChecked(), m_keyboardCheck->isChecked()); });
    connect(m_switchBtn, &QPushButton::clicked, this, [this] { if (m_session) m_session->switchControl(true); });
    connect(m_disconnectBtn, &QPushButton::clicked, this, [this] { if (m_net->link()) m_net->closeLink(); else showHome(); });
}

// --- home
void Window::updateTabOrder()
{
    // Visual order: in two-pane mode, left pane first; in one column, manual address goes last
    QList<QWidget *> l{m_camCombo}, b;
    for (auto *v : {m_pairedList, m_nearbyList}) for (int i = 0; i < v->count(); ++i) if (auto *w = v->itemAt(i)->widget()) for (auto *q : w->findChildren<QPushButton *>()) b << q;
    if (m_autoCheck) b.prepend(m_updateRow.button);
    QList<QWidget *> bottom{m_addrEdit, m_pairBtn};
    if (m_autoCheck) bottom.prepend(m_autoCheck);
    if (m_sheets[Home]->isNarrow()) l << b << bottom;
    else l << bottom << b;
    for (int i = 1; i < l.size(); ++i) setTabOrder(l[i - 1], l[i]);
}

void Window::refreshUpdate()
{
    using S = Updater::State;
    using E = Updater::Error;
    const auto s = m_updater->state();
    const auto e = m_updater->error();
    m_updateRow.box->parentWidget()->setVisible(s != S::Idle);
    if (s == S::Idle) return;
    m_updateRow.text->setText(s == S::Available ? tr("Hay una versión nueva: Pontella %1").arg(m_updater->version()) : s == S::Downloading ? tr("Descargando Pontella %1…").arg(m_updater->version()) : tr("Instalando Pontella %1…").arg(m_updater->version()));
    m_updateRow.bar->setVisible(s == S::Downloading);
    m_updateRow.bar->setValue(int(m_updater->received() * 1000 / qMax<qint64>(1, m_updater->totalBytes())));
    m_updateRow.detail->setText(s == S::Downloading ? tr("Puedes seguir usando Pontella.") : s == S::Installing ? tr("El sistema te pedirá permiso. Al terminar, Pontella se abrirá sola.")
        : e == E::Network ? tr("No se ha podido descargar. Comprueba la conexión a internet.") : e == E::Signature ? tr("Lo descargado no es de Pontella o está dañado: no se ha instalado.") : e == E::Install ? tr("No se ha instalado. Vuelve a intentarlo y acepta cuando el sistema pida permiso.")
        : tr("Pontella se cerrará un momento. Actualiza también el otro equipo."));
    static_cast<Label *>(m_updateRow.detail)->setColor(s == S::Available && e != E::None ? &Colors::warnText : &Colors::muted);
    m_updateRow.button->setText(s == S::Downloading ? tr("Cancelar") : e != E::None ? tr("Reintentar") : tr("Actualizar"));
    m_updateRow.button->setVisible(s != S::Installing);
    // While installing, neither call nor accept anyone
    m_net->setBusy(s == S::Installing);
    for (auto *w : std::initializer_list<QWidget *>{m_pairedBox, m_nearbyBox, m_addrEdit, m_pairBtn}) w->setEnabled(s != S::Installing);
}

void Window::rebuildLists()
{
    // The list updates live while used: keep keyboard focus on the same item
    auto *prev = m_pages->currentIndex() == Home ? focusWidget() : nullptr;
    const QString focusKey = prev ? prev->property("key").toString() : QString();
    clearLayout(m_pairedList);
    clearLayout(m_nearbyList);
    const auto addCard = [](QVBoxLayout *list, CardBox *t, const QString &name, const QString &detail, QWidget *status, QWidget *below = nullptr) {
        auto *wrap = boxLayout(t, QBoxLayout::TopToBottom, 4, {14, 11, 12, 11});
        auto *f = new QHBoxLayout;
        f->setSpacing(6);
        wrap->addLayout(f);
        if (below) wrap->addWidget(below);
        auto *v = new QVBoxLayout;
        v->setSpacing(3);
        v->addWidget(new Label(name, 15, true));
        auto *d = new QHBoxLayout;
        d->setSpacing(8);
        d->addWidget(new Label(detail, 13, false, &Colors::muted));
        if (status) d->addWidget(status);
        d->addStretch();
        v->addLayout(d);
        f->addLayout(v, 1);
        list->addWidget(t);
        return f;
    };
    const auto addBtn = [&focusKey](QBoxLayout *f, Button *b, const QString &key, const QString &accName) {
        b->setProperty("key", key);
        b->setAccessibleName(accName);
        f->addWidget(b);
        if (key == focusKey) QTimer::singleShot(0, b, [b] { b->setFocus(); });
    };
    const bool canConnect = m_net->canDo(Role::Use) || m_net->canDo(Role::Lend);
    for (const auto &e : m_self->peers()) {
        const bool online = m_net->findDiscovered(e.fingerprint);
        const QString id = QString::fromLatin1(e.fingerprint.toHex());
        QWidget *perm = nullptr;
        if (const bool lends = e.autoAccept[int(Role::Lend)], uses = e.autoAccept[int(Role::Use)]; lends || uses) {
            perm = new QWidget;
            auto *l = boxLayout(perm, QBoxLayout::LeftToRight, 4);
            l->addWidget(new Label(lends && uses ? tr("Entra sin preguntar") : uses ? tr("Controla este equipo sin preguntar") : tr("Usa tus monitores sin preguntar"), 13, false, &Colors::warnText), 1);
            auto *b = new Button(tr("Volver a preguntar"), Button::Flat);
            connect(b, &QPushButton::clicked, this, [this, h = e.fingerprint] { if (const auto *q = m_self->peer(h)) { auto c = *q; c.autoAccept = {}; m_self->save(c); } });
            addBtn(l, b, "ask" + id, tr("Volver a preguntar cuando llame «%1»").arg(e.name));
        }
        auto *f = addCard(m_pairedList, new CardBox(online ? &Colors::card : &Colors::side, &Colors::border, online ? &Colors::online : &Colors::offline), e.name, systemLabel(e.system),
            new Badge(online ? tr("En la red") : tr("No se ve ahora"), online ? &Colors::onlineText : &Colors::muted, online ? &Colors::onlineSoft : &Colors::offlineSoft, true), perm);
        auto *o = new Button(tr("Olvidar"), Button::Flat);
        connect(o, &QPushButton::clicked, this, [this, e] {
            m_dialingName = e.name;
            showMessage(Kind::Forget, tr("¿Olvidar «%1»?").arg(e.name), tr("Para volver a conectarlos habrá que emparejarlos otra vez."), tr("Olvidar"), tr("Cancelar"), e.system);
            m_onYes = [this, h = e.fingerprint] { m_self->forget(h); showHome(); };
        });
        addBtn(f, o, "forget" + id, tr("Olvidar «%1»").arg(e.name));
        if (!canConnect) continue;
        // Even if not seen, we can try: it might be on and just not broadcasting
        auto *b = new Button(tr("Conectar"), online ? Button::Primary : Button::Normal);
        connect(b, &QPushButton::clicked, this, [this, h = e.fingerprint] { openSetup(h); });
        addBtn(f, b, "connect" + id, tr("Conectar con «%1»").arg(e.name));
    }
    if (!canConnect) m_pairedList->addWidget(new Label(tr("Este equipo todavía no puede prestar sus monitores ni usar los de otro."), 13, false, &Colors::muted));
    const auto paired = m_self->peers().size();
    int nearby = 0;
    for (const auto &v : m_net->discovered()) {
        bool known = false;
        for (const auto &e : m_self->peers()) known = known || Network::idOf(e.fingerprint) == v.id;
        if (known) continue;
        ++nearby;
        auto *f = addCard(m_nearbyList, new CardBox(&Colors::side, &Colors::borderStrong, nullptr, true), v.name, systemLabel(v.system) + " · " + v.address, nullptr);
        auto *b = new Button(tr("Emparejar"));
        connect(b, &QPushButton::clicked, this, [this, v] {
            if (m_net->link()) return;
            m_dialingName = v.name;
            m_forSession = false;
            showWaiting(tr("Llamando a «%1»…").arg(v.name), tr("En el otro equipo tiene que estar abierto Pontella."), v.system);
            m_net->pair(v.address, v.port);
        });
        addBtn(f, b, "pair" + v.id, tr("Emparejar con «%1»").arg(v.name));
    }
    if (!nearby) m_nearbyList->addWidget(new Label(tr("Buscando… Pontella tiene que estar abierto en el otro equipo."), 13, false, &Colors::muted));
    m_pairedCount->setText(paired == 1 ? tr("1 emparejado") : tr("%1 emparejados").arg(paired));
    m_nearbyCount->setText(!nearby ? QString() : nearby == 1 ? tr("1 equipo nuevo") : tr("%1 equipos nuevos").arg(nearby));
    m_pairedBox->setVisible(paired);
    m_nearbyBox->setVisible(paired || nearby);
    m_empty->setVisible(!paired && !nearby);
    updateTabOrder();
}

void Window::pairManual()
{
    if (m_net->link()) return;
    // Address, with port appended if non-default
    const auto parts = m_addrEdit->text().trimmed().split(':');
    const QHostAddress addr(parts[0]);
    bool ok = true;
    const auto port = parts.size() > 1 ? parts[1].toUShort(&ok) : Network::Port;
    if (addr.protocol() != QAbstractSocket::IPv4Protocol || parts.size() > 2 || !ok || !port) { showHome(tr("Esa dirección no es válida. Tiene que ser como 192.168.1.20."), true); m_addrEdit->setFocus(); return; }
    m_dialingName = addr.toString();
    m_forSession = false;
    showWaiting(tr("Llamando a %1…").arg(m_dialingName), tr("En el otro equipo tiene que estar abierto Pontella."));
    m_net->pair(m_dialingName, port);
}

void Window::showHome(const QString &banner, bool isError)
{
    m_dialingName.clear();
    m_onYes = nullptr;
    static_cast<CardBox *>(m_banner)->set(isError ? &Colors::warnSoft : &Colors::onlineSoft, isError ? &Colors::warnBorder : &Colors::online);
    m_bannerText->setText(banner);
    m_banner->setVisible(!banner.isEmpty());
    if (m_pages->currentIndex() == Home) { if (!banner.isEmpty()) m_sheets[Home]->scrollTop(); return; }
    m_pages->setCurrentIndex(Home);
    m_sheets[Home]->scrollTop();
    // To the first list button: the only safe target that won't accept anything
    for (auto *b : m_pairedBox->findChildren<QPushButton *>()) if (b->isVisibleTo(this) && b->property("key").toString().startsWith("connect")) { b->setFocus(); return; }
    m_addrEdit->setFocus();
}

// --- messages
void Window::showMessage(Kind kind, const QString &title, const QString &text, const QString &yes, const QString &no, const QString &system, const QString &code)
{
    m_onYes = nullptr;
    m_kind = kind;
    const bool solo = kind == Kind::Request || kind == Kind::Forget, isError = kind == Kind::Dropped || kind == Kind::Failed;
    m_statusCard.box->setVisible(isError);
    m_statusCard.name->setText(kind == Kind::Dropped ? tr("Reconectando…") : tr("Sin conexión"));
    m_statusCard.detail->setText(tr("Hasta 30 segundos"));
    m_statusCard.detail->setVisible(kind == Kind::Dropped);
    m_selfCard.box->setVisible(!solo && !isError);
    m_arrowIcon->setVisible(!solo && !isError);
    m_peerCard.box->setVisible(!solo && !m_dialingName.isEmpty());
    const bool isNew = kind == Kind::Code;
    static_cast<CardBox *>(m_peerCard.box)->set(isError ? &Colors::card : &Colors::accentSoft, isError ? &Colors::border : &Colors::accentBorder);
    static_cast<Label *>(m_peerCard.label)->setColor(isError ? &Colors::muted : &Colors::accentText);
    m_peerCard.label->setText(isNew ? tr("Equipo nuevo") : tr("El otro equipo"));
    m_peerCard.name->setText(m_dialingName);
    m_peerCard.detail->setText(systemLabel(system));
    m_peerCard.detail->setVisible(!system.isEmpty());
    m_whoBox->setVisible(solo);
    m_whoName->setText(m_dialingName);
    m_whoSystem->setText(systemLabel(system));
    m_sheets[Message]->bottom->setVisible(kind == Kind::Dropped && !m_sheets[Message]->isNarrow());
    m_sheets[Message]->setCentered(!isError);

    m_kicker->setVisible(kind == Kind::Request);
    m_warnIcon->setVisible(isError);
    m_msgTitle->setText(title);
    m_msgText->setText(text);
    m_msgText->setVisible(!text.isEmpty());
    m_codeLabel->setText(code);
    m_codeLabel->setAccessibleName(tr("Código: %1").arg(code));
    m_codeBox->setVisible(!code.isEmpty());
    m_retryBar->setVisible(kind == Kind::Dropped);
    m_hintLabel->setVisible(kind == Kind::Dropped);
    m_rememberCheck->hide();
    m_yesBtn->setText(yes);
    m_yesBtn->setVisible(!yes.isEmpty());
    // Remote-initiated prompts can pop up right under the cursor: block accepting until there's time to read them
    const bool fromPeer = kind == Kind::Code || kind == Kind::Request;
    m_yesBtn->setEnabled(!fromPeer);
    if (fromPeer) m_acceptDelay.start(); else m_acceptDelay.stop();
    m_noBtn->setText(no);
    if (m_pages->currentIndex() != Message) m_sheets[Message]->scrollTop();
    m_pages->setCurrentIndex(Message);
    m_noBtn->setFocus(); // anything granting access is never accepted by a stray Enter
}

void Window::showWaiting(const QString &title, const QString &text, const QString &system) { showMessage(Kind::Calling, title, text, {}, tr("Cancelar"), system); }

QString Window::peerName() const { return m_net->link() ? m_net->link()->peer().name : QString(); }
QString Window::peerSystem() const { return m_net->link() ? m_net->link()->peer().system : QString(); }

void Window::promptCode(const QString &n)
{
    m_dialingName = peerName();
    showMessage(Kind::Code, tr("Comprueba el código en los dos equipos"), tr("¿Aparece este mismo número en la pantalla de «%1»? Acepta en los dos solo si es idéntico.").arg(m_dialingName), tr("Sí, es el mismo"), tr("No, cancelar"), peerSystem(), n.left(3) + ' ' + n.mid(3));
    m_onYes = [this] {
        m_yesBtn->setEnabled(false);
        m_yesBtn->setText(tr("Esperando al otro equipo…"));
        if (auto *e = m_net->link()) e->confirmCode();
    };
    raise();
    activateWindow();
}

void Window::promptRequest()
{
    m_dialingName = peerName();
    const bool lending = m_net->link()->role() == Role::Lend;
    const Mode mode = m_net->link()->mode();
    QString title, text;
    if (mode != Mode::Extend) {
        title = lending ? tr("«%1» quiere enseñar su pantalla en tus monitores") : tr("«%1» quiere ver y manejar este equipo");
        text = lending ? tr("Se manejará con el teclado y el ratón de este equipo, que también le presta la cámara, el sonido y el portapapeles.") : tr("Verá lo mismo que tú en esta pantalla y lo controlará con su teclado y su ratón. También se comparten su cámara, su sonido y el portapapeles.");
    } else {
        title = lending ? tr("«%1» quiere usar tus monitores") : tr("«%1» quiere prestarte sus monitores");
        text = lending ? tr("También el teclado, el ratón, la cámara, el sonido y el portapapeles de este equipo.") : tr("También su teclado y su ratón, que controlarán este equipo, y su cámara, su sonido y su portapapeles.");
    }
    showMessage(Kind::Request, title.arg(m_dialingName), text, tr("Aceptar"), tr("Rechazar"), peerSystem());
    m_rememberCheck->setChecked(false);
    m_rememberCheck->setText(lending ? tr("Dejarle usar mis monitores sin volver a preguntar") : tr("Dejarle controlar este equipo sin volver a preguntar"));
    m_rememberCheck->show();
    m_onYes = [this] {
        auto *e = m_net->link();
        if (!e) return;
        if (const auto *q = m_self->peer(e->peer().fingerprint); q && m_rememberCheck->isChecked()) { auto c = *q; c.autoAccept[int(e->role())] = true; m_self->save(c); }
        e->reply(true);
    };
    raise();
    activateWindow();
}

// --- direction and mode
Role Window::chosenRole() const { return m_dirRadio[1]->isChecked() ? Role::Lend : Role::Use; }
Mode Window::chosenMode() const { return m_modeRadio[1]->isChecked() ? Mode::Mirror : m_modeRadio[2]->isChecked() ? Mode::Mixed : Mode::Extend; }

void Window::openSetup(const QByteArray &fingerprint)
{
    const auto *q = m_self->peer(fingerprint);
    if (!q) return;
    m_selected = fingerprint;
    Role r = q->role == toText(Role::Lend) ? Role::Lend : Role::Use;
    if (!m_net->canDo(r)) r = opposite(r);
    if (!m_net->canDo(r)) return;
    m_dirRadio[0]->setVisible(m_net->canDo(Role::Use));
    m_dirRadio[1]->setVisible(m_net->canDo(Role::Lend));
    m_dirRadio[r == Role::Lend]->setChecked(true);
    m_modeRadio[int(q->mode)]->setChecked(true);
    m_setupPeer->setText(q->name);
    refreshDesk();
    m_pages->setCurrentIndex(Setup);
    m_sheets[Setup]->scrollTop();
    m_dirRadio[r == Role::Lend]->setFocus();
}

void Window::refreshDesk()
{
    const auto *q = m_self->peer(m_selected);
    if (!q) return;
    const Role role = chosenRole();
    const Mode mode = chosenMode();
    const bool lending = role == Role::Lend;
    const auto local = m_parts.monitors().size();
    const QString n = quote(q->name);
    m_lastUsed->setVisible(q->role == toText(role) && q->mode == mode);
    m_desk->showPreview(m_self->name(), q->name, role, mode, int(local));
    QString t = lending ? tr("Trabajas en %1 desde aquí, con tu teclado y tu ratón. ").arg(n) : tr("El teclado y el ratón de %1 controlan este equipo. ").arg(n);
    if (mode == Mode::Extend) t += lending ? tr("Tus monitores son pantallas nuevas de %1.").arg(n) : tr("Sus monitores son pantallas nuevas de este equipo.");
    else if (mode == Mode::Mirror) t += lending ? tr("Ves y manejas aquí la misma pantalla que ya tiene %1.").arg(n) : tr("Sus monitores enseñan lo mismo que la pantalla de este equipo.");
    else if (lending && local == 1) t += tr("Solo tienes un monitor: enseña la pantalla de %1 y no queda ninguno para ampliarla.").arg(n);
    else t += lending ? tr("Tu monitor principal enseña la pantalla de %1 y los demás la amplían.").arg(n) : tr("Su monitor principal enseña tu pantalla y los demás la amplían. Si solo tiene uno, no se amplía.");
    m_explain->setText(t);
    m_desk->setAccessibleName(tr("Dibujo de cómo quedará la mesa"));
    m_desk->setAccessibleDescription(t);
}

void Window::dialPeer(const QByteArray &fingerprint, Role role, Mode mode)
{
    const auto *q = m_self->peer(fingerprint);
    if (!q || m_net->link()) return;
    m_lastPeer = fingerprint;
    m_lastRole = role;
    m_lastMode = mode;
    m_forSession = true;
    m_dialingName = q->name;
    showWaiting(tr("Llamando a «%1»…").arg(m_dialingName), tr("Si pregunta, acepta en el otro equipo."), q->system);
    m_net->connectTo(fingerprint, role, mode);
}

// --- the session
void Window::onOpened()
{
    m_dropClock.invalidate();
    m_errorText.clear();
    m_onYes = nullptr;
    m_dialingName = peerName();
    m_session = std::make_unique<Session>(m_net, m_parts);
    connect(m_session.get(), &Session::failed, this, [this](const QString &t) { m_errorText = t; });
    connect(m_session.get(), &Session::changed, this, [this] {
        refreshConnected();
        if (std::exchange(m_wasRemote, m_session->remoteControl()) == m_session->remoteControl()) return; // camera or microphone
        if (m_session->role() == Role::Lend && !m_session->remoteControl() && !m_parts.hidden) { raise(); activateWindow(); }
    });
    m_wasRemote = false;
    if (auto *a = m_session->fileTransfer()) {
        connect(a, &FileTransfer::changed, this, &Window::refreshFiles);
        connect(a, &FileTransfer::finished, this, &Window::notifyFiles);
    }
    if (const auto q = std::exchange(m_disabled, {}); !q.peer.isEmpty() && q.peer == m_net->link()->peer().fingerprint) { m_session->allowInput(q.mouse, q.keyboard); m_session->setShareClipboard(q.clip); }
    refreshConnected();
    refreshFiles();
}

// --- copied files
static QString itemsLabel(const FileTransfer::Summary &q) { return q.count < 1 ? Window::tr("lo que has copiado") : q.count == 1 ? quote(q.name) : q.count == 2 ? Window::tr("%1 y 1 más").arg(quote(q.name)) : Window::tr("%1 y %2 más").arg(quote(q.name)).arg(q.count - 1); }
static QString formatSize(qint64 b) { return QLocale().formattedDataSize(b, b < 10 << 20 ? 1 : 0, QLocale::DataSizeTraditionalFormat); }

void Window::refreshFiles()
{
    auto *a = m_session ? m_session->fileTransfer() : nullptr;
    const auto showProgress = [](const StatusRow &q, const FileTransfer::Progress &m, const QString &text) {
        q.box->setVisible(m.active);
        if (!m.active) return;
        q.text->setText(text.arg(itemsLabel(m)));
        q.bar->setValue(m.bytes ? int(m.done * 1000. / m.bytes) : 0);
        q.bar->setAccessibleName(q.text->text());
        q.detail->setText(m.bytesPerSec ? tr("%1 de %2 · %3 por segundo").arg(formatSize(m.done), formatSize(m.bytes), formatSize(m.bytesPerSec)) : tr("%1 de %2").arg(formatSize(m.done), formatSize(m.bytes)));
    };
    const bool waiting = a && (a->waiting() || a->scanning());
    const QString notice = a ? fileStatusText() : QString();
    m_filesBox->setVisible(a && (a->receiving().active || a->sending().active || waiting || !notice.isEmpty()));
    if (!a) return;
    showProgress(m_recvRow, a->receiving(), tr("Recibiendo %1"));
    showProgress(m_sendingRow, a->sending(), tr("Enviando %1"));
    m_pendingRow.box->setVisible(waiting);
    m_pendingRow.button->setVisible(a->waiting());
    m_pendingRow.detail->setVisible(a->waiting());
    if (waiting) {
        const auto q = a->pending();
        m_pendingRow.text->setText(a->waiting() ? tr("¿Enviar %1?").arg(itemsLabel(q)) : tr("Mirando lo que has copiado…"));
        m_pendingRow.detail->setText(q.bytes > FileTransfer::AutoMax ? tr("Ocupa %1. Lo que pasa de 100 MB no se envía hasta que lo digas.").arg(formatSize(q.bytes)) : tr("Ocupa %1. No se envía hasta que lo digas.").arg(formatSize(q.bytes)));
    }
    m_noticeRow.box->setVisible(!notice.isEmpty());
    m_noticeRow.text->setText(notice);
    const int o = a->notice() == FileTransfer::Notice::Sent ? a->skipped() : 0;
    m_noticeRow.detail->setVisible(o);
    m_noticeRow.detail->setText(o == 1 ? tr("1 no se ha enviado: es un enlace, un acceso directo o no se puede leer.") : tr("%1 no se han enviado: son enlaces, accesos directos o no se pueden leer.").arg(o));
    m_noticeRow.button->setVisible(a->notice() == FileTransfer::Notice::ReadyAside);
}

QString Window::fileStatusText() const
{
    const auto *a = m_session->fileTransfer();
    const QString q = itemsLabel(a->noticeItem()), peer = quote(m_dialingName);
    switch (a->notice()) {
    case FileTransfer::Notice::None: return {};
    case FileTransfer::Notice::Sent: return tr("Enviado: %1. Ya se puede pegar en %2.").arg(q, peer);
    case FileTransfer::Notice::Ready: return tr("Ya puedes pegar %1.").arg(q);
    case FileTransfer::Notice::ReadyAside: return tr("Ha llegado %1, pero mientras tanto se ha copiado otra cosa.").arg(q);
    case FileTransfer::Notice::Canceled: return tr("Se ha cancelado el envío de %1.").arg(q);
    case FileTransfer::Notice::NoSpace: return a->remoteError() ? tr("No cabe %1 en el disco de %2.").arg(q, peer) : tr("No cabe %1 en el disco de este equipo.").arg(q);
    case FileTransfer::Notice::WriteError: return a->remoteError() ? tr("%2 no ha podido guardar %1.").arg(q, peer) : tr("No se ha podido guardar %1.").arg(q);
    case FileTransfer::Notice::ReadError: return tr("No se ha podido leer %1. Puede que haya cambiado: cópialo otra vez.").arg(q);
    case FileTransfer::Notice::Dropped: return tr("Se ha cortado el envío de %1.").arg(q);
    case FileTransfer::Notice::Disabled: return tr("%1 no comparte el portapapeles ahora mismo.").arg(peer);
    case FileTransfer::Notice::TooMany: return tr("Hay más de un millón de archivos en %1: no se puede enviar de una vez.").arg(q);
    }
    return {};
}

void Window::notifyFiles()
{
    const auto *a = m_session->fileTransfer();
    // Anything that arrived quickly isn't worth interrupting anyone
    if (m_parts.notify && a->wasSlow() && (a->notice() == FileTransfer::Notice::Ready || a->notice() == FileTransfer::Notice::ReadyAside)) m_parts.notify(a->notice() == FileTransfer::Notice::Ready ? tr("Listo para pegar") : tr("Han llegado los archivos"), fileStatusText());
}

void Window::refreshConnected()
{
    const bool lending = m_session->role() == Role::Lend, remote = m_session->remoteControl(), cam = m_session->cameraActive(), mic = m_session->micActive();
    const int n = m_session->monitorCount();
    const Mode mode = m_session->mode();
    const QString peer = quote(m_dialingName);
    m_connectedPeer->setText(m_dialingName);
    static_cast<Badge *>(m_stateLabel)->set(n ? tr("Conectado") : tr("Preparando…"), n ? &Colors::onlineText : &Colors::warnText, n ? &Colors::onlineSoft : &Colors::warnSoft);
    m_modeCard.name->setText(modeName(mode));
    m_modeCard.detail->setText(lending ? tr("Prestas tus monitores") : tr("Usas sus monitores"));
    m_displaysCard.name->setText(n ? monitorCountText(n) : tr("Preparando los monitores…"));
    const int mirrors = mode == Mode::Extend ? 0 : mode == Mode::Mirror ? n : qMin(1, n), extras = n - mirrors;
    const QString r = mirrors == 1 ? tr("1 réplica") : tr("%1 réplicas").arg(mirrors), x = extras == 1 ? tr("1 extra") : tr("%1 extras").arg(extras);
    m_displaysCard.detail->setText(!n ? QString() : mirrors && extras ? r + " + " + x : mirrors ? r : x);
    // What is shown
    QString t = lending ? tr("Este equipo presta %1.").arg(monitorCountText(n)) : tr("Este equipo usa %1 del otro.").arg(monitorCountText(n));
    if (mode == Mode::Mirror) t = lending ? tr("Aquí se ve la pantalla del otro equipo, en %1.").arg(monitorCountText(n)) : tr("La pantalla de este equipo se ve en %1 del otro.").arg(monitorCountText(n));
    if (mode == Mode::Mixed) t = (lending ? tr("Aquí se ve la pantalla del otro equipo") : tr("La pantalla de este equipo se ve en el otro")) + (n > 1 ? tr(" y se amplía con %1 más.").arg(monitorCountText(n - 1)) : QStringLiteral("."));
    m_layoutBox->setVisible(n);
    m_activeDesk->showActive(m_session->role(), mode, n);
    m_activeDesk->setAccessibleName(t);
    m_summaryLabel->setText(t);
    // What is on, and whose it is
    m_inUseBox->setVisible(cam || mic);
    m_camRow->setVisible(cam);
    m_micRow->setVisible(mic);
    m_camText->setText(lending ? tr("Cámara encendida") : tr("Cámara del otro equipo encendida"));
    m_micText->setText(lending ? tr("Micrófono abierto") : tr("Micrófono del otro equipo abierto"));
    m_camWhich->setText(m_camCombo->currentText());
    m_camWhich->setVisible(cam && lending && m_camCombo->count());
    // Who is in control and how to switch
    m_shortcutBox->setVisible(n);
    m_keysBox->setVisible(lending);
    m_switchHint->setVisible(lending);
    m_switchHint->setText(remote || Capture::supportsBothCtrl() ? tr("Pulsa a la vez Ctrl izquierdo y Ctrl derecho para cambiar de equipo.") : tr("Para volver, pulsa a la vez Ctrl izquierdo y Ctrl derecho."));
    m_controlLabel->setText(lending ? remote ? tr("Tu teclado y tu ratón están manejando %1.").arg(peer) : tr("Tu teclado y tu ratón están manejando este equipo.")
        : remote ? tr("El teclado y el ratón de %1 están manejando este equipo.").arg(peer) : tr("El teclado y el ratón de %1 están ahora en su equipo.").arg(peer));
    if (!lending && m_session->localInputActive()) m_controlLabel->setText(tr("Mandas tú: el otro equipo no puede mover nada."));
    // What control is allowed
    m_controlBox->setVisible(n);
    m_controlTitle->setText(lending ? tr("Qué se manda a %1").arg(peer) : tr("Qué puede manejar aquí %1").arg(peer));
    m_mouseCheck->setChecked(m_session->allowMouse());
    m_keyboardCheck->setChecked(m_session->allowKeyboard());
    const bool clip = m_session->fileTransfer();
    m_clipCheck->setVisible(clip);
    m_clipCheck->setChecked(m_session->shareClipboard());
    m_clipNote->setVisible(clip && !(m_session->shareClipboard() && m_session->peerSharesClipboard()));
    m_clipNote->setText(!m_session->shareClipboard() ? tr("Nada de lo que copies ahora se enviará, ni siquiera cuando vuelvas a ponerlo.") : tr("Ahora mismo %1 no comparte el portapapeles.").arg(peer));
    const bool noMouse = lending && !m_session->peerAllowsMouse(), noKey = lending && !m_session->peerAllowsKeyboard();
    m_controlNote->setText(noMouse && noKey ? tr("Ahora mismo %1 no deja que uses tu ratón ni tu teclado allí.").arg(peer) : noMouse ? tr("Ahora mismo %1 no deja que uses tu ratón allí.").arg(peer) : noKey ? tr("Ahora mismo %1 no deja que uses tu teclado allí.").arg(peer)
        : lending ? tr("Los monitores se siguen prestando aunque los quites.")
        : m_session->watchesLocalInput() ? tr("Tu ratón y tu teclado tienen prioridad: si los usas, el otro equipo no puede mover nada hasta que pasen 3 segundos.") : tr("Los monitores se siguen usando aunque los quites."));
    const bool entered = m_pages->currentIndex() != Connected;
    m_pages->setCurrentIndex(Connected);
    if (entered) { m_sheets[Connected]->scrollTop(); m_disconnectBtn->setFocus(); }
    m_switchBtn->setText(escapeMnemonic(tr("Pasar a «%1»").arg(m_dialingName)));
    m_switchBtn->setVisible(n && lending && !remote);
}

void Window::onClosed(Link::CloseReason r)
{
    const bool hadSession = bool(m_session), called = hadSession && m_lastPeer.size() && m_net->lastOutgoing();
    if (hadSession && r != Link::CloseReason::User) m_disabled = {m_session->peerFingerprint(), m_session->allowMouse(), m_session->allowKeyboard(), m_session->shareClipboard()};
    else if (hadSession) m_disabled = {};
    m_session.reset();
    const auto *q = m_forSession ? m_self->peer(m_lastPeer) : nullptr;
    if (r == Link::CloseReason::Dropped && called) m_dropClock.start();
    // Until the peer notices the drop, it replies that it's busy
    if (m_dropClock.isValid() && m_dropClock.elapsed() < RetryMs && (r == Link::CloseReason::Dropped || r == Link::CloseReason::Busy || r == Link::CloseReason::TimedOut)) {
        showMessage(Kind::Dropped, tr("Se ha perdido la conexión"), tr("Volviendo a conectar con «%1»…").arg(m_dialingName), {}, tr("Volver al inicio"), q ? q->system : QString());
        m_retryBar->setValue(int(m_dropClock.elapsed()));
        m_progressTimer.start();
        m_retryTimer.start();
        return;
    }
    const bool retrying = m_dropClock.isValid();
    m_dropClock.invalidate();
    const auto err = std::exchange(m_errorText, {});
    const auto text = err.isEmpty() ? reasonText(r, m_dialingName) : err;
    if (text.isEmpty()) { showHome(); return; }
    // Reconnecting only makes sense if we called and the reason can clear
    const bool isSession = m_net->lastOutgoing() && m_forSession;
    const bool canRetry = isSession && q && r != Link::CloseReason::Unpaired && r != Link::CloseReason::WrongPeer && r != Link::CloseReason::Version && (r != Link::CloseReason::Unsupported || !err.isEmpty());
    showMessage(Kind::Failed, hadSession || retrying ? tr("Se ha cerrado la conexión") : m_net->lastOutgoing() ? isSession ? tr("No se ha podido conectar") : tr("No se han podido emparejar") : tr("La conexión no ha seguido adelante"),
        text, canRetry ? tr("Reintentar") : QString(), tr("Volver al inicio"), isSession && q ? q->system : QString());
    if (canRetry) m_onYes = [this] { dialPeer(m_lastPeer, m_lastRole, m_lastMode); };
}

QString Window::reasonText(Link::CloseReason r, const QString &name)
{
    const QString n = name.isEmpty() ? tr("el otro equipo") : quote(name);
    switch (r) {
    case Link::CloseReason::User: return {};
    case Link::CloseReason::Rejected: return tr("No se ha aceptado la conexión en %1.").arg(n);
    case Link::CloseReason::Busy: return tr("%1 ya está conectado con otro equipo.").arg(n);
    case Link::CloseReason::Unpaired: return tr("%1 ya no recuerda este equipo. Olvídalo aquí y emparéjalos otra vez.").arg(n);
    case Link::CloseReason::WrongPeer: return tr("En la dirección de %1 ha contestado un equipo distinto. No se ha conectado.").arg(n);
    case Link::CloseReason::Self: return tr("Esa es la dirección de este mismo equipo.");
    case Link::CloseReason::Version: return tr("Las versiones de Pontella no coinciden. Actualiza los dos equipos.");
    case Link::CloseReason::TimedOut: return tr("%1 no ha contestado a tiempo.").arg(n);
    case Link::CloseReason::Dropped: return tr("No hay conexión con %1. Comprueba que Pontella está abierto y que el cortafuegos lo permite.").arg(n);
    case Link::CloseReason::Unsupported: return tr("%1 todavía no puede hacer esa parte en su sistema.").arg(n);
    case Link::CloseReason::Protocol: return tr("La conexión con %1 ha fallado: se ha recibido algo que no se esperaba.").arg(n);
    }
    return {};
}
