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

#pragma once

#include <qcoreevent.h>   // for QEvent::Type, QEvent (ptr ...
#include <qobjectdefs.h>  // for Q_OBJECT, signals, slots
#include <QElapsedTimer>  // for QElapsedTimer
#include <QEvent>         // for QEvent
#include <QList>          // for QList
#include <QRect>          // for QRect
#include <QScrollArea>    // for QScrollArea
#include <QSize>          // for QSize
#include <QString>        // for QString
#include <QThread>        // for QThread
#include <QTimer>         // for QTimer
#include <atomic>         // for atomic

#include "aemu/base/memory/OnDemand.h"  // for OnDemand
#include "android/emulation/vsync_config.h"
#include "android/skin/qt/OverlayMessageCenter.h"
#include "android/skin/qt/SpinnerOverlay.h"
#include "android/skin/qt/qscrollareawindow.h"
#include "android/skin/qt/vsync-adjust.h"

class EmulatorQtWindow;
class QCloseEvent;
class QFocusEvent;
class QKeyEvent;
class QMoveEvent;
class QObject;
class QResizeEvent;
class QShowEvent;
class QSize;
class QString;
class QWidget;
class VirtualSceneInfoDialog;

#ifdef __APPLE__
class EmulatorContainer : public QScrollArea {
#else
class EmulatorContainer : public QScrollAreaWindow {
#endif
    Q_OBJECT
public:
    explicit EmulatorContainer(EmulatorQtWindow* window);
    virtual ~EmulatorContainer();

    void changeEvent(QEvent* event) override;
    void closeEvent(QCloseEvent* event) override;
    bool event(QEvent* e) override;
    void focusInEvent(QFocusEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void keyReleaseEvent(QKeyEvent* event) override;
    void moveEvent(QMoveEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;

    void show();
    void showMinimized();
#ifdef __APPLE__
    void showWindowMaximized();
    void closeWindow();
    void windowAdoptShow(WId parentWid, QWidget* subWidget) const;
    bool eventFilter(QObject* watched, QEvent* event) override;
#else
    void showWindowMaximized() override;
    void closeWindow() override;
#endif
    int titleBarHeight() const;
    void stopResizeTimer();
    QSize viewportSize() const;
    QSize startDragSize() const;
    QRect screenMaskGlobalRect() const;

    void prepareForRotation() { mRotating = true; }
    Ui::OverlayMessageCenter& messageCenter();

    void setSystemSyncStatus(bool finished) { mIsSyncFinished.store(finished); }
    void runSystemSyncAndAwait(qint64 timeoutMs = 300);
    void startDetect();
    void stopDetect();
    void setVsyncAdjustEnabled(bool enabled);
    QRect lastWindowRect() const { return mLastWindowRect; }
    void setLastWindowRect(const QRect& newWindowRect) {
        mLastWindowRect = newWindowRect;
    }
    void showStartupOverlay(const QString& text);
    void hideStartupOverlay();

public slots:
    void onObscureStateReceived(int obscured_state);
signals:
    void showModalOverlay(QString text);
    void hideModalOverlay();
    void setModalOverlayFunc(QString text,
                             Ui::SpinnerOverlay::OverlayButtonFunc func);
    void showVirtualSceneInfoDialog();
    void hideVirtualSceneInfoDialog();
    void screenMaskGeometryChanged();

private slots:
    void slot_resizeDone();
    void slot_showModalOverlay(QString text);
    void slot_hideModalOverlay();
    void slot_setModalOverlayFunc(QString text,
                                  Ui::SpinnerOverlay::OverlayButtonFunc func);
    void slot_showVirtualSceneInfoDialog();
    void slot_hideVirtualSceneInfoDialog();
    void slot_messagesResized();
    void slot_vsyncPollTimerFired();
private:
    QRect contentLocalRect() const;
    QRect maskLocalRect() const;
    QRect toGlobalRect(const QRect& localRect) const;
    void ensureSpinnerOverlay(const QString& text);
    void ensureStartupOverlay(const QString& text);
    void startResizeTimer();
    void adjustModalOverlayGeometry();
    void adjustStartupOverlayGeometry();
    void adjustVirtualSceneDialogGeometry();
    void adjustMessagesOverlayGeometry();
    void notifyScreenMaskGeometryChanged();
    bool isMinimized();
    void setDisplayVsync(int vsyncFreq, const char* reason);
    void dealWithMaxFps(int obscured_state);
    void dealWithMidFps(int obscured_state);
    void dealWithMinFps(int obscured_state);
#ifdef __linux__
    int getWindowObscurationState(void* id) { return 0; }
#endif

    EmulatorQtWindow* mEmulatorWindow;
    Ui::SpinnerOverlay* mSpinnerOverlay = nullptr;
    Ui::SpinnerOverlay* mStartupOverlay = nullptr;
    VirtualSceneInfoDialog* mVirtualSceneInfo = nullptr;
    bool mShouldCreateVirtualSceneInfo = false;
    bool mVirtualSceneWindowShown = false;
    android::base::MemberOnDemandT<Ui::OverlayMessageCenter, QWidget*>
            mMessages;
    QList<QEvent::Type> mEventBuffer;
    QTimer mResizeTimer;
    bool mRotating = false;

    bool mIsDraging = false;
    QSize mStartDragSize;
    QTimer mVsyncPollTimer;
    uint32_t mMaxFps;
    uint32_t mVsyncFreq;
    uint32_t mPartialObscuredCount = 0;
    uint32_t mFullyObscuredCount = 0;

    std::atomic<bool> mIsSyncFinished = {false};
    bool mIsVsyncAdjustEnabled = false;
    bool mIsNoAdjustVsync = false;
    QRect mLastWindowRect;
    QRect mLastScreenMaskGlobalRect;
    bool mFirstShow = false;
};
