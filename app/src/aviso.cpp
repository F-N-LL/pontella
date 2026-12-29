#include "aviso.h"
#ifdef Q_OS_LINUX
#include <QDBusConnection>
#include <QDBusMessage>
#include <QVariantMap>
void avisarSistema(const QString &titulo, const QString &texto)
{
    auto m = QDBusMessage::createMethodCall("org.freedesktop.Notifications", "/org/freedesktop/Notifications", "org.freedesktop.Notifications", "Notify");
    const QString yo = "io.github.paell0.Pontella";
    m.setArguments({"Pontella", 0u, yo, titulo, texto.toHtmlEscaped(), QStringList(), QVariantMap{{"desktop-entry", yo}, {"suppress-sound", true}}, -1});
    QDBusConnection::sessionBus().call(m, QDBus::NoBlock);
}
#else
#include <QApplication>
#include <QFileIconProvider>
#include <QFileInfo>
#include <QSystemTrayIcon>
#include <QTimer>
void avisarSistema(const QString &titulo, const QString &texto)
{
    // On Windows it comes from a tray icon: only shown while the notification lasts
    static QSystemTrayIcon *i = nullptr;
    static QTimer *t = nullptr;
    if (!i) {
        i = new QSystemTrayIcon(QFileIconProvider().icon(QFileInfo(QCoreApplication::applicationFilePath())), qApp);
        i->setToolTip("Pontella");
        t = new QTimer(i);
        t->setSingleShot(true);
        t->setInterval(12000);
        QObject::connect(t, &QTimer::timeout, i, &QSystemTrayIcon::hide);
    }
    i->show();
    i->showMessage(titulo, texto, i->icon(), 10000);
    t->start();
}
#endif
