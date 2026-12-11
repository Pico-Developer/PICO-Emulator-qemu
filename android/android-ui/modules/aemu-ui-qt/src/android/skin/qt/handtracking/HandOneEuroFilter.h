#pragma once

#include <algorithm>
#include <array>
#include <cmath>

#include "HandAlgWire.h"
#include "HandRuntimeConfig.h"

// One Euro Filter Formula:
//   dt = t - t_prev
//   dx = (x - x_prev) / dt
//   a_d = alpha(d_cutoff, dt)
//   dx_hat = a_d * dx + (1 - a_d) * dx_prev
//   cutoff = min_cutoff + beta * |dx_hat|
//   a = alpha(cutoff, dt)
//   x_hat = a * x + (1 - a) * x_prev
//
// Where:
//   tau = 1 / (2 * pi * cutoff)
//   alpha(cutoff, dt) = 1 / (1 + tau / dt)
//
// Parameter meanings:
//   x           Current raw sample.
//   x_prev      Previous filtered sample.
//   t           Current sample timestamp in seconds.
//   t_prev      Previous sample timestamp in seconds.
//   dt          Time delta between adjacent samples.
//   dx          Raw derivative estimate of the signal.
//   dx_prev     Previous filtered derivative estimate.
//   dx_hat      Current filtered derivative estimate.
//   min_cutoff  Base cutoff frequency used when motion is low.
//   beta        Speed coefficient; larger values make the filter respond
//               faster during rapid motion.
//   d_cutoff    Cutoff frequency for filtering the derivative term.
//   cutoff      Adaptive cutoff frequency used for the signal itself.
//   a_d         Smoothing factor for the derivative low-pass filter.
//   a           Smoothing factor for the main signal low-pass filter.
//   x_hat       Final filtered output sample.
class OneEuroFilter {
public:
    OneEuroFilter()
        : minCutoff_(HandRuntimeConfig::getLandmarkFilterMinCutoff()),
          beta_(HandRuntimeConfig::getLandmarkFilterBeta()),
          dCutoff_(HandRuntimeConfig::getLandmarkFilterDCutoff()) {}

    OneEuroFilter(float minCutoff, float beta, float dCutoff)
        : minCutoff_(sanitizeCutoff(minCutoff, "configured min cutoff")),
          beta_(std::isfinite(beta) ? beta : 0.0f),
          dCutoff_(sanitizeCutoff(dCutoff, "configured derivative cutoff")) {}

    void setParams(float minCutoff, float beta, float dCutoff) {
        minCutoff_ = sanitizeCutoff(minCutoff, "configured min cutoff");
        beta_ = std::isfinite(beta) ? beta : 0.0f;
        dCutoff_ = sanitizeCutoff(dCutoff, "configured derivative cutoff");
    }

    float filter(float x, double t) {
        if (!inited_) {
            inited_ = true;
            xPrev_ = x;
            tPrev_ = t;
            dxPrev_ = 0.0f;
            return x;
        }

        if (!std::isfinite(x)) {
            return xPrev_;
        }

        const double rawDt = t - tPrev_;
        const double dt = sanitizeDt(rawDt);
        const float dx = (x - xPrev_) / static_cast<float>(dt);
        const float aD = alpha(dCutoff_, dt);
        const float dxHat = aD * dx + (1.0f - aD) * dxPrev_;
        const float cutoff = sanitizeCutoff(
                minCutoff_ + beta_ * std::abs(dxHat), "adaptive cutoff");
        const float a = alpha(cutoff, dt);
        const float xHat = a * x + (1.0f - a) * xPrev_;

        xPrev_ = xHat;
        dxPrev_ = dxHat;
        tPrev_ = t;
        return xHat;
    }

    void reset() {
        inited_ = false;
        xPrev_ = 0.0f;
        dxPrev_ = 0.0f;
        tPrev_ = 0.0;
    }

    void syncParamsFromRuntime() {
        minCutoff_ = HandRuntimeConfig::getLandmarkFilterMinCutoff();
        beta_ = HandRuntimeConfig::getLandmarkFilterBeta();
        dCutoff_ = HandRuntimeConfig::getLandmarkFilterDCutoff();
    }

private:
    static float alpha(float cutoff, double dt) {
        const float safeCutoff = sanitizeCutoff(cutoff, "alpha cutoff");
        const double safeDt = sanitizeDt(dt);
        const float tau =
                1.0f / (2.0f * static_cast<float>(M_PI) * safeCutoff);
        return 1.0f / (1.0f + tau / static_cast<float>(safeDt));
    }

    static float sanitizeCutoff(float cutoff, const char* name) {
        if (std::isfinite(cutoff) && cutoff >= kMinCutoff) {
            return cutoff;
        }
        return kMinCutoff;
    }

    static double sanitizeDt(double dt) {
        if (std::isfinite(dt) && dt >= kMinDt) {
            return dt;
        }
        return kMinDt;
    }

    static constexpr float kMinCutoff = 1e-4f;
    static constexpr double kMinDt = 1e-3;
    float minCutoff_ = 1.0f;
    float beta_ = 0.0f;
    float dCutoff_ = 1.0f;
    bool inited_ = false;
    float xPrev_ = 0.0f;
    float dxPrev_ = 0.0f;
    double tPrev_ = 0.0;
};

class HandOneEuroFilter {
public:
    HandOneEuroFilter() = default;

    void reset() {
        for (int i = 0; i < Hand_MaxBones; ++i) {
            for (int j = 0; j < 3; ++j) {
                filters_[i][j].reset();
            }
        }
    }

    void apply(std::array<HandJointsLocation, Hand_MaxBones>& joints,
               double tSeconds) {
        for (int i = 0; i < Hand_MaxBones; ++i) {
            if (!(joints[i].locationFlags & 0x0F)) {
                continue;
            }
            joints[i].pose.Position.x =
                    filters_[i][0].filter(joints[i].pose.Position.x, tSeconds);
            joints[i].pose.Position.y =
                    filters_[i][1].filter(joints[i].pose.Position.y, tSeconds);
            joints[i].pose.Position.z =
                    filters_[i][2].filter(joints[i].pose.Position.z, tSeconds);
        }
    }

    void updateParams() {
        for (int i = 0; i < Hand_MaxBones; ++i) {
            for (int j = 0; j < 3; ++j) {
                filters_[i][j].syncParamsFromRuntime();
            }
        }
    }

private:
    OneEuroFilter filters_[Hand_MaxBones][3];
};
