// Copyright 2015-2017 The Android Open Source Project
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
// http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <QSemaphore>
#include <QString>
#include <array>
#include <initializer_list>
#include <mutex>
#include <string>
#include <utility>

#include "android/avd/info.h"             // for avdInfo_getCach...
#include "android/base/files/IniFile.h"                  // fir IniFile
#include "aemu/base/logging/CLog.h"
#include "aemu/base/logging/Log.h"
#include "aemu/base/threads/Thread.h"
#include "android/cmdline-definitions.h"
#include "android/console.h"
#include "android/emulation/control/globals_agent.h"
#include "android/emulation/control/sensors_agent.h"
#include "android/emulation/resizable_display_config.h"
#include "android/emulator-window.h"
#include "android/hw-sensors.h"
#include "android/skin/qt/OverlayMessageCenter.h"
#include "android/skin/qt/emulator-qt-window.h"
#include "android/skin/qt/extended-pages/microphone-page.h"
#include "android/skin/qt/qt-ui-commands.h"
#include "android/skin/qt/tool-window.h"
#include "android/skin/winsys.h"
#include "android/user-config.h"
#include "glm/detail/func_geometric.hpp"
#include "glm/detail/type_vec.hpp"
#include "glm/detail/type_vec3.hpp"
#include "host-common/MultiDisplay.h"
#include "host-common/misc.h"
#include "host-common/qt_ui_defs.h"
#include "host-common/window_agent.h"
#include "android/base/logging/StudioMessage.h"

/* set >0 for very verbose debugging */
// #define DEBUG 1
#ifndef DEBUG
#define DD(...) (void)0
#else
#define DD(fmt, ...) \
    dinfo("window-agent-impl: %s:%d| " fmt, __func__, __LINE__, ##__VA_ARGS__)
#endif

// The following table is based on the layout of a 98-key keyboard.
const QHash<int, int> LinuxQtKeyMap = {
        // line 1
        {LINUX_KEY_ESC, Qt::Key_Escape},
        {LINUX_KEY_F1, Qt::Key_F1},
        {LINUX_KEY_F2, Qt::Key_F2},
        {LINUX_KEY_F3, Qt::Key_F3},
        {LINUX_KEY_F4, Qt::Key_F4},
        {LINUX_KEY_F5, Qt::Key_F5},
        {LINUX_KEY_F6, Qt::Key_F6},
        {LINUX_KEY_F7, Qt::Key_F7},
        {LINUX_KEY_F8, Qt::Key_F8},
        {LINUX_KEY_F9, Qt::Key_F9},
        {LINUX_KEY_F10, Qt::Key_F10},
        {LINUX_KEY_F11, Qt::Key_F11},
        {LINUX_KEY_F12, Qt::Key_F12},

        // line 2
        // ` 待补充
        {LINUX_KEY_GRAVE, Qt::Key_AsciiTilde},
        {LINUX_KEY_1, Qt::Key_1},
        {LINUX_KEY_2, Qt::Key_2},
        {LINUX_KEY_3, Qt::Key_3},
        {LINUX_KEY_4, Qt::Key_4},
        {LINUX_KEY_5, Qt::Key_5},
        {LINUX_KEY_6, Qt::Key_6},
        {LINUX_KEY_7, Qt::Key_7},
        {LINUX_KEY_8, Qt::Key_8},
        {LINUX_KEY_9, Qt::Key_9},
        {LINUX_KEY_0, Qt::Key_0},
        {LINUX_KEY_MINUS, Qt::Key_Minus},
        {LINUX_KEY_EQUAL, Qt::Key_Equal},
        {LINUX_KEY_BACKSPACE, Qt::Key_Backspace},

        // line 3
        {LINUX_KEY_TAB, Qt::Key_Tab},
        {LINUX_KEY_Q, Qt::Key_Q},
        {LINUX_KEY_W, Qt::Key_W},
        {LINUX_KEY_E, Qt::Key_E},
        {LINUX_KEY_R, Qt::Key_R},
        {LINUX_KEY_T, Qt::Key_T},
        {LINUX_KEY_Y, Qt::Key_Y},
        {LINUX_KEY_U, Qt::Key_U},
        {LINUX_KEY_I, Qt::Key_I},
        {LINUX_KEY_O, Qt::Key_O},
        {LINUX_KEY_P, Qt::Key_P},
        {LINUX_KEY_LEFTBRACE, Qt::Key_BraceLeft},
        {LINUX_KEY_RIGHTBRACE, Qt::Key_BraceRight},
        {LINUX_KEY_BACKSLASH, Qt::Key_Backslash},

        // line 4
        {LINUX_KEY_CAPSLOCK, Qt::Key_CapsLock},
        {LINUX_KEY_A, Qt::Key_A},
        {LINUX_KEY_S, Qt::Key_S},
        {LINUX_KEY_D, Qt::Key_D},
        {LINUX_KEY_F, Qt::Key_F},
        {LINUX_KEY_G, Qt::Key_G},
        {LINUX_KEY_H, Qt::Key_H},
        {LINUX_KEY_J, Qt::Key_J},
        {LINUX_KEY_K, Qt::Key_K},
        {LINUX_KEY_L, Qt::Key_L},
        {LINUX_KEY_SEMICOLON, Qt::Key_Semicolon},
        {LINUX_KEY_APOSTROPHE, Qt::Key_Apostrophe},
        {LINUX_KEY_ENTER, Qt::Key_Enter},

        // line 5
        {LINUX_KEY_LEFTSHIFT, Qt::Key_Shift},
        {LINUX_KEY_Z, Qt::Key_Z},
        {LINUX_KEY_X, Qt::Key_X},
        {LINUX_KEY_C, Qt::Key_C},
        {LINUX_KEY_V, Qt::Key_V},
        {LINUX_KEY_B, Qt::Key_B},
        {LINUX_KEY_N, Qt::Key_N},
        {LINUX_KEY_M, Qt::Key_M},
        {LINUX_KEY_COMMA, Qt::Key_Comma},
        {LINUX_KEY_DOT, Qt::Key_Period},
        {LINUX_KEY_SLASH, Qt::Key_Slash},
        {LINUX_KEY_RIGHTSHIFT, Qt::Key_Shift},

        // line 6
        {LINUX_KEY_LEFTCTRL, Qt::Key_Control},
        // 待补充win
        {LINUX_KEY_LEFTALT, Qt::Key_Alt},
        {LINUX_KEY_SPACE, Qt::Key_Space},
        {LINUX_KEY_RIGHTALT, Qt::Key_AltGr},
        {LINUX_KEY_RIGHTCTRL, Qt::Key_Control},

        {LINUX_KEY_LEFT, Qt::Key_Left},
        {LINUX_KEY_RIGHT, Qt::Key_Right},
        {LINUX_KEY_UP, Qt::Key_Up},
        {LINUX_KEY_DOWN, Qt::Key_Down},
        {LINUX_KEY_END, Qt::Key_End},
        {LINUX_KEY_HOME, Qt::Key_Home},

        // right numeric keypad
        {LINUX_KEY_DELETE, Qt::Key_Delete},
        {LINUX_KEY_INSERT, Qt::Key_Insert},
        {LINUX_KEY_PAGEUP, Qt::Key_PageUp},
        {LINUX_KEY_PAGEDOWN, Qt::Key_PageDown},
        {LINUX_KEY_NUMLOCK, Qt::Key_NumLock},
        {LINUX_KEY_KPSLASH, Qt::Key_Slash},        // /
        {LINUX_KEY_KPASTERISK, Qt::Key_Asterisk},  // *
        {LINUX_KEY_KPMINUS, Qt::Key_Minus},        // -
        {LINUX_KEY_KPPLUS, Qt::Key_Plus},          // +
        {LINUX_KEY_KPDOT, Qt::Key_Period},         // .
        {LINUX_KEY_KPENTER, Qt::Key_Enter},
        {LINUX_KEY_KP1, Qt::Key_1},
        {LINUX_KEY_KP2, Qt::Key_2},
        {LINUX_KEY_KP3, Qt::Key_3},
        {LINUX_KEY_KP4, Qt::Key_4},
        {LINUX_KEY_KP5, Qt::Key_5},
        {LINUX_KEY_KP6, Qt::Key_6},
        {LINUX_KEY_KP7, Qt::Key_7},
        {LINUX_KEY_KP8, Qt::Key_8},
        {LINUX_KEY_KP9, Qt::Key_9},
        {LINUX_KEY_KP0, Qt::Key_0},
};

std::unordered_map<std::string, int> commandMap{
        {"PicoHome", 1},
        {"PicoSwitchMRSence", 2},
        {"PicoEnableControllerMode", 3},
        {"PicoDisableControllerMode", 4},
        {"PicoEnableKeyboardMode", 5},
        {"PicoDisableKeyboardMode", 6},
        {"PicoTackScreenshot", 7},
        {"PicoRecordScreen", 8},
        {"PicoSetting", 9},
        {"PicoHelp", 10},
        {"PicoChangeToLeftController", 11},
        {"PicoChangeToRightController", 12},
        {"PicoVerticalPanMode", 13},
        {"PicoHorizontalPanMode", 14},
        {"PicoCameraPitchMode", 15},
        {"PicoCameraRotationMode", 16},
        {"PicoResetCamera", 17},
};

// Set this to true if you wish to enable debugging of the window position.
constexpr bool DEBUG_GRPC_ENDPOINT = false;
std::mutex s_extendedWindow;

static_assert(WINDOW_MESSAGE_GENERIC == int(Ui::OverlayMessageType::None),
              "Bad message type enum value (None)");
static_assert(WINDOW_MESSAGE_INFO == int(Ui::OverlayMessageType::Info),
              "Bad message type enum value (Info)");
static_assert(WINDOW_MESSAGE_WARNING == int(Ui::OverlayMessageType::Warning),
              "Bad message type enum value (Warning)");
static_assert(WINDOW_MESSAGE_ERROR == int(Ui::OverlayMessageType::Error),
              "Bad message type enum value (Error)");
static_assert(WINDOW_MESSAGE_OK == int(Ui::OverlayMessageType::Ok),
              "Bad message type enum value (Ok)");

static bool gUserSettingIsDontSaveSnapshot = true;
static QSemaphore gWindowPosSemaphore;

static SkinRotation getRotation() {
    const QAndroidSensorsAgent* sensorsAgent = getConsoleAgents()->sensors;
    if (!sensorsAgent)
        return SKIN_ROTATION_0;
    sensorsAgent->advanceTime();
    glm::vec3 device_accelerometer;
    auto out = {&device_accelerometer.x, &device_accelerometer.y,
                &device_accelerometer.z};
    sensorsAgent->getSensor(ANDROID_SENSOR_ACCELERATION, out.begin(),
                            out.size());
    glm::vec3 normalized_accelerometer = glm::normalize(device_accelerometer);

    static const std::array<std::pair<glm::vec3, SkinRotation>, 4> directions{
            std::make_pair(glm::vec3(0.0f, 1.0f, 0.0f), SKIN_ROTATION_0),
            std::make_pair(glm::vec3(-1.0f, 0.0f, 0.0f), SKIN_ROTATION_90),
            std::make_pair(glm::vec3(0.0f, -1.0f, 0.0f), SKIN_ROTATION_180),
            std::make_pair(glm::vec3(1.0f, 0.0f, 0.0f), SKIN_ROTATION_270)};
    SkinRotation coarse_orientation = SKIN_ROTATION_0;
    for (const auto& v : directions) {
        if (fabs(glm::dot(normalized_accelerometer, v.first) - 1.f) < 0.1f) {
            coarse_orientation = v.second;
            break;
        }
    }
    return coarse_orientation;
}

QSet<int> downKeys;

static void sendKeyEventToWindow(int key, bool down) {
    EmulatorQtWindow* const window = EmulatorQtWindow::getInstance();
    if (window == nullptr) {
        return;
    }

    int keycode;
    if (LinuxQtKeyMap.contains(key)) {
        keycode = LinuxQtKeyMap.value(key);
    } else {
        return;
    }

    window->runOnUiThread([window, keycode, down]() {
        QKeyEvent* keyevent = nullptr;
        if (down) {
// Resolve macro definition conflicts on the Linux platform
#ifdef KeyPress
            keyevent =
                    new QKeyEvent((QEvent::Type)(6), keycode, Qt::NoModifier);
#else
            keyevent = new QKeyEvent(QEvent::KeyPress, keycode, Qt::NoModifier);
#endif  // KeyPress
            window->keyPressEvent(keyevent);
        } else {
#ifdef KeyRelease
            keyevent =
                    new QKeyEvent((QEvent::Type)(7), keycode, Qt::NoModifier);
#else
            keyevent =
                    new QKeyEvent(QEvent::KeyRelease, keycode, Qt::NoModifier);
#endif  // KeyRelease
            window->keyReleaseEvent(keyevent);
        }
        delete keyevent;
    });
}

static void sendMouseEventToWindow(int x,
                                   int y,
                                   int z,
                                   int buttonsState,
                                   int displayId) {
    EmulatorQtWindow* const window = EmulatorQtWindow::getInstance();
    if (window == nullptr) {
        return;
    }

    window->runOnUiThread([window, x, y, buttonsState]() {
        QMouseEvent* mouseevent = nullptr;
        switch (buttonsState) {
            case 0: {
                mouseevent = new QMouseEvent(QEvent::MouseMove, QPointF(x, y),
                                             Qt::NoButton, Qt::NoButton,
                                             Qt::NoModifier);
                window->mouseMoveEvent(mouseevent);
                break;
            }
            case 1: {
                mouseevent = new QMouseEvent(QEvent::MouseButtonPress,
                                             QPointF(x, y), Qt::LeftButton,
                                             Qt::LeftButton, Qt::NoModifier);
                window->mousePressEvent(mouseevent);
                break;
            }
            case 2: {
                mouseevent = new QMouseEvent(QEvent::MouseMove, QPointF(x, y),
                                             Qt::LeftButton, Qt::LeftButton,
                                             Qt::NoModifier);
                window->mouseMoveEvent(mouseevent);
                break;
            }
            case 3: {
                mouseevent = new QMouseEvent(QEvent::MouseButtonRelease,
                                             QPointF(x, y), Qt::LeftButton,
                                             Qt::LeftButton, Qt::NoModifier);
                window->mouseReleaseEvent(mouseevent);
                break;
            }
            case 4: {
                mouseevent = new QMouseEvent(QEvent::MouseButtonPress,
                                             QPointF(x, y), Qt::MiddleButton,
                                             Qt::MiddleButton, Qt::NoModifier);
                window->mousePressEvent(mouseevent);
                break;
            }
            case 5: {
                mouseevent = new QMouseEvent(QEvent::MouseMove, QPointF(x, y),
                                             Qt::MiddleButton, Qt::MiddleButton,
                                             Qt::NoModifier);
                window->mouseMoveEvent(mouseevent);
                break;
            }
            case 6: {
                mouseevent = new QMouseEvent(QEvent::MouseButtonRelease,
                                             QPointF(x, y), Qt::MiddleButton,
                                             Qt::MiddleButton, Qt::NoModifier);
                window->mouseReleaseEvent(mouseevent);
                break;
            }
            case 7: {
                mouseevent = new QMouseEvent(QEvent::MouseButtonPress,
                                             QPointF(x, y), Qt::RightButton,
                                             Qt::RightButton, Qt::NoModifier);
                window->mousePressEvent(mouseevent);
                break;
            }
            case 8: {
                mouseevent = new QMouseEvent(QEvent::MouseMove, QPointF(x, y),
                                             Qt::RightButton, Qt::RightButton,
                                             Qt::NoModifier);
                window->mouseMoveEvent(mouseevent);
                break;
            }
            case 9: {
                mouseevent = new QMouseEvent(QEvent::MouseButtonRelease,
                                             QPointF(x, y), Qt::RightButton,
                                             Qt::RightButton, Qt::NoModifier);
                window->mouseReleaseEvent(mouseevent);
                break;
            }
            case 10: {
                mouseevent = new QMouseEvent(QEvent::MouseButtonPress,
                                             QPointF(x, y), Qt::LeftButton,
                                             Qt::LeftButton, Qt::ShiftModifier);
                window->mousePressEvent(mouseevent);
                break;
            }
            case 11: {
                mouseevent = new QMouseEvent(QEvent::MouseMove, QPointF(x, y),
                                             Qt::LeftButton, Qt::LeftButton,
                                             Qt::ShiftModifier);
                window->mouseMoveEvent(mouseevent);
                break;
            }
            case 12: {
                mouseevent = new QMouseEvent(QEvent::MouseButtonRelease,
                                             QPointF(x, y), Qt::LeftButton,
                                             Qt::LeftButton, Qt::ShiftModifier);
                window->mouseReleaseEvent(mouseevent);
                break;
            }
            case 13: {
                mouseevent = new QMouseEvent(
                        QEvent::MouseButtonPress, QPointF(x, y), Qt::LeftButton,
                        Qt::LeftButton, Qt::ControlModifier);
                window->mousePressEvent(mouseevent);
                break;
            }
            case 14: {
                mouseevent = new QMouseEvent(QEvent::MouseMove, QPointF(x, y),
                                             Qt::LeftButton, Qt::LeftButton,
                                             Qt::ControlModifier);
                window->mouseMoveEvent(mouseevent);
                break;
            }
            case 15: {
                mouseevent = new QMouseEvent(
                        QEvent::MouseButtonRelease, QPointF(x, y),
                        Qt::LeftButton, Qt::LeftButton, Qt::ControlModifier);
                window->mouseReleaseEvent(mouseevent);
                break;
            }
            case 16: {
                mouseevent = new QMouseEvent(QEvent::MouseButtonPress,
                                             QPointF(x, y), Qt::LeftButton,
                                             Qt::LeftButton, Qt::AltModifier);
                window->mousePressEvent(mouseevent);
                break;
            }
            case 17: {
                mouseevent = new QMouseEvent(QEvent::MouseMove, QPointF(x, y),
                                             Qt::LeftButton, Qt::LeftButton,
                                             Qt::AltModifier);
                window->mouseMoveEvent(mouseevent);
                break;
            }
            case 18: {
                mouseevent = new QMouseEvent(QEvent::MouseButtonRelease,
                                             QPointF(x, y), Qt::LeftButton,
                                             Qt::LeftButton, Qt::AltModifier);
                window->mouseReleaseEvent(mouseevent);
                break;
            }
        }
        delete mouseevent;
    });
}

static void sendWheelEventToWindow(int dx, int dy, int displayId) {
    EmulatorQtWindow* const window = EmulatorQtWindow::getInstance();
    if (window == nullptr) {
        return;
    }

    window->runOnUiThread([window, dx, dy]() {
        QWheelEvent* wheelevent = nullptr;
#if QT_VERSION >= 0x060000
        wheelevent = new QWheelEvent(QPointF(0, 0), QPointF(0, 0), QPoint(0, 0),
                                     QPoint(dx, dy), Qt::MiddleButton,
                                     Qt::NoModifier, Qt::ScrollBegin, false);
#else
        wheelevent = new QWheelEvent(QPointF(0, 0), dy, Qt::MiddleButton,
                                     Qt::NoModifier);
#endif  // QT_VERSION
        window->runOnUiThread(
                [window, wheelevent]() { window->wheelEvent(wheelevent); });
        delete wheelevent;
    });
}

static int HomeCount = 0;

static void sendUIEventToWindow(const char* command) {
    EmulatorQtWindow* const window = EmulatorQtWindow::getInstance();
    if (window == nullptr) {
        return;
    }

    std::string cmd(command);
    switch (commandMap[cmd]) {
        case 1: {
            // "PicoHome"
            HomeCount += 1;
            if (HomeCount % 2 == 1) {
                window->runOnUiThread([window]() {
                    window->leftToolWindow()->on_home_button_pressed();
                });
            } else {
                window->runOnUiThread([window]() {
                    window->leftToolWindow()->on_home_button_released();
                });
            }
            break;
        }
        case 2: {
            // "PicoSwitchMRSence"
            window->runOnUiThread([window]() {
                window->leftToolWindow()->on_scence_button_clicked();
            });
            break;
        }
        case 3: {
            // "PicoEnableControllerMode"
            window->runOnUiThread([window]() {
                window->picoUiCommandHandle()->handleUICommand(
                        QtUICommand::TOOL_CONTROLLER, std::string("On"));
            });
            break;
        }
        case 4: {
            // "PicoDisableControllerMode"
            window->runOnUiThread([window]() {
                window->picoUiCommandHandle()->handleUICommand(
                        QtUICommand::TOOL_CONTROLLER, std::string("Off"));
            });
            break;
        }
        case 5: {
            // "PicoEnableKeyboardMode"
            window->runOnUiThread([window]() {
                window->picoUiCommandHandle()->handleUICommand(
                        QtUICommand::TOOL_KEYBOARD, std::string("On"));
            });
            break;
        }
        case 6: {
            // "PicoDisableKeyboardMode"
            window->runOnUiThread([window]() {
                window->picoUiCommandHandle()->handleUICommand(
                        QtUICommand::TOOL_KEYBOARD, std::string("Off"));
            });
            break;
        }
        case 7: {
            // "PicoTackScreenshot"
            window->runOnUiThread([window]() {
                window->leftToolWindow()->on_take_screenshot_button_pressed();
            });
            break;
        }
        case 8: {
            // "PicoRecordScreen"
            window->runOnUiThread([window]() {
                window->leftToolWindow()->on_screen_record_button_clicked();
            });
            break;
        }
        case 9: {
            // "PicoSetting"
            window->runOnUiThread([window]() {
                window->leftToolWindow()->on_settings_button_clicked();
            });
            break;
        }
        case 10: {
            // "PicoHelp"
            window->runOnUiThread([window]() {
                window->leftToolWindow()->slotHelpButtonClicked();
            });
            break;
        }
        case 11: {
            // "PicoChangeToLeftController"
            window->runOnUiThread([window]() {
                window->picoUiCommandHandle()->handleUICommand(
                        QtUICommand::OPA_INTERACTION, std::string("LEFT"));
            });
            break;
        }
        case 12: {
            //  "PicoChangeToRightController"
            window->runOnUiThread([window]() {
                window->picoUiCommandHandle()->handleUICommand(
                        QtUICommand::OPA_INTERACTION, std::string("RIGHT"));
            });
            break;
        }
        case 13: {
            // "PicoVerticalPanMode"
            window->runOnUiThread([window]() {
                window->bottomToolWindow()->on_vertical_pan_button_clicked();
            });
            break;
        }
        case 14: {
            // "PicoHorizontalPanMode"
            window->runOnUiThread([window]() {
                window->bottomToolWindow()->on_horizontal_pan_button_clicked();
            });
            break;
        }
        case 15: {
            // "PicoCameraPitchMode"
            window->runOnUiThread([window]() {
                window->bottomToolWindow()->on_camera_pitch_button_clicked();
            });
            break;
        }
        case 16: {
            //  "PicoCameraRotationMode"
            window->runOnUiThread([window]() {
                window->bottomToolWindow()->on_camera_rotation_button_clicked();
            });
            break;
        }
        case 17: {
            // "PicoResetCamera"
            window->runOnUiThread([window]() {
                window->bottomToolWindow()->on_camera_reset_button_clicked();
            });
            break;
        }
        default: {
            break;
        }
    }
}

static std::string getBuildPropValue(const std::string& buildPropKey) {
    // open emulator build.prop file
    const auto buildProps =
            avdInfo_getBuildProperties(getConsoleAgents()->settings->avdInfo());
    if (!buildProps) {
        derror("fail: not find build.prop");
        return "";
    }
    // find build property
    android::base::IniFile ini((const char*)buildProps->data, buildProps->size);
    std::string buildPropValue = ini.getString(buildPropKey, "");
    dinfo("getBuildPropValue:%s =  %s", buildPropKey.c_str(),
          buildPropValue.c_str());
    return buildPropValue;
}

static const QAndroidEmulatorWindowAgent sQAndroidEmulatorWindowAgent = {
        .initUI = []() { MicrophonePage::loadSettings(); },
        .getEmulatorWindow = emulator_window_get,
        .rotate90Clockwise =
                [] {
                    if (const auto instance =
                                android::MultiDisplay::getInstance()) {
                        if (instance &&
                            (android_foldable_is_pixel_fold() ||
                             instance->isMultiDisplayEnabled() == false)) {
                            return emulator_window_rotate_90(true);
                        }
                    }
                    return false;
                },
        .rotate = emulator_window_rotate,
        .getRotation = []() -> int { return getRotation(); },

        .setPicoEmulatorMonocular = pico_emulator_set_monocular_type,
        .getPicoEmulatorMonocular = pico_emulator_get_monocular_type,
        .isSwanRom =
                [] {
                    static std::string buildPropValue =
                            getBuildPropValue("ro.product.name");
                    return buildPropValue.find("swan") != std::string::npos;
                },
        .isSpaceOS =
                [] {
                    static std::string buildPropValue =
                            getBuildPropValue("ro.build.flavor");
                    return buildPropValue.find("spaceos") != std::string::npos;
                },
        .isOversea =
                [] {
                    static std::string buildPropValue =
                            getBuildPropValue("persist.pvr.isoversea");
                    return buildPropValue.find("1") != std::string::npos;
                },
        .isDebugRom =
                [] {
                    static std::string buildPropValue =
                            getBuildPropValue("ro.build.type");
                    return buildPropValue.find("debug") != std::string::npos;
                },
        .getProductName =
                [](void* name) {
                    static std::string buildPropValue =
                            getBuildPropValue("ro.product.name");
                    if (name)
                        *((std::string*)name) = buildPropValue;
                    return true;
                },
        .getHoudiniExpireDate =
                [](void* date) {
                    static std::string buildPropValue =
                            getBuildPropValue("houdini.time");
                    if (date)
                        *((std::string*)date) = buildPropValue;
                    return true;
                },
        .getVersionSdk =
                [](int* date) {
                    static std::string buildPropValue =
                            getBuildPropValue("ro.system.build.version.sdk");
                    if (date) {
                        *date = std::stoi(buildPropValue);
                    }
                    return true;
                },

        .showMessage =
                [](const char* message, WindowMessageType type, int timeoutMs) {
                    if (const auto win = EmulatorQtWindow::getInstance()) {
                        win->showMessage(
                                QString::fromUtf8(message),
                                static_cast<Ui::OverlayMessageType>(type),
                                timeoutMs);
                    }
                    switch (type) {
                        case WINDOW_MESSAGE_ERROR:
                            USER_MESSAGE(ERROR) << message;
                            break;
                        case WINDOW_MESSAGE_WARNING:
                            USER_MESSAGE(WARNING) << message;
                            break;
                        default:
                            USER_MESSAGE(INFO) << message;
                    }
                },
        .showMessageWithDismissCallback =
                [](const char* message,
                   WindowMessageType type,
                   const char* dismissText,
                   void* context,
                   void (*func)(void*),
                   int timeoutMs) {
                    if (const auto win = EmulatorQtWindow::getInstance()) {
                        win->showMessageWithDismissCallback(
                                QString::fromUtf8(message),
                                static_cast<Ui::OverlayMessageType>(type),
                                QString::fromUtf8(dismissText),
                                [func, context] {
                                    if (func)
                                        func(context);
                                },
                                timeoutMs);
                    } else {
                        // Don't necessarily perform the func since the
                        // user doesn't get a chance to dismiss.
                        switch (type) {
                            case WINDOW_MESSAGE_ERROR:
                                derror("%s", message);
                                break;
                            case WINDOW_MESSAGE_WARNING:
                                dwarning("%s", message);
                                break;
                            default:
                                dinfo("%s", message);
                        }
                    }
                },
        .fold = [](bool is_fold) -> bool {
            if (emulator_window_recorder_state_get().state == RECORDER_RECORDING) {
                return false;
            }
            if (is_fold) {
                return android_foldable_fold();
            } else {
                return android_foldable_unfold();
            }
        },
        .isFolded = []() -> bool { return android_foldable_is_folded(); },
        .getFoldedArea = [](int* x, int* y, int* w, int* h) -> bool {
            return android_foldable_get_folded_area(x, y, w, h);
        },
        .updateFoldablePostureIndicator =
                [](bool confirmFoldedArea) {
                    if (const auto win = EmulatorQtWindow::getInstance()) {
                        QtUICommand cmd =
                                QtUICommand::UPDATE_FOLDABLE_POSTURE_INDICATOR;
                        win->runOnUiThread([win, cmd, confirmFoldedArea]() {
                            if (confirmFoldedArea) {
                                win->toolWindow()->handleUICommand(
                                        cmd, std::string("confirmFoldedArea"));
                            } else {
                                win->toolWindow()->handleUICommand(cmd);
                            }
                        });
                    }
                },
        .setPosture = [](int posture) -> bool {
            return android_foldable_set_posture(posture);
        },
        .setUIDisplayRegion =
                [](int x, int y, int w, int h, bool ignoreOrientation) {
                    // The UI display region needs to be updated when we add
                    // additional displays, or when we resize the screen. In the
                    // embedded case we do not have a visible UI, so we do not
                    // need to update display regions.
                    if (getConsoleAgents()
                                ->settings->android_cmdLineOptions()
                                ->qt_hide_window) {
                        return;
                    }
                    if (const auto win = EmulatorQtWindow::getInstance()) {
                        win->setUIDisplayRegion(x, y, w, h, ignoreOrientation);
                    };
                },
        .getMultiDisplay = [](uint32_t id,
                              int32_t* x,
                              int32_t* y,
                              uint32_t* w,
                              uint32_t* h,
                              uint32_t* dpi,
                              uint32_t* flag,
                              bool* enabled) -> bool {
            if (const auto ins = android::MultiDisplay::getInstance()) {
                return ins->getMultiDisplay(id, x, y, w, h, dpi, flag, enabled);
            }
            return false;
        },

        .setNoSkin =
                []() {
                    if (const auto win = EmulatorQtWindow::getInstance()) {
                        return win->setNoSkin();
                    }
                },
        .restoreSkin =
                []() {
                    if (const auto win = EmulatorQtWindow::getInstance()) {
                        return win->restoreSkin();
                    }
                },
        .updateUIMultiDisplayPage =
                [](uint32_t id) {
                    if (const auto win = EmulatorQtWindow::getInstance()) {
                        win->runOnUiThread(
                                [win, id]() { win->updateUIMultiDisplayPage(id); });
                    }
                },
        .addMultiDisplayWindow =
                [](uint32_t id, bool add, uint32_t w, uint32_t h) {
                    if (const auto win = EmulatorQtWindow::getInstance()) {
                        win->runOnUiThread([win, id, add, w, h]() {
                            win->addMultiDisplayWindow(id, add, w, h);
                            return;
                        });
                        return true;
                    }
                    return false;
                },
        .paintMultiDisplayWindow =
                [](uint32_t id, uint32_t texture) {
                    if (const auto win = EmulatorQtWindow::getInstance()) {
                        win->runOnUiThread([win, id, texture]() {
                            win->paintMultiDisplayWindow(id, texture);
                        });
                        return true;
                    }
                    return false;
                },
        .getMonitorRect = [](uint32_t* w, uint32_t* h) -> bool {
            SkinRect rect{0};
            skin_winsys_get_monitor_rect(&rect);
            if (w) {
                *w = rect.size.w;
            }
            if (h) {
                *h = rect.size.h;
            }
            return true;
        },
        .moveExtendedWindow =
                [](uint32_t x, uint32_t y, int horizontal, int vertical) {
                    int unused;
                    auto userConfig =
                            getConsoleAgents()->settings->userConfig();
                    if (auserConfig_getExtendedControlsPos(userConfig, &unused,
                                                           &unused, &unused,
                                                           &unused) == 0 ||
                        DEBUG_GRPC_ENDPOINT) {
                        auserConfig_setExtendedControlsPos(
                                userConfig, x, y, horizontal, vertical);
                    }
                },
#ifdef __ANDROID_EXTEND_WINDOW__
        .startExtendedWindow =
                [](int pane) {
                    std::lock_guard<std::mutex> extended(s_extendedWindow);
                    auto* win = EmulatorQtWindow::getInstance();
                    bool visibilityChanged = false;
                    if (win) {
                        QSemaphore completed;
                        visibilityChanged =
                                !win->toolWindow()->isExtendedWindowVisible();
                        win->runOnUiThread(
                                [win, pane]() {
                                    win->toolWindow()->showExtendedWindow(
                                            (ExtendedWindowPane)pane);
                                },
                                &completed);
                        completed.acquire();
                    }
                    return visibilityChanged;
                },
        .quitExtendedWindow =
                []() {
                    std::lock_guard<std::mutex> extended(s_extendedWindow);
                    auto* win = EmulatorQtWindow::getInstance();
                    bool visibilityChanged = false;
                    if (win) {
                        QSemaphore completed;
                        visibilityChanged =
                                win->toolWindow()->isExtendedWindowVisible();
                        win->runOnUiThread(
                                [win]() {
                                    win->toolWindow()->hideExtendedWindow();
                                },
                                &completed);
                        completed.acquire();
                    }
                    return visibilityChanged;
                },
        .waitForExtendedWindowVisibility =
                [](bool visible) {
                    auto* win = EmulatorQtWindow::getInstance();
                    if (win) {
                        win->toolWindow()->waitForExtendedWindowVisibility(
                                visible);
                        assert(visible ==
                               win->toolWindow()->isExtendedWindowVisible());
                    }
                },
        .setUiTheme =
                [](int type) {
                    skin_winsys_touch_qt_extended_virtual_sensors();
                    if (auto* win = EmulatorQtWindow::getInstance()) {
                        win->runOnUiThread([win, type]() {
                            win->toolWindow()->setUiTheme((SettingsTheme)type,
                                                          false);
                        });
                        return true;
                    } else {
                        return false;
                    }
                },
#else
        .startExtendedWindow =
                [](int pane) {
                    std::lock_guard<std::mutex> extended(s_extendedWindow);
                    auto* win = EmulatorQtWindow::getInstance();
                    bool visibilityChanged = false;
                    if (win) {
                        QSemaphore completed;
                        visibilityChanged =
                                !win->picoExtendedWindow()->isVisible();
                        win->runOnUiThread(
                                [win, pane]() {
                                    win->picoExtendedWindow()->showPane(
                                            PANE_IDX_CONTROLLER_SETTING);
                                },
                                &completed);
                        completed.acquire();
                    }
                    return visibilityChanged;
                },
        .quitExtendedWindow =
                []() {
                    std::lock_guard<std::mutex> extended(s_extendedWindow);
                    auto* win = EmulatorQtWindow::getInstance();
                    bool visibilityChanged = false;
                    if (win) {
                        QSemaphore completed;
                        visibilityChanged =
                                win->picoExtendedWindow()->isVisible();
                        win->runOnUiThread(
                                [win]() { win->picoExtendedWindow()->hide(); },
                                &completed);
                        completed.acquire();
                    }
                    return visibilityChanged;
                },
        .waitForExtendedWindowVisibility =
                [](bool visible) {
                    auto* win = EmulatorQtWindow::getInstance();
                    if (win) {
                        win->picoExtendedWindow()->waitForVisibility(visible);
                        assert(visible ==
                               win->picoExtendedWindow()->isVisible());
                    }
                },
        .setUiTheme =
                [](int type) {
                    skin_winsys_touch_qt_extended_virtual_sensors();
                    if (auto* win = EmulatorQtWindow::getInstance()) {
                        win->runOnUiThread([win, type]() {
                            win->picoExtendedWindow()->setAndroidTheme(
                                    pico::PICO_DARK);
                        });
                        return true;
                    } else {
                        return false;
                    }
                },
#endif
        .runOnUiThread =
                [](UiUpdateFunc f, void* data, bool wait) {
                    skin_winsys_run_ui_update(f, data, wait);
                },
        .isRunningInUiThread =
                []() { return android::base::isRunningInUiThread(); },
        .changeResizableDisplay =
                [](int presetSize) {
                    if (!resizableEnabled()) {
                        return false;
                    }
                    if (const auto win = EmulatorQtWindow::getInstance()) {
                        win->runOnUiThread([win, presetSize]() {
                            win->toolWindow()->presetSizeAdvance(
                                    (PresetEmulatorSizeType)presetSize);
                        });
                        return true;
                    }
                    return false;
                },
        .getLayout =
                []() {
                    SkinLayout* layout = nullptr;
                    auto win = emulator_window_get();
                    if (win) {
                        layout = emulator_window_get_layout(win);
                    }
                    return (void*)layout;
                },
        .getWindowPosition = [](int* x,
                                int* y) { skin_winsys_get_window_pos(x, y); },
        .hasWindow = [] { return true; },
        .userSettingIsDontSaveSnapshot =
                []() { return gUserSettingIsDontSaveSnapshot; },
        .setUserSettingIsDontSaveSnapshot =
                [](bool val) { gUserSettingIsDontSaveSnapshot = val; },
        .setXrInputMode = [](int mode) -> bool {
            return android_xr_set_input_mode(mode);
        },
        .setXrEnvironmentMode = [](int mode) -> bool {
            return android_xr_set_environment_mode(mode);
        },
        .setXrScreenRecenter = []() -> bool {
            return android_xr_set_screen_recenter();
        },
        .setXrViewportControlMode = [](int mode) -> bool {
            return android_xr_set_viewport_control_mode(mode);
        },
        .sendXrHeadRotationEvent = [](float x, float y, float z) -> bool {
            return android_xr_set_head_rotation(x, y, z);
        },
        .sendXrHeadMovementEvent =
                [](float delta_x, float delta_y, float delta_z) -> bool {
            return android_xr_set_head_movement(delta_x, delta_y, delta_z);
        },
        .sendXrHeadAngularVelocityEvent =
                [](float omega_x, float omega_y, float omega_z) -> bool {
            return android_xr_set_head_angular_velocity(
                    omega_x, omega_y, omega_z);
        },
        .sendXrHeadVelocityEvent = [](float x, float y, float z) -> bool {
            return android_xr_set_head_velocity(x, y, z);
        },
        .setXrOptions = [](int environment,
                           float passthroughCoefficient) -> bool {
            return android_xr_set_options(environment, passthroughCoefficient);
        },
        .getXrOptions = [](int* environment,
                           float* passthroughCoefficient) -> bool {
            return android_xr_get_options(environment, passthroughCoefficient);
        },
        .sendKeyEventToWindow =
                [](int key, bool down) {
                    printf("sendKeyEventToWindow: key %d down %d \n", key,
                           down);
                    sendKeyEventToWindow(key, down);
                },
        .sendMouseEventToWindow =
                [](int x, int y, int z, int buttonsState, int displayId) {
                    if (buttonsState != 0) {
                        printf("sendMouseEventToWindow: x%d y%d z%d "
                               "buttonState%d display%d\n ",
                               x, y, z, buttonsState, displayId);
                    }
                    sendMouseEventToWindow(x, y, z, buttonsState, displayId);
                },
        .sendWheelEventToWindow =
                [](int dx, int dy, int displayId) {
                    printf("sendWheelEventToWindow: dx%d dy%d displayId%d\n",
                           dx, dy, displayId);
                    sendWheelEventToWindow(dx, dy, displayId);
                },
        .sendUIEventToWindow =
                [](const char* command) {
                    printf("sendUIEventToWindow: command %s \n", command);
                    sendUIEventToWindow(command);
                },
        .isKeyboardInputOpen =
                []() {
                    if (const auto win = EmulatorQtWindow::getInstance()) {
                        return win->picoUiCommandHandle()
                                ->isKeyboardInputOpen();
                    }
                    return false;
                },
        .isControllerKeyOpen =
                []() {
                    if (const auto win = EmulatorQtWindow::getInstance()) {
                        return win->picoUiCommandHandle()
                                ->isControllerKeyOpen();
                    }
                    return false;
                },
};

const QAndroidEmulatorWindowAgent* const gQAndroidEmulatorWindowAgent =
        &sQAndroidEmulatorWindowAgent;

const QAndroidEmulatorWindowAgent* const getEmulatorWindowAgent() {
    return gQAndroidEmulatorWindowAgent;
}
