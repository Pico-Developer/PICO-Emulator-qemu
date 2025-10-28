// Copyright (C) 2016 The Android Open Source Project
//
// This software is licensed under the terms of the GNU General Public
// License version 2, as published by the Free Software Foundation, and
// may be copied, distributed, and modified under those terms.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.

#include "android/skin/qt/emulator-container.h"

#include <qframe.h>       // for QFrame::NoFrame
#include <qglobal.h>      // for Q_ASSERT
#include <qlist.h>        // for QList<>::iterator
#include <qnamespace.h>   // for WindowMinimized
#include <qwindowdefs.h>  // for WId
#include <QFlags>         // for QFlags
#include <QFrame>         // for QFrame
#include <QMoveEvent>     // for QMoveEvent
#include <QObject>        // for QObject
#include <QPoint>         // for QPoint
#include <QScrollBar>     // for QScrollBar
#include <QStyle>         // for QStyle
#include <QStyleFactory>  // for QStyleFactory
#include <QVector2D>      // for QVector2D
#include <algorithm>      // for min, find, max
#include <functional>     // for __base
#include <tuple>          // for tuple
#include <utility>        // for move

#if QT_VERSION < 0x060000
#include <QDesktopWidget>
#endif

#include "android/cmdline-option.h"  // for android_cmdLineOptions
#include "android/console.h"
#include "android/skin/qt/ModalOverlay.h"            // for ModalOverlay
#include "android/skin/qt/OverlayMessageCenter.h"    // for OverlayMessageCe...
#include "android/skin/qt/VirtualSceneInfoDialog.h"  // for VirtualSceneInfo...
#include "android/skin/qt/emulator-qt-window.h"      // for EmulatorQtWindow
#include "android/skin/qt/size-tweaker.h"            // for SizeTweaker
#include "android/skin/qt/tool-window.h"             // for ToolWindow
#include "android/utils/debug.h"                     // for VERBOSE_PRINT

class QCloseEvent;
class QFocusEvent;
class QKeyEvent;
class QMoveEvent;
class QResizeEvent;
class QScrollBar;
class QShowEvent;
class QStyle;

#if defined(__APPLE__)
#include "android/skin/qt/mac-native-window.h"  // for getNSWindow, nsW...
#endif

#if defined(_WIN32)
#include "android/skin/qt/windows-native-window.h"
#endif

static constexpr int kEventBufferSize = 8;

EmulatorContainer::EmulatorContainer(EmulatorQtWindow* window)
    : QScrollAreaWindow("Pico Emulator-1.0.0"),
      mEmulatorWindow(window),
      mMessages(this) {
    setCentralWidget(window);
    setMinimumSize({500, 500});
    setFrameShape(QFrame::NoFrame);
    mEventBuffer.reserve(kEventBufferSize);
    this->installEventFilter(this);

#ifdef __APPLE__
    // On OS X the native scrollbars disappear when not in use which
    // makes the zoomed-in emulator window look unscrollable. Also, due
    // to the semi-transparent nature of the scrollbar, it will
    // interfere with the main GL window, causing all kinds of ugly
    // effects.
    QStyle* style = QStyleFactory::create("Fusion");
    if (style) {
        this->verticalScrollBar()->setStyle(style);
        this->horizontalScrollBar()->setStyle(style);
        QObject::connect(this, &QObject::destroyed, [style] { delete style; });
    }

#endif  // __APPLE__

    mResizeTimer.setSingleShot(true);
    connect(&mResizeTimer, SIGNAL(timeout()), this, SLOT(slot_resizeDone()));

    connect(this, SIGNAL(showModalOverlay(QString)), this,
            SLOT(slot_showModalOverlay(QString)));
    connect(this, SIGNAL(hideModalOverlay()), this,
            SLOT(slot_hideModalOverlay()));
    connect(this,
            SIGNAL(setModalOverlayFunc(QString,
                                       Ui::ModalOverlay::OverlayButtonFunc)),
            this,
            SLOT(slot_setModalOverlayFunc(
                    QString, Ui::ModalOverlay::OverlayButtonFunc)));
    connect(this, SIGNAL(showVirtualSceneInfoDialog()), this,
            SLOT(slot_showVirtualSceneInfoDialog()));
    connect(this, SIGNAL(hideVirtualSceneInfoDialog()), this,
            SLOT(slot_hideVirtualSceneInfoDialog()));
}

EmulatorContainer::~EmulatorContainer() {
    slot_hideModalOverlay();
    slot_hideVirtualSceneInfoDialog();

    // This object is owned directly by |window|.  Avoid circular
    // destructor calls by explicitly unsetting the widget.
    takeWidget();

    // Same thing with the parent here.
    mMessages.ifExists([this] {
        mMessages->setParent(nullptr);
        mMessages.clear();
    });
}

bool EmulatorContainer::event(QEvent* e) {
    // Ignore MetaCall and UpdateRequest events, and don't snap in zoom mode.
    if (mEmulatorWindow->isInZoomMode() || e->type() == QEvent::MetaCall ||
        e->type() == QEvent::UpdateRequest) {
        return QScrollArea::event(e);
    }

    if (mEventBuffer.size() < kEventBufferSize) {
        mEventBuffer.push_back(e->type());
    } else {
        // Overwrite the first element and move it to the back to avoid extra
        // allocations.
        mEventBuffer.first() = e->type();
        mEventBuffer.move(0, mEventBuffer.size() - 1);
    }

    // Scan to see if a resize event happened recently
    const auto resizeIt =
            std::find(mEventBuffer.begin(), mEventBuffer.end(), QEvent::Resize);
    if (resizeIt != mEventBuffer.end()) {
        // Determining resize-over is OS specific
        // Do so by scanning the remainder of the event buffer for specific
        // combinations

#ifdef _WIN32
        if (std::find(std::next(resizeIt), mEventBuffer.end(),
                      QEvent::MouseButtonRelease) != mEventBuffer.end()) {
#elif defined(__linux__)
        static constexpr QEvent::Type sequence[] = {QEvent::WindowActivate,
                                                    QEvent::ActivationChange,
                                                    QEvent::FocusIn};
        if (std::search(std::next(resizeIt), mEventBuffer.end(),
                        std::begin(sequence),
                        std::end(sequence)) != mEventBuffer.end()) {
#elif defined(__APPLE__)
        if (e->type() == QEvent::NonClientAreaMouseMove ||
            e->type() == QEvent::Enter || e->type() == QEvent::Leave) {
#endif
            // clear() deallocates internal buffer, but we need it.
            mEventBuffer.erase(mEventBuffer.begin(), mEventBuffer.end());
            mEmulatorWindow->doResize(this->size(), true);
            mIsDraging = false;

            // Kill the resize timer to avoid double resizes.
            stopResizeTimer();
        }
    }

    if (e->type() == QEvent::NonClientAreaMouseButtonRelease) {
        // Tool-window sometimes doesn't resize correctly when moving across displays. As a
        // workaround, we request for a tool-window repaint when the user releases the mouse button
        // after dragging the window.
        mEmulatorWindow->toolWindow()->repaint();
    }

    return QScrollArea::event(e);
}

void EmulatorContainer::changeEvent(QEvent* event) {
#ifdef Q_OS_LINUX
    switch (event->type()) {
        case QEvent::ActivationChange:
            if (!(windowState() & Qt::WindowMinimized)) {
                mEmulatorWindow->leftToolWindow()->setVisible(isVisible());
                mEmulatorWindow->bottomToolWindow()->setVisible(isVisible());
            }
            break;
        default:
            break;
    }
#endif
}

void EmulatorContainer::showWindowMaximized() {
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
    QRect screenGeo = this->screen()->availableGeometry();
#else
    QRect screenGeo = qApp->desktop()->availableGeometry(this);
#endif
    int screenWidth = screenGeo.width();
    int screenheight = screenGeo.height() - titleBarHeight();
    this->move(screenGeo.topLeft());
    mEmulatorWindow->doResize(QSize(screenWidth, screenheight), true);
    mIsDraging = false;
}

int EmulatorContainer::titleBarHeight() {
    return 32;
}

void EmulatorContainer::closeEvent(QCloseEvent* event) {
    // make sure the toolWindow's close button is the only exit point
    // from qt: we could get closeEvent directly from host windowing
    // framework.
    if (mEmulatorWindow->isMainThreadRunning() &&
        !mEmulatorWindow->toolWindow()->closeButtonClicked()) {
        mEmulatorWindow->toolWindow()->on_close_button_clicked();
        event->ignore();
        return;
    }

    slot_hideModalOverlay();
    slot_hideVirtualSceneInfoDialog();
    mEmulatorWindow->closeEvent(event);
    // In embedded mode, sometimes QCoreApplication::quit() doesn't get called,
    // which means the Qt main loop never quits. So let's explicitly call quit()
    // here prevent that situation from occurring.
    if (getConsoleAgents()
                ->settings->android_cmdLineOptions()
                ->qt_hide_window) {
        qApp->quit();
    }
}

void EmulatorContainer::focusInEvent(QFocusEvent* event) {
    if (mModalOverlay) {
        mModalOverlay->raise();
    }
    if (mVirtualSceneInfo) {
        mVirtualSceneInfo->raise();
    }
    mMessages.ifExists([this] { mMessages->raise(); });
    if (mEmulatorWindow->isInZoomMode()) {
        mEmulatorWindow->showZoomIfNotUserHidden();
    }
}

void EmulatorContainer::focusOutEvent(QFocusEvent* event) {
    mEmulatorWindow->focusOutEvent(event);
    QFrame::focusOutEvent(event);
}

void EmulatorContainer::keyPressEvent(QKeyEvent* event) {
    mEmulatorWindow->keyPressEvent(event);
}

void EmulatorContainer::keyReleaseEvent(QKeyEvent* event) {
    mEmulatorWindow->keyReleaseEvent(event);
}

void EmulatorContainer::moveEvent(QMoveEvent* event) {
#ifdef Q_OS_MAC
    QPoint newWinPos = event->pos();
    QRect screenRect = screen()->availableGeometry();
    if (newWinPos.y() < screenRect.y()) {
        newWinPos.setY(screenRect.y());
    }
    move(newWinPos);
#else
    QScrollArea::moveEvent(event);
#endif

    repaint();
    mEmulatorWindow->simulateWindowMoved(event->pos());
    adjustModalOverlayGeometry();
    adjustVirtualSceneDialogGeometry();
    adjustMessagesOverlayGeometry();
}

void EmulatorContainer::mouseReleaseEvent(QMouseEvent* event) {
    QScrollArea::mouseReleaseEvent(event);
    if (event->button() == Qt::LeftButton) {
        mEmulatorWindow->leftToolWindow()->repaint();
        mEmulatorWindow->bottomToolWindow()->repaint();
#ifdef Q_OS_MAC
        QTimer::singleShot(100, this, [&]() {
            mEmulatorWindow->queueSkinEvent(
                    createSkinEvent(kEventScreenChanged));
        });
#endif
    }
}

void EmulatorContainer::resizeEvent(QResizeEvent* event) {
    QScrollArea::resizeEvent(event);
    mEmulatorWindow->simulateZoomedWindowResized(this->viewportSize());
    adjustModalOverlayGeometry();
    adjustVirtualSceneDialogGeometry();
    adjustMessagesOverlayGeometry();

    if (mRotating) {
        // Rotation event also generate a resize, but it shouldn't recalculate
        // the sizes via scaling - scale is already correct, we've rotatated
        // from a correct shape.
        VERBOSE_PRINT(rotation, "Ignored a resize event on rotation");
        mRotating = false;
    } else {
        // To solve some resizing edge cases on OSX/Windows/KDE, start a short
        // timer that will attempt to trigger a resize in case the user's mouse
        // has not entered the window again.
        startResizeTimer();
    }
}

#ifdef __APPLE__
void EmulatorContainer::windowAdoptShow(WId parentWid,
                                        QWidget* subWidget) const {
    Q_ASSERT(subWidget != nullptr);
    subWidget->showNormal();
    WId subWid = subWidget->effectiveWinId();
    subWid = (WId)getNSWindow((void*)subWid);
    if (parentWid && subWid) {
        nsWindowAdopt((void*)parentWid, (void*)subWid);
    }
}
#endif

void EmulatorContainer::showEvent(QShowEvent* event) {
    if (!(windowState() & Qt::WindowMinimized)) {
#ifdef Q_OS_LINUX
        if (!mEmulatorWindow->isWindowMinimized()) {
            // The subwindow won't redraw until the guest screen changes, which
            // may not happen for a minute (when the clock changes), so force a
            // redraw after re-showing the window.
            mEmulatorWindow->queueSkinEvent(createSkinEvent(kEventForceRedraw));
        }
#endif  // Q_OS_LINUX

#ifdef Q_OS_MAC
        WId wid = (WId)getNSWindow((void*)effectiveWinId());
        nsWindowHideWindowButtons((void*)wid);
        windowAdoptShow(wid, mEmulatorWindow->leftToolWindow());
        windowAdoptShow(wid, mEmulatorWindow->bottomToolWindow());
#endif  // Q_OS_MAC

#ifdef Q_OS_WIN
        mEmulatorWindow->leftToolWindow()->show();
        mEmulatorWindow->bottomToolWindow()->show();
#endif  // Q_OS_WIN

        if (mModalOverlay) {
            mModalOverlay->showNormal();
        }
        if (mVirtualSceneInfo) {
            mVirtualSceneInfo->showNormal();
        }
        mMessages.ifExists([&] { mMessages->showNormal(); });
    }
}

void EmulatorContainer::show() {
    // When emulator is running in embedded mode,
    // hide all windows except for extended controls window.
    if (getConsoleAgents()
                ->settings->android_cmdLineOptions()
                ->qt_hide_window) {
        return;
    }
    QScrollArea::show();
}

void EmulatorContainer::showMinimized() {
#ifdef __linux__
    setWindowFlags(windowFlags() | Qt::WindowMinimizeButtonHint);
    showNormal();
#endif  // __linux__
    QScrollArea::showMinimized();
}

void EmulatorContainer::stopResizeTimer() {
    mResizeTimer.stop();
}

QSize EmulatorContainer::viewportSize() const {
    QSize output = this->size();

    QScrollBar* vertical = this->verticalScrollBar();
    output.setWidth(output.width() -
                    (vertical->isVisible() ? vertical->width() : 0));

    QScrollBar* horizontal = this->horizontalScrollBar();
    output.setHeight(output.height() -
                     (horizontal->isVisible() ? horizontal->height() : 0));

    return output;
}

QSize EmulatorContainer::startDragSize() const {
    return mStartDragSize;
}

Ui::OverlayMessageCenter& EmulatorContainer::messageCenter() {
    connect(mMessages.ptr(), SIGNAL(resized()), this,
            SLOT(slot_messagesResized()), Qt::UniqueConnection);
    return mMessages.get();
}

#ifdef __linux__
// X11 doesn't have a getter for current mouse button state. Use the Qt's
// synchronous mouse state tracking that might be a little bit off.
static int numHeldMouseButtons() {
    const auto buttons = QApplication::mouseButtons();
    int numButtons = 0;
    if (buttons & Qt::LeftButton) {
        ++numButtons;
    }
    if (buttons & Qt::RightButton) {
        ++numButtons;
    }
    return numButtons;
}
#endif

void EmulatorContainer::slot_resizeDone() {
    if (mEmulatorWindow->isInZoomMode()) {
        return;
    }

    // Only do a resize if no mouse buttons are held down.
    // A hacky way of determining if the user is still holding down for a
    // resize. This queries the global event state to see if any mouse buttons
    // are held down. If there are, then the user must not be done resizing
    // yet.
    if (numHeldMouseButtons() == 0) {
        mEmulatorWindow->doResize(this->size(), true);
        mIsDraging = false;
    } else {
        startResizeTimer();
    }
}

void EmulatorContainer::slot_showModalOverlay(QString text) {
    slot_hideModalOverlay();
    slot_hideVirtualSceneInfoDialog();
    // When emulator is running in embedded mode,
    // hide all windows except for extended controls window.
    if (getConsoleAgents()
                ->settings->android_cmdLineOptions()
                ->qt_hide_window) {
        return;
    }
    mModalOverlay = new Ui::ModalOverlay(text, this);
    adjustModalOverlayGeometry();
    mModalOverlay->show();

    if (windowState() & Qt::WindowMinimized) {
        mModalOverlay->hide();
    }
}

void EmulatorContainer::slot_hideModalOverlay() {
    if (mModalOverlay) {
        mModalOverlay->hide([](Ui::ModalOverlay* mo) { mo->deleteLater(); });
        mModalOverlay = nullptr;

        if (mShouldCreateVirtualSceneInfo) {
            mShouldCreateVirtualSceneInfo = false;
            slot_showVirtualSceneInfoDialog();
        }
    }
}

void EmulatorContainer::slot_setModalOverlayFunc(
        QString text,
        Ui::ModalOverlay::OverlayButtonFunc f) {
    if (mModalOverlay) {
        mModalOverlay->showButtonFunc(text, std::move(f));
    }
}

void EmulatorContainer::slot_showVirtualSceneInfoDialog() {
    if (mVirtualSceneInfo) {
        return;
    }

    // If there's an existing modal overlay, defer creating the virtual scene
    // info dialog until that is dismissed.
    if (mModalOverlay) {
        mShouldCreateVirtualSceneInfo = true;
    } else {
        mVirtualSceneInfo = new VirtualSceneInfoDialog(this);
        connect(mVirtualSceneInfo, SIGNAL(closeButtonPressed()), this,
                SIGNAL(hideVirtualSceneInfoDialog()));

        adjustVirtualSceneDialogGeometry();

        mVirtualSceneInfo->show();
        if (windowState() & Qt::WindowMinimized) {
            mVirtualSceneInfo->hide();
        }
    }
}

void EmulatorContainer::slot_hideVirtualSceneInfoDialog() {
    if (mVirtualSceneInfo) {
        mVirtualSceneInfo->hide(
                [](VirtualSceneInfoDialog* info) { info->deleteLater(); });
        mVirtualSceneInfo = nullptr;
    }
}

void EmulatorContainer::slot_messagesResized() {
    adjustMessagesOverlayGeometry();
}

void EmulatorContainer::startResizeTimer() {
    // We use a longer timer on Linux because it is not needed on non-KDE
    // systems, so we want it to be less noticeable.
#ifdef __linux__
    mResizeTimer.start(1000);
#else
    mResizeTimer.start(500);
#endif

    if (!mIsDraging) {
        mIsDraging = true;
        mStartDragSize = this->size();
    }
}

void EmulatorContainer::adjustModalOverlayGeometry() {
    if (!mModalOverlay) {
        return;
    }

    auto overlaySize = QSize(std::min(300, width()), std::min(300, height()));
    mModalOverlay->resize(overlaySize, size());
    mModalOverlay->move(
            mapToGlobal(QPoint((width() - mModalOverlay->width()) / 2,
                               (height() - mModalOverlay->height()) / 2)));
}

void EmulatorContainer::adjustVirtualSceneDialogGeometry() {
    if (!mVirtualSceneInfo) {
        return;
    }

    mVirtualSceneInfo->resize(size());
    mVirtualSceneInfo->move(
            mapToGlobal(QPoint((width() - mVirtualSceneInfo->width()) / 2,
                               (height() - mVirtualSceneInfo->height()) / 2)));
}

void EmulatorContainer::adjustMessagesOverlayGeometry() {
    if (!mMessages.hasInstance()) {
        return;
    }

    auto scaleFactor = SizeTweaker::scaleFactor(this).x();
    auto w = std::min<int>(width() - 2 * 30 * scaleFactor,
                           std::max<int>(300 * scaleFactor,
                                         (width() - 2 * 150 * scaleFactor)));
    mMessages->setFixedWidth(w);
    mMessages->adjustSize();
    mMessages->move(mapToGlobal(QPoint()) +=
                    {(width() - mMessages->width()) / 2, 0});
}
