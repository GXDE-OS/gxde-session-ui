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

#include "bubble.h"

#include <QLabel>
#include <QDebug>
#include <QTimer>
#include <QPropertyAnimation>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonDocument>
#include <QApplication>
#include <QProcess>
#include <QDBusArgument>
#include <QMoveEvent>
#include <QGSettings>
#include <QGuiApplication>
#include <QScreen>
#include <QPainterPath>
#include <QPainter>
#include <QResizeEvent>
#include <QParallelAnimationGroup>
#include <QGraphicsOpacityEffect>
#include <KWindowEffects>
#include <DWindowManagerHelper>

#include "notificationentity.h"
#include "appicon.h"
#include "appbody.h"
#include "actionbutton.h"
#include "icondata.h"

#include <xcb/xcb.h>
#include <xcb/xcb_ewmh.h>
#include <QGuiApplication>
#include <QScreen>
#include <QWindow>

#include <LayerShellQt/Window>

#include "sessiontype.h"

DWIDGET_USE_NAMESPACE

// Qt6 dropped QX11Info, the xcb connection is exposed through the native interface.
static xcb_connection_t *x11Connection()
{
    if (auto *x11App = qGuiApp->nativeInterface<QNativeInterface::QX11Application>())
        return x11App->connection();

    return nullptr;
}

static const QString BubbleStyleSheet = "QFrame#Background { "
                                        "background-color: rgba(0, 0, 0, 60);"
                                        "border-radius: 8px;"
                                        "}"
                                        "QLabel#Title {"
                                        "font-size: 11px;"
                                        "color: black;"
                                        "}";

static const QStringList HintsOrder {
    "desktop-entry",
    "image-data",
    "image-path",
    "image_path",
    "icon_data"
};

void register_wm_state(WId winid) {
    // EWMH is a X11 only protocol. Under Wayland there is no xcb connection
    // and xcb_ewmh_init_atoms() would crash.
    xcb_connection_t *connection = x11Connection();
    if (!connection)
        return;

    xcb_ewmh_connection_t m_ewmh_connection;
    xcb_intern_atom_cookie_t *cookie = xcb_ewmh_init_atoms(connection, &m_ewmh_connection);
    xcb_ewmh_init_atoms_replies(&m_ewmh_connection, cookie, NULL);

    xcb_atom_t atoms[2];
    atoms[0] = m_ewmh_connection._NET_WM_WINDOW_TYPE_DOCK;
    atoms[1] = m_ewmh_connection._NET_WM_STATE_BELOW;
    xcb_ewmh_set_wm_window_type(&m_ewmh_connection, winid, 1, atoms);
}

Bubble::Bubble(NotificationEntity *entity)
    : QWidget(nullptr)
    , m_entity(entity)
    , m_icon(new AppIcon(this))
    , m_body(new AppBody(this))
    , m_actionButton(new ActionButton(this))
    , m_quitTimer(new QTimer(this))
    , m_effectMargins(SessionType::isWayland() ? QMargins(14, 14, 14, 18) : QMargins())

{
    m_quitTimer->setInterval(60 * 1000);
    m_quitTimer->setSingleShot(true);

    Qt::WindowFlags flags = Qt::FramelessWindowHint | Qt::Tool;
    if (!SessionType::isWayland())
        flags |= Qt::WindowStaysOnTopHint;
    setWindowFlags(flags);

    if (SessionType::isWayland()) {
        setAttribute(Qt::WA_TranslucentBackground);
        m_waylandBlur = new DBlurEffectWidget(this);
        m_waylandBlur->setAttribute(Qt::WA_TransparentForMouseEvents);
        m_waylandBlur->setBlendMode(DBlurEffectWidget::BehindWindowBlend);
        m_waylandBlur->setMaskColor(DBlurEffectWidget::LightColor);
        m_waylandBlur->setBlurRectXRadius(BubbleRadius);
        m_waylandBlur->setBlurRectYRadius(BubbleRadius);
        m_waylandBlur->lower();

        m_opacityEffect = new QGraphicsOpacityEffect(this);
        m_opacityEffect->setOpacity(1.0);
        setGraphicsEffect(m_opacityEffect);
    } else if (DWindowManagerHelper::instance()->hasComposite()) {
        // An ARGB window is required for the compositor to blend the blurred
        // backdrop through the translucent mask painted in paintEvent().
        setAttribute(Qt::WA_TranslucentBackground);
    }

    initUI();
    initAnimations();
    initTimers();

    setEntity(entity);

    connect(m_quitTimer, &QTimer::timeout, this, &Bubble::onDelayQuit);

    if (!SessionType::isWayland()) {
        connect(DWindowManagerHelper::instance(), &DWindowManagerHelper::hasCompositeChanged,
                this, &Bubble::updateX11WindowMask);
        QTimer::singleShot(0, this, [=] {
            // FIXME: 锁屏不允许显示任何通知，而通知又需要禁止窗管进行管理，
            // 为了避免二者的冲突，将气泡修改为dock，保持在其他程序置顶，又不会显示在锁屏之上。
            register_wm_state(winId());
        });
    }
}

NotificationEntity *Bubble::entity() const
{
    return m_entity;
}

void Bubble::setEntity(NotificationEntity *entity)
{
    if (!entity) return;

    m_entity = entity;

    m_outTimer->stop();

    updateContent();

    const bool entering = SessionType::isWayland() && !isVisible();
    if (entering) {
        m_enterAnimation->stop();
        m_opacityEffect->setOpacity(0.0);
        setWaylandEnterOffset(-12);
    }

    show();

    if (entering)
        m_enterAnimation->start();

    // freedesktop expire_timeout semantics:
    //   0       never expire (closed explicitly by CloseNotification)
    //   -1      server default
    //   > 0     milliseconds
    bool timeoutValid = false;
    int timeout = m_entity->timeout().toInt(&timeoutValid);
    if (!timeoutValid)
        timeout = -1;
    if (timeout == 0) {
        m_outTimer->stop();
    } else {
        m_outTimer->setInterval(timeout < 0 ? 5000 : timeout);
        m_outTimer->start();
    }
}


bool Bubble::updateLayerShellPosition(const QPoint &pos)
{
    if (!SessionType::isWayland())
        return false;

    // Make sure the window handle exists, otherwise LayerShellQt::Window::get()
    // has nothing to attach the layer surface to.
    createWinId();

    QWindow *win = windowHandle();
    if (!win)
        win = window() ? window()->windowHandle() : nullptr;
    if (!win)
        return false;

    LayerShellQt::Window *lsWin = LayerShellQt::Window::get(win);
    if (!lsWin)
        return false;

    m_layerPosition = pos;

    QRect outputGeometry = m_screenGeometry;
    if (outputGeometry.isEmpty()) {
        if (const QScreen *screen = win->screen())
            outputGeometry = screen->geometry();
    }

    int rightMargin = Padding;
    int bottomMargin = Padding;
    if (!outputGeometry.isEmpty()) {
        rightMargin = outputGeometry.right() + 1 - (pos.x() + width());
        bottomMargin = outputGeometry.bottom() + 1 - (pos.y() + height());
    }

    rightMargin += m_waylandEnterOffset;

    LayerShellQt::Window::Anchors anchors(LayerShellQt::Window::AnchorBottom);
    anchors |= LayerShellQt::Window::AnchorRight;
    lsWin->setAnchors(anchors);
    lsWin->setExclusiveZone(0);
    // Notifications must stay above regular windows but below the lock screen.
    lsWin->setLayer(LayerShellQt::Window::LayerTop);
    lsWin->setKeyboardInteractivity(LayerShellQt::Window::KeyboardInteractivityNone);
    lsWin->setMargins(QMargins(0, 0, qMax(0, rightMargin), qMax(0, bottomMargin)));

    return true;
}

void Bubble::setBasePosition(int x, int y, QRect rect)
{
    x -= Padding;
    y += Padding;

    QPoint contentPos(x - BubbleWidth, y);
    const QSize contentSize(BubbleWidth, BubbleHeight);

    if (!rect.isEmpty())
        m_screenGeometry = rect;

    // Safety net: never let the bubble land outside the screen. Under X11 the
    // move() below takes effect verbatim and window managers do not constrain
    // notification-type windows, so a bad coordinate would make the bubble
    // silently invisible instead of merely misplaced.
    QRect bounds = m_screenGeometry;
    if (bounds.isEmpty()) {
        if (QScreen *screen = QGuiApplication::screenAt(contentPos))
            bounds = screen->geometry();
        else if (QScreen *screen = QGuiApplication::primaryScreen())
            bounds = screen->geometry();
    }
    if (!bounds.isEmpty()) {
        contentPos.setX(qBound(bounds.left(), contentPos.x(), bounds.right() - BubbleWidth));
        contentPos.setY(qBound(bounds.top(), contentPos.y(), bounds.bottom() - BubbleHeight));
    }

    const QPoint dPos = contentPos - QPoint(m_effectMargins.left(), m_effectMargins.top());
    const QSize dSize = contentSize + QSize(m_effectMargins.left() + m_effectMargins.right(),
                                            m_effectMargins.top() + m_effectMargins.bottom());
    resize(dSize);

    // Under Wayland a client cannot position its own toplevel, move() is a
    // no-op there and the compositor would place the bubble arbitrarily.
    if (!updateLayerShellPosition(dPos))
        move(dPos);

    if (m_outAnimation->state() != QPropertyAnimation::Running) {
        const QRect normalGeo( dPos, dSize );
        QRect outGeo( normalGeo.right(), normalGeo.y(), 0, normalGeo.height());

        m_outAnimation->setStartValue(normalGeo);
        m_outAnimation->setEndValue(outGeo);
    }
}

void Bubble::updateX11WindowMask()
{
    const bool composite = DWindowManagerHelper::instance()->hasComposite();

    if (composite) {
        if (!testAttribute(Qt::WA_TranslucentBackground)) {
            // Changing the translucency attribute requires recreating the
            // native window, which only matters when compositing is toggled
            // on while the bubble is already visible.
            setAttribute(Qt::WA_TranslucentBackground);
            if (isVisible()) {
                hide();
                show();
            }
        }
        QPainterPath path;
        path.addRoundedRect(QRectF(rect()), BubbleRadius, BubbleRadius);
        setMask(QRegion(path.toFillPolygon().toPolygon()));
    } else {
        clearMask();
    }

    updateBlurRegion();
    update();
}

void Bubble::mousePressEvent(QMouseEvent *)
{
    if (!m_defaultAction.isEmpty()) {
        Q_EMIT actionInvoked(m_entity->id(), m_defaultAction);
        m_defaultAction.clear();
    } else {
        Q_EMIT dismissed(m_entity->id());
    }

    m_outTimer->stop();
}

void Bubble::enterEvent(QEnterEvent *event)
{
    QWidget::enterEvent(event);

    m_mouseInside = true;
}

void Bubble::leaveEvent(QEvent *event)
{
    QWidget::leaveEvent(event);

    m_mouseInside = false;
}

QRect Bubble::panelRect() const
{
    return rect().marginsRemoved(m_effectMargins);
}

void Bubble::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)
    if (m_waylandBlur) {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);

        const QRectF body(panelRect());
        if (!body.isValid())
            return;
        for (int spread = 12; spread >= 1; --spread) {
            const qreal strength = qreal(13 - spread) / 12.0;
            painter.setBrush(QColor(0, 0, 0, qRound(2 + 5 * strength)));
            painter.drawRoundedRect(body.adjusted(-spread, -spread + 2,
                                                  spread, spread + 2),
                                     BubbleRadius + spread, BubbleRadius + spread);
        }
    } else {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);

        if (DWindowManagerHelper::instance()->hasComposite()) {
            // Same translucent light mask as the Wayland DBlurEffectWidget
            // (DBlurEffectWidget::LightColor) so the blurred desktop behind
            // the window shows through.
            painter.setBrush(QColor(252, 252, 252, 102));
            painter.drawRoundedRect(QRectF(panelRect()), BubbleRadius, BubbleRadius);
        } else {
            painter.fillRect(rect(), QColor("#FCFCFC"));
        }
    }
}

void Bubble::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    if (m_waylandBlur) {
        m_waylandBlur->setGeometry(panelRect());
        updateBlurRegion();
    } else {
        updateX11WindowMask();
    }
}

void Bubble::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);

    m_quitTimer->start();
    updateBlurRegion();
}

void Bubble::updateBlurRegion()
{
    if (!isVisible())
        return;
    if (!windowHandle())
        createWinId();
    if (!windowHandle())
        return;

    const bool wayland = SessionType::isWayland();
    if (!wayland && !DWindowManagerHelper::instance()->hasComposite()) {
        KWindowEffects::enableBlurBehind(windowHandle(), false);
        return;
    }

    // Restrict blur to the notification's rounded body so the corner/shadow
    // area stays clear.
    const QRect body = panelRect();
    if (!body.isValid())
        return;

    QPainterPath path;
    path.addRoundedRect(QRectF(body), BubbleRadius, BubbleRadius);
    const QRegion bubbleRegion(path.toFillPolygon().toPolygon());
    KWindowEffects::enableBlurBehind(windowHandle(), true, bubbleRegion);
}

int Bubble::waylandEnterOffset() const
{
    return m_waylandEnterOffset;
}

void Bubble::setWaylandEnterOffset(int offset)
{
    m_waylandEnterOffset = offset;
    if (SessionType::isWayland() && !m_layerPosition.isNull())
        updateLayerShellPosition(m_layerPosition);
}

void Bubble::hideEvent(QHideEvent *event)
{
    QWidget::hideEvent(event);

    m_outAnimation->stop();

    m_quitTimer->start();

    // The pointer may still be over the (now hidden) window; make sure the
    // stale hover state does not leak into the next shown notification.
    m_mouseInside = false;
}

void Bubble::onActionButtonClicked(const QString &actionId)
{
    QMap<QString, QVariant> hints = m_entity->hints();
    QMap<QString, QVariant>::const_iterator i = hints.constBegin();
    while (i != hints.constEnd()) {
        QStringList args = i.value().toString().split(",");
        if (!args.isEmpty()) {
            QString cmd = args.first();
            args.removeFirst();
            if (i.key() == "x-deepin-action-" + actionId) {
                QProcess::startDetached(cmd, args);
            }
        }
        ++i;
    }

    m_outTimer->stop();
    Q_EMIT actionInvoked(m_entity->id(), actionId);
}

void Bubble::onOutTimerTimeout()
{
    // Hovering the bubble pauses the auto-hide countdown. The hover state is
    // tracked with enter/leave events (m_mouseInside) instead of
    // QCursor::pos(), because under Wayland QCursor::pos() only returns the
    // position of the last mouse event the application received: once the
    // pointer has left the bubble that position stays stale, containsMouse()
    // would keep returning true and the notification would never disappear.
    if (m_mouseInside) {
        m_outTimer->stop();
        m_outTimer->start();
    } else {
        m_outAnimation->start();
    }
}

void Bubble::onOutAnimFinished()
{
    // FIXME: There should be no empty pointers here
    if (m_entity) {
        Q_EMIT expired(m_entity->id());
    }
}

void Bubble::updateContent()
{
    m_body->setTitle(m_entity->summary());
    m_body->setText(m_entity->body());

    processIconData();
    processActions();
}

void Bubble::initUI()
{
    resize(QSize(BubbleWidth, BubbleHeight)
           + QSize(m_effectMargins.left() + m_effectMargins.right(),
                   m_effectMargins.top() + m_effectMargins.bottom()));

    m_icon->setFixedSize(48, 48);
    m_icon->move(m_effectMargins.left() + 11, m_effectMargins.top() + 11);

    m_body->setObjectName("Body");
    m_body->move(m_effectMargins.left() + 70, m_effectMargins.top());

    m_actionButton->move(m_effectMargins.left() + BubbleWidth - m_actionButton->width(),
                         m_effectMargins.top());

    setStyleSheet(BubbleStyleSheet);

    connect(m_actionButton, &ActionButton::buttonClicked, this, &Bubble::onActionButtonClicked);
}

void Bubble::initAnimations()
{
    m_outAnimation = new QPropertyAnimation(this, "geometry", this);
    m_outAnimation->setDuration(300);
    m_outAnimation->setEasingCurve(QEasingCurve::OutCubic);

    connect(m_outAnimation, &QPropertyAnimation::finished, this, &Bubble::onOutAnimFinished);

    m_moveAnimation = new QPropertyAnimation(this, "pos", this);
    m_moveAnimation->setEasingCurve(QEasingCurve::OutCubic);

    if (SessionType::isWayland()) {
        m_enterAnimation = new QParallelAnimationGroup(this);

        auto *opacity = new QPropertyAnimation(m_opacityEffect, "opacity", m_enterAnimation);
        opacity->setDuration(180);
        opacity->setStartValue(0.0);
        opacity->setEndValue(1.0);
        opacity->setEasingCurve(QEasingCurve::OutCubic);

        auto *slide = new QPropertyAnimation(this, "waylandEnterOffset", m_enterAnimation);
        slide->setDuration(180);
        slide->setStartValue(-12);
        slide->setEndValue(0);
        slide->setEasingCurve(QEasingCurve::OutCubic);
    }
}

void Bubble::initTimers()
{
    m_outTimer = new QTimer(this);
    m_outTimer->setInterval(5000);
    m_outTimer->setSingleShot(true);
    connect(m_outTimer, &QTimer::timeout, this, &Bubble::onOutTimerTimeout);
}

// Each even element in the list (starting at index 0) represents the identifier for the action.
// Each odd element in the list is the localized string that will be displayed to the user.
void Bubble::processActions()
{
    m_actionButton->clear();

    QStringList list = m_entity->actions();
    // the "default" is identifier for the default action
    if (list.contains("default")) {
        const int index = list.indexOf("default");
        m_defaultAction = list[index];
        // Default action does not need to be displayed, removed from the list
        list.removeAt(index + 1);
        list.removeAt(index);
    }

    m_actionButton->addButtons(list);

    if (m_actionButton->isEmpty()) {
        m_actionButton->hide();
        m_body->setFixedSize(220, BubbleHeight);
    } else {
        m_actionButton->show();
        m_body->setFixedSize(150, BubbleHeight);
    }

}

void Bubble::processIconData()
{
    const QVariantMap &hints = m_entity->hints();
    QString imagePath;
    QPixmap imagePixmap;

    for (const QString &hint : HintsOrder) {
        const QVariant &source = hints.contains(hint) ? hints[hint] : QVariant();

        if (source.isNull()) continue;

        if (source.canConvert<QDBusArgument>()) {
            QDBusArgument argument = source.value<QDBusArgument>();
            imagePixmap = converToPixmap(argument);
            break;
        }

        imagePath = source.toString();
    }

    if (!imagePixmap.isNull()) {
        m_icon->setPixmap(imagePixmap);
    }
    else {
        m_icon->setIcon(imagePath.isEmpty() ? m_entity->appIcon() : imagePath, m_entity->appName());
    }
}

void Bubble::saveImg(const QImage &image)
{
    QDir dir;
    dir.mkdir(CachePath);

    const QString id = m_entity->storageId().isEmpty()
            ? QString::number(m_entity->id())
            : m_entity->storageId();
    image.save(CachePath + id + ".png");
}

inline void copyLineRGB32(QRgb* dst, const char* src, int width)
{
    const char* end = src + width * 3;
    for (; src != end; ++dst, src+=3) {
        *dst = qRgb(src[0], src[1], src[2]);
    }
}

inline void copyLineARGB32(QRgb* dst, const char* src, int width)
{
    const char* end = src + width * 4;
    for (; src != end; ++dst, src+=4) {
        *dst = qRgba(src[0], src[1], src[2], src[3]);
    }
}

static QImage decodeNotificationSpecImageHint(const QDBusArgument& arg)
{
    int width, height, rowStride, hasAlpha, bitsPerSample, channels;
    QByteArray pixels;
    char* ptr;
    char* end;

    arg.beginStructure();
    arg >> width >> height >> rowStride >> hasAlpha >> bitsPerSample >> channels >> pixels;
    arg.endStructure();
    //qDebug() << width << height << rowStride << hasAlpha << bitsPerSample << channels;

    #define SANITY_CHECK(condition) \
    if (!(condition)) { \
        qWarning() << "Sanity check failed on" << #condition; \
        return QImage(); \
    }

    SANITY_CHECK(width > 0);
    SANITY_CHECK(width < 2048);
    SANITY_CHECK(height > 0);
    SANITY_CHECK(height < 2048);
    SANITY_CHECK(rowStride > 0);

    #undef SANITY_CHECK

    QImage::Format format = QImage::Format_Invalid;
    void (*fcn)(QRgb*, const char*, int) = 0;
    if (bitsPerSample == 8) {
        if (channels == 4) {
            format = QImage::Format_ARGB32;
            fcn = copyLineARGB32;
        } else if (channels == 3) {
            format = QImage::Format_RGB32;
            fcn = copyLineRGB32;
        }
    }
    if (format == QImage::Format_Invalid) {
        qWarning() << "Unsupported image format (hasAlpha:" << hasAlpha << "bitsPerSample:" << bitsPerSample << "channels:" << channels << ")";
        return QImage();
    }

    QImage image(width, height, format);
    ptr = pixels.data();
    end = ptr + pixels.length();
    for (int y=0; y<height; ++y, ptr += rowStride) {
        if (ptr + channels * width > end) {
            qWarning() << "Image data is incomplete. y:" << y << "height:" << height;
            break;
        }
        fcn((QRgb*)image.scanLine(y), ptr, width);
    }

    return image;
}

const QPixmap Bubble::converToPixmap(const QDBusArgument &value)
{
    // use plasma notify source code to conver photo, solving encoded question.
    const QImage &img = decodeNotificationSpecImageHint(value);
    saveImg(img);
    return QPixmap::fromImage(img).scaled(m_icon->width(), m_icon->height(),
                                          Qt::KeepAspectRatioByExpanding,
                                          Qt::SmoothTransformation);
}

void Bubble::onDelayQuit()
{
    const QGSettings gsettings("com.deepin.dde.notification", "/com/deepin/dde/notification/");
    if (gsettings.keys().contains("autoExit") && gsettings.get("auto-exit").toBool()) {
        qWarning() << "Killer Timeout, now quiiting...";
        qApp->quit();
    }
}

void Bubble::resetMoveAnim(const QRect &rect)
{
    if (isVisible() && m_outAnimation->state() != QPropertyAnimation::Running) {
        // m_layerPosition is maintained by the layer-shell path only. On X11
        // updateLayerShellPosition() returns before assigning it, so using it
        // here would animate the bubble to the default (0, 0) position.
        const int currentY = SessionType::isWayland() ? m_layerPosition.y() : y();
        const QPoint endPoint = QPoint(rect.x() - Padding - BubbleWidth - m_effectMargins.left(),
            currentY);

        const QRect startRect(endPoint, size());
        m_outAnimation->setStartValue(startRect);
        m_outAnimation->setEndValue(QRect(startRect.right(), startRect.y(), 0, height()));

        // Animating the "pos" property has no effect on Wayland, jump straight
        // to the final position through the layer surface margins instead.
        if (updateLayerShellPosition(endPoint))
            return;

        m_moveAnimation->setStartValue(QPoint(x(), y()));
        m_moveAnimation->setEndValue(endPoint);
        m_moveAnimation->start();
    }
}
