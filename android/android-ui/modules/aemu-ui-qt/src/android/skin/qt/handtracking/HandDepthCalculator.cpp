#include "HandDataProcessor.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <unordered_map>

#include "HandAlgParms.h"
#include "HandDiagnosticsConfig.h"
#include "HandRuntimeConfig.h"
#include "utils/Algorithm_epnp.h"

// Empirical reference palm size used by the size-based distance estimator.
static constexpr float kDepthComboReferenceMeters = 0.4;
// Empirically tuned blend ratio between the measured joint-length depth and EPnP depth.
static constexpr float kDepthPnpBlendWeight = 0.7f;
// Temporarily use a fixed 80-degree FOV because most laptop and desktop
// webcams are roughly in that range.
static constexpr double kDepthEstimatorHfovDeg = 80.0;

// calculate_depth_meters() first estimates cameraDistance by blending:
// comboDistance = focalLengthPx * kDepthComboReferenceMeters / weightedPixelLength
// cameraDistance = comboDistance * (1 - kDepthPnpBlendWeight) +
//                  pnpDistance * kDepthPnpBlendWeight
// The usable camera-distance range is cropped, and different cameras or hand
// shapes may produce different absolute depth-to-distance scales at the same
// physical distance. Even so, the computed depth remains approximately linear
// with the real camera-to-hand distance. The exported tuning constants in
// HandDataProcessor.h define the camera-distance and mapped-depth ranges so UI
// warnings and depth mapping stay in sync.
//
// The reference occupancy ratios below were measured using the author's hand
// and the palm-region landmarks that actually drive the depth estimate rather
// than the full-hand bbox. Around cameraDistance = 0.15, that normalized
// palm-region bbox is roughly 0.29 of frame width and 0.86 of frame height;
// around cameraDistance = 0.65, it is roughly 0.11 of frame width and 0.38 of
// frame height. Use these occupancy ratios as a quick visual anchor when
// retuning the camera-distance and mapped-depth ranges.

struct WeightedJointConnection {
    int start;
    int end;
    float weight;
};

// Vertical motion combo connections
static constexpr std::array<WeightedJointConnection, 3> kDepthComboConnections{{
        {WRIST, INDEX_FINGER_MCP, 1.0f},
        {INDEX_FINGER_MCP, PINKY_MCP, 1.0f},
        {WRIST, PINKY_MCP, 1.0f},
}};

// Clamps blend weights into the [0, 1] range so bad runtime/config values do
// not extrapolate outside the two distance estimates.
static float clamp01f(float value) {
    return std::max(0.0f, std::min(1.0f, value));
}

// Returns the 2D screen-space length of a projected vector. Depth estimation
// intentionally ignores z here because MediaPipe image landmarks are normalized
// image coordinates.
static float norm2_qt(const QVector3D& v) {
    return std::sqrt(v.x() * v.x() + v.y() * v.y());
}

// Converts horizontal field-of-view to a pixel focal length for the pinhole
// camera model. The tangent denominator is bounded to avoid division by zero
// when the configured FOV is missing or invalid.
static float focal_length_px_from_fov(int frameWidth, double hfovDeg) {
    const double halfAngle = hfovDeg * M_PI / 360.0;
    return static_cast<float>((frameWidth * 0.5) /
                              std::max(std::tan(halfAngle), 1e-6));
}

// Converts normalized MediaPipe image coordinates to pixel coordinates before
// measuring a landmark segment length.
static float pixel_distance(const QVector3D& a,
                            const QVector3D& b,
                            int frameWidth,
                            int frameHeight) {
    const QVector3D pa(a.x() * frameWidth, a.y() * frameHeight, 0.0f);
    const QVector3D pb(b.x() * frameWidth, b.y() * frameHeight, 0.0f);
    return norm2_qt(pa - pb);
}

static float estimate_combo_distance_meters(
        const QVector<QVector3D>& normalizedLandmarks,
        int frameWidth,
        int frameHeight,
        float focalLengthPx) {
    // Estimate camera distance from a weighted sum of projected hand segment
    // lengths. Larger projected hand size means the hand is closer.
    float weightedPixelLength = 0.0f;
    // Sum several stable joint-to-joint pixel lengths to reduce sensitivity
    // to noise from any single landmark pair.
    for (const WeightedJointConnection& connection : kDepthComboConnections) {
        const float lengthPx = pixel_distance(normalizedLandmarks[connection.start],
                                              normalizedLandmarks[connection.end],
                                              frameWidth,
                                              frameHeight);
        if (!std::isfinite(lengthPx) || lengthPx <= 1e-3f) {
            return 0.0f;
        }
        weightedPixelLength += connection.weight * lengthPx;
    }
    if (weightedPixelLength <= 1e-3f) {
        return 0.0f;
    }
    // Pinhole-camera approximation:
    // distance ~= focal_length_px * real_reference_length_m / image_length_px.
    return focalLengthPx * kDepthComboReferenceMeters / weightedPixelLength;
}

static float estimate_weighted_pnp_distance_meters(
        const QVector<QVector3D>& normalizedLandmarks,
        const std::vector<std::array<float, 3>>& worldLandmarks,
        int frameWidth,
        int frameHeight,
        float focalLengthPx) {
    // Estimate the camera-to-palm distance by solving the hand pose from all
    // available 2D image landmarks and 3D world landmarks.
    // EPnP needs a full set of valid 2D/3D correspondences and camera intrinsics.
    if (static_cast<int>(normalizedLandmarks.size()) < MediaPipe_Joints_Num ||
        static_cast<int>(worldLandmarks.size()) < MediaPipe_Joints_Num ||
        frameWidth <= 0 || frameHeight <= 0 || focalLengthPx <= 1e-6f) {
        return 0.0f;
    }

    std::array<float, 3> palmCenter = {0.0f, 0.0f, 0.0f};
    constexpr int kPalmCenterIndices[] = {
            WRIST,
            INDEX_FINGER_MCP,
            MIDDLE_FINGER_MCP,
            RING_FINGER_MCP,
            PINKY_MCP,
    };
    constexpr int kPalmCenterCount = 5;
    // Use a palm-centered local frame so the solved translation represents
    // the camera distance to the palm region instead of an arbitrary hand joint.
    for (int index : kPalmCenterIndices) {
        palmCenter[0] += worldLandmarks[index][0];
        palmCenter[1] += worldLandmarks[index][1];
        palmCenter[2] += worldLandmarks[index][2];
    }
    const float invPalmCount = 1.0f / kPalmCenterCount;
    palmCenter[0] *= invPalmCount;
    palmCenter[1] *= invPalmCount;
    palmCenter[2] *= invPalmCount;

    epnp pnpSolver;
    // Approximate the principal point as the image center and reuse the same
    // focal length on x/y because depth only needs a stable distance estimate.
    pnpSolver.set_internal_parameters(frameWidth * 0.5,
                                      frameHeight * 0.5,
                                      focalLengthPx,
                                      focalLengthPx);

    constexpr int kPnpIndices[] = {
            WRIST,
            THUMB_CMC,
            INDEX_FINGER_MCP,
            MIDDLE_FINGER_MCP,
            RING_FINGER_MCP,
            PINKY_MCP,
    };
    constexpr int kPnpCount = 6;
    pnpSolver.set_maximum_number_of_correspondences(kPnpCount);
    pnpSolver.reset_correspondences();
    for (int i = 0; i < kPnpCount; ++i) {
        int index = kPnpIndices[i];
        // MediaPipe image landmarks are normalized; convert them to pixel
        // coordinates and pair them with palm-centered 3D world landmarks.
        const double u = normalizedLandmarks[index].x() * frameWidth;
        const double v = normalizedLandmarks[index].y() * frameHeight;
        const double x = worldLandmarks[index][0] - palmCenter[0];
        const double y = worldLandmarks[index][1] - palmCenter[1];
        const double z = worldLandmarks[index][2] - palmCenter[2];
        if (!std::isfinite(u) || !std::isfinite(v) || !std::isfinite(x) ||
            !std::isfinite(y) || !std::isfinite(z)) {
            return 0.0f;
        }
        pnpSolver.add_correspondence(x, y, z, u, v);
    }

    double rotation[3][3];
    double translation[3];
    // EPnP solves the camera pose from the 21 hand correspondences.
    const double reprojectionError = pnpSolver.compute_pose(rotation, translation);
    if (!std::isfinite(reprojectionError)) {
        return 0.0f;
    }
    if (!std::isfinite(translation[0]) || !std::isfinite(translation[1]) ||
        !std::isfinite(translation[2])) {
        return 0.0f;
    }
    // Convert the solved translation into a scalar camera-to-palm distance.
    const double distance = std::sqrt(translation[0] * translation[0] +
                                      translation[1] * translation[1] +
                                      translation[2] * translation[2]);
    if (!std::isfinite(distance) || distance <= 1e-6) {
        return 0.0f;
    }
    return static_cast<float>(distance);
}

// Blends the joint-length distance and EPnP distance while allowing either
// estimator to fail independently. A non-positive distance is treated as
// unavailable.
static float blend_distance_meters(float comboDistance, float pnpDistance) {
    if (comboDistance <= 0.0f) {
        return pnpDistance;
    }
    if (pnpDistance <= 0.0f) {
        return comboDistance;
    }
    const float weight = clamp01f(kDepthPnpBlendWeight);
    return comboDistance * (1.0f - weight) + pnpDistance * weight;
}

// Maps camera distance to the configured simulator depth range.
// Values outside that camera range are clamped to the nearest depth endpoint.
static float map_camera_distance_to_depth(float cameraDistanceMeters) {
    const float distanceRatio = clamp01f(
            (cameraDistanceMeters - kCameraDistanceForMaxDepthMeters) /
            (kCameraDistanceForMinDepthMeters -
             kCameraDistanceForMaxDepthMeters));
    const float depth =
            kMappedMaxDepthMeters +
            distanceRatio * (kMappedMinDepthMeters - kMappedMaxDepthMeters);
    return std::clamp(depth, kMappedMinDepthMeters, kMappedMaxDepthMeters);
}

// Uses a monotonic clock for OneEuroFilter timestamps so depth smoothing is not
// affected by wall-clock adjustments.
static double depth_filter_time_seconds() {
    using Clock = std::chrono::steady_clock;
    return std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
}

// Keeps one depth filter per caller-owned prevDepth slot. The existing API
// stores smoothing state in prevDepth, so the address provides a stable key for
// independent hand/depth streams without changing the public signature.
static OneEuroFilter& depth_filter_for_prev_depth(float& prevDepth) {
    static std::unordered_map<float*, OneEuroFilter> filters;
    auto iter = filters.find(&prevDepth);
    if (iter != filters.end()) {
        return iter->second;
    }
    auto inserted = filters.emplace(&prevDepth, OneEuroFilter(8.0f, 0.02f, 1.0f));
    return inserted.first->second;
}

void reset_depth_filter(float& prev_depth) {
    depth_filter_for_prev_depth(prev_depth).reset();
    prev_depth = 0.0f;
}

static bool estimate_raw_depth_meters(
        const QVector<QVector3D>& normalized_landmarks,
        const std::vector<std::array<float, 3>>& worldLandmarks,
        float* outRawDepthMeters,
        float* outCameraDistanceMeters = nullptr) {
    if (!outRawDepthMeters ||
        normalized_landmarks.size() < MediaPipe_Joints_Num ||
        worldLandmarks.size() < MediaPipe_Joints_Num) {
        return false;
    }
    const int frameWidth = HandRuntimeConfig::getSourceW() > 0
                                   ? HandRuntimeConfig::getSourceW()
                                   : HandRuntimeConfig::getViewportW();
    const int frameHeight = HandRuntimeConfig::getSourceH() > 0
                                    ? HandRuntimeConfig::getSourceH()
                                    : HandRuntimeConfig::getViewportH();
    if (frameWidth <= 0 || frameHeight <= 0) {
        return false;
    }
    const float focalLengthPx =
            focal_length_px_from_fov(frameWidth, kDepthEstimatorHfovDeg);
    const float comboDistance = estimate_combo_distance_meters(
            normalized_landmarks, frameWidth, frameHeight, focalLengthPx);
    const float pnpDistance = estimate_weighted_pnp_distance_meters(
            normalized_landmarks, worldLandmarks, frameWidth, frameHeight,
            focalLengthPx);
    const float cameraDistance =
            blend_distance_meters(comboDistance, pnpDistance);
    if (!std::isfinite(cameraDistance) || cameraDistance <= 0.0f) {
        return false;
    }
    if (outCameraDistanceMeters) {
        *outCameraDistanceMeters = cameraDistance;
    }
    *outRawDepthMeters = map_camera_distance_to_depth(cameraDistance);
    return std::isfinite(*outRawDepthMeters);
}

bool calculate_raw_depth_meters(
        const QVector<QVector3D>& normalized_landmarks,
        const std::vector<std::array<float, 3>>& worldLandmarks,
        float* out_raw_depth_meters) {
    return estimate_raw_depth_meters(normalized_landmarks,
                                     worldLandmarks,
                                     out_raw_depth_meters);
}

// Calculates the smoothed simulator palm depth from MediaPipe landmarks.
// normalized_landmarks: MediaPipe hand_landmarks in normalized image coordinates.
// worldLandmarks: MediaPipe hand_world_landmarks as 21 local 3D points in meters.
// Returns an approximate simulator palm depth.
// This value is not a physical real-world distance. For example, a returned
// depth of 0.3 does not mean the hand is 0.3 m from the camera. It is a
// calibrated simulator-space depth whose absolute scale varies across hands,
// while still changing approximately linearly with camera distance.
float calculate_depth_meters(const QVector<QVector3D>& normalized_landmarks,
                             const std::vector<std::array<float, 3>>& worldLandmarks,
                             float& prev_depth,
                             float* out_camera_distance_meters) {
    if (out_camera_distance_meters) {
        *out_camera_distance_meters = 0.0f;
    }
    OneEuroFilter& depthFilter = depth_filter_for_prev_depth(prev_depth);
    if (normalized_landmarks.size() < MediaPipe_Joints_Num ||
        worldLandmarks.size() < MediaPipe_Joints_Num) {
        depthFilter.reset();
        prev_depth = DEFAULT_DEPTH_METERS;
        return DEFAULT_DEPTH_METERS;
    }
    float rawDepth = 0.0f;
    float cameraDistance = 0.0f;
    if (!estimate_raw_depth_meters(normalized_landmarks,
                                   worldLandmarks,
                                   &rawDepth,
                                   &cameraDistance)) {
        return prev_depth > 0.0f ? prev_depth : DEFAULT_DEPTH_METERS;
    }
    if (out_camera_distance_meters) {
        *out_camera_distance_meters = cameraDistance;
    }
    const double filterTimeSeconds = depth_filter_time_seconds();
    float depth = rawDepth;
    const bool zFilterStatsEnabled =
            HandDiagnosticsConfig::isZFilterStatsEnabled();
    if (zFilterStatsEnabled) {
        if (HandRuntimeConfig::isDepthFilterEnabled()) {
            depthFilter.setParams(HandRuntimeConfig::getDepthFilterMinCutoff(),
                                  HandRuntimeConfig::getDepthFilterBeta(),
                                  HandRuntimeConfig::getDepthFilterDCutoff());
            depth = depthFilter.filter(rawDepth, filterTimeSeconds);
        } else {
            depthFilter.reset();
        }
    } else {
        depth = depthFilter.filter(rawDepth, filterTimeSeconds);
    }
    depth = std::clamp(depth,
                       kMappedMinDepthMeters,
                       kMappedMaxDepthMeters);
    prev_depth = depth;
    return depth;
}
