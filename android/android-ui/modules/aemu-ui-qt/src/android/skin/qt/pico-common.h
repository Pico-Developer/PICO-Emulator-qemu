/*
 *  PICO Emulator Include Common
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

#include <QQuaternion>  // for QQuaternion
#include <QVector3D>    // for QVector3D

#include <cstdint>

enum class DisplayMode {
    // STEREO = 0,
    LEFT_EYE = 1,
    RIGHT_EYE = 2,
};

enum class DataType { HEADSET = 0, LEFT_CONTROLLER = 1, RIGHT_CONTROLLER = 2 };

enum class OperationMode {
    RIGHT_CONTROLLER = 0,
    LEFT_CONTROLLER = 1,
    CAMERA_PAN = 2,
    CAMERA_DOLLY = 3,
    CAMERA_TILT = 4,
    CAMERA_ORBIT = 5,
    EYE_HAND = 6,
};

enum class TrackingMode {
    UNKNOWN = -1,
    CONTROLLER_TRACKING = 0,
    EYE_HAND_TRACKING = 1,
};

enum class EmuHand : std::int32_t {
    LEFT_HAND = 0,
    RIGHT_HAND = 1,
    BOTH_HAND = 2,
};

enum class HookkeyType : std::int32_t {
    // Runtime convention, do not modify lightly
    HOOKKEY_HOME = 0,
    HOOKKEY_APP = 1,
    HOOKKEY_AX = 2,
    HOOKKEY_BY = 3,
    HOOKKEY_GRIP = 4,
    HOOKKEY_ROCKER = 5,
    HOOKKEY_TRIGGER_VALUE = 6,
    HOOKKEY_GRIP_VALUE = 7,
    HOOKKEY_BATTERY = 8,
    HOOKKEY_ISCHARGING = 9,
    HOOKKEY_TOUCH_AX = 10,
    HOOKKEY_TOUCH_BY = 11,
    HOOKKEY_TOUCH_ROCKER = 12,
    HOOKKEY_TOUCH_TRIGGER = 13,
    HOOKKEY_TOUCH_THUMBREST = 14,
    HOOKKEY_ROCKER_X = 15,
    HOOKKEY_ROCKER_Y = 16,
    HOOKKEY_TRIGGER = 17,

    HOOKKEY_ROCKER_TILT = 19,
    // Left controller key
    HOOKKEY_LC_LEFT = 20,
    HOOKKEY_LC_RIGHT = 21,
    HOOKKEY_LC_DOWN = 22,
    HOOKKEY_LC_UP = 23,
    // Right controller key
    HOOKKEY_RC_LEFT = 25,
    HOOKKEY_RC_RIGHT = 26,
    HOOKKEY_RC_DOWN = 27,
    HOOKKEY_RC_UP = 28,

    HOOKKEY_STATUS_CHANGE = 99,
};

enum class XrDeviceType : std::int64_t{
    HEADSET = 0,
    LEFT_CONTROLLER = 1,
    RIGHT_CONTROLLER = 2,
};

struct SixDof {
    std::int64_t type;           // 0:headset 1:left 2:right
    std::int64_t timestamp = 0;  // nanoseconds
    double x;                    // positrion X
    double y;                    // positrion Y
    double z;                    // positrion Z
    double rw;                   // rotation W
    double rx;                   // rotation X
    double ry;                   // rotation Y
    double rz;                   // rotation Z
};

struct XrDeviceState {
    SixDof pose;
    double vx, vy, vz;        //!< 线速度
    double ax, ay, az;        //!< 线加速度
    double wx, wy, wz;        //!< 角速度
    double w_ax, w_ay, w_az;  //!< 角加速度
};

struct ControllerKey {
    std::int32_t handle;  // 0:left 1:right
    std::int32_t keycode;
    std::int32_t value;
};

struct ImuSnapshot {
    std::int64_t timestamp = 0;
    QVector3D position;
    QQuaternion rotation;
    QVector3D linearVelocity;
    QVector3D linearAcceleration;
    QVector3D angularVelocity;
    QVector3D angularAcceleration;
};

struct HmdSnapshot {
    QVector3D position;
    QQuaternion rotation;
    QVector3D forward;
    QVector3D up;
    QVector3D right;
    QQuaternion sRotation;  // Spherical Start Quaternion
    int operationMode;
};

struct EyeTrackResult {
    double leftEyeGazePoint[3];       //!< Left Eye Gaze Point
    double rightEyeGazePoint[3];      //!< Right Eye Gaze Point
    double combinedEyeGazePoint[3];   //!< Combined Eye Gaze Point (HMD
                                      //!< center-eye point)
    double leftEyeGazeVector[3];      //!< Left Eye Gaze Point
    double rightEyeGazeVector[3];     //!< Right Eye Gaze Point
    double combinedEyeGazeVector[3];  //!< Comnbined Eye Gaze Vector (HMD
                                      //!< center-eye point)
    double foveatedGazeDirection[3];
    int64_t timestamp_us;
};

struct Quatf {
    double x, y, z, w;
};

struct Vectf {
    double x, y, z;
};

struct Posef {
    Quatf Orientation;  // -- rotation
    Vectf Position;     // -- position
};

typedef enum {
    pvrConfidence_LOW,   // -- low
    pvrConfidence_HIGH,  // -- high
} TrackingConfidence;

enum HandClickType { null_click = -1, fist_click = 0, pinch_click = 1 };

struct HandStateResult {
    int64_t status;           // 手部追踪状态，1表示追踪成功，0表示追踪失败
    double ClickStrength;     // 点击力度
    Posef PointerPose;        // 交互姿态
    double HandScale;         // 手部缩放
    int64_t SampleTimeStamp;  // 手部追踪数据的时间戳
    int64_t HandType;         // 手部类型，0表示左手，1表示右手
    int64_t ClickType = HandClickType::null_click;  // 点击类型
    int64_t PinchActionReadyOpenxr;                 // 食指是否可以进行捏合操作
    double PinchActionValueOpenxr;                  // 食指捏合程度
    Posef PinchPoseOpenxr;                          // 捏合时食指位置和旋转
};

enum class HostCommandType : std::int32_t {
    START_CONTROLLER_TRACKING = 1,
    START_EYEHAND_TRACKING = 2,
    CONNECT_LEFT_CONTROLLER = 3,
    CONNECT_RIGHT_CONTROLLER = 4,
    CONNECT_BOTH_CONTROLLER = 5,

    DEBUG_UI_STATISTICS = 20,
    DEBUG_UI_BOX = 21,
    DEBUG_UI_COLLISION = 22,
    DEBUG_UI_AXES = 23,
};

struct HostCommand {
    HostCommandType type;
    int32_t value;
};

enum class GuestCommandType : std::int32_t {
    PICO_SERVICE_STARTED = 0,
    GET_CURRENT_FOV = 1,
    SWITCH_TO_CONTROLLER_TRACKING = 2,
    SWITCH_TO_EYE_TRACKING = 3,
    KEYBOARD_TO_INPUT = 4,
    KEYBOARD_TO_CAMERACONTROL = 5,
};

struct GuestCommand {
    int32_t type;
    float value;
};

Q_DECLARE_METATYPE(GuestCommand);
