#pragma once
// Hand-drawn elements: both themes' colors, icons and "How your desk will look"
#include "link.h"
#include <QColor>
#include <QCoreApplication>
#include <QWidget>

struct Colors {
    QColor bg, side, card, raised, border, borderStrong, field; // field: border of inputs and checkboxes
    QColor text, muted;
    QColor accent, accentText, fill, onFill, accentSoft, accentBorder, screen; // fill: primary button background, and its label on top
    QColor online, onlineText, onlineSoft, offline, offlineSoft;
    QColor danger, dangerSoft, dangerBorder, dangerText, white;
    QColor warn, warnText, warnSoft, warnBorder, focus;
};
using ColorMember = QColor Colors::*;
const Colors &colors();
void setColors(bool dark);
QFont makeFont(QFont f, int px, bool bold);

class Icon : public QWidget
{
public:
    enum Kind { Computer, Empty, Warning, Camera, Mic, Arrow };
    Icon(Kind k, QSize size, ColorMember color = &Colors::accent) : m_kind(k), m_color(color) { setFixedSize(size); }
    void setHorizontal(bool on) { m_horizontal = on; update(); } // horizontal arrow
protected:
    void paintEvent(QPaintEvent *) override;
private:
    Kind m_kind;
    ColorMember m_color;
    bool m_horizontal = false;
};

// Local monitors are known; the peer's only once connected: before that we don't show a count
class Desk : public QWidget
{
    Q_DECLARE_TR_FUNCTIONS(Desk)
public:
    Desk() { setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed); }
    void showPreview(const QString &self, const QString &peer, Role role, Mode mode, int localCount); // both computers
    void showActive(Role role, Mode mode, int count);                                                 // only the monitors in use
    QSize sizeHint() const override { return {300, m_preview ? 236 : 54}; }
    QSize minimumSizeHint() const override { return {200, sizeHint().height()}; }
protected:
    void paintEvent(QPaintEvent *) override;
private:
    enum class SlotKind { Normal, Mirror, Extra };
    struct Slot { QString name, detail; SlotKind kind; };
    void setSlots(bool preview, Role role, const QList<Slot> &top, const QList<Slot> &bottom);
    void drawSlot(QPainter &p, const QRectF &r, const Slot &s) const;
    void drawRow(QPainter &p, const QRectF &r, const QList<Slot> &l, qreal width) const;
    bool m_preview = false;
    Role m_role = Role::Use;
    QString m_topLabel, m_bottomLabel;
    QList<Slot> m_top, m_bottom;
};
