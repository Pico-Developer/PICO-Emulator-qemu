/*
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
#include "android/skin/qt/pico-hmd-simulator.h"

#include "android/skin/qt/emulator-qt-window.h"
#if ENABLE_HANDTRACKING
#include "android/skin/qt/handtracking/HandRuntimeConfig.h"
#endif
#include "android/skin/qt/pico-controller-simulator.h"
#include "android/skin/qt/pico-eyehand-simulator.h"
#include "android/skin/qt/pico-ui-command-handle.h"

#ifndef DEBUG
#define DEBUG 1
#endif

#if DEBUG
#include "android/utils/debug.h"
#define D(...) VERBOSE_PRINT(surface, __VA_ARGS__)
#else
#define D(...) ((void)0)
#endif

#include <QTimer>

#include <chrono>
#include <cmath>
#include <memory>

static constexpr std::int64_t kMinFrameIntervalMs = 10;  // 10ms = 100FPS
static constexpr float kOrbitRadius = 2.f;
static const QVector3D kGlobalReferencePos = QVector3D(0.f, 0.f, 0.f);
static const QQuaternion kGlobalReferenceRot = QQuaternion(1.f, 0.f, 0.f, 0.f);
static const QVector3D kGlobalReferenceFront = QVector3D(0.f, 0.f, -1.f);
static const QVector3D kGlobalReferenceRight = QVector3D(1.f, 0.f, 0.f);
static const QVector3D kGlobalReferenceUp = QVector3D(0.f, 1.f, 0.f);

PicoHMDSimulator::PicoHMDSimulator(EmulatorQtWindow* emulatorWindow,
                                   PicoUiCommandHandle* commandHandle,
                                   QObject* parent)
    : QObject(parent),
      mEmulatorWindow(emulatorWindow),
      mCommandHandle(commandHandle),
      mHmdPosition(0.f, 0.f, 0.f),
      mHmdRotation(1.f, 0.f, 0.f, 0.f),
      mFrontDir(0.f, 0.f, -1.f),
      mRightDir(1.f, 0.f, 0.f),
      mUpDir(0.f, 1.f, 0.f) {
    // Initialize Camera Parameters​
    if (getConsoleAgents()->emu->isSwanRom()) {
        // Swan Emulator XrRuntime fov is 80
        mHorizontalFov = 80.0f;
        mVerticalFov = 80.0f;
        mEyeOffset = 0.064f;
    } else {
        // Sparrow Emulator XrRuntime fov is 90
        mHorizontalFov = 90.0f;
        mVerticalFov = 90.0f;
        mEyeOffset = 0.064f;
    }
    resetHelperVariables();
    // Initialize movement timer
    mMovementTimer = new QTimer(this);
    mMovementTimer->setTimerType(Qt::PreciseTimer);
    mMovementTimer->setInterval(kMinFrameIntervalMs);
    QObject::connect(mMovementTimer, &QTimer::timeout, this,
                     &PicoHMDSimulator::updateMovement);
}

PicoHMDSimulator::~PicoHMDSimulator() {}

void PicoHMDSimulator::handleQtKeyEvent(QKeyEvent* event) {
    if (event->isAutoRepeat())
        return;

    const int key = event->key();
    if (event->type() == QEvent::KeyPress) {
        if (mMovementKeys.contains(key)) {
            mPressedKeys.insert(key);
            startMovementTimer();
        }
    } else if (event->type() == QEvent::KeyRelease) {
        if (mMovementKeys.contains(key)) {
            mPressedKeys.remove(key);
            checkStopMovementTimer();
        }
    }
}

void PicoHMDSimulator::handleQtLeaveEvent(QEvent* event) {
    // Stop movement timer when mouse leave window
    if (!mPressedKeys.isEmpty()) {
        mPressedKeys.clear();
        mMovementTimer->stop();
    }

    auto copiedModifier = mPressedModifier;
    if (copiedModifier == Qt::NoModifier) {
        return;
    }
    // Release modifier key event when mouse leave window
    std::unique_ptr<QMouseEvent> tmpEvent = std::make_unique<QMouseEvent>(
            QEvent::MouseButtonRelease, mLastLeftMousePos, Qt::LeftButton,
            Qt::LeftButton, copiedModifier);
    handleLeftMouseEvent(tmpEvent.get());

    mPressedModifier = Qt::NoModifier;
}

void PicoHMDSimulator::handleQtMouseEvent(QMouseEvent* event) {
    // Ignore mouse events that are not synthesized by the user
    if (event->source() == Qt::MouseEventSynthesizedByApplication) {
        return;
    }
    // For mouse movement events, the return value of event->button() is always
    // Qt::NoButton. need to use event->buttons() to determine which buttons are
    // currently pressed
    if ((event->buttons() & Qt::LeftButton) &&
        (event->buttons() & Qt::RightButton)) {
        if (event->type() == QEvent::MouseButtonPress &&
            event->button() == Qt::LeftButton) {
            handleLeftMouseEvent(event);
            mLastLeftMousePos = event->pos();
            mLastRightMousePos = event->pos();
        } else if (event->type() == QEvent::MouseButtonPress &&
                   event->button() == Qt::RightButton) {
            handleRightMouseEvent(event);
            mLastLeftMousePos = event->pos();
            mLastRightMousePos = event->pos();
        } else if (event->type() == QEvent::MouseMove) {
            mLastLeftMousePos = event->pos();
            handleRightMouseEvent(event);
        }
    } else if (event->button() == Qt::LeftButton ||
        (event->type() == QEvent::MouseMove &&
         event->buttons() == Qt::LeftButton)) {
        handleLeftMouseEvent(event);
    } else if (event->button() == Qt::MiddleButton ||
               (event->type() == QEvent::MouseMove &&
                event->buttons() == Qt::MiddleButton)) {
        handleMiddleMouseEvent(event);
    } else if (event->button() == Qt::RightButton ||
               (event->type() == QEvent::MouseMove &&
                event->buttons() == Qt::RightButton)) {
        handleRightMouseEvent(event);
    }
}

void PicoHMDSimulator::handleQtWheelEvent(QWheelEvent* event) {
    if (event->source() == Qt::MouseEventNotSynthesized) {
        // This event come from the user's real operation on mouse wheel
        const double wheelDelta = event->angleDelta().y() / 120.0;
        if ((wheelDelta * mWheelSensitivity < 0) &&
            (mWheelSensitivity != 0.0)) {
            // Reverse velocity direction instantly with 50% momentum retained
            mWheelSensitivity = qBound(
                    -0.03, -mWheelSensitivity * 0.5 + wheelDelta * 0.01, 0.03);
        } else {
            mWheelSensitivity =
                    qBound(-0.03, mWheelSensitivity + wheelDelta * 0.01, 0.03);
        }

        mHmdPosition += mWheelSensitivity * mFrontDir;
        mTouchpadInput = QVector2D(0, 0);
    } else if (event->source() == Qt::MouseEventSynthesizedBySystem) {
        // This event come from the touchpad synthesis
        const QVector2D rawInput(event->pixelDelta().x(),
                                 event->pixelDelta().y());
        const double lerpFactor = 0.35;
        mTouchpadInput = mTouchpadInput * (1 - lerpFactor) +
                         rawInput * lerpFactor * 0.0075;
        mTouchpadInput.setX(qBound(-0.02f, mTouchpadInput.x(), 0.02f));
        mTouchpadInput.setY(qBound(-0.02f, mTouchpadInput.y(), 0.02f));

        mHmdPosition -= mTouchpadInput.x() * mRightDir;
        mHmdPosition += mTouchpadInput.y() * mUpDir;
        mWheelSensitivity = 0;
    }
    mOrbitCenterPoint = mHmdPosition + kOrbitRadius * mFrontDir;
    sendHmdPoseToGuest();
}

void PicoHMDSimulator::handleGestureEvent(const QGestureEvent& event) {
    if (QPinchGesture* pinch =
                static_cast<QPinchGesture*>(event.gesture(Qt::PinchGesture))) {
        // Check if the scale factor has changed
        if (pinch->changeFlags() & QPinchGesture::ScaleFactorChanged) {
            double speedFactor = pinch->scaleFactor() - 1.0;
            double targetSpeed = speedFactor * 1.0;  // 灵敏度调整

            double lerpFactor = 0.35;
            mGestureSensitivity = mGestureSensitivity * (1 - lerpFactor) +
                                  targetSpeed * lerpFactor;
            mGestureSensitivity = qBound(-0.075, mGestureSensitivity, 0.075);

            mHmdPosition += mGestureSensitivity * mFrontDir;
            mOrbitCenterPoint = mHmdPosition + kOrbitRadius * mFrontDir;
            sendHmdPoseToGuest();
            mGestureSensitivity *= 0.92;
        }
        if (pinch->state() == Qt::GestureFinished ||
            pinch->state() == Qt::GestureCanceled) {
            mGestureSensitivity = 0.0;
        }
    }
}

QVector3D PicoHMDSimulator::leftEyePosition() const {
    return mHmdPosition - mRightDir * mEyeOffset / 2.0f;
}

QVector3D PicoHMDSimulator::rightEyePosition() const {
    return mHmdPosition + mRightDir * mEyeOffset / 2.0f;
}

QVector3D PicoHMDSimulator::cameraPosition() const {
    if (mCommandHandle->displayMode() == DisplayMode::RIGHT_EYE) {
        return rightEyePosition();
    } else if (mCommandHandle->displayMode() == DisplayMode::LEFT_EYE) {
        return leftEyePosition();
    }
}

QVector3D PicoHMDSimulator::spatialPointFromMouse(const QPoint& mousePoint,
                                                  const float depth) {
    const QPoint windowCenter = QPoint(mEmulatorWindow->width() / 2.0,
                                       mEmulatorWindow->height() / 2.0);
    // Calculate normalized viewport coordinates [-1, 1]
    const float normalizedX =
            static_cast<float>(mousePoint.x() - windowCenter.x()) /
            mEmulatorWindow->width();
    const float normalizedY =
            static_cast<float>(windowCenter.y() - mousePoint.y()) /
            mEmulatorWindow->height();  // Inverted Y
    // Precompute tangent values for FOV calculations
    const float halfHorizRadians = qDegreesToRadians(mHorizontalFov / 2.0f);
    const float halfVertRadians = qDegreesToRadians(mVerticalFov / 2.0f);
    const float horizScale = tan(halfHorizRadians) * depth * 2.0f;
    const float vertScale = tan(halfVertRadians) * depth * 2.0f;
    // Calculate view-space offsets
    QVector3D viewOffsetX = horizScale * normalizedX * mRightDir;
    QVector3D viewOffsetY = vertScale * normalizedY * mUpDir;
    // Calculate target point in 3D space
    const QVector3D viewPlaneCenter = cameraPosition() + depth * mFrontDir;
    const QVector3D viewPlaneTarget =
            viewPlaneCenter + viewOffsetX + viewOffsetY;
    return viewPlaneTarget;
}

void PicoHMDSimulator::setEyeOffset(const float offset){
    mEyeOffset = offset;
}

void PicoHMDSimulator::setHorizontalFov(const float fov){
    mHorizontalFov = fov;
}

void PicoHMDSimulator::setVerticalFov(const float fov){
    mVerticalFov = fov;
}

void PicoHMDSimulator::setOperationMode(OperationMode newmode) {
    // 只有Tilt->Orbit 才需要重置Orbit的辅助方向变量
    if (mOperationMode == OperationMode::CAMERA_TILT &&
        newmode == OperationMode::CAMERA_ORBIT) {
        mOrbitBaseRotation = mHmdRotation;
        mOrbitPhiAngle = 0.f;
        mOrbitThetaAngle = 0.f;
    }
    // 只有Orbit->Tilt 才需要重置Tilt的辅助变量
    if (mOperationMode == OperationMode::CAMERA_ORBIT &&
        newmode == OperationMode::CAMERA_TILT) {
        mTiltBaseRotation = mHmdRotation;
        mTiltYawAngle = 0.f;
        mTiltPitchAngle = 0.f;
    }
    // 更新当前模式
    mOperationMode = newmode;
}

void PicoHMDSimulator::resetCameraPose() {
    D("%s\n", __func__);
    mHmdPosition = QVector3D(0.f, 0.f, 0.f);
    mHmdRotation = QQuaternion(1.f, 0.f, 0.f, 0.f);
    mFrontDir = QVector3D(0.f, 0.f, -1.f);
    mUpDir = QVector3D(0.f, 1.f, 0.f);
    mRightDir = QVector3D(1.f, 0.f, 0.f);

    resetHelperVariables();
    sendHmdPoseToGuest();
    setOperationMode(mOperationMode);
}

void PicoHMDSimulator::handleLeftMouseEvent(QMouseEvent* event) {
    if (event->type() == QEvent::MouseButtonPress) {
        // 先记录当前按钮锁定的操作模式，再根据快捷键切换至对应操作模式
        if (event->modifiers() != Qt::NoModifier) {
            {
                mPressedModifier = event->modifiers();
            }
            mPreviousMode = mOperationMode;
        }
        switch (event->modifiers()) {
            case Qt::ShiftModifier: {
                setOperationMode(OperationMode::CAMERA_PAN);
                break;
            }
            case Qt::ControlModifier: {
                setOperationMode(OperationMode::CAMERA_TILT);
                break;
            }
            case Qt::AltModifier: {
                setOperationMode(OperationMode::CAMERA_ORBIT);
                break;
            }
            default:
                break;
        }
    } else if (event->type() == QEvent::MouseMove) {
        // 防止移动时释放修饰键，引起状态异常
        auto copiedModifier = mPressedModifier;
        if (event->modifiers() == Qt::NoModifier &&
            copiedModifier != Qt::NoModifier) {
            std::unique_ptr<QMouseEvent> tmpEvent =
                    std::make_unique<QMouseEvent>(
                            QEvent::MouseButtonRelease, mLastLeftMousePos,
                            Qt::LeftButton, Qt::LeftButton, copiedModifier);
            handleLeftMouseEvent(tmpEvent.get());
        }
        switch (mOperationMode) {
            case OperationMode::CAMERA_PAN: {
                panCameraView(event->pos() - mLastLeftMousePos);
                break;
            }
            case OperationMode::CAMERA_DOLLY: {
                dollyCameraView(event->pos() - mLastLeftMousePos);
                break;
            }
            case OperationMode::CAMERA_TILT: {
                tiltCameraView(event->pos() - mLastLeftMousePos);
                break;
            }
            case OperationMode::CAMERA_ORBIT: {
                orbitCameraView(event->pos() - mLastLeftMousePos);
                break;
            }
            default:
                break;
        }
    } else if (event->type() == QEvent::MouseButtonRelease) {
        // 释放快捷键，恢复为按钮锁定的操作模式
        auto copiedModifier = mPressedModifier;
        if (copiedModifier != Qt::NoModifier) {
            mPressedModifier = Qt::NoModifier;
            setOperationMode(mPreviousMode);
        }
    }
    mLastLeftMousePos = event->pos();
}

void PicoHMDSimulator::handleMiddleMouseEvent(QMouseEvent* event) {
    if (event->type() == QEvent::MouseMove) {
        panCameraView(event->pos() - mLastMiddleMousePos);
    }
    mLastMiddleMousePos = event->pos();
}

void PicoHMDSimulator::handleRightMouseEvent(QMouseEvent* event) {
    static bool rightButtonPressed = false;
    switch (event->type()) {
        case QEvent::MouseButtonPress: {
            rightButtonPressed = true;
            mPreviousMode = mOperationMode;
            setOperationMode(OperationMode::CAMERA_TILT);
            break;
        }
        case QEvent::MouseMove: {
            if (!rightButtonPressed) {
                break;
            }
            tiltCameraView(event->pos() - mLastRightMousePos);
            break;
        }
        case QEvent::MouseButtonRelease: {
            rightButtonPressed = false;
            setOperationMode(mPreviousMode);
            break;
        }
        default:
            break;
    }
    mLastRightMousePos = event->pos();
}

void PicoHMDSimulator::panCameraView(const QPoint& delta) {
    mHmdPosition -= delta.x() * mViewMoveSpeed * mRightDir / 5.f;
    mHmdPosition += delta.y() * mViewMoveSpeed * mUpDir / 5.f;
    mOrbitCenterPoint = mHmdPosition + kOrbitRadius * mFrontDir;
    sendHmdPoseToGuest();
}

void PicoHMDSimulator::dollyCameraView(const QPoint& delta) {
    mHmdPosition -= delta.x() * mViewMoveSpeed * mRightDir / 5.f;
    mHmdPosition += delta.y() * mViewMoveSpeed * mFrontDir / 5.f;
    mOrbitCenterPoint = mHmdPosition + kOrbitRadius * mFrontDir;
    sendHmdPoseToGuest();
}

void PicoHMDSimulator::tiltCameraView(const QPoint& delta) {
    // Update the tilt angle
    if (std::abs(delta.x()) >= std::abs(delta.y())) {
        mTiltYawAngle -= delta.x() * mViewRotationSpeed * 5.f;
    } else {
        mTiltPitchAngle -= delta.y() * mViewRotationSpeed * 5.f;
    }
    // Calculate the base pinch/yaw/roll
    QVector3D baseEuler = mTiltBaseRotation.toEulerAngles();
    float basePitchAngle = baseEuler.x();
    float baseYawAngle = baseEuler.y();
    float baseRollAngle = baseEuler.z();
    // Calculate the end rotation
    auto endPitchAngle = basePitchAngle + mTiltPitchAngle;
    auto endYawAngle = baseYawAngle + mTiltYawAngle;
    auto endRollAngle = baseRollAngle;
    // Normalize the yaw angle to -180 to 180.
    endYawAngle = std::fmod(endYawAngle, 360.0);
    if (endYawAngle > 180.) {
        endYawAngle -= 360.;
    } else if (endYawAngle < -180.) {
        endYawAngle += 360.;
    }
    // Limit the pitch angle to -89.9 to 89.9
    if (endPitchAngle > 89.9f) {
        endPitchAngle = 89.9f;
        mTiltPitchAngle = endPitchAngle - basePitchAngle;
    } else if (endPitchAngle < -89.9f) {
        endPitchAngle = -89.9f;
        mTiltPitchAngle = endPitchAngle - basePitchAngle;
    }
    // Update the HMD rotation and direction vector
    mHmdRotation = QQuaternion::fromEulerAngles(endPitchAngle, endYawAngle,
                                                endRollAngle);
    updateDirectionVectors();
    {
        mOrbitPhiAngle = 0.f;
        mOrbitThetaAngle = 0.f;
        mOrbitCenterPoint = mHmdPosition + kOrbitRadius * mFrontDir;
        mOrbitBaseRotation = mHmdRotation;
    }
    sendHmdPoseToGuest();
}

void PicoHMDSimulator::orbitCameraView(const QPoint& delta) {
    // Update the orbit angle
    if (std::abs(delta.x()) >= std::abs(delta.y())) {
        mOrbitPhiAngle -= delta.x() * mViewRotationSpeed * 5.f;
    } else {
        mOrbitThetaAngle -= delta.y() * mViewRotationSpeed * 5.f;
    }
    // Calculate the end phi/theta
    auto baseFront = -mOrbitBaseRotation.rotatedVector(kGlobalReferenceFront)
                              .normalized();
    qreal basePhiAngle =
            std::atan2(baseFront.x(), baseFront.z()) * 180.0f / M_PI;
    qreal baseThetaAngle = std::acos(baseFront.y()) * 180.0f / M_PI;
    qreal endPhiAngle = basePhiAngle + mOrbitPhiAngle;
    qreal endThetaAngle = baseThetaAngle + mOrbitThetaAngle;
    // Spherical coordinate to euler angles
    qreal endPitchAngle = endThetaAngle - 90.0f;
    qreal endYawAngle = endPhiAngle;
    // Normalize the yaw/pitch angle to -180 to 180.
    endYawAngle = std::fmod(endYawAngle, 360.0);
    if (endYawAngle > 180.) {
        endYawAngle -= 360.;
    } else if (endYawAngle < -180.) {
        endYawAngle += 360.;
    }
    endPitchAngle = std::fmod(endPitchAngle, 360.0);
    if (endPitchAngle > 180.) {
        endPitchAngle -= 360.;
    } else if (endPitchAngle < -180.) {
        endPitchAngle += 360.;
    }
    // Update the HMD rotation and direction vector
    mHmdRotation = QQuaternion::fromEulerAngles(endPitchAngle, endYawAngle, 0);
    updateDirectionVectors();
    mHmdPosition = mOrbitCenterPoint - kOrbitRadius * mFrontDir;
    {
        mTiltYawAngle = 0.f;
        mTiltPitchAngle = 0.f;
        mTiltBaseRotation = mHmdRotation;
    }
    sendHmdPoseToGuest();
}

void PicoHMDSimulator::updateDirectionVectors() {
    mFrontDir = mHmdRotation.rotatedVector(kGlobalReferenceFront).normalized();
    mRightDir = mHmdRotation.rotatedVector(kGlobalReferenceRight).normalized();
    mUpDir = mHmdRotation.rotatedVector(kGlobalReferenceUp).normalized();
}

void PicoHMDSimulator::resetHelperVariables() {
    mOrbitCenterPoint = mHmdPosition + kOrbitRadius * mFrontDir;
    mOrbitBaseRotation = mHmdRotation;
    mOrbitPhiAngle = 0.f;
    mOrbitThetaAngle = 0.f;

    mTiltBaseRotation = mHmdRotation;
    mTiltYawAngle = 0.f;
    mTiltPitchAngle = 0.f;
}

void PicoHMDSimulator::beginAutomatedPose() {
    mMovementTimer->stop();
    mPressedKeys.clear();
    mPressedModifier = Qt::NoModifier;
    mGestureSensitivity = 0.0;
    mWheelSensitivity = 0.0;
    mTouchpadInput = QVector2D();
    mLastHmdState = XrDeviceState{};
    resetHelperVariables();
}

bool PicoHMDSimulator::submitAutomatedPose(const QVector3D& position,
                                          const QQuaternion& rotation,
                                          bool stationary) {
    if (!getConsoleAgents() || !getConsoleAgents()->picopipe ||
        !std::isfinite(position.x()) || !std::isfinite(position.y()) ||
        !std::isfinite(position.z()) || !std::isfinite(rotation.x()) ||
        !std::isfinite(rotation.y()) || !std::isfinite(rotation.z()) ||
        !std::isfinite(rotation.scalar()) || rotation.length() <= 1e-6f) {
        return false;
    }
    mHmdPosition = position;
    mHmdRotation = rotation.normalized();
    updateDirectionVectors();
    resetHelperVariables();
    sendHmdPoseToGuest(true, false, stationary);
    return true;
}

void PicoHMDSimulator::sendHmdPoseToGuest(bool force,
                                        bool resetDependentPose,
                                        bool stationary) {
    // Throttle data rate to config value
    const auto currentTimestamp =
            static_cast<std::int64_t>(QDateTime::currentMSecsSinceEpoch());
    if (!force &&
        currentTimestamp - mLastHmdState.pose.timestamp < kMinFrameIntervalMs) {
        return;
    }
    // Update pose data
    mHmdState = XrDeviceState{};
    mHmdState.pose = SixDof{
            .type = static_cast<std::int64_t>(XrDeviceType::HEADSET),
            .timestamp = currentTimestamp,
            .x = mHmdPosition.x(),
            .y = mHmdPosition.y(),
            .z = mHmdPosition.z(),
            .rw = mHmdRotation.scalar(),
            .rx = mHmdRotation.x(),
            .ry = mHmdRotation.y(),
            .rz = mHmdRotation.z(),
    };
#if ENABLE_HANDTRACKING
    HandRuntimeConfig::setHmdPos(mHmdPosition.x(), mHmdPosition.y(), mHmdPosition.z());
    HandRuntimeConfig::setHmdRot(mHmdRotation.scalar(), mHmdRotation.x(), mHmdRotation.y(), mHmdRotation.z());
    if (resetDependentPose) {
        HandRuntimeConfig::setPointerDepthLeft(0.5);
        HandRuntimeConfig::setPointerDepthRight(0.5);
    }
#endif
    // Update Imu state
    if (!stationary && mLastHmdState.pose.timestamp > 0 &&
        currentTimestamp > mLastHmdState.pose.timestamp) {
        updateImuState();
    }
    // Send Hmd state to guest
    getConsoleAgents()->picopipe->sendGuestPicoemuContents(
            "emusixdof", reinterpret_cast<const uint8_t*>(&mHmdState),
            sizeof(mHmdState));
    // record history state
    mLastHmdState = mHmdState;
    if (!resetDependentPose) {
        return;
    }
    // 更新手柄或者眼睛位置
    if (mCommandHandle->trackingMode() == TrackingMode::CONTROLLER_TRACKING) {
        mCommandHandle->controllerSimulator()->resetControllerPose();
    } else if (mCommandHandle->trackingMode() ==
               TrackingMode::EYE_HAND_TRACKING) {
        mCommandHandle->eyeHandSimulator()->resetEyePose();
    }
}

void PicoHMDSimulator::updateImuState() {
    // Calculate time delta in seconds
    const double deltaSeconds =
            (mHmdState.pose.timestamp - mLastHmdState.pose.timestamp) / 1000.0;
    // Calculate motion derivatives
    const QVector3D linearVelocity =
            (QVector3D(mHmdState.pose.x, mHmdState.pose.y, mHmdState.pose.z) -
             QVector3D(mLastHmdState.pose.x, mLastHmdState.pose.y,
                       mLastHmdState.pose.z)) /
            deltaSeconds;
    const QVector3D angularVelocity =
            (QQuaternion(mHmdState.pose.rw, mHmdState.pose.rx,
                         mHmdState.pose.ry, mHmdState.pose.rz) *
             QQuaternion(mLastHmdState.pose.rw, mLastHmdState.pose.rx,
                         mLastHmdState.pose.ry, mLastHmdState.pose.rz)
                     .inverted())
                    .toEulerAngles() /
            deltaSeconds;
    const QVector3D linearAcceleration =
            (linearVelocity -
             QVector3D(mLastHmdState.vx, mLastHmdState.vy, mLastHmdState.vz)) /
            deltaSeconds;
    const QVector3D angularAcceleration =
            (angularVelocity -
             QVector3D(mLastHmdState.wx, mLastHmdState.wy, mLastHmdState.wz)) /
            deltaSeconds;
    // Update HmdState Imu data
    mHmdState.vx = linearVelocity.x();
    mHmdState.vy = linearVelocity.y();
    mHmdState.vz = linearVelocity.z();
    mHmdState.ax = linearAcceleration.x();
    mHmdState.ay = linearAcceleration.y();
    mHmdState.az = linearAcceleration.z();
    mHmdState.wx = angularVelocity.x();
    mHmdState.wy = angularVelocity.y();
    mHmdState.wz = angularVelocity.z();
    mHmdState.w_ax = angularAcceleration.x();
    mHmdState.w_ay = angularAcceleration.y();
    mHmdState.w_az = angularAcceleration.z();
}

void PicoHMDSimulator::startMovementTimer() {
    if (!mMovementTimer->isActive()) {
        mMovementTimer->start();
    }
}

void PicoHMDSimulator::checkStopMovementTimer() {
    if (mPressedKeys.isEmpty()) {
        mMovementTimer->stop();
    }
    bool hasMovement = false;
    for (int key : mMovementKeys) {
        if (mPressedKeys.contains(key)) {
            hasMovement = true;
            break;
        }
    }
    if (!hasMovement) {
        mMovementTimer->stop();
    }
}

void PicoHMDSimulator::updateMovement() {
    const float deltaTime = mMovementTimer->interval() / 1000.0f;
    const float frameSpeed = mViewMoveSpeed * deltaTime * 75.f;

    QVector3D movement(0, 0, 0);
    if (mPressedKeys.contains(Qt::Key_W) || mPressedKeys.contains(Qt::Key_Up))
        movement += mFrontDir;
    if (mPressedKeys.contains(Qt::Key_S) || mPressedKeys.contains(Qt::Key_Down))
        movement -= mFrontDir;
    if (mPressedKeys.contains(Qt::Key_D) ||
        mPressedKeys.contains(Qt::Key_Right))
        movement += mRightDir;
    if (mPressedKeys.contains(Qt::Key_A) || mPressedKeys.contains(Qt::Key_Left))
        movement -= mRightDir;
    if (mPressedKeys.contains(Qt::Key_E))
        movement += mUpDir;
    if (mPressedKeys.contains(Qt::Key_Q))
        movement -= mUpDir;

    if (!movement.isNull()) {
        mHmdPosition += movement.normalized() * frameSpeed;
        mOrbitCenterPoint = mHmdPosition + kOrbitRadius * mFrontDir;
        sendHmdPoseToGuest();
    }
}