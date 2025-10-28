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

#include "android/skin/qt/pico-eyehand-simulator.h"

#include "android/skin/keycode.h"                    // for LINUX_KEY_BACK
#include "android/skin/qt/emulator-qt-window.h"      // for EmulatorQtWindow
#include "android/skin/qt/pico-hmd-simulator.h"      // for PicoHmdSimulator
#include "android/skin/qt/pico-ui-command-handle.h"  // for PicoUiCommandHandle

#ifndef DEBUG
#define DEBUG 1
#endif

#if DEBUG
#include "android/utils/debug.h"
#define D(...) VERBOSE_PRINT(surface, __VA_ARGS__)
#else
#define D(...) ((void)0)
#endif

PicoEyeHandSimulator::PicoEyeHandSimulator(EmulatorQtWindow* emulatorWindow,
                                           PicoUiCommandHandle* commandHandle,
                                           QObject* parent)
    : QObject(parent),
      mEmulatorWindow(emulatorWindow),
      mCommandHandle(commandHandle) {}

PicoEyeHandSimulator::~PicoEyeHandSimulator() {}

void PicoEyeHandSimulator::handleQtKeyEvent(QKeyEvent* event) {
    // check if show pico overlay for tow-hands
#ifdef __APPLE__
    auto overlayModifiers = Qt::MetaModifier;
#else
    auto overlayModifiers = Qt::ControlModifier;
#endif
    if (event->type() == QEvent::KeyPress &&
        event->modifiers() == (overlayModifiers | Qt::ShiftModifier) &&
        ((event->modifiers() & overlayModifiers) &&
         (event->modifiers() & Qt::ShiftModifier))) {
        dinfo("%s: PICO Using default display for multi touch", __func__);
        mShowOverlayPos = mLastMousePos;
        mEmulatorWindow->getPicoOverlay().showForTwoHanded(
                true, QPoint(mEmulatorWindow->width() / 2.0f,
                             mEmulatorWindow->height() / 2.0f));
    }
}

void PicoEyeHandSimulator::handleQtLeaveEvent(QEvent* event) {}

void PicoEyeHandSimulator::handleQtMouseEvent(QMouseEvent* event) {
    mLastMousePos = event->pos();

    // 当前不是眼手操作模式，不处理鼠标事件
    auto operationMode = mCommandHandle->hmdSimulator()->currentOperationMode();
    if (operationMode != OperationMode::EYE_HAND) {
        return;
    }

    static qint64 mousePressTime = 0;
    const bool isOverlayVisible = mEmulatorWindow->getPicoOverlay().isVisible();
    // 处理鼠标左键点击事件，模拟单手或双手捏合手势
    if (event->button() == Qt::LeftButton) {
        const auto currentTime = QDateTime::currentMSecsSinceEpoch();
        const auto pos = event->pos();
        if (event->type() == QEvent::MouseButtonPress) {
            mousePressTime = currentTime;
            isOverlayVisible ? onTwoHandedPinchGesture(pos, true)
                             : onHandPinchGesture(pos, true);
        } else if (event->type() == QEvent::MouseButtonRelease) {
            const qint64 duration = currentTime - mousePressTime;
            auto triggerGesture = [this, isOverlayVisible, pos]() {
                isOverlayVisible ? onTwoHandedPinchGesture(pos, false)
                                 : onHandPinchGesture(pos, false);
            };
            // duration > 50 表示用户真实操作，触发手势
            // 否则，延迟 50ms 触发手势，避免系统自动合成的事件触发手势
            duration > 50 ? triggerGesture()
                          : QTimer::singleShot(50, this, triggerGesture);
        }
    }

    // 鼠标左键拖动时，模拟单手或双手的拖动手势
    if (event->buttons() == Qt::LeftButton &&
        event->type() == QEvent::MouseMove) {
        isOverlayVisible ? onTwoHandedPinchGesture(event->pos(), true)
                         : onHandPinchGesture(event->pos(), true);
    }

    // 鼠标移动时，模拟眼动追踪数据
    if (event->buttons() == Qt::NoButton &&
        event->type() == QEvent::MouseMove) {
        onGazeRotation(event->pos());
    }
}

void PicoEyeHandSimulator::resetEyePose() {
    onGazeRotation(mLastMousePos);
    return;
}

void PicoEyeHandSimulator::forwardHomeEvent(bool down) {
    dinfo("%s: %s", __func__, down ? "down" : "up");
    SkinEvent skin_event = createSkinEvent(down ? kEventKeyDown : kEventKeyUp);
    skin_event.u.key.keycode = LINUX_KEY_HOME;
    skin_event.u.key.mod = 0;
    mEmulatorWindow->queueSkinEvent(std::move(skin_event));
    return;
}

void PicoEyeHandSimulator::onGazeRotation(const QPoint& pos) {
    // get HMD pose and eye parameter
    const QVector3D hmdPos = mCommandHandle->hmdSimulator()->hmdPosition();
    const QQuaternion hmdRot = mCommandHandle->hmdSimulator()->hmdOrientation();
    const float eyeOffset = mCommandHandle->hmdSimulator()->eyeOffset();
    const QVector3D leftEyePos =
            mCommandHandle->hmdSimulator()->leftEyePosition();
    const QVector3D rightEyePos =
            mCommandHandle->hmdSimulator()->rightEyePosition();
    // Calculate 3D Position From Mouse Coordinates
    const float depth = 2.f;
    QVector3D spatialPosition =
            mCommandHandle->hmdSimulator()->spatialPointFromMouse(pos, depth);

    // 眼球追踪位姿
    mEyePose.leftEyeGazePoint[0] = -eyeOffset / 2.0f;
    mEyePose.leftEyeGazePoint[1] = 0;
    mEyePose.leftEyeGazePoint[2] = 0;
    mEyePose.rightEyeGazePoint[0] = eyeOffset / 2.0f;
    mEyePose.rightEyeGazePoint[1] = 0;
    mEyePose.rightEyeGazePoint[2] = 0;
    // 眼球追踪方向
    QQuaternion invQua = hmdRot.normalized().conjugated();
    QVector3D leftVec =
            invQua.rotatedVector((spatialPosition - leftEyePos)).normalized();
    QVector3D rightVec =
            invQua.rotatedVector((spatialPosition - rightEyePos)).normalized();
    mEyePose.leftEyeGazeVector[0] = leftVec.x();
    mEyePose.leftEyeGazeVector[1] = leftVec.y();
    mEyePose.leftEyeGazeVector[2] = leftVec.z();
    mEyePose.rightEyeGazeVector[0] = rightVec.x();
    mEyePose.rightEyeGazeVector[1] = rightVec.y();
    mEyePose.rightEyeGazeVector[2] = rightVec.z();
    // 合成眼动数据
    if (mCommandHandle->displayMode() == DisplayMode::RIGHT_EYE) {
        mEyePose.combinedEyeGazePoint[0] = mEyePose.rightEyeGazePoint[0];
        mEyePose.combinedEyeGazePoint[1] = mEyePose.rightEyeGazePoint[1];
        mEyePose.combinedEyeGazePoint[2] = mEyePose.rightEyeGazePoint[2];
        mEyePose.combinedEyeGazeVector[0] = mEyePose.rightEyeGazeVector[0];
        mEyePose.combinedEyeGazeVector[1] = mEyePose.rightEyeGazeVector[1];
        mEyePose.combinedEyeGazeVector[2] = mEyePose.rightEyeGazeVector[2];
    } else if (mCommandHandle->displayMode() == DisplayMode::LEFT_EYE) {
        mEyePose.combinedEyeGazePoint[0] = mEyePose.leftEyeGazePoint[0];
        mEyePose.combinedEyeGazePoint[1] = mEyePose.leftEyeGazePoint[1];
        mEyePose.combinedEyeGazePoint[2] = mEyePose.leftEyeGazePoint[2];
        mEyePose.combinedEyeGazeVector[0] = mEyePose.leftEyeGazeVector[0];
        mEyePose.combinedEyeGazeVector[1] = mEyePose.leftEyeGazeVector[1];
        mEyePose.combinedEyeGazeVector[2] = mEyePose.leftEyeGazeVector[2];
    }

    // 注视点渲染, 0点为起点
    mEyePose.foveatedGazeDirection[0] = spatialPosition.x();
    mEyePose.foveatedGazeDirection[1] = spatialPosition.y();
    mEyePose.foveatedGazeDirection[2] = spatialPosition.z();

    qint64 nowTime = QDateTime::currentMSecsSinceEpoch();
    mEyePose.timestamp_us = static_cast<int64_t>(nowTime) * 1000;
    getConsoleAgents()->picopipe->sendGuestPicoemuContents(
            "emueyetrack", reinterpret_cast<const uint8_t*>(&mEyePose),
            sizeof(mEyePose));
}

void PicoEyeHandSimulator::onHandPinchGesture(const QPoint& pos,
                                              bool down,
                                              int64_t handType) {
    mHandState.status = 1;        // 手部追踪状态为成功
    mHandState.HandScale = 1.0f;  // 手部缩放系数
    mHandState.SampleTimeStamp = static_cast<int64_t>(
            QDateTime::currentMSecsSinceEpoch() * 1000);  // 追踪数据时间戳
    mHandState.HandType = handType;                     // 0表示左手，1表示右手
    mHandState.ClickType = HandClickType::pinch_click;  // 点击类型
    mHandState.PinchActionReadyOpenxr = true;           // 食指可以进行捏合操作

    if (down) {
        mHandState.ClickStrength = 1.0;           // 捏合力度为最大
        mHandState.PinchActionValueOpenxr = 1.0;  // 食指捏合程度为最大
    } else {
        mHandState.ClickStrength = 0.6;           // 释放力度为中等
        mHandState.PinchActionValueOpenxr = 0.0;  // 食指捏合程度为最小
    }

    // 获取当前头显的位姿信息
    const QVector3D hmdPos = mCommandHandle->hmdSimulator()->hmdPosition();
    const QQuaternion hmdRot = mCommandHandle->hmdSimulator()->hmdOrientation();

    // 手的位姿为当前鼠标指针对应的位置前方0.5m处
    QVector3D handPos =
            mCommandHandle->hmdSimulator()->spatialPointFromMouse(pos, 0.5f);
    mHandState.PointerPose.Orientation.x = hmdRot.x();
    mHandState.PointerPose.Orientation.y = hmdRot.y();
    mHandState.PointerPose.Orientation.z = hmdRot.z();
    mHandState.PointerPose.Orientation.w = hmdRot.scalar();
    mHandState.PointerPose.Position.x = handPos.x();
    mHandState.PointerPose.Position.y = handPos.y();
    mHandState.PointerPose.Position.z = handPos.z();
    mHandState.PinchPoseOpenxr =
            mHandState.PointerPose;  // 食指的位姿设定为与手的一致

    getConsoleAgents()->picopipe->sendGuestPicoemuContents(
            "emuhandstate", reinterpret_cast<const uint8_t*>(&mHandState),
            sizeof(mHandState));
}

void PicoEyeHandSimulator::onTwoHandedPinchGesture(const QPoint& pos,
                                                   bool down) {
    mHandState.status = 1;        // 手部追踪状态为成功
    mHandState.HandScale = 1.0f;  // 手部缩放系数
    mHandState.SampleTimeStamp = static_cast<int64_t>(
            QDateTime::currentMSecsSinceEpoch() * 1000);  // 追踪数据时间戳
    mHandState.ClickType = HandClickType::pinch_click;    // 点击类型
    mHandState.PinchActionReadyOpenxr = true;  // 食指可以进行捏合操作
    if (down) {
        mHandState.ClickStrength = 1.0;           // 捏合力度为最大
        mHandState.PinchActionValueOpenxr = 1.0;  // 食指捏合程度为最大
    } else {
        mHandState.ClickStrength = 0.6;           // 释放力度为中等
        mHandState.PinchActionValueOpenxr = 0.0;  // 食指捏合程度为最小
    }
    // 手的旋转与头显保持一致
    const QQuaternion hmdRot = mCommandHandle->hmdSimulator()->hmdOrientation();
    mHandState.PointerPose.Orientation.x = hmdRot.x();
    mHandState.PointerPose.Orientation.y = hmdRot.y();
    mHandState.PointerPose.Orientation.z = hmdRot.z();
    mHandState.PointerPose.Orientation.w = hmdRot.scalar();
    {
        // 主手(右手)数据
        mHandState.HandType = 1;  // 1表示右手
        // 手的位姿为当前鼠标指针对应的位置前方0.6m处
        QVector3D handPos =
                mCommandHandle->hmdSimulator()->spatialPointFromMouse(pos,
                                                                      0.6f);
        mHandState.PointerPose.Position.x = handPos.x();
        mHandState.PointerPose.Position.y = handPos.y();
        mHandState.PointerPose.Position.z = handPos.z();
        mHandState.PinchPoseOpenxr =
                mHandState.PointerPose;  // 食指的位姿设定为与手的一致

        getConsoleAgents()->picopipe->sendGuestPicoemuContents(
                "emuhandstate", reinterpret_cast<const uint8_t*>(&mHandState),
                sizeof(mHandState));
    }
    {
        // 副手(左手)数据
        mHandState.HandType = 0;  // 0表示左手
        // 手的位姿为当前鼠标指针对应的位置前方0.6m处
        QVector3D handPos =
                mCommandHandle->hmdSimulator()->spatialPointFromMouse(
                        QPoint(mEmulatorWindow->width() - pos.x(),
                               mEmulatorWindow->height() - pos.y()),
                        0.6f);
        mHandState.PointerPose.Position.x = handPos.x();
        mHandState.PointerPose.Position.y = handPos.y();
        mHandState.PointerPose.Position.z = handPos.z();
        mHandState.PinchPoseOpenxr =
                mHandState.PointerPose;  // 食指的位姿设定为与手的一致

        getConsoleAgents()->picopipe->sendGuestPicoemuContents(
                "emuhandstate", reinterpret_cast<const uint8_t*>(&mHandState),
                sizeof(mHandState));
    }
}
