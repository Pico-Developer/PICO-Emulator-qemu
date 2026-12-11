#include "HandDiagnosticsLogger.h"

#include "HandAlgParms.h"
#include "HandRuntimeConfig.h"
#include "android/utils/debug.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <limits>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace {

constexpr int kMotionLagStatsWindowSamples = 60;
constexpr int kMotionLagSearchMaxMs = 300;
constexpr int kMotionLagSearchStepMs = 1;
constexpr int kMotionLagMinMatchSamples = 20;
constexpr int kPipelineStatsWindowSamples = 60;
constexpr size_t kPipelineStatsMaxInFlightFrames = 256;
constexpr double kMotionLagMinPathMeters = 0.01;
constexpr double kDepthDirectionMinInputDeltaMeters = 0.0005;
constexpr double kDepthDirectionStallDeltaMeters = 0.0002;

using PipelineClock = std::chrono::steady_clock;

enum class MotionSeries {
    Raw,
    Upstream,
    Final,
};

struct VectorMotionSample {
    int64_t timestampMs = 0;
    float rawX = 0.0f;
    float rawY = 0.0f;
    float upstreamX = 0.0f;
    float upstreamY = 0.0f;
    float finalX = 0.0f;
    float finalY = 0.0f;
};

struct ScalarMotionSample {
    int64_t timestampMs = 0;
    float raw = 0.0f;
    float upstream = 0.0f;
    float final = 0.0f;
};

struct DelayEstimate {
    bool valid = false;
    double lagMs = 0.0;
    double confidence = 0.0;
    int matchCount = 0;
};

struct VectorMotionStats {
    int sampleCount = 0;
    int totalSamples = 0;
    std::array<VectorMotionSample, kMotionLagStatsWindowSamples> samples{};
};

struct ScalarMotionStats {
    int sampleCount = 0;
    int totalSamples = 0;
    std::array<ScalarMotionSample, kMotionLagStatsWindowSamples> samples{};
};

struct SkeletonMotionLagStats {
    VectorMotionStats leftIndexXy;
    VectorMotionStats rightIndexXy;
    ScalarMotionStats leftIndexZ;
    ScalarMotionStats rightIndexZ;
    ScalarMotionStats leftDepth;
    ScalarMotionStats rightDepth;
};

SkeletonMotionLagStats sSkeletonMotionLagStats;
std::mutex sMotionStatsMutex;

struct PipelineFrameTrace {
    bool hasFrameReady = false;
    bool hasDetectSubmit = false;
    bool hasCallback = false;
    int64_t frameReadyNs = 0;
    int64_t detectSubmitNs = 0;
    int64_t callbackNs = 0;
};

struct PipelineLatencyStats {
    int sampleCount = 0;
    int totalSamples = 0;
    double e2eMsSum = 0.0;
    double preMediapipeMsSum = 0.0;
    double mediapipeMsSum = 0.0;
    double postprocessMsSum = 0.0;
};

std::mutex sPipelineLatencyMutex;
std::unordered_map<int64_t, PipelineFrameTrace> sPipelineLatencyFrames;
PipelineLatencyStats sPipelineLatencyStats;

int64_t pipeline_now_ns() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
                   PipelineClock::now().time_since_epoch())
            .count();
}

double ns_to_ms(int64_t ns) {
    return static_cast<double>(ns) / 1000000.0;
}

void trim_pipeline_latency_frames_locked() {
    while (sPipelineLatencyFrames.size() > kPipelineStatsMaxInFlightFrames) {
        sPipelineLatencyFrames.erase(sPipelineLatencyFrames.begin());
    }
}

void flush_pipeline_latency_stats_locked() {
    PipelineLatencyStats& stats = sPipelineLatencyStats;
    if (stats.sampleCount <= 0) {
        return;
    }
    const double sampleCount = static_cast<double>(stats.sampleCount);
    dinfo(
            "[HandPipelineStats] samples=%d total=%d "
            "e2e_ms_avg=%.2f pre_mediapipe_ms_avg=%.2f "
            "mediapipe_ms_avg=%.2f postprocess_ms_avg=%.2f",
            stats.sampleCount,
            stats.totalSamples,
            stats.e2eMsSum / sampleCount,
            stats.preMediapipeMsSum / sampleCount,
            stats.mediapipeMsSum / sampleCount,
            stats.postprocessMsSum / sampleCount);
    stats.sampleCount = 0;
    stats.e2eMsSum = 0.0;
    stats.preMediapipeMsSum = 0.0;
    stats.mediapipeMsSum = 0.0;
    stats.postprocessMsSum = 0.0;
}

float vector_sample_x(const VectorMotionSample& sample,
                      MotionSeries series) {
    if (series == MotionSeries::Raw) {
        return sample.rawX;
    }
    return series == MotionSeries::Upstream ? sample.upstreamX
                                            : sample.finalX;
}

float vector_sample_y(const VectorMotionSample& sample,
                      MotionSeries series) {
    if (series == MotionSeries::Raw) {
        return sample.rawY;
    }
    return series == MotionSeries::Upstream ? sample.upstreamY
                                            : sample.finalY;
}

float scalar_sample_value(const ScalarMotionSample& sample,
                          MotionSeries series) {
    if (series == MotionSeries::Raw) {
        return sample.raw;
    }
    return series == MotionSeries::Upstream ? sample.upstream
                                            : sample.final;
}

double clamp_unit_interval(double value) {
    if (value < 0.0) {
        return 0.0;
    }
    return value > 1.0 ? 1.0 : value;
}

bool interpolate_vector_sample(const VectorMotionStats& stats,
                               MotionSeries series,
                               double timestampMs,
                               float* outX,
                               float* outY) {
    if (!outX || !outY || stats.sampleCount <= 0 ||
        timestampMs < stats.samples[0].timestampMs ||
        timestampMs > stats.samples[stats.sampleCount - 1].timestampMs) {
        return false;
    }
    for (int i = 1; i < stats.sampleCount; ++i) {
        const auto& prev = stats.samples[i - 1];
        const auto& next = stats.samples[i];
        if (timestampMs > next.timestampMs) {
            continue;
        }
        const double dt = static_cast<double>(next.timestampMs -
                                              prev.timestampMs);
        const double a = dt > 0.0
                ? (timestampMs - prev.timestampMs) / dt
                : 0.0;
        *outX = static_cast<float>(vector_sample_x(prev, series) +
                (vector_sample_x(next, series) -
                 vector_sample_x(prev, series)) * a);
        *outY = static_cast<float>(vector_sample_y(prev, series) +
                (vector_sample_y(next, series) -
                 vector_sample_y(prev, series)) * a);
        return true;
    }
    *outX = vector_sample_x(stats.samples[stats.sampleCount - 1], series);
    *outY = vector_sample_y(stats.samples[stats.sampleCount - 1], series);
    return true;
}

bool interpolate_scalar_sample(const ScalarMotionStats& stats,
                               MotionSeries series,
                               double timestampMs,
                               float* outValue) {
    if (!outValue || stats.sampleCount <= 0 ||
        timestampMs < stats.samples[0].timestampMs ||
        timestampMs > stats.samples[stats.sampleCount - 1].timestampMs) {
        return false;
    }
    for (int i = 1; i < stats.sampleCount; ++i) {
        const auto& prev = stats.samples[i - 1];
        const auto& next = stats.samples[i];
        if (timestampMs > next.timestampMs) {
            continue;
        }
        const double dt = static_cast<double>(next.timestampMs -
                                              prev.timestampMs);
        const double a = dt > 0.0
                ? (timestampMs - prev.timestampMs) / dt
                : 0.0;
        *outValue = static_cast<float>(scalar_sample_value(prev, series) +
                (scalar_sample_value(next, series) -
                 scalar_sample_value(prev, series)) * a);
        return true;
    }
    *outValue = scalar_sample_value(stats.samples[stats.sampleCount - 1],
                                    series);
    return true;
}

double vector_path_length(const VectorMotionStats& stats,
                          MotionSeries series) {
    double path = 0.0;
    for (int i = 1; i < stats.sampleCount; ++i) {
        const float dx = vector_sample_x(stats.samples[i], series) -
                         vector_sample_x(stats.samples[i - 1], series);
        const float dy = vector_sample_y(stats.samples[i], series) -
                         vector_sample_y(stats.samples[i - 1], series);
        path += std::sqrt(dx * dx + dy * dy);
    }
    return path;
}

double scalar_path_length(const ScalarMotionStats& stats,
                          MotionSeries series) {
    double path = 0.0;
    for (int i = 1; i < stats.sampleCount; ++i) {
        path += std::abs(scalar_sample_value(stats.samples[i], series) -
                         scalar_sample_value(stats.samples[i - 1], series));
    }
    return path;
}

double percentile(std::vector<double>* values, double percentileValue) {
    if (!values || values->empty()) {
        return 0.0;
    }
    std::sort(values->begin(), values->end());
    const double clampedPercentile =
            std::clamp(percentileValue, 0.0, 1.0);
    const size_t rank = std::max<size_t>(
            1, static_cast<size_t>(std::ceil(
                       clampedPercentile *
                       static_cast<double>(values->size()))));
    const size_t index = rank - 1;
    return (*values)[std::min(index, values->size() - 1)];
}

double scalar_spread_p95_mm(const ScalarMotionStats& stats,
                            MotionSeries series) {
    std::vector<double> values;
    values.reserve(stats.sampleCount);
    for (int i = 0; i < stats.sampleCount; ++i) {
        values.push_back(scalar_sample_value(stats.samples[i], series));
    }
    const double median = percentile(&values, 0.5);
    std::vector<double> deviations;
    deviations.reserve(values.size());
    for (double value : values) {
        deviations.push_back(std::abs(value - median) * 1000.0);
    }
    return percentile(&deviations, 0.95);
}

double vector_spread_p95_mm(const VectorMotionStats& stats,
                            MotionSeries series) {
    std::vector<double> xValues;
    std::vector<double> yValues;
    xValues.reserve(stats.sampleCount);
    yValues.reserve(stats.sampleCount);
    for (int i = 0; i < stats.sampleCount; ++i) {
        xValues.push_back(vector_sample_x(stats.samples[i], series));
        yValues.push_back(vector_sample_y(stats.samples[i], series));
    }
    const double medianX = percentile(&xValues, 0.5);
    const double medianY = percentile(&yValues, 0.5);
    std::vector<double> deviations;
    deviations.reserve(stats.sampleCount);
    for (int i = 0; i < stats.sampleCount; ++i) {
        const double dx =
                vector_sample_x(stats.samples[i], series) - medianX;
        const double dy =
                vector_sample_y(stats.samples[i], series) - medianY;
        deviations.push_back(std::sqrt(dx * dx + dy * dy) * 1000.0);
    }
    return percentile(&deviations, 0.95);
}

double scalar_roughness_p95_mm(const ScalarMotionStats& stats,
                               MotionSeries series) {
    std::vector<double> residuals;
    residuals.reserve(std::max(0, stats.sampleCount - 2));
    for (int i = 1; i + 1 < stats.sampleCount; ++i) {
        const auto& prev = stats.samples[i - 1];
        const auto& sample = stats.samples[i];
        const auto& next = stats.samples[i + 1];
        const double intervalMs =
                static_cast<double>(next.timestampMs - prev.timestampMs);
        if (intervalMs <= 0.0) {
            continue;
        }
        const double ratio =
                static_cast<double>(sample.timestampMs - prev.timestampMs) /
                intervalMs;
        const double predicted =
                scalar_sample_value(prev, series) +
                (scalar_sample_value(next, series) -
                 scalar_sample_value(prev, series)) * ratio;
        residuals.push_back(std::abs(
                scalar_sample_value(sample, series) - predicted) * 1000.0);
    }
    return percentile(&residuals, 0.95);
}

double vector_roughness_p95_mm(const VectorMotionStats& stats,
                               MotionSeries series) {
    std::vector<double> residuals;
    residuals.reserve(std::max(0, stats.sampleCount - 2));
    for (int i = 1; i + 1 < stats.sampleCount; ++i) {
        const auto& prev = stats.samples[i - 1];
        const auto& sample = stats.samples[i];
        const auto& next = stats.samples[i + 1];
        const double intervalMs =
                static_cast<double>(next.timestampMs - prev.timestampMs);
        if (intervalMs <= 0.0) {
            continue;
        }
        const double ratio =
                static_cast<double>(sample.timestampMs - prev.timestampMs) /
                intervalMs;
        const double predictedX =
                vector_sample_x(prev, series) +
                (vector_sample_x(next, series) -
                 vector_sample_x(prev, series)) * ratio;
        const double predictedY =
                vector_sample_y(prev, series) +
                (vector_sample_y(next, series) -
                 vector_sample_y(prev, series)) * ratio;
        const double dx = vector_sample_x(sample, series) - predictedX;
        const double dy = vector_sample_y(sample, series) - predictedY;
        residuals.push_back(std::sqrt(dx * dx + dy * dy) * 1000.0);
    }
    return percentile(&residuals, 0.95);
}

double scalar_frame_delta_p95_mm(const ScalarMotionStats& stats,
                                 MotionSeries series) {
    std::vector<double> deltas;
    deltas.reserve(std::max(0, stats.sampleCount - 1));
    for (int i = 1; i < stats.sampleCount; ++i) {
        deltas.push_back(std::abs(
                scalar_sample_value(stats.samples[i], series) -
                scalar_sample_value(stats.samples[i - 1], series)) * 1000.0);
    }
    return percentile(&deltas, 0.95);
}

double vector_frame_delta_p95_mm(const VectorMotionStats& stats,
                                 MotionSeries series) {
    std::vector<double> deltas;
    deltas.reserve(std::max(0, stats.sampleCount - 1));
    for (int i = 1; i < stats.sampleCount; ++i) {
        const double dx =
                vector_sample_x(stats.samples[i], series) -
                vector_sample_x(stats.samples[i - 1], series);
        const double dy =
                vector_sample_y(stats.samples[i], series) -
                vector_sample_y(stats.samples[i - 1], series);
        deltas.push_back(std::sqrt(dx * dx + dy * dy) * 1000.0);
    }
    return percentile(&deltas, 0.95);
}

double aligned_scalar_error_p95_mm(const ScalarMotionStats& stats,
                                   MotionSeries source,
                                   MotionSeries target,
                                   double lagMs) {
    std::vector<double> errors;
    errors.reserve(stats.sampleCount);
    for (int i = 0; i < stats.sampleCount; ++i) {
        const auto& sample = stats.samples[i];
        float sourceValue = 0.0f;
        if (!interpolate_scalar_sample(stats, source,
                                       sample.timestampMs - lagMs,
                                       &sourceValue)) {
            continue;
        }
        errors.push_back(std::abs(
                scalar_sample_value(sample, target) - sourceValue) * 1000.0);
    }
    return percentile(&errors, 0.95);
}

double aligned_vector_error_p95_mm(const VectorMotionStats& stats,
                                   MotionSeries source,
                                   MotionSeries target,
                                   double lagMs) {
    std::vector<double> errors;
    errors.reserve(stats.sampleCount);
    for (int i = 0; i < stats.sampleCount; ++i) {
        const auto& sample = stats.samples[i];
        float sourceX = 0.0f;
        float sourceY = 0.0f;
        if (!interpolate_vector_sample(stats, source,
                                       sample.timestampMs - lagMs,
                                       &sourceX, &sourceY)) {
            continue;
        }
        const double dx = vector_sample_x(sample, target) - sourceX;
        const double dy = vector_sample_y(sample, target) - sourceY;
        errors.push_back(std::sqrt(dx * dx + dy * dy) * 1000.0);
    }
    return percentile(&errors, 0.95);
}

struct DirectionStats {
    double mismatchPercent = 0.0;
    double stallPercent = 0.0;
};

DirectionStats aligned_direction_stats(const ScalarMotionStats& stats,
                                       MotionSeries source,
                                       MotionSeries target,
                                       double lagMs) {
    int considered = 0;
    int mismatches = 0;
    int stalls = 0;
    for (int i = 1; i < stats.sampleCount; ++i) {
        const auto& prev = stats.samples[i - 1];
        const auto& sample = stats.samples[i];
        float sourcePrev = 0.0f;
        float sourceCurrent = 0.0f;
        if (!interpolate_scalar_sample(stats, source,
                                       prev.timestampMs - lagMs,
                                       &sourcePrev) ||
            !interpolate_scalar_sample(stats, source,
                                       sample.timestampMs - lagMs,
                                       &sourceCurrent)) {
            continue;
        }
        const double sourceDelta = sourceCurrent - sourcePrev;
        if (std::abs(sourceDelta) < kDepthDirectionMinInputDeltaMeters) {
            continue;
        }
        const double targetDelta =
                scalar_sample_value(sample, target) -
                scalar_sample_value(prev, target);
        ++considered;
        if (std::abs(targetDelta) < kDepthDirectionStallDeltaMeters) {
            ++stalls;
        } else if (sourceDelta * targetDelta < 0.0) {
            ++mismatches;
        }
    }
    DirectionStats result;
    if (considered > 0) {
        result.mismatchPercent =
                100.0 * mismatches / static_cast<double>(considered);
        result.stallPercent =
                100.0 * stalls / static_cast<double>(considered);
    }
    return result;
}

DelayEstimate estimate_vector_delay(const VectorMotionStats& stats,
                                    MotionSeries source,
                                    MotionSeries target) {
    DelayEstimate estimate;
    if (stats.sampleCount < kMotionLagStatsWindowSamples ||
        vector_path_length(stats, source) < kMotionLagMinPathMeters) {
        return estimate;
    }
    double bestMse = std::numeric_limits<double>::infinity();
    double zeroMse = std::numeric_limits<double>::infinity();
    for (int lagMs = 0; lagMs <= kMotionLagSearchMaxMs;
         lagMs += kMotionLagSearchStepMs) {
        double sse = 0.0;
        int matches = 0;
        for (int i = 0; i < stats.sampleCount; ++i) {
            const auto& sample = stats.samples[i];
            float sourceX = 0.0f;
            float sourceY = 0.0f;
            if (!interpolate_vector_sample(stats, source,
                                           sample.timestampMs - lagMs,
                                           &sourceX, &sourceY)) {
                continue;
            }
            const float targetX = vector_sample_x(sample, target);
            const float targetY = vector_sample_y(sample, target);
            const float dx = targetX - sourceX;
            const float dy = targetY - sourceY;
            sse += dx * dx + dy * dy;
            ++matches;
        }
        if (matches < kMotionLagMinMatchSamples) {
            continue;
        }
        const double mse = sse / static_cast<double>(matches);
        if (lagMs == 0) {
            zeroMse = mse;
        }
        if (mse < bestMse) {
            bestMse = mse;
            estimate.lagMs = lagMs;
            estimate.matchCount = matches;
            estimate.valid = true;
        }
    }
    if (estimate.valid && std::isfinite(zeroMse) && zeroMse > 1e-12) {
        estimate.confidence = clamp_unit_interval((zeroMse - bestMse) /
                                                  zeroMse);
    }
    return estimate;
}

DelayEstimate estimate_scalar_delay(const ScalarMotionStats& stats,
                                    MotionSeries source,
                                    MotionSeries target) {
    DelayEstimate estimate;
    if (stats.sampleCount < kMotionLagStatsWindowSamples ||
        scalar_path_length(stats, source) < kMotionLagMinPathMeters) {
        return estimate;
    }
    double bestMse = std::numeric_limits<double>::infinity();
    double zeroMse = std::numeric_limits<double>::infinity();
    for (int lagMs = 0; lagMs <= kMotionLagSearchMaxMs;
         lagMs += kMotionLagSearchStepMs) {
        double sse = 0.0;
        int matches = 0;
        for (int i = 0; i < stats.sampleCount; ++i) {
            const auto& sample = stats.samples[i];
            float sourceValue = 0.0f;
            if (!interpolate_scalar_sample(stats, source,
                                           sample.timestampMs - lagMs,
                                           &sourceValue)) {
                continue;
            }
            const float targetValue = scalar_sample_value(sample, target);
            const float diff = targetValue - sourceValue;
            sse += diff * diff;
            ++matches;
        }
        if (matches < kMotionLagMinMatchSamples) {
            continue;
        }
        const double mse = sse / static_cast<double>(matches);
        if (lagMs == 0) {
            zeroMse = mse;
        }
        if (mse < bestMse) {
            bestMse = mse;
            estimate.lagMs = lagMs;
            estimate.matchCount = matches;
            estimate.valid = true;
        }
    }
    if (estimate.valid && std::isfinite(zeroMse) && zeroMse > 1e-12) {
        estimate.confidence = clamp_unit_interval((zeroMse - bestMse) /
                                                  zeroMse);
    }
    return estimate;
}

void reset_vector_motion_window(VectorMotionStats* stats) {
    if (stats) {
        stats->sampleCount = 0;
    }
}

void reset_scalar_motion_window(ScalarMotionStats* stats) {
    if (stats) {
        stats->sampleCount = 0;
    }
}

VectorMotionStats& skeleton_xy_stats(bool isRight) {
    return isRight ? sSkeletonMotionLagStats.rightIndexXy
                   : sSkeletonMotionLagStats.leftIndexXy;
}

ScalarMotionStats& skeleton_z_stats(bool isRight) {
    return isRight ? sSkeletonMotionLagStats.rightIndexZ
                   : sSkeletonMotionLagStats.leftIndexZ;
}

ScalarMotionStats& depth_stats(bool isRight) {
    return isRight ? sSkeletonMotionLagStats.rightDepth
                   : sSkeletonMotionLagStats.leftDepth;
}

void maybe_flush_vector_motion_stats(const char* axis,
                                     const char* hand,
                                     const char* joint,
                                     VectorMotionStats* stats) {
    if (!stats || stats->sampleCount < kMotionLagStatsWindowSamples) {
        return;
    }
    const DelayEstimate total = estimate_vector_delay(
            *stats, MotionSeries::Raw, MotionSeries::Final);
    dinfo(
            "[HandXyStabilityStats] hand=%s samples=%d total=%d "
            "ema_alpha=%.2f world_ema=%d one_euro_min_cutoff=%.2f "
            "one_euro_beta=%.2f one_euro_d_cutoff=%.2f raw_path_mm=%.2f "
            "raw_spread_p95_mm=%.2f upstream_spread_p95_mm=%.2f "
            "final_spread_p95_mm=%.2f raw_roughness_p95_mm=%.2f "
            "upstream_roughness_p95_mm=%.2f final_roughness_p95_mm=%.2f "
            "final_delta_p95_mm=%.2f aligned_error_p95_mm=%.2f",
            hand,
            stats->sampleCount,
            stats->totalSamples,
            HandRuntimeConfig::getLandmarkEmaAlpha(),
            HandRuntimeConfig::isWorldLandmarkEmaEnabled() ? 1 : 0,
            HandRuntimeConfig::getLandmarkFilterMinCutoff(),
            HandRuntimeConfig::getLandmarkFilterBeta(),
            HandRuntimeConfig::getLandmarkFilterDCutoff(),
            vector_path_length(*stats, MotionSeries::Raw) * 1000.0,
            vector_spread_p95_mm(*stats, MotionSeries::Raw),
            vector_spread_p95_mm(*stats, MotionSeries::Upstream),
            vector_spread_p95_mm(*stats, MotionSeries::Final),
            vector_roughness_p95_mm(*stats, MotionSeries::Raw),
            vector_roughness_p95_mm(*stats, MotionSeries::Upstream),
            vector_roughness_p95_mm(*stats, MotionSeries::Final),
            vector_frame_delta_p95_mm(*stats, MotionSeries::Final),
            total.valid
                    ? aligned_vector_error_p95_mm(
                              *stats, MotionSeries::Raw,
                              MotionSeries::Final, total.lagMs)
                    : -1.0);
    if (!total.valid) {
        reset_vector_motion_window(stats);
        return;
    }
    const DelayEstimate upstream = estimate_vector_delay(
            *stats, MotionSeries::Raw, MotionSeries::Upstream);
    const DelayEstimate oneEuro = estimate_vector_delay(
            *stats, MotionSeries::Upstream, MotionSeries::Final);
    const double segmentSumMs = upstream.lagMs + oneEuro.lagMs;
    dinfo(
            "[HandMotionLagStats] axis=%s path=skeleton hand=%s "
            "joint=%s samples=%d total=%d total_response_lag_ms=%.0f "
            "upstream_response_lag_ms=%.0f one_euro_response_lag_ms=%.0f "
            "segment_sum_ms=%.0f residual_ms=%.0f confidence=%.2f",
            axis,
            hand,
            joint,
            stats->sampleCount,
            stats->totalSamples,
            total.lagMs,
            upstream.lagMs,
            oneEuro.lagMs,
            segmentSumMs,
            total.lagMs - segmentSumMs,
            total.confidence);
    reset_vector_motion_window(stats);
}

void maybe_flush_scalar_motion_stats(const char* axis,
                                     const char* hand,
                                     const char* joint,
                                     ScalarMotionStats* stats) {
    if (!stats || stats->sampleCount < kMotionLagStatsWindowSamples) {
        return;
    }
    const DelayEstimate total = estimate_scalar_delay(
            *stats, MotionSeries::Raw, MotionSeries::Final);
    if (!total.valid) {
        reset_scalar_motion_window(stats);
        return;
    }
    const DelayEstimate upstream = estimate_scalar_delay(
            *stats, MotionSeries::Raw, MotionSeries::Upstream);
    const DelayEstimate oneEuro = estimate_scalar_delay(
            *stats, MotionSeries::Upstream, MotionSeries::Final);
    const double segmentSumMs = upstream.lagMs + oneEuro.lagMs;
    dinfo(
            "[HandMotionLagStats] axis=%s path=skeleton hand=%s "
            "joint=%s samples=%d total=%d total_response_lag_ms=%.0f "
            "upstream_response_lag_ms=%.0f one_euro_response_lag_ms=%.0f "
            "segment_sum_ms=%.0f residual_ms=%.0f confidence=%.2f",
            axis,
            hand,
            joint,
            stats->sampleCount,
            stats->totalSamples,
            total.lagMs,
            upstream.lagMs,
            oneEuro.lagMs,
            segmentSumMs,
            total.lagMs - segmentSumMs,
            total.confidence);
    reset_scalar_motion_window(stats);
}

void maybe_flush_depth_stats(const char* hand, ScalarMotionStats* stats) {
    if (!stats || stats->sampleCount < kMotionLagStatsWindowSamples) {
        return;
    }
    const DelayEstimate total = estimate_scalar_delay(
            *stats, MotionSeries::Raw, MotionSeries::Final);
    const DelayEstimate landmark = estimate_scalar_delay(
            *stats, MotionSeries::Raw, MotionSeries::Upstream);
    const DelayEstimate depthFilter = estimate_scalar_delay(
            *stats, MotionSeries::Upstream, MotionSeries::Final);
    const DirectionStats direction = aligned_direction_stats(
            *stats, MotionSeries::Raw, MotionSeries::Final,
            total.valid ? total.lagMs : 0.0);
    dinfo(
            "[HandDepthStabilityStats] hand=%s samples=%d total=%d "
            "min_cutoff=%.2f beta=%.2f d_cutoff=%.2f "
            "raw_path_mm=%.2f raw_spread_p95_mm=%.2f "
            "pre_filter_spread_p95_mm=%.2f filtered_spread_p95_mm=%.2f "
            "total_response_lag_ms=%.0f landmark_response_lag_ms=%.0f "
            "depth_filter_response_lag_ms=%.0f "
            "raw_roughness_p95_mm=%.2f pre_filter_roughness_p95_mm=%.2f "
            "filtered_roughness_p95_mm=%.2f filtered_delta_p95_mm=%.2f "
            "aligned_error_p95_mm=%.2f direction_mismatch_pct=%.1f "
            "stall_pct=%.1f confidence=%.2f",
            hand,
            stats->sampleCount,
            stats->totalSamples,
            HandRuntimeConfig::getDepthFilterMinCutoff(),
            HandRuntimeConfig::getDepthFilterBeta(),
            HandRuntimeConfig::getDepthFilterDCutoff(),
            scalar_path_length(*stats, MotionSeries::Raw) * 1000.0,
            scalar_spread_p95_mm(*stats, MotionSeries::Raw),
            scalar_spread_p95_mm(*stats, MotionSeries::Upstream),
            scalar_spread_p95_mm(*stats, MotionSeries::Final),
            total.valid ? total.lagMs : -1.0,
            landmark.valid ? landmark.lagMs : -1.0,
            depthFilter.valid ? depthFilter.lagMs : -1.0,
            scalar_roughness_p95_mm(*stats, MotionSeries::Raw),
            scalar_roughness_p95_mm(*stats, MotionSeries::Upstream),
            scalar_roughness_p95_mm(*stats, MotionSeries::Final),
            scalar_frame_delta_p95_mm(*stats, MotionSeries::Final),
            aligned_scalar_error_p95_mm(
                    *stats, MotionSeries::Raw, MotionSeries::Final,
                    total.valid ? total.lagMs : 0.0),
            direction.mismatchPercent,
            direction.stallPercent,
            total.valid ? total.confidence : 0.0);
    reset_scalar_motion_window(stats);
}

bool is_right_hand(SkeletonType type) {
    return type == SkeletonType::HandRight;
}

}  // namespace

void HandDiagnosticsLogger::resetRuntimeStats() {
    {
        std::lock_guard<std::mutex> lock(sMotionStatsMutex);
        sSkeletonMotionLagStats = {};
    }
    {
        std::lock_guard<std::mutex> lock(sPipelineLatencyMutex);
        sPipelineLatencyFrames.clear();
        sPipelineLatencyStats = {};
    }
}

void HandDiagnosticsLogger::recordSkeletonXyMotionLagStats(
        SkeletonType type,
        int64_t timestampMs,
        const std::array<HandJointsLocation, Hand_MaxBones>& raw,
        const std::array<HandJointsLocation, Hand_MaxBones>& upstream,
        const std::array<HandJointsLocation, Hand_MaxBones>& filtered) {
    const int indexTip =
            static_cast<int>(XrHandJointEXT::XR_HAND_JOINT_INDEX_TIP_EXT);
    if (!raw[indexTip].locationFlags || !upstream[indexTip].locationFlags ||
        !filtered[indexTip].locationFlags) {
        return;
    }
    std::lock_guard<std::mutex> lock(sMotionStatsMutex);
    const bool isRight = is_right_hand(type);
    const char* hand = isRight ? "R" : "L";
    VectorMotionStats& stats = skeleton_xy_stats(isRight);
    if (stats.sampleCount >= kMotionLagStatsWindowSamples) {
        reset_vector_motion_window(&stats);
    }
    VectorMotionSample& sample = stats.samples[stats.sampleCount++];
    sample.timestampMs = timestampMs;
    sample.rawX = raw[indexTip].pose.Position.x;
    sample.rawY = raw[indexTip].pose.Position.y;
    sample.upstreamX = upstream[indexTip].pose.Position.x;
    sample.upstreamY = upstream[indexTip].pose.Position.y;
    sample.finalX = filtered[indexTip].pose.Position.x;
    sample.finalY = filtered[indexTip].pose.Position.y;
    ++stats.totalSamples;
    maybe_flush_vector_motion_stats("xy", hand, "index_tip", &stats);
}

void HandDiagnosticsLogger::recordSkeletonZMotionLagStats(
        SkeletonType type,
        int64_t timestampMs,
        const std::array<HandJointsLocation, Hand_MaxBones>& raw,
        const std::array<HandJointsLocation, Hand_MaxBones>& upstream,
        const std::array<HandJointsLocation, Hand_MaxBones>& filtered) {
    const int indexTip =
            static_cast<int>(XrHandJointEXT::XR_HAND_JOINT_INDEX_TIP_EXT);
    if (!raw[indexTip].locationFlags || !upstream[indexTip].locationFlags ||
        !filtered[indexTip].locationFlags) {
        return;
    }
    std::lock_guard<std::mutex> lock(sMotionStatsMutex);
    const bool isRight = is_right_hand(type);
    const char* hand = isRight ? "R" : "L";
    ScalarMotionStats& stats = skeleton_z_stats(isRight);
    if (stats.sampleCount >= kMotionLagStatsWindowSamples) {
        reset_scalar_motion_window(&stats);
    }
    ScalarMotionSample& sample = stats.samples[stats.sampleCount++];
    sample.timestampMs = timestampMs;
    sample.raw = raw[indexTip].pose.Position.z;
    sample.upstream = upstream[indexTip].pose.Position.z;
    sample.final = filtered[indexTip].pose.Position.z;
    ++stats.totalSamples;
    maybe_flush_scalar_motion_stats("z", hand, "index_tip", &stats);
}

void HandDiagnosticsLogger::recordDepthStabilityStats(
        bool isRightHand,
        int64_t timestampMs,
        float rawInputDepthMeters,
        float preFilterDepthMeters,
        float filteredDepthMeters) {
    if (!std::isfinite(rawInputDepthMeters) ||
        !std::isfinite(preFilterDepthMeters) ||
        !std::isfinite(filteredDepthMeters)) {
        return;
    }
    std::lock_guard<std::mutex> lock(sMotionStatsMutex);
    ScalarMotionStats& stats = depth_stats(isRightHand);
    if (stats.sampleCount >= kMotionLagStatsWindowSamples) {
        reset_scalar_motion_window(&stats);
    }
    ScalarMotionSample& sample = stats.samples[stats.sampleCount++];
    sample.timestampMs = timestampMs;
    sample.raw = rawInputDepthMeters;
    sample.upstream = preFilterDepthMeters;
    sample.final = filteredDepthMeters;
    ++stats.totalSamples;
    maybe_flush_depth_stats(isRightHand ? "R" : "L", &stats);
}

void HandDiagnosticsLogger::recordPipelineFrameReady(int64_t timestampMs,
                                                     int64_t monotonicNs) {
    if (timestampMs <= 0 || monotonicNs <= 0) {
        return;
    }
    std::lock_guard<std::mutex> lock(sPipelineLatencyMutex);
    PipelineFrameTrace& trace = sPipelineLatencyFrames[timestampMs];
    trace.frameReadyNs = monotonicNs;
    trace.hasFrameReady = true;
    trim_pipeline_latency_frames_locked();
}

void HandDiagnosticsLogger::recordPipelineDetectSubmit(int64_t timestampMs) {
    if (timestampMs <= 0) {
        return;
    }
    std::lock_guard<std::mutex> lock(sPipelineLatencyMutex);
    PipelineFrameTrace& trace = sPipelineLatencyFrames[timestampMs];
    trace.detectSubmitNs = pipeline_now_ns();
    trace.hasDetectSubmit = true;
    trim_pipeline_latency_frames_locked();
}

void HandDiagnosticsLogger::recordPipelineCallback(int64_t timestampMs) {
    if (timestampMs <= 0) {
        return;
    }
    std::lock_guard<std::mutex> lock(sPipelineLatencyMutex);
    PipelineFrameTrace& trace = sPipelineLatencyFrames[timestampMs];
    trace.callbackNs = pipeline_now_ns();
    trace.hasCallback = true;
    trim_pipeline_latency_frames_locked();
}

void HandDiagnosticsLogger::recordPipelineGuestEmit(int64_t timestampMs) {
    if (timestampMs <= 0) {
        return;
    }
    const int64_t emitNs = pipeline_now_ns();
    std::lock_guard<std::mutex> lock(sPipelineLatencyMutex);
    const auto it = sPipelineLatencyFrames.find(timestampMs);
    if (it == sPipelineLatencyFrames.end()) {
        return;
    }
    const PipelineFrameTrace trace = it->second;
    sPipelineLatencyFrames.erase(it);
    if (!trace.hasFrameReady || !trace.hasDetectSubmit ||
        !trace.hasCallback) {
        return;
    }
    const int64_t preMediapipeNs =
            trace.detectSubmitNs - trace.frameReadyNs;
    const int64_t mediapipeNs = trace.callbackNs - trace.detectSubmitNs;
    const int64_t postprocessNs = emitNs - trace.callbackNs;
    const int64_t e2eNs = emitNs - trace.frameReadyNs;
    if (preMediapipeNs < 0 || mediapipeNs < 0 || postprocessNs < 0 ||
        e2eNs < 0) {
        return;
    }

    PipelineLatencyStats& stats = sPipelineLatencyStats;
    ++stats.sampleCount;
    ++stats.totalSamples;
    stats.e2eMsSum += ns_to_ms(e2eNs);
    stats.preMediapipeMsSum += ns_to_ms(preMediapipeNs);
    stats.mediapipeMsSum += ns_to_ms(mediapipeNs);
    stats.postprocessMsSum += ns_to_ms(postprocessNs);
    if (stats.sampleCount >= kPipelineStatsWindowSamples) {
        flush_pipeline_latency_stats_locked();
    }
}

void HandDiagnosticsLogger::discardPipelineFrame(int64_t timestampMs) {
    if (timestampMs <= 0) {
        return;
    }
    std::lock_guard<std::mutex> lock(sPipelineLatencyMutex);
    sPipelineLatencyFrames.erase(timestampMs);
}
