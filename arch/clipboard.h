#pragma once
// One shared clipboard for both computers: text, images and copied files
#include <QObject>
#include <QTimer>
class QMimeData;
class Clipboard : public QObject
{
    Q_OBJECT
public:
    explicit Clipboard(QObject *parent = nullptr);
    void setEnabled(bool on) { m_active = on; }
    void receive(const QByteArray &d); // copied on the PC
Q_SIGNALS:
    void copied(const QByteArray &d); // copied here
private:
    void read();
    bool m_active = false;
    QTimer m_debounce;
    QByteArray m_lastHash; // hash of the last transfer, to prevent bounce-back
};
