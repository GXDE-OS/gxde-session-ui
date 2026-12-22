/*
 * Copyright (C) 2011 ~ 2018 Deepin Technology Co., Ltd.
 *
 * Author:     listenerri <listenerri@gmail.com>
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

#include "networksecretdialog.h"
#include "qtranslator.h"

#include <QApplication>
#include <QCursor>
#include <QGuiApplication>
#include <QScreen>
#include <QWindow>

#include <DLog>
#include <DApplication>
#include <bernese/window_effects.h>
#include "sessiontype.h"
#include <QCommandLineOption>
#include <QCommandLineParser>

#include <cstdio>
#include <unistd.h>

DCORE_USE_NAMESPACE
DWIDGET_USE_NAMESPACE

namespace {

QScreen *screenAtCursor()
{
    const QPoint cursorPos = QCursor::pos();
    for (QScreen *screen : QGuiApplication::screens()) {
        if (screen->geometry().contains(cursorPos))
            return screen;
    }

    return QGuiApplication::primaryScreen();
}

// Wayland 不提供让客户端定位普通顶层窗口的协议。GXDE 合成器（以及 KWin）实现
// 了 org_kde_plasma_shell，gxde-bernese 封装了它的 set_position 请求；没有该
// 协议或 X11 会话时仍然由客户端直接 move()。
void centerDialogOnScreen(QWidget *dialog)
{
    if (!dialog)
        return;

    QScreen *screen = screenAtCursor();
    if (!screen)
        return;

    const QRect area = screen->availableGeometry();
    if (area.isEmpty())
        return;

    const QPoint position = area.center()
            - QPoint(dialog->width() / 2, dialog->height() / 2);

    if (!bernese::window_effects::IsWindowPositionSupported()) {
        dialog->move(position);
        return;
    }

    if (!dialog->windowHandle())
        dialog->winId();
    if (QWindow *window = dialog->windowHandle()) {
        bernese::window_effects::SetWindowPosition(window, position);
    }
}

} // namespace

// 本程序是一次性的密码输入工具，stdout 是向 secret agent 返回结果的数据通道。
// dtkwidget 的静态对象在进程退出阶段析构时会破坏堆（glibc 报
// "corrupted size vs. prev_size while consolidating"），导致密码已经写出后
// 进程仍以 SIGABRT (core dumped) 结束，父进程会误判为获取密码失败、WiFi
// 连接随即以 no-secrets 失败。结果写出后直接结束进程，跳过静态析构。
[[noreturn]] static void finish(int code)
{
    std::fflush(nullptr);
    ::_exit(code);
}

int main(int argc, char *argv[])
{
    // dxcb is a X11 only platform plugin.
    if (!SessionType::isWayland())
        DApplication::loadDXcbPlugin();

    // translator 必须比 app 更早构造，析构时才会晚于 app，避免
    // QCoreApplication 清理 translators 时访问已销毁的对象。
    QTranslator translator;
    DApplication app(argc, argv);
    app.setOrganizationName("deepin");
    app.setApplicationName("dnetwork-secret-dialog");
    app.setTheme("dlight");
    app.setAttribute(Qt::AA_UseHighDpiPixmaps);

    DLogManager::registerConsoleAppender();
    DLogManager::registerFileAppender();

    translator.load("/usr/share/gxde-session-ui/translations/gxde-session-ui_" + QLocale::system().name());
    app.installTranslator(&translator);

    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addPositionalArgument("filepath",
                                 "the file of json format data.\n"
                                 "data will be read from STDIN if filepath is not specified.",
                                 "[filepath]");
    parser.process(app);
    const QStringList &posArguments = parser.positionalArguments();

    QJsonDocument jsonDoc;
    QFile file;
    if (posArguments.isEmpty()) {
        qDebug() << "read json data from STDIN";
        if (!file.open(stdin, QFile::ReadOnly)) {
            qDebug() << "read from STDIN failed";
            finish(-2);
        }
    } else {
        file.setFileName(posArguments.first());
        if (!file.open(QFile::ReadOnly)) {
            qDebug() << "file:" << file.fileName()<< "open failed";
            finish(-1);
        }
    }

    jsonDoc = QJsonDocument::fromJson(file.readAll());
    if (jsonDoc.isEmpty()) {
        qDebug() << "invalid json data.";
        finish(-3);
    }

    file.close();

    NetworkSecretDialog dialog(jsonDoc);
    dialog.show();
    // DDialog 在 showEvent 中才按最终布局调整尺寸，因此在窗口实际显示并确定
    // 尺寸后再居中，保证不会按调整前的尺寸偏到一边。
    centerDialogOnScreen(&dialog);

    const int ret = app.exec();
    finish(ret);
}
