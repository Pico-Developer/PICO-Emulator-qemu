#pragma once
#include <cstdint>

typedef struct Quatf_ { float x, y, z, w; } Quat_f;
typedef struct Vectf_ { float x, y, z; } Vect_f;
typedef struct Posef_ { Quat_f Orientation; Vect_f Position; } Pose_f;

typedef enum {
    confidence_LOW, confidence_HIGH
} ConfidenceLevel;

typedef enum {
    None = -1,
    HandLeft = 0,
    HandRight = 1
} SkeletonType;
// Hand click type in eye-hand mode: -1 for no click, 0 for fist click, 1 for pinch click.
// Currently only pinch click is supported in the emulator.
typedef enum {
    nullClick = -1,
    fistClick = 0,
    pinchClick = 1
} ClickType;


typedef enum {
    invalid = -1,
    normal_pose = 0,
    template_in,
    template_enter
} HandPoseType;

typedef enum {
    HandPinch_Thumb = 1,
    HandPinch_Index = 1 << 1,   // -- hand is in the index finger pinch state
    HandPinch_Middle = 1 << 2,  // -- hand is in the middle finger pinch state
    HandPinch_Ring = 1 << 3,    // -- hand is in the ring finger pinch state
    HandPinch_Pinky = 1 << 4,   // -- hand is in the pinky finger pinch state
} HandFingerPinch;

typedef enum {
    HandTracked = (1 << 0),              // if this is set the hand pose and bone rotations
                                         // data is usable
    InputStateValid = (1 << 1),          // clicked
    RayValid = (1 << 2),                 // ray is valid
    HomeValid = (1 << 3),                // home pressed
    SystemGestureInProgress = (1 << 6),  // if this is set the hand is currently
                                         // processing a system gesture
    DominantHand = (1 << 7),             // if this is set the hand is currently the
                                         // dominant hand
    MenuPressed = (1 << 8),              // if this is set the hand performed a menu
                                         // press
    HomePressed = (1 << 9),
    ResetPressed = (1 << 10),
    QuickHomePressed = (1 << 11),

    FistGesture = (1 << 12),
    ReleaseGesture = (1 << 13)
} HandTrackingStatus;

static const int Hand_Pinch_Num = 4;
static const int Hand_MaxFingers = 5;
static const int Hand_MaxPinch = 5;
static const int Hand_MaxBones = 26;
static const int MediaPipe_Joints_Num = 21;

enum class XrHandJointEXT : int32_t {
  XR_HAND_JOINT_PALM_EXT = 0,
  XR_HAND_JOINT_WRIST_EXT = 1,
  XR_HAND_JOINT_THUMB_METACARPAL_EXT = 2,
  XR_HAND_JOINT_THUMB_PROXIMAL_EXT = 3,
  XR_HAND_JOINT_THUMB_DISTAL_EXT = 4,
  XR_HAND_JOINT_THUMB_TIP_EXT = 5,
  XR_HAND_JOINT_INDEX_METACARPAL_EXT = 6,
  XR_HAND_JOINT_INDEX_PROXIMAL_EXT = 7,
  XR_HAND_JOINT_INDEX_INTERMEDIATE_EXT = 8,
  XR_HAND_JOINT_INDEX_DISTAL_EXT = 9,
  XR_HAND_JOINT_INDEX_TIP_EXT = 10,
  XR_HAND_JOINT_MIDDLE_METACARPAL_EXT = 11,
  XR_HAND_JOINT_MIDDLE_PROXIMAL_EXT = 12,
  XR_HAND_JOINT_MIDDLE_INTERMEDIATE_EXT = 13,
  XR_HAND_JOINT_MIDDLE_DISTAL_EXT = 14,
  XR_HAND_JOINT_MIDDLE_TIP_EXT = 15,
  XR_HAND_JOINT_RING_METACARPAL_EXT = 16,
  XR_HAND_JOINT_RING_PROXIMAL_EXT = 17,
  XR_HAND_JOINT_RING_INTERMEDIATE_EXT = 18,
  XR_HAND_JOINT_RING_DISTAL_EXT = 19,
  XR_HAND_JOINT_RING_TIP_EXT = 20,
  XR_HAND_JOINT_LITTLE_METACARPAL_EXT = 21,
  XR_HAND_JOINT_LITTLE_PROXIMAL_EXT = 22,
  XR_HAND_JOINT_LITTLE_INTERMEDIATE_EXT = 23,
  XR_HAND_JOINT_LITTLE_DISTAL_EXT = 24,
  XR_HAND_JOINT_LITTLE_TIP_EXT = 25
};

typedef struct HandJointsLocation_ {
    uint64_t locationFlags;
    Pose_f pose;
    float radius;
} HandJointsLocation;

typedef struct HandStateForAlg_ {
    int16_t Status; // tracked or no
    HandJointsLocation RootPose; // root pose in global
    HandJointsLocation BonePose[Hand_MaxBones]; // pose of bones
    int16_t Pinches; // finger pinched
    float PinchStrength[Hand_MaxPinch]; // degree of pinch
    float ClickStrength; // Strength of click
    Pose_f PointerPose; // interaction pose
    float HandScale; // scale
    ConfidenceLevel HandConfidence; // confidence of hand
    ConfidenceLevel FingerConfidence[Hand_MaxFingers]; // confidence of finger
    int64_t RequestedTimeStamp; // time stamp of requested
    int64_t SampleTimeStamp; // time stamp of camera return  exposure time
    int64_t OutputTimeStamp; // time stamp of algorithm return  predicted time
    int16_t PoseType; // pose type, normal or others
    SkeletonType HandType; // hand type, left or right
    Pose_f RootPoseVel; // root pose velocity in global
    Pose_f BonePoseVel[Hand_MaxBones]; // pose velocity of bones
    Pose_f RootPoseAcc; // root pose acceleration in global
    Pose_f BonePoseAcc[Hand_MaxBones]; // pose acceleration of bones
    int16_t ClickType; // click type
    bool PinchActionReadyOpenxr[Hand_Pinch_Num]; // pinch is ready, inclue Index,Middle,Ring,Pinky, openxr2.0 api
    bool AimActionReadyOpenxr; // aim is ready, openxr2.0 api
    bool GripActionReadyOpenxr; // grip is ready, openxr2.0 api
    float PinchActionValueOpenxr[Hand_Pinch_Num]; // degree of pinch, inclue Index,Middle,Ring,Pinky, openxr2.0 api
    float AimActionValueOpenxr; // same with pinch_action_value, openxr2.0 api
    float GripActionValueOpenxr; // strength of grip, openxr2.0 api
    Pose_f PinchPoseOpenxr[Hand_Pinch_Num]; // pinch pose and position, inclue
                                            // Index,Middle,Ring,Pinky finger's pinch, openxr2.0 api
    Pose_f AimPoseOpenxr; // aim pose and position, openxr2.0 api
    Pose_f PokePoseOpenxr; // poke pose and position, openxr2.0 api
    Pose_f GripPoseOpenxr; // grip pose and position, openxr2.0 api
    Pose_f GripSurfacePoseOpenxr; // grip surface pose and position, openxr2.0 api
} HandStateForAlg;

typedef enum {
    WRIST = 0,
    THUMB_CMC = 1,
    THUMB_MCP = 2,
    THUMB_IP = 3,
    THUMB_TIP = 4,
    INDEX_FINGER_MCP = 5,
    INDEX_FINGER_PIP = 6,
    INDEX_FINGER_DIP = 7,
    INDEX_FINGER_TIP = 8,
    MIDDLE_FINGER_MCP = 9,
    MIDDLE_FINGER_PIP = 10,
    MIDDLE_FINGER_DIP = 11,
    MIDDLE_FINGER_TIP = 12,
    RING_FINGER_MCP = 13,
    RING_FINGER_PIP = 14,
    RING_FINGER_DIP = 15,
    RING_FINGER_TIP = 16,
    PINKY_MCP = 17,
    PINKY_PIP = 18,
    PINKY_DIP = 19,
    PINKY_TIP = 20
} MediaPipeJoint;

#pragma pack(push, 1)
typedef struct HandFrameWire_ {
    int64_t ts_ms;
    uint8_t has_left;
    uint8_t has_right;
    HandStateForAlg left;
    HandStateForAlg right;
} HandFrameWire;
#pragma pack(pop)
