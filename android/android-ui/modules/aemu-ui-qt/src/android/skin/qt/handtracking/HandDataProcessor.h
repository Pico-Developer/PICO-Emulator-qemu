#pragma once
#include <array>
#include <vector>
#include <cstdint>
#include <QVector>
#include <QVector3D>
#include <QPointF>

#include "android/skin/qt/handtracking/HandAlgWire.h"
#include "android/skin/qt/handtracking/HandOneEuroFilter.h"

constexpr float kMediaPipeAcceptXMin = 0.1f;
constexpr float kMediaPipeAcceptXMax = 0.9f;
// Reject vertical edge samples as well; they are common false positives when a
// hand is leaving the camera view but MediaPipe still returns a partial result.
constexpr float kMediaPipeAcceptYMin = 0.2f;
constexpr float kMediaPipeAcceptYMax = 1.0f;
constexpr float kMediaPipeRemapXMin = 0.15f;
constexpr float kMediaPipeRemapXMax = 0.85f;
// Keep the remap input aligned with the accept window so accepted hands do not
// jump when they enter from the upper edge.
constexpr float kMediaPipeRemapYMin = 0.35f;
constexpr float kMediaPipeRemapYMax = 0.8f;

// Anchor landmarks that must stay inside the MediaPipe accept window for a hand
// to be treated as stable. The debug panel also highlights these same anchors
// so the visual state matches the filtering rule.
constexpr int kMediaPipeRequiredLandmarks[] = {
        WRIST,
        THUMB_TIP,
        INDEX_FINGER_MCP,
        MIDDLE_FINGER_PIP,
        MIDDLE_FINGER_MCP,
        RING_FINGER_MCP,
        PINKY_MCP,
};

// MediaPipe's 21-point hand skeleton connections used by the camera debug
// preview. PicoHandSkeletonView uses separate XR 26-joint connections.
constexpr int kMediaPipeBonePairs[][2] = {
        {WRIST, THUMB_CMC},
        {THUMB_CMC, THUMB_MCP},
        {THUMB_MCP, THUMB_IP},
        {THUMB_IP, THUMB_TIP},
        {WRIST, INDEX_FINGER_MCP},
        {INDEX_FINGER_MCP, INDEX_FINGER_PIP},
        {INDEX_FINGER_PIP, INDEX_FINGER_DIP},
        {INDEX_FINGER_DIP, INDEX_FINGER_TIP},
        {WRIST, MIDDLE_FINGER_MCP},
        {MIDDLE_FINGER_MCP, MIDDLE_FINGER_PIP},
        {MIDDLE_FINGER_PIP, MIDDLE_FINGER_DIP},
        {MIDDLE_FINGER_DIP, MIDDLE_FINGER_TIP},
        {WRIST, RING_FINGER_MCP},
        {RING_FINGER_MCP, RING_FINGER_PIP},
        {RING_FINGER_PIP, RING_FINGER_DIP},
        {RING_FINGER_DIP, RING_FINGER_TIP},
        {WRIST, PINKY_MCP},
        {PINKY_MCP, PINKY_PIP},
        {PINKY_PIP, PINKY_DIP},
        {PINKY_DIP, PINKY_TIP},
};

constexpr float kCameraDistanceForMaxDepthMeters = 0.15f;
constexpr float kCameraDistanceForMinDepthMeters = 0.65f;
constexpr float kMappedMaxDepthMeters = 0.75f;
constexpr float kMappedMinDepthMeters = 0.05f;

std::array<float, 3> local_to_global_coords(const std::array<float, 3>& local,
                                            const std::array<float, 3>& base,
                                            const std::array<float, 3>& right,
                                            const std::array<float, 3>& up,
                                            const std::array<float, 3>& front,
                                            float offset_x,
                                            float offset_y);
void calculate_joint_positions(std::array<HandJointsLocation, Hand_MaxBones>& joints,
                               const std::vector<std::array<float, 3>>& world_landmarks,
                               const std::array<float, 3>& base,
                               const std::array<float, 3>& right,
                               const std::array<float, 3>& up,
                               const std::array<float, 3>& front,
                               float offset_x,
                               float offset_y);
void calculate_joint_orientations(std::array<HandJointsLocation, Hand_MaxBones>& joints, SkeletonType hand_type);
void calculate_joint_radius(std::array<HandJointsLocation, Hand_MaxBones>& joints);
std::array<HandJointsLocation, Hand_MaxBones> complete_xr_joints(const std::vector<std::array<float, 3>>& world_landmarks,
                                                      SkeletonType hand_type,
                                                      const std::array<float, 3>& base,
                                                      const std::array<float, 3>& right,
                                                      const std::array<float, 3>& up,
                                                      const std::array<float, 3>& front,
                                                      float offset_x,
                                                      float offset_y);
std::pair<std::array<float, 4>, int32_t> calculate_pinch_strength(
        const std::array<HandJointsLocation, Hand_MaxBones>& joints,
        int32_t prev_pinches);
std::array<Pose_f, Hand_MaxBones> calculate_kinematics(const std::array<HandJointsLocation, Hand_MaxBones>& prev, const std::array<HandJointsLocation, Hand_MaxBones>& curr, float dt);
void map_openxr_poses(const std::array<HandJointsLocation, Hand_MaxBones>& joints, std::array<Pose_f, Hand_Pinch_Num>& pinch_poses, Pose_f& aim_pose, Pose_f& poke_pose, Pose_f& grip_pose);

QVector3D calculate_palm_center(const QVector<QVector3D>& normImagePts);

struct HandProcessorDiagnosticsContext {
    const std::vector<std::array<float, 3>>* raw_world_landmarks_for_stats =
            nullptr;
    bool has_raw_palm_center_for_stats = false;
    QVector3D raw_palm_center_for_stats;
    bool has_raw_depth_meters_for_stats = false;
    float raw_depth_meters_for_stats = 0.0f;
};

bool process_single_hand_result_wire(
        const std::vector<std::array<float, 3>>& world_landmarks,
        const std::string& handedness,
        const HandFrameWire* prev_frame,
        int64_t timestamp_ms,
        const QVector3D& palm_center,
        HandOneEuroFilter* filter,
        HandStateForAlg* out_state,
        bool* out_is_right,
        const HandProcessorDiagnosticsContext* diagnostics = nullptr);

void reverse_z_coords(std::vector<std::array<float, 3>>& coords);

float calculate_depth_meters(const QVector<QVector3D>& normalized_landmarks,
                             const std::vector<std::array<float, 3>>& worldLandmarks,
                             float& prev_depth,
                             float* out_camera_distance_meters = nullptr);
bool calculate_raw_depth_meters(
        const QVector<QVector3D>& normalized_landmarks,
        const std::vector<std::array<float, 3>>& worldLandmarks,
        float* out_raw_depth_meters);
void reset_depth_filter(float& prev_depth);
