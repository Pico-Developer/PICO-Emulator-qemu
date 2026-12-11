#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <vector>

#include <QVector>
#include <QVector3D>

#include "android/skin/qt/handtracking/HandAlgWire.h"

static constexpr int kThreeFingerTipIdxs[3][4] = {
        {(int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_TIP_EXT,
         (int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_INTERMEDIATE_EXT,
         (int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_DISTAL_EXT,
         (int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_PROXIMAL_EXT},
        {(int)XrHandJointEXT::XR_HAND_JOINT_RING_TIP_EXT,
         (int)XrHandJointEXT::XR_HAND_JOINT_RING_INTERMEDIATE_EXT,
         (int)XrHandJointEXT::XR_HAND_JOINT_RING_DISTAL_EXT,
         (int)XrHandJointEXT::XR_HAND_JOINT_RING_PROXIMAL_EXT},
        {(int)XrHandJointEXT::XR_HAND_JOINT_LITTLE_TIP_EXT,
         (int)XrHandJointEXT::XR_HAND_JOINT_LITTLE_INTERMEDIATE_EXT,
         (int)XrHandJointEXT::XR_HAND_JOINT_LITTLE_DISTAL_EXT,
         (int)XrHandJointEXT::XR_HAND_JOINT_LITTLE_PROXIMAL_EXT},
};

struct FingerMotionGate {
    float enterThreshold = 0.1f;
    float exitThreshold = 0.02f;
    int historyFrames = 4;
    int cooldownMs = 200;

    QVector<QVector3D> prevLandmarks;
    std::deque<float> recentMotion;
    bool isMoving = false;
    int64_t exitTimestampMs = -1;

    void reset() {
        prevLandmarks.clear();
        recentMotion.clear();
        isMoving = false;
        exitTimestampMs = -1;
    }

    std::pair<bool, float> update(const QVector<QVector3D>& landmarks,
                                  float palmRefNorm,
                                  int64_t timestampMs) {
        if (prevLandmarks.isEmpty()) {
            prevLandmarks = landmarks;
            return {false, 0.0f};
        }

        if (landmarks.size() < MediaPipe_Joints_Num || palmRefNorm < 1e-6f) {
            return {false, 0.0f};
        }

        float totalMotion = 0.0f;
        int totalPoints = 0;
        for (int f = 0; f < 3; ++f) {
            for (int p = 0; p < 4; ++p) {
                const int idx = kThreeFingerTipIdxs[f][p];
                if (idx >= landmarks.size() || idx >= prevLandmarks.size()) {
                    continue;
                }
                const QVector3D& cur = landmarks[idx];
                const QVector3D& prev = prevLandmarks[idx];
                const float dx = cur.x() - prev.x();
                const float dy = cur.y() - prev.y();
                totalMotion += std::sqrt(dx * dx + dy * dy);
                ++totalPoints;
            }
        }

        const float avgMotion =
                (totalMotion / std::max(totalPoints, 1)) / palmRefNorm;
        recentMotion.push_back(avgMotion);
        while (recentMotion.size() > static_cast<size_t>(historyFrames)) {
            recentMotion.pop_front();
        }

        std::vector<float> sorted(recentMotion.begin(), recentMotion.end());
        std::sort(sorted.begin(), sorted.end());
        const float medianMotion = sorted[sorted.size() / 2];

        if (isMoving) {
            if (medianMotion < exitThreshold) {
                isMoving = false;
                exitTimestampMs = timestampMs;
            }
        } else if (medianMotion > enterThreshold) {
            isMoving = true;
            exitTimestampMs = -1;
        }

        bool inCooldown = false;
        if (!isMoving && exitTimestampMs >= 0) {
            const int64_t elapsed = timestampMs - exitTimestampMs;
            if (elapsed < cooldownMs) {
                inCooldown = true;
            } else {
                exitTimestampMs = -1;
            }
        }

        prevLandmarks = landmarks;
        return {isMoving || inCooldown, medianMotion};
    }
};
