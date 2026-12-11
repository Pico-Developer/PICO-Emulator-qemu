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
#include <QCoreApplication>
#include <QFrame>         // for QFrame
#include <QGuiApplication>
#include <QMoveEvent>     // for QMoveEvent
#include <QObject>        // for QObject
#include <QPoint>         // for QPoint
#include <QScreen>
#include <QScrollBar>     // for QScrollBar
#include <QStyle>         // for QStyle
#include <QStyleFactory>  // for QStyleFactory
#include <QVector2D>      // for QVector2D
#include <algorithm>      // for min, find, max
#include <chrono>         // for high_resolution_clock, milliseconds
#include <ctime>
#include <functional>     // for __base
#include <tuple>          // for tuple
#include <utility>        // for move

#if QT_VERSION < 0x060000
#include <QDesktopWidget>
#endif

#include "android/cmdline-option.h"  // for android_cmdLineOptions
#include "android/console.h"
#include "android/skin/qt/OverlayMessageCenter.h"    // for OverlayMessageCe...
#include "android/skin/qt/SpinnerOverlay.h"          // for SpinnerOverlay
#include "android/skin/qt/VirtualSceneInfoDialog.h"  // for VirtualSceneInfo...
#include "android/skin/qt/emulator-qt-window.h"      // for EmulatorQtWindow
#include "android/skin/qt/extended-pages/common.h"
#include "android/skin/qt/size-tweaker.h"  // for SizeTweaker
#include "android/skin/qt/tool-window.h"   // for ToolWindow
#include "android/utils/debug.h"           // for VERBOSE_PRINT
#include "android/version.h"
#include "host-common/opengles.h"

class QCloseEvent;
class QFocusEvent;
class QKeyEvent;
class QMoveEvent;
class QResizeEvent;
class QScrollBar;
class QShowEvent;
class QStyle;

#if defined(__APPLE__)
#include "android/skin/qt/MacTitlebarHelper.h"
#include "android/skin/qt/mac-native-window.h"  // for getNSWindow, nsW...
#endif

#if defined(_WIN32)
#include "android/skin/qt/windows-native-window.h"
#endif

#ifdef __APPLE__
static void onMacTitleMaxBtnClicked(void* windowPtr, bool isMax) {
    EmulatorContainer* containerWindow = (EmulatorContainer*)windowPtr;
    Q_ASSERT(containerWindow != nullptr);

    if (isMax) {
        containerWindow->setLastWindowRect(containerWindow->geometry());
        containerWindow->showWindowMaximized();
    } else {
        containerWindow->showNormal();
        containerWindow->setGeometry(containerWindow->lastWindowRect());
    }
}

static void onMacTitleCloseBtnClicked(void* windowPtr, bool ismax) {
    EmulatorContainer* containerWindow = (EmulatorContainer*)windowPtr;
    Q_ASSERT(containerWindow != nullptr);
    containerWindow->closeWindow();
}

static bool isWindowSizeNearMaximized(const QSize& candidateSize,
                                      QWidget* window) {
    Q_ASSERT(window != nullptr);

    // macOS window border visual offset
    static constexpr int kBorderMargin = 1;
    const int titleBarHeight =
            window->style()->pixelMetric(QStyle::PM_TitleBarHeight);
    const QRect screenAvailableBounds = window->screen()->availableGeometry();

    const bool isWidthNearMax = candidateSize.width() >=
                                (screenAvailableBounds.width() - kBorderMargin);
    const bool isHeightNearMax =
            candidateSize.height() >=
            (screenAvailableBounds.height() - titleBarHeight - kBorderMargin);

    return (isWidthNearMax || isHeightNearMax);
}

bool EmulatorContainer::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::NonClientAreaMouseButtonDblClick) {
        QMouseEvent* mouseEvent = (QMouseEvent*)event;
        if (mouseEvent && (mouseEvent->buttons() & Qt::LeftButton)) {
            MacTitleBar_TriggerMaxBtnClick(this);
            return true;
        }
    }

    if (event->type() == QEvent::Move) {
        if (!isWindowSizeNearMaximized(size(), this)) {
            mLastWindowRect = this->geometry();
        }
    }
    return QScrollArea::eventFilter(watched, event);
}
#endif

static constexpr int kEventBufferSize = 8;
EmulatorContainer::EmulatorContainer(EmulatorQtWindow* window)
#ifdef __APPLE__
    : mEmulatorWindow(window), mMessages(this) {
    setWidget(window);
    mLastWindowRect = this->geometry();
    this->installEventFilter(this);
#else
    : QScrollAreaWindow("PICO Emulator - " EMULATOR_VERSION_STRING_SHORT),
      mEmulatorWindow(window),
      mMessages(this) {
    setCentralWidget(window);
#endif

#ifdef __APPLE__
    setMinimumSize({500, 500});
    setStyleSheet(
            "QScrollArea{background-color:#232426;}"
            "QScrollArea QWidget#qt_scrollarea_viewport{background-color:"
            "#232426;}");
#else
    setMinimumSize({500, 500 + titleBarHeight()});
#endif
    setFrameShape(QFrame::NoFrame);
    mEventBuffer.reserve(kEventBufferSize);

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
    connect(&mResizeTimer, &QTimer::timeout, this,
            &EmulatorContainer::slot_resizeDone);

    connect(this, &EmulatorContainer::showModalOverlay, this,
            &EmulatorContainer::slot_showModalOverlay);
    connect(this, &EmulatorContainer::hideModalOverlay, this,
            &EmulatorContainer::slot_hideModalOverlay);
    connect(this, &EmulatorContainer::setModalOverlayFunc, this,
            &EmulatorContainer::slot_setModalOverlayFunc);
    connect(this, &EmulatorContainer::showVirtualSceneInfoDialog, this,
            &EmulatorContainer::slot_showVirtualSceneInfoDialog);
    connect(this, &EmulatorContainer::hideVirtualSceneInfoDialog, this,
            &EmulatorContainer::slot_hideVirtualSceneInfoDialog);
    mVsyncPollTimer.setSingleShot(true);
    connect(&mVsyncPollTimer, &QTimer::timeout, this,
            &EmulatorContainer::slot_vsyncPollTimerFired);
    mMaxFps = getMaxFps();
    INFO("EmulatorContainer: init get Max fps: %d", mMaxFps);
    mVsyncFreq = mMaxFps;
    mIsNoAdjustVsync = getConsoleAgents()->settings->android_cmdLineOptions()->no_adjust_vsync;
}

EmulatorContainer::~EmulatorContainer() {
    dinfo("EmulatorContainer::~EmulatorContainer()");
    stopDetect();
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
            mEmulatorWindow->doResize(this->viewportSize(), true);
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
        mEmulatorWindow->leftToolWindow()->repaint();
        mEmulatorWindow->bottomToolWindow()->repaint();
    }

    if (e->type() == QEvent::WindowActivate && mVsyncFreq != mMaxFps) {
        setDisplayVsync(mMaxFps, "window_activate");
    }

    return QScrollArea::event(e);
}

void EmulatorContainer::changeEvent(QEvent* event) {
    QScrollArea::changeEvent(event);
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
    QScreen* targetScreen = nullptr;
    if (frameGeometry().isValid()) {
        targetScreen = QGuiApplication::screenAt(frameGeometry().center());
    }
    if (!targetScreen) {
        targetScreen = this->screen();
    }

    QRect screenGeo = targetScreen->availableGeometry();
    if (!screenGeo.isValid()) {
        if (targetScreen) {
            screenGeo = targetScreen->availableGeometry();
        } else if (this->screen()) {
            screenGeo = this->screen()->availableGeometry();
        }
    }
    move(screenGeo.topLeft());
    int screenWidth = screenGeo.width();
    int screenheight = screenGeo.height() - titleBarHeight();
    mEmulatorWindow->doResize(QSize(screenWidth, screenheight), true);
    mIsDraging = false;
}

int EmulatorContainer::titleBarHeight() const {
#ifdef __APPLE__
    return this->style()->pixelMetric(QStyle::PM_TitleBarHeight);
#endif
    return 32;
}

void EmulatorContainer::runSystemSyncAndAwait(qint64 timeoutMs) {
    // Notify the guest to perform the synchronization operation
    HostCommand hostCmd{HostCommandType::START_SYSTEM_SYNC, 1};
    getConsoleAgents()->picopipe->sendGuestPicoemuContents(
            "emuqtcommand", reinterpret_cast<const uint8_t*>(&hostCmd),
            sizeof(HostCommand));

    // Wait for synchronization to complete or until timeout occurs
    QElapsedTimer timer;
    timer.start();
    while (true) {
        if (mIsSyncFinished.load() || timer.elapsed() > timeoutMs) {
            dinfo("System run sync status: %d, timer.elapsed(): %d",
                  mIsSyncFinished.load(), timer.elapsed());
            break;
        }
        QCoreApplication::processEvents();
    }
}

void EmulatorContainer::closeWindow() {
    // make sure the toolWindow's close button is the only exit point
    // from qt: we could get closeEvent directly from host windowing
    // framework.
    if (mEmulatorWindow->isMainThreadRunning() &&
        !mEmulatorWindow->toolWindow()->closeButtonClicked()) {
        mEmulatorWindow->toolWindow()->on_close_button_clicked();
        return;
    }
}

void EmulatorContainer::closeEvent(QCloseEvent* event) {
    if (mEmulatorWindow->isMainThreadRunning() &&
        !mEmulatorWindow->toolWindow()->closeButtonClicked()) {
        mEmulatorWindow->toolWindow()->on_close_button_clicked();
        return;
    }

    dinfo("EmulatorContainer::closeEvent()");
    stopDetect();
    hideStartupOverlay();
    slot_hideModalOverlay();
    slot_hideVirtualSceneInfoDialog();
    mEmulatorWindow->setHidden(true);
#if ENABLE_HANDTRACKING
    mEmulatorWindow->hideHandTrackingDebugWindow();
#endif
    mEmulatorWindow->closeExtendWindow();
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
    if (mStartupOverlay) {
        mStartupOverlay->raise();
    }
    if (mSpinnerOverlay) {
        mSpinnerOverlay->raise();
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
    QScrollArea::moveEvent(event);
    mEmulatorWindow->simulateWindowMoved(event->pos());
    mEmulatorWindow->leftToolWindow()->dockMainWindow();
    mEmulatorWindow->bottomToolWindow()->dockMainWindow();
    mEmulatorWindow->leftToolWindow()->repaint();
    mEmulatorWindow->bottomToolWindow()->repaint();
    adjustModalOverlayGeometry();
    adjustStartupOverlayGeometry();
    adjustVirtualSceneDialogGeometry();
    adjustMessagesOverlayGeometry();
    notifyScreenMaskGeometryChanged();
}

void EmulatorContainer::mouseReleaseEvent(QMouseEvent* event) {
    QScrollArea::mouseReleaseEvent(event);
    if (event->button() == Qt::LeftButton) {
        mEmulatorWindow->leftToolWindow()->repaint();
        mEmulatorWindow->bottomToolWindow()->repaint();
    }
}

void EmulatorContainer::resizeEvent(QResizeEvent* event) {
    QScrollArea::resizeEvent(event);
    mEmulatorWindow->bottomToolWindow()->dockMainWindow();
    mEmulatorWindow->simulateZoomedWindowResized(this->viewportSize());
    adjustModalOverlayGeometry();
    adjustStartupOverlayGeometry();
    adjustVirtualSceneDialogGeometry();
    adjustMessagesOverlayGeometry();
    notifyScreenMaskGeometryChanged();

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
#ifdef Q_OS_MAC
    if (!mFirstShow) {
        MacTitleBar_ReplaceMaxBtn(this, onMacTitleMaxBtnClicked);
        MacTitleBar_InterceptCloseBtn(this, onMacTitleCloseBtnClicked);
        mFirstShow = true;
    }
#endif

    if (android::base::System::get()->envGet("SHOW_EMULATOR_TOOL_WINDOW") == "1"){
        mEmulatorWindow->toolWindow()->show();
    }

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

        if (mStartupOverlay) {
            mStartupOverlay->showNormal();
        }
        if (mSpinnerOverlay) {
            mSpinnerOverlay->showNormal();
        }
        if (mVirtualSceneInfo) {
            mVirtualSceneInfo->showNormal();
        }
        mMessages.ifExists([&] { mMessages->showNormal(); });
    }
    notifyScreenMaskGeometryChanged();
}

void EmulatorContainer::show() {
    // When emulator is running in embedded mode,
    // hide all windows except for extended controls window.
    if (getConsoleAgents()->settings->android_cmdLineOptions()->qt_hide_window) {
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

QRect EmulatorContainer::contentLocalRect() const {
    const int titleHeight = titleBarHeight();
    QSize size = viewportSize();
    size.setHeight(std::max(0, size.height() - titleHeight));
    return QRect(QPoint(0, titleHeight), size);
}

QRect EmulatorContainer::maskLocalRect() const {
#ifdef __APPLE__
    return rect();
#else
    return contentLocalRect();
#endif
}

QRect EmulatorContainer::toGlobalRect(const QRect& localRect) const {
    return QRect(mapToGlobal(localRect.topLeft()), localRect.size());
}

QRect EmulatorContainer::screenMaskGlobalRect() const {
    return toGlobalRect(maskLocalRect());
}

void EmulatorContainer::notifyScreenMaskGeometryChanged() {
    const QRect rect = screenMaskGlobalRect();
    if (rect == mLastScreenMaskGlobalRect) {
        return;
    }
    mLastScreenMaskGlobalRect = rect;
    emit screenMaskGeometryChanged();
}

QSize EmulatorContainer::startDragSize() const {
    return mStartDragSize;
}

Ui::OverlayMessageCenter& EmulatorContainer::messageCenter() {
    connect(mMessages.ptr(), &Ui::OverlayMessageCenter::resized, this,
            &EmulatorContainer::slot_messagesResized, Qt::UniqueConnection);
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
        mEmulatorWindow->doResize(this->viewportSize(), true);
        mIsDraging = false;
    } else {
        startResizeTimer();
    }
}

void EmulatorContainer::showStartupOverlay(const QString& text) {
    if (getConsoleAgents()->settings->android_cmdLineOptions()->qt_hide_window) {
        return;
    }

    ensureStartupOverlay(text);
    adjustStartupOverlayGeometry();
    if (isVisible() && !(windowState() & Qt::WindowMinimized)) {
        const bool wasVisible = mStartupOverlay->isVisible();
        if (!wasVisible) {
            // Hide the first native show/adopt pass so macOS cannot expose the
            // transient overlay position before the queued geometry adjustment.
            mStartupOverlay->setWindowOpacity(0.0);
        }
        mStartupOverlay->show();
        mStartupOverlay->raise();
        adjustStartupOverlayGeometry();
        mStartupOverlay->setWindowOpacity(1.0);

    }
}

void EmulatorContainer::hideStartupOverlay() {
    if (mStartupOverlay) {
        mStartupOverlay->hideAnimated(
                [](Ui::SpinnerOverlay* so) { so->deleteLater(); });
        mStartupOverlay = nullptr;
    }
}

void EmulatorContainer::ensureSpinnerOverlay(const QString& text) {
    if(!mSpinnerOverlay){
        mSpinnerOverlay = new Ui::SpinnerOverlay(text, this);
    }else{
        mSpinnerOverlay->setText(text);
    }
}

void EmulatorContainer::ensureStartupOverlay(const QString& text) {
    if (!mStartupOverlay) {
        mStartupOverlay = new Ui::SpinnerOverlay(text, this);
        mStartupOverlay->setBackgroundTransparent(true);
        mStartupOverlay->setTextWordWrap(false);
    } else {
        mStartupOverlay->setText(text);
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

    ensureSpinnerOverlay(text);
    adjustModalOverlayGeometry();
    mSpinnerOverlay->showAnimated();
    if (windowState() & Qt::WindowMinimized) {
        mSpinnerOverlay->hide();
    }
}

void EmulatorContainer::slot_hideModalOverlay() {
    if (mSpinnerOverlay) {
        mSpinnerOverlay->hideAnimated(
                [](Ui::SpinnerOverlay* so) { so->deleteLater(); });
        mSpinnerOverlay = nullptr;

        if (mShouldCreateVirtualSceneInfo) {
            mShouldCreateVirtualSceneInfo = false;
            slot_showVirtualSceneInfoDialog();
        }
    }
}

void EmulatorContainer::slot_setModalOverlayFunc(
        QString text,
        Ui::SpinnerOverlay::OverlayButtonFunc f) {
    if (mSpinnerOverlay) {
        mSpinnerOverlay->setActionButton(text, std::move(f));
    }
}

void EmulatorContainer::slot_showVirtualSceneInfoDialog() {
    if (mVirtualSceneInfo) {
        return;
    }

    // If there's an existing modal overlay, defer creating the virtual scene
    // info dialog until that is dismissed.
    if (mSpinnerOverlay) {
        mShouldCreateVirtualSceneInfo = true;
    } else {
        mVirtualSceneInfo = new VirtualSceneInfoDialog(this);
        connect(mVirtualSceneInfo, &VirtualSceneInfoDialog::closeButtonPressed,
                this, &EmulatorContainer::hideVirtualSceneInfoDialog);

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

bool EmulatorContainer::isMinimized() {
    if (windowState() & Qt::WindowMinimized) {
        return true;
    }
    return false;
}

void EmulatorContainer::setDisplayVsync(int vsyncFreq, const char* reason) {
    if (vsyncFreq == mVsyncFreq) {
        return;
    }
    const uint32_t previousFreq = mVsyncFreq;
    HostCommand hostCmd{
        HostCommandType::SET_VSYNC_FREQ,
        vsyncFreq,
    };
    getConsoleAgents()->picopipe->sendGuestPicoemuContents(
            "emuqtcommand", reinterpret_cast<const uint8_t*>(&hostCmd),
            sizeof(hostCmd));
    mVsyncFreq = vsyncFreq;
    dinfo("setDisplayVsync to %d (from=%u reason=%s max=%u enabled=%d "
          "no_adjust=%d active=%d visible=%d minimized=%d)",
          vsyncFreq, previousFreq, reason, mMaxFps, mIsVsyncAdjustEnabled,
          mIsNoAdjustVsync, isActiveWindow(), isVisible(), isMinimized());
}

void EmulatorContainer::dealWithMaxFps(int obscured_state) {
    if (obscured_state == PARTIAL_OBSCURED_STATE) {
        mPartialObscuredCount++;
        mFullyObscuredCount = 0;
        if (mPartialObscuredCount >= WAIT_TIMES_COUNT) {
            mPartialObscuredCount = 0;
            setDisplayVsync(MID_FPS, "partial_debounce");
        }
    } else if (obscured_state == FULLY_OBSCURED_STATE) {
        mFullyObscuredCount++;
        mPartialObscuredCount = 0;
        if (mFullyObscuredCount >= WAIT_TIMES_COUNT) {
            mFullyObscuredCount = 0;
            setDisplayVsync(MIN_FPS, "full_debounce");
        }
    } else {
        mPartialObscuredCount = 0;
        mFullyObscuredCount = 0;
    }
}

void EmulatorContainer::dealWithMidFps(int obscured_state) {
    if (obscured_state == FULLY_OBSCURED_STATE) {
        mFullyObscuredCount++;
        mPartialObscuredCount = 0;
        if (mFullyObscuredCount >= WAIT_TIMES_COUNT) {
            mFullyObscuredCount = 0;
            setDisplayVsync(MIN_FPS, "full_debounce");
        }
    } else if (obscured_state == NO_OBSCURED_STATE || obscured_state == INVALID_STATE) {
        mPartialObscuredCount = 0;
        mFullyObscuredCount = 0;
        setDisplayVsync(mMaxFps,
                        obscured_state == INVALID_STATE ? "invalid_state"
                                                       : "uncovered");
    } else {
        mPartialObscuredCount = 0;
        mFullyObscuredCount = 0;
    }
}

void EmulatorContainer::dealWithMinFps(int obscured_state) {
    if (obscured_state == PARTIAL_OBSCURED_STATE) {
        setDisplayVsync(MID_FPS, "partial_recovery");
    } else if (obscured_state == NO_OBSCURED_STATE || obscured_state == INVALID_STATE) {
        setDisplayVsync(mMaxFps,
                        obscured_state == INVALID_STATE ? "invalid_recovery"
                                                       : "uncovered_recovery");
    }
    mPartialObscuredCount = 0;
    mFullyObscuredCount = 0;
}

void EmulatorContainer::slot_vsyncPollTimerFired() {
    if (!mIsVsyncAdjustEnabled || mIsNoAdjustVsync) {
        return;
    }
#ifdef __APPLE__
    onObscureStateReceived(calculateObscureState((void*)winId()));
    mVsyncPollTimer.start(WAIT_INTERVAL_MS);
#endif
#ifdef _WIN32
    int obscured_state = getWindowObscurationState((void*)this->winId());
    if (mVsyncFreq == mMaxFps) {
        dealWithMaxFps(obscured_state);
    } else if (mVsyncFreq == MID_FPS) {
        dealWithMidFps(obscured_state);
    } else if (mVsyncFreq == MIN_FPS) {
        dealWithMinFps(obscured_state);
    }
    mVsyncPollTimer.start(WAIT_INTERVAL_MS);
#endif
}

void EmulatorContainer::onObscureStateReceived(int obscured_state) {
#ifdef __APPLE__
    if (!mIsVsyncAdjustEnabled || mIsNoAdjustVsync) {
        return;
    }
    if (mVsyncFreq == mMaxFps) {
        dealWithMaxFps(obscured_state);
    } else if (mVsyncFreq == MID_FPS) {
        dealWithMidFps(obscured_state);
    } else if (mVsyncFreq == MIN_FPS) {
        dealWithMinFps(obscured_state);
    }
#endif
}

void EmulatorContainer::startDetect() {
    mPartialObscuredCount = 0;
    mFullyObscuredCount = 0;
#ifdef __APPLE__
    // Preserve the first check after the startup delay and one poll interval.
    mVsyncPollTimer.start(DETECT_DELAY_MS + WAIT_INTERVAL_MS);
#elif defined(_WIN32)
    mVsyncPollTimer.start(DETECT_DELAY_MS);
#endif
}

void EmulatorContainer::stopDetect() {
    mVsyncPollTimer.stop();
    mIsVsyncAdjustEnabled = false;
    mPartialObscuredCount = 0;
    mFullyObscuredCount = 0;
}

void EmulatorContainer::setVsyncAdjustEnabled(bool enabled) {
    if (mIsNoAdjustVsync) {
        dinfo("%s to %d, but no_adjust_vsync is set", __func__, enabled);
        return;
    }
    if (mIsVsyncAdjustEnabled == enabled) {
        dinfo("%s to %d, but it is already %d", __func__, enabled, mIsVsyncAdjustEnabled);
        return;
    }
    mIsVsyncAdjustEnabled = enabled;
    if (enabled) {
        dinfo("%s start detect", __func__);
        startDetect();
    } else {
        dinfo("%s stop detect", __func__);
        stopDetect();
        setDisplayVsync(mMaxFps, "guest_disable");
    }
}

void EmulatorContainer::adjustModalOverlayGeometry() {
    if (!mSpinnerOverlay) {
        return;
    }

    mSpinnerOverlay->move(
            mapToGlobal(QPoint((width() - mSpinnerOverlay->width()) / 2,
                               (height() - mSpinnerOverlay->height()) / 2)));
}

void EmulatorContainer::adjustStartupOverlayGeometry() {
    if (!mStartupOverlay) {
        return;
    }

    mStartupOverlay->move(
            mapToGlobal(QPoint((width() - mStartupOverlay->width()) / 2,
                               (height() - mStartupOverlay->height()) / 2)));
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
#ifdef __APPLE__
    constexpr int kTopInset = 0;
#else
    constexpr int kTopInset = 32;
#endif
    mMessages->move(mapToGlobal(QPoint()) +=
                    {(width() - mMessages->width()) / 2, kTopInset});
}
