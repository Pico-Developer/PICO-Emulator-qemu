#pragma once

#include "HandAlgWire.h"

#include <array>
#include <cstdint>

class HandDiagnosticsLogger {
public:
    static void resetRuntimeStats();

    static void recordSkeletonXyMotionLagStats(
            SkeletonType type,
            int64_t timestampMs,
            const std::array<HandJointsLocation, Hand_MaxBones>& raw,
            const std::array<HandJointsLocation, Hand_MaxBones>& upstream,
            const std::array<HandJointsLocation, Hand_MaxBones>& filtered);

    static void recordSkeletonZMotionLagStats(
            SkeletonType type,
            int64_t timestampMs,
            const std::array<HandJointsLocation, Hand_MaxBones>& raw,
            const std::array<HandJointsLocation, Hand_MaxBones>& upstream,
            const std::array<HandJointsLocation, Hand_MaxBones>& filtered);

    static void recordDepthStabilityStats(bool isRightHand,
                                          int64_t timestampMs,
                                          float rawInputDepthMeters,
                                          float preFilterDepthMeters,
                                          float filteredDepthMeters);

    static void recordPipelineFrameReady(int64_t timestampMs,
                                         int64_t monotonicNs);
    static void recordPipelineDetectSubmit(int64_t timestampMs);
    static void recordPipelineCallback(int64_t timestampMs);
    static void recordPipelineGuestEmit(int64_t timestampMs);
    static void discardPipelineFrame(int64_t timestampMs);
};
