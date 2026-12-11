/*
 *  PICO EyeHand Simulator
 *
 * Copyright (c) 2024 ByteDance Ltd.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#pragma once

#include "android/skin/qt/pico-common.h"
#include "android/skin/qt/pico-left-right-drag.h"

#include <QEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QObject>
#include <QQuaternion>
#include <QVector3D>

class EmulatorQtWindow;
class PicoUiCommandHandle;

class PicoEyeHandSimulator : public QObject {
    Q_OBJECT
public:
    enum class TwoHandedCenterMode {
        ViewCenter,
        MousePosition,
    };

    PicoEyeHandSimulator(EmulatorQtWindow* emulatorWindow,
                         PicoUiCommandHandle* commandHandle,
                         QObject* parent);
    ~PicoEyeHandSimulator();

    void handleQtKeyEvent(QKeyEvent* event);
    void handleQtLeaveEvent(QEvent* event);
    void handleQtMouseEvent(QMouseEvent* event);

    void resetEyePose();
    void resetLocalTransform();
    void forwardHomeEvent(bool down);
    void onGazeRotation(const QPoint& pos,
                        bool usePointerDepth = false,
                        float upOffsetMeters = 0.0f,
                        int handType = 1);
    void onHandPinchGesture(const QPoint& pos,
                            bool down,
                            int64_t handType = 1,
                            bool isMediapipe = false);
    void setTwoHandedCenterMode(TwoHandedCenterMode mode);
    TwoHandedCenterMode twoHandedCenterMode() const;
private:
    // Exit two-hand gesture mode and ensure any active pinch is released.
    void exitTwoHandGestureMode();
    // Two-hand mode is considered valid only when the chord is still pressed
    // and the overlay is still visible.
    bool isTwoHandGestureModeValid(Qt::KeyboardModifiers modifiers) const;
    // Enter two-hand gesture mode and show overlay at the given mouse position.
    void enterTwoHandGestureMode(const QPoint& mousePos);
    void onTwoHandedPinchGesture(const QPoint& pos, bool down);
    QPoint resolveTwoHandedCenter(const QPoint& mousePos) const;

private:
    EmulatorQtWindow* mEmulatorWindow = nullptr;
    PicoUiCommandHandle* mCommandHandle = nullptr;
    bool mIsTwoHandGestureMode = false;
    TwoHandedCenterMode mTwoHandedCenterMode =
            TwoHandedCenterMode::MousePosition;

    QPoint mLastMousePos;
    QPoint mTwoHandedCenterPos;
    LeftRightDragContext mLeftRightDrag;
    EyeTrackResult mEyePose;
    HandStateResult mHandState;
};
