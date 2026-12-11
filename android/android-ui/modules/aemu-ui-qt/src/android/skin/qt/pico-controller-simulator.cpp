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
#include "android/skin/qt/pico-controller-simulator.h"

#include "android/avd/util.h"                    // for path_getA...
#include "android/cmdline-option.h"              // for android_cmdLineOptions
#include "android/console.h"                     // for getConsoleAgents
#include "android/skin/linux_keycodes.h"         // for LINUX_KEY
#include "android/skin/qt/emulator-qt-window.h"  // for EmulatorQtWindow
#include "android/skin/qt/extended-pages/controller-setting-page.h"  // for ControllerSettingPage
#include "android/skin/qt/pico-hmd-simulator.h"      // for PicoHmdSimulator
#include "android/skin/qt/pico-ui-command-handle.h"  // for PicoUiCommandHandle
#include "android/skin/qt/qt-settings.h"  // for PER_CONTROLLER_SETTINGS_NAME
#include "host-common/hw-config.h"        // for AndroidHwConfig
#include "host-common/qt_ui_defs.h"       // for avdPath

#ifndef DEBUG
#define DEBUG 1
#endif

#if DEBUG
#include "android/utils/debug.h"
#define D(...) VERBOSE_PRINT(surface, __VA_ARGS__)
#else
#define D(...) ((void)0)
#endif

#include <QGuiApplication>
#include <QSet>
#include <QTimer>

#include <chrono>
#include <memory>

/** Define left controller key mapping 定义左手柄按键映射*/

static constexpr char kLController[] = "Left_Controller";  // 左手柄,配置文件左手柄group
static constexpr char kLcLeft[] = "LC_Left";        //左手柄摇杆向左
static constexpr char kLcRight[] = "LC_Right";      //左手柄摇杆向右
static constexpr char kLcUp[] = "LC_Up";            //左手柄摇杆向上
static constexpr char kLcDown[] = "LC_Down";        //左手柄摇杆向下

static constexpr char kLcMenu[] = "LC_Menu";
static constexpr char kLcHome[] = "LC_Home";
static constexpr char kLcX[] = "LC_X";
static constexpr char kLcY[] = "LC_Y";
static constexpr char kLcTrigger[] = "LC_Trigger";
static constexpr char kLcGrip[] = "LC_Grip";
static constexpr char kLcJoystick[] = "LC_Joystick";

/** Define right controller key mapping 定义右手柄按键映射*/
static constexpr char kRController[] = "Right_Controller";
static constexpr char kRcLeft[] = "RC_Left";        //右手柄摇杆向左
static constexpr char kRcRight[] = "RC_Right";      //右手柄摇杆向右
static constexpr char kRcUp[] = "RC_Up";            //右手柄摇杆向上
static constexpr char kRcDown[] = "RC_Down";        //右手柄摇杆向下
static constexpr char kRcCamera[] = "RC_Camera";
static constexpr char kRcHome[] = "RC_Home";
static constexpr char kRcA[] = "RC_A";
static constexpr char kRcB[] = "RC_B";
static constexpr char kRcTrigger[] = "RC_Trigger";
static constexpr char kRcGrip[] = "RC_Grip";
static constexpr char kRcJoystick[] = "RC_Joystick";

/** Define two controller ray offset mapping 定义左右手柄射线偏移映射*/
static constexpr char kSparrowLrRayOffset[] = "Sparrow_RayOffset";
static constexpr char kSpaceLrRayOffset[] = "Space_RayOffset";
static constexpr char kLcHorRayOffset[] = "LC_HorRayOffset";
static constexpr char kLcVerRayOffset[] = "LC_VerRayOffset";
static constexpr char kRcHorRayOffset[] = "RC_HorRayOffset";
static constexpr char kRcVerRayOffset[] = "RC_VerRayOffset";

static constexpr int kLeftHandle = 0;
static constexpr int kRightHandle = 1;
static constexpr int kBothHandle = 2;
static constexpr std::int64_t MIN_FRAME_INTERVAL_MS = 10;  // 10ms = 100FPS

static constexpr int kJoystickKeyRelease = 0;
static constexpr int kJoystickKeyPress = 1;

PicoControllerSimulator::PicoControllerSimulator(
        EmulatorQtWindow* emulatorWindow,
        PicoUiCommandHandle* commandHandle,
        QObject* parent)
    : QObject(parent),
      mEmulatorWindow(emulatorWindow),
      mCommandHandle(commandHandle) {
    const char* avdPath = path_getAvdContentPath(
            getConsoleAgents()->settings->hw()->avd_name);
    if (!QDir(avdPath).exists()) {
        avdPath = QDir::homePath().toUtf8().data();
    }
    mKeyMappingFilePath =
            avdPath + QString(Ui::Settings::PER_CONTROLLER_SETTINGS_NAME);
    readKeyMap();
    readRayOffset();
}

PicoControllerSimulator::~PicoControllerSimulator() {}

void PicoControllerSimulator::handleQtKeyEvent(QKeyEvent* event) {
    // 记录被按下的按键，防止离开窗口是按键没有释放
    if (event->type() == QEvent::KeyPress) {
        mPressedKeys.insert(event->key());
    } else {
        mPressedKeys.remove(event->key());
    }

    // 当前模式是不是手柄按键映射模式，如果是就处理手柄按键映射，否则就处理默认按键映射
    if (mCommandHandle->isControllerKeyOpen()) {
        // 手柄按键映射模式
        processKeyUserMapping(event);
    } else {
        // 默认按键映射模式
        processKeyDefault(event);
    }
}

void PicoControllerSimulator::handleQtLeaveEvent(QEvent* event) {
    Q_UNUSED(event);
    if ((QGuiApplication::mouseButtons() & Qt::LeftButton) != Qt::LeftButton) {
        mLeftRightDrag.clear();
    }

    auto copiedPressedKeys = mPressedKeys;
    if (copiedPressedKeys.isEmpty())
        return;
    // 将之前所有按下的手柄按键释放
    for (auto pressedKey : copiedPressedKeys) {
        std::unique_ptr<QKeyEvent> tmpEvent = std::make_unique<QKeyEvent>(
                QEvent::KeyRelease, pressedKey, Qt::NoModifier);
        handleQtKeyEvent(tmpEvent.get());
    }
    mPressedKeys.clear();
}

void PicoControllerSimulator::handleQtMouseEvent(QMouseEvent* event) {
    if (event->source() == Qt::MouseEventSynthesizedByApplication) {
        return;
    }
    mLastMousePos = event->pos();

    auto operationMode = mCommandHandle->hmdSimulator()->currentOperationMode();
    const auto dragUpdate = mLeftRightDrag.updateState(
            event->pos(), event->type(), event->button(), event->buttons(),
            mEmulatorWindow->width(), mEmulatorWindow->height());
    if (operationMode != OperationMode::RIGHT_CONTROLLER &&
        operationMode != OperationMode::LEFT_CONTROLLER &&
        !dragUpdate.shouldHandleOutsideControllerMode) {
        return;
    }

    if (dragUpdate.transition == LeftRightDragTransition::EnterPinned &&
        !dragUpdate.isLeftMouseEvent) {
        rotateControllerRay(mLeftRightDrag.resolvePos(event->pos()));
    }

    if (dragUpdate.isLeftMouseEvent) {
        handleLeftMouseEvent(event);
        if (dragUpdate.isLeftRelease) {
            mLeftRightDrag.clear();
        }
    }
    if (event->button() == Qt::NoButton && event->buttons() == Qt::NoButton) {
        handleNoButtonMouseEvent(event);
    }
}

void PicoControllerSimulator::forwardControllerKey(int32_t handle,
                                                   int32_t keycode,
                                                   int32_t value) {
    D("%s: handle %d key %d value %d\n", __func__, handle, keycode, value);
    sendControllerKeyToGuest(handle, keycode, value);
}

void PicoControllerSimulator::resetLocalTransform() {
    // bugfix: Clear the deviation caused by the home button.
    auto hand = mCommandHandle->onlineHand();
    sendControllerKeyToGuest(static_cast<int32_t>(hand),
                             static_cast<int32_t>(HookkeyType::HOOKKEY_HOME),
                             1);
    QTimer::singleShot(700, this, [this, hand]() {
        sendControllerKeyToGuest(
                static_cast<int32_t>(hand),
                static_cast<int32_t>(HookkeyType::HOOKKEY_HOME), 0);
    });
}

void PicoControllerSimulator::resetControllerPose() {
    if (!mCommandHandle->isControllerKeyOpen()) {
        mControllerPosition = mCommandHandle->hmdSimulator()->cameraPosition();
    }
    //rotateControllerRay(mLastMousePos);
}

void PicoControllerSimulator::handleLeftMouseEvent(QMouseEvent* event) {
    auto hand = mCommandHandle->onlineHand();
    // bugfix: 5810921126
    // rootcause:
    // For some system-synthesized events such as clicks generated by apps or
    // clicks on the trackpad of the Mac system, the time interval between the
    // press and release events is too short. As a result, the XR runtime cannot
    // read t is state change.
    static qint64 mousePressTime = 0;
    if (event->type() == QEvent::MouseButtonPress ||
        event->type() == QEvent::MouseButtonDblClick) {
        mousePressTime = QDateTime::currentMSecsSinceEpoch();
        ++mLeftReleaseGeneration;
        if (mLeftRightDrag.isPinned()) {
            rotateControllerRay(mLeftRightDrag.resolvePos(event->pos()));
        }
        sendControllerKeyToGuest(static_cast<int32_t>(hand), 17, 1);
    } else if (event->type() == QEvent::MouseButtonRelease) {
        qint64 duration = QDateTime::currentMSecsSinceEpoch() - mousePressTime;
        if (duration > 50) {
            // this event comes from the user's real operation
            sendControllerKeyToGuest(static_cast<int32_t>(hand), 17, 0);
        } else {
            // this event comes from the system's automatic synthesis
            const int releaseGeneration = mLeftReleaseGeneration;
            QTimer::singleShot(50, this, [this, hand, releaseGeneration]() {
                if (releaseGeneration != mLeftReleaseGeneration) {
                    return;
                }
                sendControllerKeyToGuest(static_cast<int32_t>(hand), 17, 0);
            });
        }
    } else if (event->type() == QEvent::MouseMove) {
        const QPoint pos = mLeftRightDrag.resolvePos(event->pos());
        rotateControllerRay(pos);
    }
}

void PicoControllerSimulator::handleNoButtonMouseEvent(QMouseEvent* event) {
    rotateControllerRay(event->pos());
}

void PicoControllerSimulator::rotateControllerRay(const QPoint& point) {
    const QVector3D hmdForward =
            mCommandHandle->hmdSimulator()->hmdForwardVector();
    const QVector3D hmdRight = mCommandHandle->hmdSimulator()->hmdRightVector();
    const QVector3D hmdUp = mCommandHandle->hmdSimulator()->hmdUpVector();
    // Calculate 3D Position From Mouse Coordinates
    const float depth = 5.f;
    QVector3D spatialPosition =
            mCommandHandle->hmdSimulator()->spatialPointFromMouse(point, depth);
    QVector3D spatialTargetVec =
            (spatialPosition - mControllerPosition).normalized();
    // 读取用户设置的射线瞄准偏移量
    if (mEmulatorWindow->extendWindowIsExist()) {
        mControllerSettingPage = mEmulatorWindow->picoExtendedWindow()
                                         ->getControllerSettingPage();
        mHashRayOffset = mControllerSettingPage->getRayOffsetMapping();
    }
    QQuaternion leftCtrlDeltaX =
            QQuaternion::fromAxisAndAngle(hmdUp, mHashRayOffset.value(0));
    QQuaternion leftCtrlDeltaY =
            QQuaternion::fromAxisAndAngle(hmdRight, mHashRayOffset.value(1));
    QQuaternion rightCtrlDeltaX =
            QQuaternion::fromAxisAndAngle(hmdUp, mHashRayOffset.value(2));
    QQuaternion rightCtrlDeltaY =
            QQuaternion::fromAxisAndAngle(hmdRight, mHashRayOffset.value(3));
    // 计算最终手柄射线的旋转
    if (mCommandHandle->onlineHand() == EmuHand::RIGHT_HAND) {
        mControllerOrientation =
                QQuaternion::rotationTo(hmdForward, spatialTargetVec) *
                rightCtrlDeltaY * rightCtrlDeltaX *
                mCommandHandle->hmdSimulator()->hmdOrientation();
        sendControllerPoseToGuest(kRightHandle);
    } else if (mCommandHandle->onlineHand() == EmuHand::LEFT_HAND) {
        mControllerOrientation =
                QQuaternion::rotationTo(hmdForward, spatialTargetVec) *
                leftCtrlDeltaY * leftCtrlDeltaX *
                mCommandHandle->hmdSimulator()->hmdOrientation();
        sendControllerPoseToGuest(kLeftHandle);
    }
}

void PicoControllerSimulator::sendControllerPoseToGuest(int32_t handle) {
    // Throttle data rate to config value
    const auto currentTimestamp =
            static_cast<std::int64_t>(QDateTime::currentMSecsSinceEpoch());
    if (currentTimestamp - mLastControllerState.pose.timestamp <
        MIN_FRAME_INTERVAL_MS) {
        return;
    }
    // Update pose data
    mControllerState.pose = SixDof{
            .type = handle == kLeftHandle
                            ? static_cast<std::int64_t>(
                                      XrDeviceType::LEFT_CONTROLLER)
                            : static_cast<std::int64_t>(
                                      XrDeviceType::RIGHT_CONTROLLER),
            .timestamp = currentTimestamp,
            .x = mControllerPosition.x(),
            .y = mControllerPosition.y(),
            .z = mControllerPosition.z(),
            .rw = mControllerOrientation.scalar(),
            .rx = mControllerOrientation.x(),
            .ry = mControllerOrientation.y(),
            .rz = mControllerOrientation.z(),
    };
    // Update Imu state
    updateImuState();
    // Send Hmd state to guest
    getConsoleAgents()->picopipe->sendGuestPicoemuContents(
            "emusixdof", reinterpret_cast<const uint8_t*>(&mControllerState),
            sizeof(mControllerState));
    // record history state
    mLastControllerState = mControllerState;
}

void PicoControllerSimulator::sendControllerKeyToGuest(int32_t handle,
                                                       int32_t keycode,
                                                       int32_t value) {
    D("%s: handle %d keycode %d value %d\n", __func__, handle, keycode, value);
    static ControllerKey mControllerKey;
    mControllerKey.handle = handle;
    mControllerKey.keycode = keycode;
    mControllerKey.value = value;
    // grip key need set HOOKKEY_GRIP_VALUE
    if (keycode == (int)HookkeyType::HOOKKEY_GRIP) {
        mControllerKey.keycode = (int)HookkeyType::HOOKKEY_GRIP_VALUE;
        mControllerKey.value = value == 1 ? 255 : 0;
        getConsoleAgents()->picopipe->sendGuestPicoemuContents(
                "emucontroller",
                reinterpret_cast<const uint8_t*>(&mControllerKey),
                sizeof(mControllerKey));
    }
    // joystick key need send HOOKKEY_ROCKER_X and HOOKKEY_ROCKER_Y
    if (keycode == (int)HookkeyType::HOOKKEY_ROCKER_TILT) {
        mControllerKey.keycode = (int)HookkeyType::HOOKKEY_ROCKER_X;
        mControllerKey.value =
                value == kJoystickKeyPress
                        ? (handle == kLeftHandle ? controllerJoystickX[0]
                                                 : controllerJoystickX[1])
                        : 128;
        getConsoleAgents()->picopipe->sendGuestPicoemuContents(
                "emucontroller",
                reinterpret_cast<const uint8_t*>(&mControllerKey),
                sizeof(mControllerKey));
        mControllerKey.keycode = (int)HookkeyType::HOOKKEY_ROCKER_Y;
        mControllerKey.value =
                value == kJoystickKeyPress
                        ? (handle == kLeftHandle ? controllerJoystickY[0]
                                                 : controllerJoystickY[1])
                        : 128;
        getConsoleAgents()->picopipe->sendGuestPicoemuContents(
                "emucontroller",
                reinterpret_cast<const uint8_t*>(&mControllerKey),
                sizeof(mControllerKey));
    }
    // trigger key need set HOOKKEY_TRIGGER_VALUE
    if (keycode == (int)HookkeyType::HOOKKEY_TRIGGER) {
        mControllerKey.keycode = (int)HookkeyType::HOOKKEY_TRIGGER_VALUE;
        mControllerKey.value = value == kJoystickKeyPress ? 255 : 0;
        getConsoleAgents()->picopipe->sendGuestPicoemuContents(
                "emucontroller",
                reinterpret_cast<const uint8_t*>(&mControllerKey),
                sizeof(mControllerKey));
    }
    // send physical vKeycode
    if (keycode != (int)HookkeyType::HOOKKEY_ROCKER_TILT) {
        mControllerKey.handle = handle;
        mControllerKey.keycode = keycode;
        mControllerKey.value = value;
        getConsoleAgents()->picopipe->sendGuestPicoemuContents(
                "emucontroller",
                reinterpret_cast<const uint8_t*>(&mControllerKey),
                sizeof(mControllerKey));
    }
}

void PicoControllerSimulator::updateImuState() {
    // Calculate time delta in seconds
    const double deltaSeconds = (mControllerState.pose.timestamp -
                                 mLastControllerState.pose.timestamp) /
                                1000.0;
    // Calculate motion derivatives
    const QVector3D linearVelocity =
            (QVector3D(mControllerState.pose.x, mControllerState.pose.y,
                       mControllerState.pose.z) -
             QVector3D(mLastControllerState.pose.x, mLastControllerState.pose.y,
                       mLastControllerState.pose.z)) /
            deltaSeconds;
    const QVector3D angularVelocity =
            (QQuaternion(mControllerState.pose.rw, mControllerState.pose.rx,
                         mControllerState.pose.ry, mControllerState.pose.rz) *
             QQuaternion(
                     mLastControllerState.pose.rw, mLastControllerState.pose.rx,
                     mLastControllerState.pose.ry, mLastControllerState.pose.rz)
                     .inverted())
                    .toEulerAngles() /
            deltaSeconds;
    const QVector3D linearAcceleration =
            (linearVelocity - QVector3D(mLastControllerState.vx,
                                        mLastControllerState.vy,
                                        mLastControllerState.vz)) /
            deltaSeconds;
    const QVector3D angularAcceleration =
            (angularVelocity - QVector3D(mLastControllerState.wx,
                                         mLastControllerState.wy,
                                         mLastControllerState.wz)) /
            deltaSeconds;
    // Update HmdState Imu data
    mControllerState.vx = linearVelocity.x();
    mControllerState.vy = linearVelocity.y();
    mControllerState.vz = linearVelocity.z();
    mControllerState.ax = linearAcceleration.x();
    mControllerState.ay = linearAcceleration.y();
    mControllerState.az = linearAcceleration.z();
    mControllerState.wx = angularVelocity.x();
    mControllerState.wy = angularVelocity.y();
    mControllerState.wz = angularVelocity.z();
    mControllerState.w_ax = angularAcceleration.x();
    mControllerState.w_ay = angularAcceleration.y();
    mControllerState.w_az = angularAcceleration.z();
}

void PicoControllerSimulator::updateJoystickState(int32_t handle) {
    bool leftPressed = false;
    bool rightPressed = false;
    bool downPressed = false;
    bool upPressed = false;

    for (int pressedKey : mPressedKeys) {
        const auto mapping = mHashKeyMap.constFind(pressedKey);
        if (mapping == mHashKeyMap.cend() || mapping.value().first != handle) {
            continue;
        }

        switch (mapping.value().second) {
            case static_cast<int>(HookkeyType::HOOKKEY_LC_LEFT):
            case static_cast<int>(HookkeyType::HOOKKEY_RC_LEFT):
                leftPressed = true;
                break;
            case static_cast<int>(HookkeyType::HOOKKEY_LC_RIGHT):
            case static_cast<int>(HookkeyType::HOOKKEY_RC_RIGHT):
                rightPressed = true;
                break;
            case static_cast<int>(HookkeyType::HOOKKEY_LC_DOWN):
            case static_cast<int>(HookkeyType::HOOKKEY_RC_DOWN):
                downPressed = true;
                break;
            case static_cast<int>(HookkeyType::HOOKKEY_LC_UP):
            case static_cast<int>(HookkeyType::HOOKKEY_RC_UP):
                upPressed = true;
                break;
            default:
                break;
        }
    }

    controllerJoystickY[handle] =
            leftPressed == rightPressed ? 128 : (leftPressed ? 0 : 255);
    controllerJoystickX[handle] =
            downPressed == upPressed ? 128 : (downPressed ? 0 : 255);

    const bool joystickTilted = controllerJoystickX[handle] != 128 ||
                                controllerJoystickY[handle] != 128;
    sendControllerKeyToGuest(
            handle, static_cast<int>(HookkeyType::HOOKKEY_ROCKER_TILT),
            joystickTilted ? kJoystickKeyPress : kJoystickKeyRelease);
}

void PicoControllerSimulator::processKeyUserMapping(QKeyEvent* event) {
    // Shift+WASDQE: move controller
    if ((event->key() == Qt::Key_W || event->key() == Qt::Key_S ||
         event->key() == Qt::Key_A || event->key() == Qt::Key_D ||
         event->key() == Qt::Key_Q || event->key() == Qt::Key_E) &&
        event->modifiers() == Qt::ShiftModifier) {
        //移动手柄位置  按下Shift+WASDQE 手柄会移动
        moveControllerFreely(event);
        return;
    }

    if (mEmulatorWindow->extendWindowIsExist()) {
        mControllerSettingPage = mEmulatorWindow->picoExtendedWindow()
                                         ->getControllerSettingPage();
        mHashKeyMap = mControllerSettingPage->getKeyMapping();
    }
    if (mHashKeyMap.contains(event->key())) {
        QPair<int, int> result = mHashKeyMap.value(event->key());
        if (result.second >= (int)HookkeyType::HOOKKEY_LC_LEFT &&
            result.second <= (int)HookkeyType::HOOKKEY_RC_UP) {
            // Ignore auto-repeat events
            if (event->isAutoRepeat()) {
                return;
            }
            updateJoystickState(result.first);
        } else {
            // Physical controller keys
            if (!event->isAutoRepeat()) {
                event->type() == QEvent::KeyPress
                        ? sendControllerKeyToGuest(result.first, result.second,
                                                   kJoystickKeyPress)
                        : sendControllerKeyToGuest(result.first, result.second,
                                                   kJoystickKeyRelease);
            }
        }
    }
}

void PicoControllerSimulator::processKeyDefault(QKeyEvent* event) {
    int down = int(event->type() == QEvent::KeyPress);
    switch (event->key()) {
        // Controller Key Press
        case Qt::Key_X: {
            sendControllerKeyToGuest(0, 2, down);  // Left X
            break;
        }
        case Qt::Key_Z: {
            sendControllerKeyToGuest(0, 3, down);  // Left Y
            break;
        }
        case Qt::Key_M: {
            sendControllerKeyToGuest(0, 1, down);  // Left Memu
            break;
        }
        case Qt::Key_Delete: {
            sendControllerKeyToGuest(1, 2, down);  // Right A
            break;
        }
        case Qt::Key_Space: {
            sendControllerKeyToGuest(1, 3, down);  // Right B
            break;
        }
        case Qt::Key_C: {
            sendControllerKeyToGuest(1, 1, down);  // Right Camera
            break;
        }
        default:  // other key
            return;
    }
}

void PicoControllerSimulator::moveControllerFreely(QKeyEvent* event) {
    // Only SpaceOS supports controller movement
    if (!getConsoleAgents()->emu->isSpaceOS()) {
        return;
    }
    // In Qt, the key events automatically generated by ​long-pressing a key
    // are of type KeyPress.
    if (event->type() == QEvent::KeyRelease) {
        return;
    }
    // Move controller
    switch (event->key()) {
        case Qt::Key_W: {
            mControllerPosition +=
                    mCommandHandle->hmdSimulator()->hmdForwardVector() * 0.01f;
            break;
        }
        case Qt::Key_S: {
            mControllerPosition -=
                    mCommandHandle->hmdSimulator()->hmdForwardVector() * 0.01f;
            break;
        }
        case Qt::Key_A: {
            mControllerPosition -=
                    mCommandHandle->hmdSimulator()->hmdRightVector() * 0.01f;
            break;
        }
        case Qt::Key_D: {
            mControllerPosition +=
                    mCommandHandle->hmdSimulator()->hmdRightVector() * 0.01f;
            break;
        }
        case Qt::Key_Q: {
            mControllerPosition -=
                    mCommandHandle->hmdSimulator()->hmdUpVector() * 0.01f;
            break;
        }
        case Qt::Key_E: {
            mControllerPosition +=
                    mCommandHandle->hmdSimulator()->hmdUpVector() * 0.01f;
            break;
        }
        default:  // other key
            return;
    }
    rotateControllerRay(mLastMousePos);
}

void PicoControllerSimulator::readKeyMap() {
    QSettings setting(mKeyMappingFilePath, QSettings::IniFormat);

    setting.beginGroup(kLController);
    int lleftCode = setting.value(kLcLeft, Qt::Key_A).toInt();
    mHashKeyMap.insert(lleftCode, qMakePair(kLeftHandle,
                                            (int)HookkeyType::HOOKKEY_LC_LEFT));
    int lRightCode = setting.value(kLcRight, Qt::Key_D).toInt();
    mHashKeyMap.insert(
            lRightCode,
            qMakePair(kLeftHandle, (int)HookkeyType::HOOKKEY_LC_RIGHT));
    int lupCode = setting.value(kLcUp, Qt::Key_W).toInt();
    mHashKeyMap.insert(lupCode,
                       qMakePair(kLeftHandle, (int)HookkeyType::HOOKKEY_LC_UP));
    int ldownCode = setting.value(kLcDown, Qt::Key_S).toInt();
    mHashKeyMap.insert(ldownCode, qMakePair(kLeftHandle,
                                            (int)HookkeyType::HOOKKEY_LC_DOWN));
    int lmenuCode = setting.value(kLcMenu, Qt::Key_M).toInt();
    mHashKeyMap.insert(lmenuCode,
                       qMakePair(kLeftHandle, (int)HookkeyType::HOOKKEY_APP));
    int lhomeCode = setting.value(kLcHome, 0).toInt();
    mHashKeyMap.insert(lhomeCode,
                       qMakePair(kLeftHandle, (int)HookkeyType::HOOKKEY_HOME));
    int lxCode = setting.value(kLcX, Qt::Key_X).toInt();
    mHashKeyMap.insert(lxCode,
                       qMakePair(kLeftHandle, (int)HookkeyType::HOOKKEY_AX));
    int lyCode = setting.value(kLcY, Qt::Key_Z).toInt();
    mHashKeyMap.insert(lyCode,
                       qMakePair(kLeftHandle, (int)HookkeyType::HOOKKEY_BY));
    int ltriggerCode = setting.value(kLcTrigger, Qt::Key_Q).toInt();
    mHashKeyMap.insert(
            ltriggerCode,
            qMakePair(kLeftHandle, (int)HookkeyType::HOOKKEY_TRIGGER));
    int lgripCode = setting.value(kLcGrip, Qt::Key_E).toInt();
    mHashKeyMap.insert(lgripCode,
                       qMakePair(kLeftHandle, (int)HookkeyType::HOOKKEY_GRIP));
    int ljoystickCode = setting.value(kLcJoystick, Qt::Key_R).toInt();
    mHashKeyMap.insert(
            ljoystickCode,
            qMakePair(kLeftHandle, (int)HookkeyType::HOOKKEY_ROCKER));
    setting.endGroup();

    setting.beginGroup(kRController);
    int rleftCode = setting.value(kRcLeft, Qt::Key_J).toInt();
    mHashKeyMap.insert(rleftCode, qMakePair(kRightHandle,
                                            (int)HookkeyType::HOOKKEY_RC_LEFT));
    int rRightCode = setting.value(kRcRight, Qt::Key_L).toInt();
    mHashKeyMap.insert(
            rRightCode,
            qMakePair(kRightHandle, (int)HookkeyType::HOOKKEY_RC_RIGHT));
    int rupCode = setting.value(kRcUp, Qt::Key_I).toInt();
    mHashKeyMap.insert(
            rupCode, qMakePair(kRightHandle, (int)HookkeyType::HOOKKEY_RC_UP));
    int rdownCode = setting.value(kRcDown, Qt::Key_K).toInt();
    mHashKeyMap.insert(rdownCode, qMakePair(kRightHandle,
                                            (int)HookkeyType::HOOKKEY_RC_DOWN));
    int rcameraCode = setting.value(kRcCamera, Qt::Key_C).toInt();
    mHashKeyMap.insert(rcameraCode,
                       qMakePair(kRightHandle, (int)HookkeyType::HOOKKEY_APP));
    int rhomeCode = setting.value(kRcHome, 0).toInt();
    mHashKeyMap.insert(rhomeCode,
                       qMakePair(kRightHandle, (int)HookkeyType::HOOKKEY_HOME));
    int raCode = setting.value(kRcA, Qt::Key_Space).toInt();
    mHashKeyMap.insert(raCode,
                       qMakePair(kRightHandle, (int)HookkeyType::HOOKKEY_AX));
    int rbCode = setting.value(kRcB, Qt::Key_Delete).toInt();
    mHashKeyMap.insert(rbCode,
                       qMakePair(kRightHandle, (int)HookkeyType::HOOKKEY_BY));
    int rtriggerCode = setting.value(kRcTrigger, Qt::Key_U).toInt();
    mHashKeyMap.insert(
            rtriggerCode,
            qMakePair(kRightHandle, (int)HookkeyType::HOOKKEY_TRIGGER));
    int rgripCode = setting.value(kRcGrip, Qt::Key_O).toInt();
    mHashKeyMap.insert(rgripCode,
                       qMakePair(kRightHandle, (int)HookkeyType::HOOKKEY_GRIP));
    int rjoystickCode = setting.value(kRcJoystick, Qt::Key_Y).toInt();
    mHashKeyMap.insert(
            rjoystickCode,
            qMakePair(kRightHandle, (int)HookkeyType::HOOKKEY_ROCKER));
    setting.endGroup();
}

void PicoControllerSimulator::readRayOffset() {
    QSettings setting(mKeyMappingFilePath, QSettings::IniFormat);

    bool isspaceos = getConsoleAgents()->emu->isSpaceOS();
    isspaceos ? setting.beginGroup(kSpaceLrRayOffset)
              : setting.beginGroup(kSparrowLrRayOffset);
    QVariant lHorRayOffset = setting.value(kLcHorRayOffset);
    QVariant lVerRayOffset = setting.value(kLcVerRayOffset);
    QVariant rHorRayOffset = setting.value(kRcHorRayOffset);
    QVariant rVerRayOffset = setting.value(kRcVerRayOffset);
    lHorRayOffset.isNull() ? mHashRayOffset.insert(0, 0)
                           : mHashRayOffset.insert(0, lHorRayOffset.toInt());
    lVerRayOffset.isNull() ? mHashRayOffset.insert(1, 0)
                           : mHashRayOffset.insert(1, lVerRayOffset.toInt());
    rHorRayOffset.isNull() ? mHashRayOffset.insert(2, 0)
                           : mHashRayOffset.insert(2, rHorRayOffset.toInt());
    rVerRayOffset.isNull() ? mHashRayOffset.insert(3, 0)
                           : mHashRayOffset.insert(3, rVerRayOffset.toInt());
    setting.endGroup();
}
