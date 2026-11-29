/*
 * Copyright (C) 2015 ~ 2018 Deepin Technology Co., Ltd.
 *
 * Author:     sbw <sbw@sbw.so>
 *             kirigaya <kirigaya@mkacg.com>
 *             Hualet <mr.asianwang@gmail.com>
 *
 * Maintainer: sbw <sbw@sbw.so>
 *             kirigaya <kirigaya@mkacg.com>
 *             Hualet <mr.asianwang@gmail.com>
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include <QTranslator>

#include <DApplication>
#include <QByteArray>
#include <QFile>
#include <QList>
#include <QDBusConnection>
#include <QDBusMetaType>
#include <QMap>
#include <QProcess>
#include <DDBusSender>
#include <DLog>

#include <LayerShellQt/Shell>

#include "notification/bubblemanager.h"
#include "notification/notifications_dbus_adaptor.h"
#include "manager.h"
#include "kblayoutindicator.h"
#include "sessiontype.h"

DWIDGET_USE_NAMESPACE
DCORE_USE_NAMESPACE

// dde-osd owns org.freedesktop.Notifications and com.deepin.dde.osd, so it must
// not be started on desktops it does not belong to. GXDE is derived from the
// Deepin desktop and shares the same D-Bus services, therefore it is accepted
// as well.
// XDG_CURRENT_DESKTOP is a colon separated list of desktop names, e.g.
// "GXDE" or "Deepin:GNOME".
static bool isDeepinLikeDesktop()
{
    const QList<QByteArray> desktops = qgetenv("XDG_CURRENT_DESKTOP").split(':');

    for (const QByteArray &desktop : desktops) {
        const QByteArray name = desktop.trimmed();
        if (name.compare("Deepin", Qt::CaseInsensitive) == 0
                || name.compare("GXDE", Qt::CaseInsensitive) == 0
                || name.compare("DDE", Qt::CaseInsensitive) == 0) {
            return true;
        }
    }

    return false;
}

int main(int argc, char *argv[])
{
    // Register D-Bus meta types that are not built into QtDBus. Without this,
    // calls such as org.freedesktop.DBus.UpdateActivationEnvironment (which use
    // a{ss}) abort the application on X11 with
    // "type QMap<QString,QString> is not registered with QtDBus".
    qDBusRegisterMetaType<QMap<QString, QString>>();

    if (!isDeepinLikeDesktop()) {
        qDebug() << "I only run the Deepin Desktop!";
        return -1;
    }

    // The dxcb platform plugin is X11 only, loading it in a Wayland session
    // makes the application abort on startup.
    if (!SessionType::isWayland()) {
        DApplication::loadDXcbPlugin();
    } else {
        // Wayland clients cannot position their own windows, so the bubbles are
        // placed through the layer-shell protocol instead. This has to happen
        // before the QGuiApplication instance is created.
        LayerShellQt::Shell::useLayerShell();
    }

    DApplication a(argc, argv);
    a.setAttribute(Qt::AA_UseHighDpiPixmaps);
    a.setApplicationName("dde-osd");
    a.setApplicationVersion("1.0");

#if DTK_VERSION >= DTK_VERSION_CHECK(2, 0, 9, 0)
    a.setOOMScoreAdj(500);
#endif

    a.setTheme("light");

    DLogManager::registerConsoleAppender();
    DLogManager::registerFileAppender();

    QTranslator translator;
    translator.load("/usr/share/gxde-session-ui/translations/gxde-session-ui_" + QLocale::system().name());
    a.installTranslator(&translator);

    QFile file(":/themes/light.qss");
    if (file.open(QFile::ReadOnly | QFile::Text)) {
        a.setStyleSheet(file.readAll());
        file.close();
    }

    QStringList args = a.arguments();
    QString action;
    if (args.length() > 1) {
        action = args.at(1);
    }

    // run osd
    Manager m;
    QDBusConnection connection = QDBusConnection::sessionBus();

    connection.interface()->registerService("com.deepin.dde.osd",
                                            QDBusConnectionInterface::ReplaceExistingService,
                                            QDBusConnectionInterface::AllowReplacement);

    connection.registerObject("/", "com.deepin.dde.osd", &m, QDBusConnection::ExportAllSlots);

    QObject::connect(connection.interface(), &QDBusConnectionInterface::serviceUnregistered, qApp, &QApplication::quit);

    if (!action.isEmpty()) {
        m.ShowOSD(action);
    }

    // run notification
    BubbleManager manager;

    DDENotifyDBus ddenotify(&manager);
    NotificationsDBusAdaptor adapter(&manager);

    return a.exec();
}
