/*
 *  PICO Controller Simulator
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
#include <QHash>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QObject>
#include <QQuaternion>
#include <QSet>
#include <QString>
#include <QVector3D>
#include <QVector>

class ControllerSettingPage;
class EmulatorQtWindow;
class PicoUiCommandHandle;

class PicoControllerSimulator : public QObject {
    Q_OBJECT
public:
    PicoControllerSimulator(EmulatorQtWindow* emulatorWindow,
                            PicoUiCommandHandle* commandHandle,
                            QObject* parent);
    ~PicoControllerSimulator();

    void handleQtKeyEvent(QKeyEvent* event);
    void handleQtLeaveEvent(QEvent* event);
    void handleQtMouseEvent(QMouseEvent* event);

    void forwardControllerKey(int32_t handle, int32_t keycode, int32_t value);
    void resetControllerPose();
    void resetLocalTransform();

private:
    void handleLeftMouseEvent(QMouseEvent* event);
    void handleNoButtonMouseEvent(QMouseEvent* event);

    void rotateControllerRay(const QPoint& point);

    void sendControllerPoseToGuest(int32_t handle);
    void sendControllerKeyToGuest(int32_t handle,
                                  int32_t keycode,
                                  int32_t value);
    void updateImuState();
    void processKeyUserMapping(QKeyEvent* event);
    void processKeyDefault(QKeyEvent* event);
    void updateJoystickState(int32_t handle);
    void moveControllerFreely(QKeyEvent* event);
    void readKeyMap();
    void readRayOffset();

private:
    ControllerSettingPage* mControllerSettingPage = nullptr;
    EmulatorQtWindow* mEmulatorWindow = nullptr;
    PicoUiCommandHandle* mCommandHandle = nullptr;

    QVector3D mControllerPosition;
    QQuaternion mControllerOrientation;
    XrDeviceState mControllerState;
    LeftRightDragContext mLeftRightDrag;
    XrDeviceState mLastControllerState;
    int mLeftReleaseGeneration = 0;

    // default joystick value: [0]left [1]right
    QVector<int> controllerJoystickX = {128, 128};
    QVector<int> controllerJoystickY = {128, 128};
    /** key: physical keycode value: L/R, real code */
    QHash<int, QPair<int, int>> mHashKeyMap;
    /** key: L/R(0 or 1) value: offset */
    QHash<int, int> mHashRayOffset;

    QSet<int> mPressedKeys;
    QPoint mLastMousePos;
    QString mKeyMappingFilePath;
};
