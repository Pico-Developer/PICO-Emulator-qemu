#ifndef SYNTHETIC_HAND_CONSTANTS_H
#define SYNTHETIC_HAND_CONSTANTS_H

#include <QtGlobal>
#if ENABLE_HANDTRACKING
#include "android/skin/qt/handtracking/HandAlgWire.h"
#include <array>
#endif

namespace synthetic_hand {

// Shared limits and geometry used by hand requests, planning and playback.
constexpr int kSyntheticHandDefaultLeaseMs = 2000;
constexpr int kSyntheticHandMinLeaseMs = 100;
constexpr int kSyntheticHandMaxLeaseMs = 10000;
constexpr double kSyntheticGazeDefaultDepthMeters = 2.0;
constexpr double kSyntheticGazeMinDepthMeters = 0.05;
constexpr double kSyntheticGazeMaxDepthMeters = 10.0;
constexpr int kSyntheticHandSequenceMinDurationMs = 60;
constexpr int kSyntheticHandSequenceMaxDurationMs = 30000;
constexpr int kSyntheticHandSequenceMaxKeyframes = 128;
constexpr int kSyntheticHandSequenceMaxTracks = 2;
constexpr double kSyntheticHandSequenceMinPlaybackRate = 0.1;
constexpr double kSyntheticHandSequenceMaxPlaybackRate = 4.0;
constexpr int kSyntheticHandTrajectoryDefaultDurationMs = 1000;
constexpr int kSyntheticHandCurveSegmentsPerTurn = 24;
constexpr int kSyntheticHandTrajectoryMaxTurns = 8;
constexpr int kSyntheticHandPushPullMaxCycles = 8;
constexpr double kSyntheticHandJointPositionLimitMeters = 2.0;
constexpr double kSyntheticHandMinQuaternionNorm = 1e-6;
constexpr double kSyntheticHandDefaultDepthMeters = 0.5;
constexpr double kSyntheticHandMinDepthMeters = 0.05;
constexpr double kSyntheticHandMaxDepthMeters = 2.0;
constexpr double kSyntheticHandMinRadius = 0.001;
constexpr double kSyntheticHandMinSpan = 0.01;
constexpr double kSyntheticHandGeometryEpsilon = 1e-9;
constexpr double kPi = 3.14159265358979323846;
constexpr quint64 kMaxSyntheticHandActionId = (1ULL << 53) - 1;

#if ENABLE_HANDTRACKING
constexpr int kSyntheticFrameIntervalMs = 33;
constexpr int kSyntheticReleaseFrames = 2;
constexpr int kSyntheticSequenceHistoryCapacity = 16;
constexpr float kSyntheticGazeDirectionMinLengthSquared = 1e-12f;
constexpr uint64_t kTrackedLocationFlags = 0x0000000F;
constexpr float kJointRadiusMeters = 0.015f;

constexpr std::array<Vect_f, Hand_MaxBones> kOpenHandOffsets{{
        {0.000f, 0.000f, 0.000f},   {0.000f, -0.055f, 0.010f},
        {-0.030f, -0.018f, 0.000f}, {-0.050f, 0.005f, -0.005f},
        {-0.065f, 0.025f, -0.010f}, {-0.075f, 0.045f, -0.012f},
        {-0.028f, -0.004f, 0.000f}, {-0.032f, 0.035f, 0.000f},
        {-0.034f, 0.066f, 0.000f},  {-0.035f, 0.093f, 0.000f},
        {-0.036f, 0.116f, 0.000f},  {-0.006f, -0.002f, 0.000f},
        {-0.006f, 0.040f, 0.000f},  {-0.006f, 0.075f, 0.000f},
        {-0.006f, 0.105f, 0.000f},  {-0.006f, 0.130f, 0.000f},
        {0.016f, -0.004f, 0.000f},  {0.019f, 0.037f, 0.000f},
        {0.022f, 0.069f, 0.000f},   {0.024f, 0.095f, 0.000f},
        {0.026f, 0.116f, 0.000f},   {0.036f, -0.008f, 0.000f},
        {0.042f, 0.031f, 0.000f},   {0.048f, 0.059f, 0.000f},
        {0.052f, 0.082f, 0.000f},   {0.056f, 0.102f, 0.000f},
}};

constexpr std::array<Vect_f, Hand_MaxBones> kPinchHandOffsets{{
        {0.000f, 0.000f, 0.000f},   {0.000f, -0.055f, 0.010f},
        {-0.030f, -0.018f, 0.000f}, {-0.050f, 0.005f, -0.005f},
        {-0.057f, 0.032f, -0.010f}, {-0.050f, 0.055f, -0.015f},
        {-0.028f, -0.004f, 0.000f}, {-0.032f, 0.032f, 0.000f},
        {-0.040f, 0.053f, -0.005f}, {-0.045f, 0.060f, -0.010f},
        {-0.050f, 0.055f, -0.015f}, {-0.006f, -0.002f, 0.000f},
        {-0.006f, 0.036f, 0.000f},  {-0.006f, 0.057f, 0.014f},
        {-0.006f, 0.050f, 0.034f},  {-0.006f, 0.034f, 0.045f},
        {0.016f, -0.004f, 0.000f},  {0.019f, 0.034f, 0.000f},
        {0.022f, 0.054f, 0.015f},   {0.024f, 0.047f, 0.035f},
        {0.026f, 0.031f, 0.045f},   {0.036f, -0.008f, 0.000f},
        {0.042f, 0.028f, 0.000f},   {0.048f, 0.047f, 0.014f},
        {0.052f, 0.040f, 0.032f},   {0.056f, 0.026f, 0.041f},
}};
constexpr int kHandPoseMaxEntries = 128;
constexpr int kHandPoseIdMaxLength = 128;
constexpr qint64 kHandPoseIdleTtlMs = 30 * 60 * 1000;
// OpenXR topology, rooted at wrist. Palm and the five metacarpals are wrist
// children; all remaining finger bones follow their preceding joint.
constexpr std::array<int, Hand_MaxBones> kHandJointParents = {{
        1, -1, 1, 2, 3, 4, 1, 6, 7, 8, 9, 1, 11, 12, 13, 14,
        1, 16, 17, 18, 19, 1, 21, 22, 23, 24}};
constexpr float kMinHandBoneLength = 1e-6f;
constexpr int kHandTimelineAppendMaxKeyframes = 64;
constexpr int kHandTimelineMaxKeyframesPerHand = 1024;
constexpr int kHandTimelineMaxTotalKeyframes = 2048;
constexpr int kHandTimelineMaxTracks = 2;
// Chunk keyframes reuse the handKeyframe schema whose atMs ceiling is 30000,
// so timeline sessions share the one-shot duration ceiling for now.
constexpr int kHandTimelineSessionDurationMs = 30000;
constexpr qint64 kHandTimelineIdleTtlMs = 10 * 60 * 1000;
constexpr int kHandTimelineMaxSessions = 16;
constexpr int kHandTimelineCacheMaxKeyframes = 8192;
constexpr int kHandAuthoringPurgeIntervalMs = 10000;
constexpr int kHandDiagnosticCapacity = 128;
constexpr int kHandPreviewMaxSamples = 16;
constexpr int kHandPreviewMaxExtraPoints = 32;
constexpr int kHandPreviewMaxResponseBytes = 1024 * 1024;
constexpr int kHandCheckMaxSamples = 8192;
constexpr int kHandCheckMaxIssues = 128;
#endif  // ENABLE_HANDTRACKING

}  // namespace synthetic_hand

#endif  // SYNTHETIC_HAND_CONSTANTS_H
