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

// 显示模式
enum class DisplayMode {
    BOTH_EYES = 0,
    LEFT_EYE = 1,
    RIGHT_EYE = 2,
};

//鼠标模拟器的操作模式
enum class OperationMode {
    RIGHT_CONTROLLER = 0,   // 鼠标模拟右手柄
    LEFT_CONTROLLER = 1,    // 鼠标模拟左手柄
    CAMERA_PAN = 2,         // 鼠标模拟相机平移
    CAMERA_DOLLY = 3,       // 鼠标模拟相机 dolly 缩放
    CAMERA_TILT = 4,        // 鼠标模拟相机倾斜
    CAMERA_ORBIT = 5,       // 鼠标模拟相机旋转
    EYE_HAND = 6,           // 鼠标模拟眼睛手模式
};

// 跟踪模式,通知guest端当前使用的跟踪模式，手柄模式或眼睛手模式
enum class TrackingMode {
    UNKNOWN = -1,
    CONTROLLER_TRACKING = 0,
    EYE_HAND_TRACKING = 1,
};

// 手柄的连接状态，通知guest当前是哪个手柄连接上了，或者都连接上了
enum class EmuHand : std::int32_t {
    LEFT_HAND = 0,
    RIGHT_HAND = 1,
    BOTH_HAND = 2,
};

//模拟手柄上的各种类型的按键对应的值，和guest端中的xrframework中的HookkeyType保持一致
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

    //左右手柄上摇杆往什么方向摇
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

// host模拟器完数据时，要注入到guest，告诉他是哪个设备的数据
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

// imu(惯性传感器)数据模拟，包含pose和运动数据
struct XrDeviceState {
    SixDof pose;
    double vx, vy, vz;        //!< 线速度
    double ax, ay, az;        //!< 线加速度
    double wx, wy, wz;        //!< 角速度
    double w_ax, w_ay, w_az;  //!< 角加速度
};

// 与6dof数据对应的手柄按键数据，比如扳机键、摇杆键等
struct ControllerKey {
    std::int32_t handle;  // 0:left 1:right
    std::int32_t keycode;
    std::int32_t value;
};

// 辅助计算imu数据的结构体，比如根据当前结构体和上一个结构体，计算出线速度、线加速度、角速度、角加速度
struct ImuSnapshot {
    std::int64_t timestamp = 0;
    QVector3D position;
    QQuaternion rotation;
    QVector3D linearVelocity;
    QVector3D linearAcceleration;
    QVector3D angularVelocity;
    QVector3D angularAcceleration;
};

// 使用眼手模式下，需要注入的模拟器眼球数据
struct EyeTrackResult {
    double leftEyeGazePoint[3];       //!< Left Eye Gaze Point          左眼位置，默认在相机位置左偏一个瞳距
    double rightEyeGazePoint[3];      //!< Right Eye Gaze Point         右眼位置，默认在相机位置右偏一个瞳距
    double combinedEyeGazePoint[3];   //!< Combined Eye Gaze Point (HMD 根据左右眼位置计算得到的中心位置)
                                      //!< center-eye point)        
    double leftEyeGazeVector[3];      //!< Left Eye Gaze Point          左眼看向哪里
    double rightEyeGazeVector[3];     //!< Right Eye Gaze Point         右眼看向哪里
    double combinedEyeGazeVector[3];  //!< Comnbined Eye Gaze Vector (HMD 根据左右眼看向哪里计算得到的中心方向)
                                      //!< center-eye point)
    double foveatedGazeDirection[3];                                   //相当于起始点到hover点的方向向量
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

// 追踪数据的精度，模拟器下都是高
typedef enum {
    pvrConfidence_LOW,   // -- low
    pvrConfidence_HIGH,  // -- high
} TrackingConfidence;

// 眼手模式下，手部点击类型，-1表示无点击，0表示拳头点击，1表示捏合点击，模拟器当前只有捏合点击
enum HandClickType { null_click = -1, fist_click = 0, pinch_click = 1 };


// 眼手模式下，手部状态结果
struct HandStateResult {
    int64_t status;           // 手部追踪状态，1表示追踪成功，0表示追踪失败，模拟器固定成功
    double ClickStrength;     // 点击力度
    Posef PointerPose;        // 交互姿态，手模型的空间位置和方向
    double HandScale;         // 手部缩放 ，模拟器固定为1.0
    int64_t SampleTimeStamp;  // 手部追踪数据的时间戳
    int64_t HandType;         // 手部类型，0表示左手，1表示右手
    int64_t ClickType = HandClickType::null_click;  // 点击类型，对应上面的HandClickType，模拟器固定为pinch_click
    int64_t PinchActionReadyOpenxr;                 // 食指是否可以进行捏合操作，模拟器只模拟了食指，所以固定为1
    double PinchActionValueOpenxr;                  // 食指捏合程度，模拟器捏的时候是一个固定值，松开是一个固定值
    Posef PinchPoseOpenxr;                          // 捏合时食指位置和旋转，可以类比手柄的位置和方向的6dof
};

// 主机模拟器发送给guest的命令类型
enum class HostCommandType : std::int32_t {
    START_CONTROLLER_TRACKING = 1,  // Start controller tracking
    START_EYEHAND_TRACKING = 2,     // Enable eye-hand tracking mode

    SET_HORIZONTAL_FOV = 6,  // Set horizontal FOV; fixed to 90 degrees
    // Simulate the crown button:
    // in eye-hand mode, recenter camera and reset spatial runtime origin
    RECENTER_CAMERA_ETHT = 7,
    SWITCH_MR_SCENE = 8,  // Switch MR scene command

    // debug ui commands
    DEBUG_UI_CENTRAL_FIELD = 13,
    DEBUG_UI_TRANSPARENT_LAYER = 14,
    DEBUG_UI_AUDIO = 15,
    DEBUG_UI_AXES = 16,
    DEBUG_UI_COLLISION_BOUNDS = 17,
    DEBUG_UI_CONTAINER_BOUNDS = 18,
    DEBUG_UI_CONTAINER_CLIPPING = 19,
    DEBUG_UI_MODEL_BOUNDS = 20,
    DEBUG_UI_PLANE_DETECTION = 21,
    DEBUG_UI_SPATIAL_ANCHOR = 22,
    DEBUG_UI_SPATIAL_MESH = 23,
    SET_VSYNC_FREQ = 24,
    START_SYSTEM_SYNC = 25,
    SET_IMMERSIVE_VALUE = 26,
    SET_RENDER_CAMERA_TYPE = 27,
    GET_SYSTEM_PROP_CONFIG = 28,
    SET_SCREEN_STATE = 29,
    SET_GRAPHIC_2D_HD = 30,
    SET_MSAA_LEVEL = 31,
    SET_RESOLUTION_LEVEL = 32,
    SET_HAND_MODEL_VISIBLE = 33,  // value: 0 = hidden, 1 = visible
    SWITCH_IME_LANGUAGE = 34,
};

// Command sent from host to guest
struct HostCommand {
    HostCommandType type;
    int32_t value;  // e.g. FOV switch: value is 90 or another angle;
                    // multi-scene switch: value is the scene index;
                    // custom scene: file index * 10 + file type
                    // (0 = PNG, 1 = JPG, 2 = JPEG, 3 = HDR)
                    // may be unused for other command types
};

//guest发给host的指令，模拟器中的服务发送过来的
enum class GuestCommandType : std::int32_t {
    PICO_SERVICE_STARTED = 0,           // pico-pipe-service启动成功, 通知 host 该服务器已经启动，此时 host可以设置相关指令
                                        // 目前host会 重置hmd，重置追踪模式，清除debugui设置，重置fov，设置按钮状态可用
    GET_CURRENT_FOV = 1,                // service 发送出来当前rom的fov, host目前没有使用

    //根据当前启动的应用，一些应用比如不支持眼手追踪，所以需要通知 host 切换为控制器追踪模式
    SWITCH_TO_CONTROLLER_TRACKING = 2,   // 有些当前打开的游戏不支持眼手模式，只能用手柄追踪，这个指令会发送到host，host收到后会开启手柄追踪
    SWITCH_TO_EYE_TRACKING = 3,         // 有些当前打开的游戏支持眼手模式，这个指令会发送到host，host收到后会开启眼手模式

    KEYBOARD_TO_INPUT = 4,              // guest中请求键盘输入，host收到后会模拟键盘输入
    KEYBOARD_TO_CAMERACONTROL = 5,      // guest中键盘输入关闭，此时guest发送需要键盘控制相机移动

    //沉浸度调节放在host调节，只有在 Stage.progressive模式下，才可以调节
    IMMERSIVE_MODE_ENABLE = 6,         // 通知 host 开启沉浸度调节
    IMMERSIVE_MODE_DISABLE = 7,        // 通知 host 禁用沉浸度调节
   
    // 接收来自guest的系统同步完成通知
    FINISH_SYSTEM_SYNC = 8,
    VSYNC_ADJUST_ENABLED = 9,
    SYSTEM_PROP_CONFIG = 10,              // debugui配置内容
    SCREEN_STATUS_CHANGED = 11,             // Screen status changed (on/off)
    RENDER_TYPE_CHANGED = 12,               // Render type changed (0=both, 1=left, 2=right)
    IME_LANGUAGE_CHANGED = 13,               // Current input language text changed
};

enum class SystemPropType : std::int32_t {
    UI_AUDIO = 0,
    UI_AXES = 1,
    UI_COLLISION_BOUNDS = 2,
    UI_MODEL_BOUNDS = 3,
    UI_CONTAINER_BOUNDS = 4,
    UI_CONTAINER_CLIPPING = 5,
    UI_PLANE_DETECTION = 6,
    UI_SPATIAL_ANCHOR = 7,
    UI_SPATIAL_MESH = 8,
    UI_CENTRAL_FIELD = 9,
    UI_TRANSPARENT_LAYER = 10,
    GRAPHIC_2D_HD = 11,
    MSAA_LEVEL = 12,
    RESOLUTION_LEVEL = 13,
};

struct GuestCommand {
    int32_t type;
    union {
        float float_value;
        int32_t int_value;
        uint8_t raw[128];
    };
};

Q_DECLARE_METATYPE(GuestCommand);
