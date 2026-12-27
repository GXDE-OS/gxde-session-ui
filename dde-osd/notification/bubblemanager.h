/*
 * Copyright (C) 2014 ~ 2018 Deepin Technology Co., Ltd.
 *
 * Author:     kirigaya <kirigaya@mkacg.com>
 *             listenerri <listenerri@gmail.com>
 *
 * Maintainer: listenerri <listenerri@gmail.com>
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

#ifndef BUBBLEMANAGER_H
#define BUBBLEMANAGER_H

#include <QObject>
#include <QStringList>
#include <QVariantMap>
#include <QQueue>
#include <QScreen>
#include <QApplication>
#include <QGuiApplication>
#include <limits>
#include "bubble.h"
#include "dbusdock_interface.h"
#include "generated/gxde_dock.h"

// The gxde dock exposes its window geometry via top.gxde.daemon.dock. The legacy
// com.deepin.dde.daemon.Dock interface is broken under Wayland, so use the gxde
// proxy generated from the live service introspection instead.
using DockDaemonInter = top::gxde::daemon::dock;

static const QString ControlCenterDBusService = "com.deepin.dde.ControlCenter";
static const QString ControlCenterDBusPath = "/com/deepin/dde/ControlCenter";
static const QString DBbsDockDBusServer = "com.deepin.dde.Dock";
static const QString DBusDockDBusPath = "/com/deepin/dde/Dock";
static const QString DBusDaemonDBusService = "org.freedesktop.DBus";
static const QString DBusDaemonDBusPath = "/org/freedesktop/DBus";
static const QString NotificationsDBusService = "org.freedesktop.Notifications";
static const QString NotificationsDBusPath = "/org/freedesktop/Notifications";
static const QString DDENotifyDBusServer = "com.deepin.dde.Notification";
static const QString DDENotifyDBusPath = "/com/deepin/dde/Notification";
static const QString Login1DBusService = "org.freedesktop.login1";
static const QString Login1DBusPath = "/org/freedesktop/login1";
static const QString DockDaemonDBusServie = "top.gxde.daemon.dock";
static const QString DockDaemonDBusPath = "/top/gxde/daemon/dock";
static const int ControlCenterWidth = 400;

class DBusControlCenter;
class DBusDaemonInterface;
class Login1ManagerInterface;
class DBusDockInterface;
class Persistence;
class BubbleManager : public QObject
{
    Q_OBJECT
public:
    explicit BubbleManager(QObject *parent = 0);
    ~BubbleManager();

    enum ClosedReason {
        Expired = 1,
        Dismissed = 2,
        Closed = 3,
        Unknown = 4
    };

    enum DockPosition {
        Top = 0,
        Right = 1,
        Bottom = 2,
        Left = 3
    };

Q_SIGNALS:
    // Standard Notifications dbus implementation
    void ActionInvoked(uint, const QString &);
    void NotificationClosed(uint, uint);

    // Extra DBus APIs
    void RecordAdded(const QString &);

public Q_SLOTS:
    // Standard Notifications dbus implementation
    void CloseNotification(uint);
    QStringList GetCapabilities();
    QString GetServerInformation(QString &, QString &, QString &);
    // new notify will be received by this slot
    uint Notify(const QString &, uint replacesId, const QString &, const QString &, const QString &, const QStringList &, const QVariantMap, int);

    // Extra DBus APIs
    QString GetAllRecords();
    QString GetRecordById(const QString &id);
    QString GetRecordsFromId(int rowCount, const QString &offsetId);
    void RemoveRecord(const QString &id);
    void ClearRecords();

private Q_SLOTS:
    void onRecordAdded(NotificationEntity *entity);

    void onCCDestRectChanged(const QRect &destRect);
    void onCCRectChanged(const QRect &rect);
    void onDockRectChanged(const QRect &geometry);
    void onDockPositionChanged(int position);
    void onDockFrontendRectChanged(const QRect &rect);
    void onDockPropertiesChanged(const QString &interface, const QVariantMap &changed, const QStringList &invalidated);
    void onDbusNameOwnerChanged(QString, QString, QString);
    void onPrepareForSleep(bool);

    void bubbleExpired(int);
    void bubbleDismissed(int);
    void bubbleReplacedByOther(int);
    void bubbleActionInvoked(uint, QString);

private:
    void registerAsService();
    void removePersisted(NotificationEntity *entity);
    NotificationEntity *findNotification(uint id) const;

    bool checkDockExistence();
    bool checkControlCenterExistence();

    int getX();
    int getY();
    int getBottom();

    // return geometry of the containing specified point screen,
    // and return true if primary-screen and specified-point-screen are the same screen,
    // or return false.
    QPair<QRect, bool> screensInfo(const QPoint &point) const;

    // The dock exposes its geometry in native (device) pixels, while Qt widget
    // coordinates are in logical (device-independent) pixels. With a scale
    // factor other than 1 the two differ, so convert before use.
    QRect toLogicalGeometry(const QRect &deviceRect) const;

    // Play the notification sound. DDesktopServices::playSystemSoundEffect()
    // is broken for .wav files in this DTK build (it constructs a QSoundEffect
    // but never calls play() and leaks the object), so we play directly.
    void playNotifySound();

    void consumeEntities();

private:
    Bubble *m_bubble;
    Persistence *m_persistence;
    DBusControlCenter *m_dbusControlCenter;
    DBusDaemonInterface *m_dbusDaemonInterface;
    Login1ManagerInterface *m_login1ManagerInterface;
    DBusDockInterface *m_dbusdockinterface;
    DockDaemonInter *m_dockDeamonInter;

    QQueue<NotificationEntity*> m_entities;
    QPointer<NotificationEntity> m_currentNotify;
    uint m_nextNotifyId { 1 };

    QRect m_ccGeometry;
    QRect m_dockGeometry;
    bool m_controlCenterVisible = false;
    bool m_controlCenterClosing = false;
    int m_lastControlCenterX = std::numeric_limits<int>::max();

    DockPosition m_dockPosition;
};

#endif // BUBBLEMANAGER_H
