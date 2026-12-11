/*
 *  PICO Hmd Simulator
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

#include <QEvent>
#include <QGestureEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QObject>
#include <QPoint>
#include <QQuaternion>
#include <QTimer>
#include <QVector2D>
#include <QVector3D>
#include <QWheelEvent>

#include <mutex>

class EmulatorQtWindow;
class PicoUiCommandHandle;

class PicoHMDSimulator : public QObject {
    Q_OBJECT
public:
    PicoHMDSimulator(EmulatorQtWindow* emulatorWindow,
                     PicoUiCommandHandle* commandHandle,
                     QObject* parent);
    ~PicoHMDSimulator();

    void handleQtKeyEvent(QKeyEvent* event);
    void handleQtLeaveEvent(QEvent* event);
    void handleQtMouseEvent(QMouseEvent* event);
    void handleQtWheelEvent(QWheelEvent* event);
    void handleGestureEvent(const QGestureEvent& event);

    QVector3D leftEyePosition() const;
    QVector3D rightEyePosition() const;
    QVector3D cameraPosition() const;
    QVector3D spatialPointFromMouse(const QPoint& mousePoint,
                                    const float depth);

    inline QVector3D& hmdPosition() { return mHmdPosition; }
    inline QQuaternion& hmdOrientation() { return mHmdRotation; }
    inline QVector3D& hmdForwardVector() { return mFrontDir; }
    inline QVector3D& hmdRightVector() { return mRightDir; }
    inline QVector3D& hmdUpVector() { return mUpDir; }
    inline float eyeOffset() const { return mEyeOffset; }
    inline float horizontalFov() const { return mHorizontalFov; }
    inline float verticalFov() const { return mVerticalFov; }

    void setEyeOffset(const float offset);
    void setHorizontalFov(const float fov);
    void setVerticalFov(const float fov);
    void setOperationMode(OperationMode newmode);
    OperationMode currentOperationMode() { return mOperationMode; }
    void resetCameraPose();

    // UI-thread automation entry points. Call begin only after request/busy
    // validation; submissions preserve pointer depth and eye/controller state.
    void beginAutomatedPose();
    bool submitAutomatedPose(const QVector3D& position,
                             const QQuaternion& rotation,
                             bool stationary);

private:
    void handleLeftMouseEvent(QMouseEvent* event);
    void handleMiddleMouseEvent(QMouseEvent* event);
    void handleRightMouseEvent(QMouseEvent* event);

    void panCameraView(const QPoint& delta);
    void dollyCameraView(const QPoint& delta);
    void tiltCameraView(const QPoint& delta);
    void orbitCameraView(const QPoint& delta);
    void updateDirectionVectors();
    void resetHelperVariables();

    void sendHmdPoseToGuest(bool force = false,
                            bool resetDependentPose = true,
                            bool stationary = false);
    void updateImuState();
    void startMovementTimer();
    void checkStopMovementTimer();

private slots:
    void updateMovement();

private:
    EmulatorQtWindow* mEmulatorWindow = nullptr;
    PicoUiCommandHandle* mCommandHandle = nullptr;
    QTimer* mMovementTimer = nullptr;

    /* PICO Camera 硬件参数 */
    float mHorizontalFov = 90.f;  // camera horizontal fov, degrees
    float mVerticalFov = 90.f;    // camera vertical fov, degrees
    float mEyeOffset = 0.064f;    // pupillary distance, m

    /* HMD 核心Pose数据 */
    QVector3D mHmdPosition;
    QQuaternion mHmdRotation;
    QVector3D mFrontDir;
    QVector3D mRightDir;
    QVector3D mUpDir;

    /* 操作模式设定 */
    OperationMode mOperationMode = OperationMode::RIGHT_CONTROLLER;
    OperationMode mPreviousMode = OperationMode::RIGHT_CONTROLLER;

    /* 视角移动模式参数 */
    float mViewMoveSpeed = 0.015f;     // HMD movement speed
    float mViewRotationSpeed = 0.02f;  // HMD rotation speed
    double mGestureSensitivity = 0.0;
    double mWheelSensitivity = 0.0;
    QVector2D mTouchpadInput;

    /* 视角旋转模式参数 */
    // CAMERA_ORBIT 模式参数
    float mOrbitPhiAngle = 0.f;
    float mOrbitThetaAngle = 0.f;
    QVector3D mOrbitCenterPoint;
    QQuaternion mOrbitBaseRotation;
    // CAMERA_TILT 模式参数
    float mTiltYawAngle = 0.f;
    float mTiltPitchAngle = 0.f;
    QQuaternion mTiltBaseRotation;

    XrDeviceState mHmdState{};
    XrDeviceState mLastHmdState{};

    QPoint mLastLeftMousePos;
    QPoint mLastMiddleMousePos;
    QPoint mLastRightMousePos;
    Qt::KeyboardModifiers mPressedModifier = Qt::NoModifier;
    QSet<int> mPressedKeys;
    const QSet<int> mMovementKeys{
            Qt::Key_W,    Qt::Key_S,    Qt::Key_A,     Qt::Key_D, Qt::Key_Up,
            Qt::Key_Down, Qt::Key_Left, Qt::Key_Right, Qt::Key_Q, Qt::Key_E};
};