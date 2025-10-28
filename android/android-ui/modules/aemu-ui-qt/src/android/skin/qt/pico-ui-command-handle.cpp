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
#include "android/skin/qt/pico-ui-command-handle.h"

#include "android/avd/info.h"
#include "android/avd/util.h"
#include "android/cmdline-option.h"
#include "android/console.h"
#include "android/emulation/control/adb/AdbInterface.h"
#include "android/skin/qt/emulator-qt-window.h"
#include "android/skin/qt/pico-controller-simulator.h"
#include "android/skin/qt/pico-eyehand-simulator.h"
#include "android/skin/qt/pico-hmd-simulator.h"

#ifndef DEBUG
#define DEBUG 1
#endif

#if DEBUG
#include "android/utils/debug.h"
#define D(...) VERBOSE_PRINT(surface, __VA_ARGS__)
#else
#define D(...) ((void)0)
#endif

#include <QDesktopServices>
#include <QUrl>

#ifdef _WIN32
#include "aemu/base/sockets/Winsock.h"
#else
#include <arpa/inet.h>
#endif

static const char GUIDE_DOCS_URL_CN[] =
        "https://developer-cn.picoxr.com/document/unity/pico-emulator/";
static const char GUIDE_DOCS_URL_EN[] =
        "https://developer.picoxr.com/document/unity/pico-emulator/";

static void handleGuestToHostCommand(void* handle,
                                     const uint8_t* buf,
                                     size_t size) {
    auto cmdHandle = static_cast<PicoUiCommandHandle*>(handle);
    GuestCommand guestCommand;
    memcpy(&guestCommand, buf, sizeof(guestCommand));
    guestCommand.type = ntohl(guestCommand.type);
    emit cmdHandle->handleGuestCommand(guestCommand);
}

PicoUiCommandHandle::PicoUiCommandHandle(EmulatorQtWindow* emulatorWindow,
                                         QObject* parent)
    : QObject(parent), mEmulatorWindow(emulatorWindow) {
    qRegisterMetaType<GuestCommand>();
    QObject::connect(this, &PicoUiCommandHandle::handleGuestCommand, this,
                     &PicoUiCommandHandle::slot_handleGuestCommand);

    getConsoleAgents()->picopipe->setEnabled(true);
    getConsoleAgents()->picopipe->registerGuestPicoemuCallback(
            "emuqtcommand", &handleGuestToHostCommand, this);

    mHMDSimulator = new PicoHMDSimulator(mEmulatorWindow, this, this);
    mControllerSimulator =
            new PicoControllerSimulator(mEmulatorWindow, this, this);
    mEyeHandSimulator = new PicoEyeHandSimulator(mEmulatorWindow, this, this);

    startedFromIDE = getConsoleAgents()
                             ->settings->android_cmdLineOptions()
                             ->qt_hide_window;
    // Todo: 后续与XrRuntime探讨是否支持切换左右眼
    // mDisplayMode = static_cast<DisplayMode>(
    //         getConsoleAgents()->emu->getPicoEmulatorMonocular());
    // mDisplayMode = DisplayMode::RIGHT_EYE;
}

PicoUiCommandHandle::~PicoUiCommandHandle() {
    getConsoleAgents()->picopipe->setEnabled(false);
    if (mControllerSimulator) {
        delete mControllerSimulator;
        mControllerSimulator = nullptr;
    }
    if (mEyeHandSimulator) {
        delete mEyeHandSimulator;
        mEyeHandSimulator = nullptr;
    }
    if (mHMDSimulator) {
        delete mHMDSimulator;
        mHMDSimulator = nullptr;
    }
}

void PicoUiCommandHandle::handleUICommand(QtUICommand cmd,
                                          bool down,
                                          std::string extra) {
    switch (cmd) {
        case QtUICommand::TOOL_HOME: {
            backToHomePage(down);
            break;
        }
        case QtUICommand::TOOL_SCENE: {
            if (down) {
                switchEmulatorScene();
            }
            break;
        }
        case QtUICommand::TOOL_CONTROLLER: {
            if (down) {
                controllerKeyOpen = extra == "On";
                if (controllerKeyOpen) {
                    // 游戏手柄按键模式下，连接双手柄
                    mControllerSimulator->connectController(
                            static_cast<int32_t>(EmuHand::BOTH_HAND));
                    // Remind user to check controller settings
                    mEmulatorWindow->picoExtendedWindow()->showPane(
                            PANE_IDX_CONTROLLER_SETTING);
                } else {
                    mControllerSimulator->connectController(
                            static_cast<int32_t>(mOnlineHand));
                    mControllerSimulator->resetControllerPose();
                }
            }
            break;
        }
        case QtUICommand::TOOL_KEYBOARD: {
            if (down) {
                keyboardInputOpen = extra == "On";
            }
            break;
        }
        case QtUICommand::TOOL_DEBUGUI: {
            if (down) {
                mEmulatorWindow->picoExtendedWindow()->showPane(
                        PANE_IDX_SETTINGS);
            }
            break;
        }
        case QtUICommand::TOOL_SCREENSHOT: {
            if (down) {
                mEmulatorWindow->screenshot();
            }
            break;
        }
        case QtUICommand::TOOL_RECORD_SCREEN: {
            if (down) {
                mEmulatorWindow->picoExtendedWindow();
            }
            break;
        }
        case QtUICommand::TOOL_STOP_RECORD: {
            if (down) {
                mEmulatorWindow->picoExtendedWindow()->showPane(
                        PANE_IDX_RECORD);
            }
            break;
        }
        case QtUICommand::TOOL_SETTINGS: {
            if (down) {
                mEmulatorWindow->picoExtendedWindow()->showPane(
                        PANE_IDX_BATTERY);
            }
            break;
        }
        case QtUICommand::TOOL_HELP: {
            if (down) {
                if (getConsoleAgents()->emu->isOversea()) {
                    QDesktopServices::openUrl(
                            QUrl::fromEncoded(GUIDE_DOCS_URL_EN));
                } else {
                    QDesktopServices::openUrl(
                            QUrl::fromEncoded(GUIDE_DOCS_URL_CN));
                }
            }
            break;
        }
        case QtUICommand::OPA_INTERACTION: {
            if (down && (extra == "LEFT")) {
                mHMDSimulator->setOperationMode(OperationMode::LEFT_CONTROLLER);
                mOnlineHand = EmuHand::LEFT_HAND;
                setTrackingMode(TrackingMode::CONTROLLER_TRACKING);
                // 游戏手柄按键模式下，保持双手连接
                if (!controllerKeyOpen) {
                    dinfo("connectController left hand");
                    mControllerSimulator->connectController(
                            static_cast<int32_t>(mOnlineHand));
                    mControllerSimulator->resetControllerPose();
                }
            } else if (down && (extra == "RIGHT")) {
                mHMDSimulator->setOperationMode(
                        OperationMode::RIGHT_CONTROLLER);
                mOnlineHand = EmuHand::RIGHT_HAND;
                setTrackingMode(TrackingMode::CONTROLLER_TRACKING);
                if (!controllerKeyOpen) {
                    dinfo("connectController right hand");
                    mControllerSimulator->connectController(
                            static_cast<int32_t>(mOnlineHand));
                    mControllerSimulator->resetControllerPose();
                }
            } else if (down && (extra == "EYE")) {
                mHMDSimulator->setOperationMode(OperationMode::EYE_HAND);
                setTrackingMode(TrackingMode::EYE_HAND_TRACKING);
                mEyeHandSimulator->resetEyePose();
            }
            break;
        }
        case QtUICommand::OPA_VERTICAL_PAN: {
            if (down) {
                mHMDSimulator->setOperationMode(OperationMode::CAMERA_PAN);
            }
            break;
        }
        case QtUICommand::OPA_HORIZONTAL_PAN: {
            if (down) {
                mHMDSimulator->setOperationMode(OperationMode::CAMERA_DOLLY);
            }
            break;
        }
        case QtUICommand::OPA_CAMERA_PITCH: {
            if (down) {
                mHMDSimulator->setOperationMode(OperationMode::CAMERA_TILT);
            }
            break;
        }
        case QtUICommand::OPA_CAMERA_ROTATION: {
            if (down) {
                mHMDSimulator->setOperationMode(OperationMode::CAMERA_ORBIT);
            }
            break;
        }
        case QtUICommand::OPA_CAMERA_RESET: {
            if (down) {
                resetCameraPose();
            }
            break;
        }
        default:;
    }
}

void PicoUiCommandHandle::handleQtKeyEvent(QKeyEvent* event) {
    // "Ctrl+R" and "command+R" is the shortcut key for resetCamera
    if (event->type() == QEvent::KeyPress && event->key() == Qt::Key_R &&
        event->modifiers() == Qt::ControlModifier) {
        resetCameraPose();
        return;
    }

    if (controllerKeyOpen &&
        mTrackingMode == TrackingMode::CONTROLLER_TRACKING) {
        mControllerSimulator->handleQtKeyEvent(event);
        return;
    }

    if (!controllerKeyOpen) {
        mHMDSimulator->handleQtKeyEvent(event);
        if (mTrackingMode == TrackingMode::CONTROLLER_TRACKING) {
            mControllerSimulator->handleQtKeyEvent(event);
        } else if (mTrackingMode == TrackingMode::EYE_HAND_TRACKING) {
            mEyeHandSimulator->handleQtKeyEvent(event);
        }
    }
}

void PicoUiCommandHandle::handleQtLeaveEvent(QEvent* event) {
    mHMDSimulator->handleQtLeaveEvent(event);
    if (mTrackingMode == TrackingMode::CONTROLLER_TRACKING) {
        mControllerSimulator->handleQtLeaveEvent(event);
    } else if (mTrackingMode == TrackingMode::EYE_HAND_TRACKING) {
        mEyeHandSimulator->handleQtLeaveEvent(event);
    }
}

void PicoUiCommandHandle::handleQtMouseEvent(QMouseEvent* event) {
    mHMDSimulator->handleQtMouseEvent(event);
    if (mTrackingMode == TrackingMode::CONTROLLER_TRACKING) {
        mControllerSimulator->handleQtMouseEvent(event);
    } else if (mTrackingMode == TrackingMode::EYE_HAND_TRACKING) {
        mEyeHandSimulator->handleQtMouseEvent(event);
    }
}

void PicoUiCommandHandle::handleQtWheelEvent(QWheelEvent* event) {
    mHMDSimulator->handleQtWheelEvent(event);
}

void PicoUiCommandHandle::handleGestureEvent(const QGestureEvent& event) {
    mHMDSimulator->handleGestureEvent(event);
}

PicoControllerSimulator* PicoUiCommandHandle::controllerSimulator() const {
    return mControllerSimulator;
}

PicoHMDSimulator* PicoUiCommandHandle::hmdSimulator() const {
    return mHMDSimulator;
}

PicoEyeHandSimulator* PicoUiCommandHandle::eyeHandSimulator() const {
    return mEyeHandSimulator;
}

void PicoUiCommandHandle::slot_handleGuestCommand(GuestCommand cmd) {
    auto cmdType = static_cast<GuestCommandType>(cmd.type);
    switch (cmdType) {
        case GuestCommandType::PICO_SERVICE_STARTED: {
            D("GetGuestCmd: PICO_SERVICE_STARTED\n");
            // init controller button status
            mEmulatorWindow->bottomToolWindow()->initButtonsStatus();
            // reset rom tracking mode
            resetTrackingMode();
            // reset camera to default position
            resetCameraPose();
            // clear DebugUI config
            if (mEmulatorWindow->extendWindowIsExist()) {
                dinfo("extendWindowIsExist");
                mEmulatorWindow->picoExtendedWindow()->clearDebugUIConfig();
            }
            break;
        }
        case GuestCommandType::GET_CURRENT_FOV: {
            D("GetGuestCmd: GET_CURRENT_FOV, ConfigFOV %f\n", cmd.value);
            break;
        }
        case GuestCommandType::SWITCH_TO_CONTROLLER_TRACKING: {
            D("GetGuestCmd: SWITCH_TO_CONTROLLER_TRACKING\n");
            if (mOnlineHand == EmuHand::LEFT_HAND) {
                mEmulatorWindow->bottomToolWindow()->switchTrackingMode(0);
            } else if (mOnlineHand == EmuHand::RIGHT_HAND) {
                mEmulatorWindow->bottomToolWindow()->switchTrackingMode(1);
            }
            break;
        }
        case GuestCommandType::SWITCH_TO_EYE_TRACKING: {
            D("GetGuestCmd: SWITCH_TO_EYE_TRACKING\n");
            mEmulatorWindow->bottomToolWindow()->switchTrackingMode(2);
            break;
        }
        case GuestCommandType::KEYBOARD_TO_INPUT: {
            D("GetGuestCmd: KEYBOARD_TO_INPUT\n");
            mEmulatorWindow->leftToolWindow()->switchKeyboardMode(1);
            break;
        }
        case GuestCommandType::KEYBOARD_TO_CAMERACONTROL: {
            D("GetGuestCmd: KEYBOARD_TO_CAMERACONTROL\n");
            mEmulatorWindow->leftToolWindow()->switchKeyboardMode(0);
            break;
        }
        default:
            break;
    }
}

void PicoUiCommandHandle::backToHomePage(bool down) {
    if (mTrackingMode == TrackingMode::CONTROLLER_TRACKING) {
        D("%s: down:%d, controller tracking mode\n", __func__, down);
        mControllerSimulator->forwardControllerKey(
                static_cast<int32_t>(mOnlineHand),
                static_cast<int32_t>(HookkeyType::HOOKKEY_HOME),
                static_cast<int32_t>(down));
    } else if (mTrackingMode == TrackingMode::EYE_HAND_TRACKING) {
        D("%s: down:%d, eye-hand tracking mode\n", __func__, down);
        mEyeHandSimulator->forwardHomeEvent(down);
    }
}

void PicoUiCommandHandle::resetCameraPose() {
    mHMDSimulator->resetCameraPose();
    mControllerSimulator->resetControllerPose();
    mControllerSimulator->resetLocalTransform();
};

void PicoUiCommandHandle::resetTrackingMode() {
    if (mTrackingMode == TrackingMode::UNKNOWN) {
        dinfo("resetTrackingMode: mTrackingMode is UNKNOWN ");
        return;
    }
    setTrackingMode(mTrackingMode);
}

void PicoUiCommandHandle::switchEmulatorScene() {}

void PicoUiCommandHandle::setTrackingMode(TrackingMode mode) {
    // only SpaceOS support eye-hand tracking
    if (!getConsoleAgents()->emu->isSpaceOS() &&
        mode == TrackingMode::EYE_HAND_TRACKING) {
        return;
    }

    mTrackingMode = mode;
    // set PICO OS tracking mode
    HostCommand hostCmd;
    if (mode == TrackingMode::EYE_HAND_TRACKING) {
        // notify guest to start eye-hand tracking
        hostCmd = {
                HostCommandType::START_EYEHAND_TRACKING,
                static_cast<int32_t>(controllerKeyOpen ? EmuHand::BOTH_HAND
                                                       : mOnlineHand),
        };
    } else if (mode == TrackingMode::CONTROLLER_TRACKING) {
        // notify guest to start controller tracking
        hostCmd = {
                HostCommandType::START_CONTROLLER_TRACKING,
                static_cast<int32_t>(controllerKeyOpen ? EmuHand::BOTH_HAND
                                                       : mOnlineHand),
        };
    }
    // send host command to guest
    getConsoleAgents()->picopipe->sendGuestPicoemuContents(
            "emuqtcommand", reinterpret_cast<const uint8_t*>(&hostCmd),
            sizeof(hostCmd));
}

void PicoUiCommandHandle::runAdbCommand(const std::string& tag,
                                        const std::vector<std::string>& cmd) {
    auto adbInterface =
            android::emulation::AdbInterface::createGlobalOwnThread();
    adbInterface->runAdbCommand(
            cmd,
            [this, cmd,
             tag](const android::emulation::OptionalAdbCommandResult& result) {
                const char* status = (result && result->exit_code == 0)
                                             ? " success "
                                             : " failed  ";
                std::cout << "[PICO:" << tag << "]" << status << ": adb";
                for (const auto& arg : cmd) {
                    std::cout << " " << arg;
                }
                std::cout << std::endl;
            },
            android::base::System::kInfinite);
}