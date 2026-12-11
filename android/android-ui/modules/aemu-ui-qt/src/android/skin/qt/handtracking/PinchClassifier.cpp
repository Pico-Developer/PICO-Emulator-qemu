#include "PinchClassifier.h"

#include <algorithm>
#include <cmath>
#include <memory>

#include <QDir>
#include <QFileInfo>
#include <QPointF>
#include <QSettings>

#include "android/avd/info.h"
#include "aemu/base/logging/Log.h"
#include "android/console.h"
#include "android/skin/qt/handtracking/HandAlgWire.h"
#include "base/logging.h"
#include "aemu/base/StringFormat.h"

namespace {

constexpr float kMinPalmRefSize = 1e-6f;

inline float length2d(const QPointF& a, const QPointF& b) {
    const double dx = a.x() - b.x();
    const double dy = a.y() - b.y();
    return static_cast<float>(std::sqrt(dx * dx + dy * dy));
}

inline QPointF pointFromLandmark(const QVector<QVector3D>& landmarks,
                                 MediaPipeJoint index,
                                 int frameWidth,
                                 int frameHeight) {
    const QVector3D& lm = landmarks[index];
    return QPointF(lm.x() * static_cast<float>(frameWidth - 1),
                   lm.y() * static_cast<float>(frameHeight - 1));
}

inline float clamp01(float value) {
    return std::max(0.0f, std::min(1.0f, value));
}

}  // namespace

class PinchClassifier::Impl {
public:
    struct Settings {
        bool enabled = true;
        float ready_threshold = 0.32f;
        float direct_pinch_threshold = 0.13f;
        float pinch_drop_threshold = 0.10f;
        bool enable_z_gate = true;
        float max_z_delta_ratio = 0.30f;
        int trend_window_ms = 320;
        float fast_drop_ratio = 0.14f;
        float relative_drop_ratio = 0.25f;
        float click_rise_ratio = 0.10f;
        float click_return_ratio = 0.50f;
        int click_window_ms = 650;
        int long_press_stable_ms = 220;
        float long_press_hold_slack_ratio = 0.28f;
        float long_press_entry_release_delta = 0.04f;
        int long_press_release_frames = 3;
        float long_press_release_threshold = 0.32f;
        int long_press_soft_release_frames = 5;
        float long_press_soft_release_threshold = 0.22f;
        float fast_release_threshold = 0.27f;
        bool log_debug = false;
        int log_every_n = 30;
    };

    // @brief Initializes the pinch classifier with runtime directory and settings.
    // Loads configuration from default and override config files, then validates
    // if the classifier is enabled.
    //
    // @param runtimeDir   The directory path containing runtime configuration.
    // @param errorMessage Output parameter for error description if initialization fails.
    // @return true if initialization succeeds and classifier is enabled, false otherwise.
    bool initialize(const QString& runtimeDir, QString* errorMessage) {
        runtime_dir_ = runtimeDir;
        loadSettings();
        active_provider_ = QStringLiteral("d_norm");

        // Check if classifier is enabled in configuration
        if (!settings_.enabled) {
            if (errorMessage) {
                *errorMessage = "pinch d_norm logic disabled by config";
            }
            ready_ = false;
            initialized_ = true;
            return false;
        }

        if (errorMessage) {
            errorMessage->clear();
        }
        ready_ = true;
        initialized_ = true;
        return true;
    }

    bool isReady() const { return ready_; }
    QString activeProvider() const { return active_provider_; }
    ~Impl() = default;

    // @brief Evaluates pinch gesture state based on hand tracking data.
    // Main entry point that orchestrates the evaluation pipeline: preconditions check,
    // distance calculation, Z-gate evaluation, state machine update, and result population.
    //
    // @param frameWidth    Width of the input frame.
    // @param frameHeight   Height of the input frame.
    // @param landmarks     3D hand landmark coordinates from the tracking model.
    // @param state         Pointer to the persistent state object for this gesture session.
    // @param timestampMs   Current timestamp in milliseconds.
    // @return Result object containing classification output and state information.
    PinchClassifier::Result evaluate(int frameWidth,
                                     int frameHeight,
                                     const QVector<QVector3D>& landmarks,
                                     PinchClassifier::State* state,
                                     int64_t timestampMs) const {
        PinchClassifier::Result result;

        // Step 1: Validate preconditions
        if (!CheckPreconditions(frameWidth, frameHeight, landmarks, state, &result)) {
            return result;
        }

        // Step 2: Save previous state for transition detection
        const bool prevPinching = state->pinching;
        const int64_t prevPressStartMs = state->press_start_ms;
        const bool prevLongPressFired = state->long_press_fired;

        // Step 3: Calculate distances and normalize
        CalculateDistances(landmarks, &result);

        // Step 4: Evaluate Z-axis depth constraints
        const bool zGatePassed = EvaluateZGate(&result);

        // Step 5: Update gesture state machine
        updateState(result.d_norm, zGatePassed, state, timestampMs);

        // Step 6: Package final result with event messages
        PopulateFinalResult(state, prevPinching, prevPressStartMs, prevLongPressFired, timestampMs, &result);
        if (!settings_.log_debug) {
            return result;
        }
        // Step 7: Log debug information if configured
        LogDebugInfoIfNeeded(state,
                             result,
                             prevPinching,
                             landmarks,
                             frameWidth,
                             frameHeight,
                             timestampMs,
                             zGatePassed);

        return result;
    }

private:
    // @brief Checks if basic preconditions are met for pinch classification.
    // Validates classifier readiness, frame dimensions, state pointer, and landmark count.
    //
    // @param frameWidth  Width of the input frame.
    // @param frameHeight Height of the input frame.
    // @param landmarks   Hand landmark coordinates.
    // @param state       Pointer to the state structure to update.
    // @param result      Pointer to the result structure to populate.
    // @return true if all preconditions are met, false otherwise.
    bool CheckPreconditions(int frameWidth,
                            int frameHeight,
                            const QVector<QVector3D>& landmarks,
                            PinchClassifier::State* state,
                            PinchClassifier::Result* result) const {
        result->ready = ready_;

        // Validate classifier readiness and frame dimensions
        if (!ready_ || frameWidth <= 0 || frameHeight <= 0 || !state) {
            return false;
        }

        // Increment frame counter
        state->frame_count += 1;

        // Check if landmark data is sufficient (need at least up to pinky MCP)
        if (landmarks.size() <= PINKY_MCP) {
            return false;
        }

        result->used = true;
        return true;
    }

    // @brief Computes the palm reference size, used to normalize finger distances.
    // Takes the maximum of index-pinky MCP distance and wrist-index MCP distance.
    // This reference size ensures distance measurements are scale-invariant.
    //
    // @param indexMcp  2D coordinate of the index finger MCP joint.
    // @param pinkyMcp  2D coordinate of the pinky finger MCP joint.
    // @param wrist     2D coordinate of the wrist joint.
    // @return The palm reference size (always >= kMinPalmRefSize).

    // @brief Populates the result structure with normalized distance and Z-axis metrics.
    // This method centralizes the assignment of classification results to ensure
    // consistent calculation and easy maintenance of result fields.
    //
    // @param thumbTip3D    3D coordinate of the thumb tip landmark.
    // @param indexTip3D    3D coordinate of the index finger tip landmark.
    // @param tipDistNorm   Euclidean distance between thumb and index tips in 3D.
    // @param palmRefNorm   Normalized palm reference size in 3D coordinates.
    // @param result        Pointer to the result structure to populate.
    void FillDistanceResults(const QVector3D& thumbTip3D,
                             const QVector3D& indexTip3D,
                             float tipDistNorm,
                             float palmRefNorm,
                             PinchClassifier::Result* result) const {
        // Calculate normalized thumb-index distance
        result->d_norm = tipDistNorm / palmRefNorm;

        // Calculate Z-axis (depth) difference between thumb and index
        result->z_delta = std::abs(thumbTip3D.z() - indexTip3D.z());
        result->z_delta_ratio = result->z_delta / palmRefNorm;

        // Set classification metadata
        result->layer = QStringLiteral("d_norm");
        result->ran_classifier = false;

        // Compute classifier probability: closer fingers = higher probability
        result->classifier_prob = clamp01(1.0f - result->d_norm /
                                         std::max(settings_.ready_threshold, kMinPalmRefSize));
    }

    // Calculates the normalized distance and Z-axis difference between thumb and index fingertip.
    // It identifies key landmarks, calculates the palm reference size for normalization, and
    // populates the result object with the normalized distance (d_norm) and Z-gate ratio.
    //
    // @param landmarks   The 3D landmark coordinates from the hand tracking model.
    // @param result      Pointer to the result structure to be populated.
    void CalculateDistances(const QVector<QVector3D>& landmarks,
                            PinchClassifier::Result* result) const {
        const QVector3D& thumbTip3D = landmarks[THUMB_TIP];
        const QVector3D& indexTip3D = landmarks[INDEX_FINGER_TIP];
        const QVector3D& wrist3D = landmarks[WRIST];
        const QVector3D& indexMcp3D = landmarks[INDEX_FINGER_MCP];
        const QVector3D& pinkyMcp3D = landmarks[PINKY_MCP];

        // Calculate normalized palm reference size in 3D space to avoid division by zero
        const float palmRefNorm = std::max(std::max(std::max((indexMcp3D - pinkyMcp3D).length(),
                                                   (wrist3D - indexMcp3D).length()),
                                                   (pinkyMcp3D - wrist3D).length()),
                                          kMinPalmRefSize);

        // Calculate Euclidean distance between thumb and index tips in 3D.
        const float tipDistNorm = (thumbTip3D - indexTip3D).length();

        // Populate result structure with computed metrics
        FillDistanceResults(thumbTip3D, indexTip3D, tipDistNorm, palmRefNorm, result);
    }

    // @brief Evaluates whether the finger depth (Z-axis) difference is within acceptable range.
    // The Z-gate prevents false positives when thumb and index finger are at significantly
    // different depths, which would indicate they are not actually pinching.
    //
    // @param result Pointer to the result structure to update with Z-gate evaluation.
    // @return true if Z-gate constraints are satisfied or Z-gate is disabled, false otherwise.
    bool EvaluateZGate(PinchClassifier::Result* result) const {
        const bool zGatePassed = !settings_.enable_z_gate ||
                                 (result->z_delta_ratio <= settings_.max_z_delta_ratio);

        // If Z-gate fails, effective probability is zeroed out
        result->effective_prob = zGatePassed ? result->classifier_prob : 0.0f;
        if (!zGatePassed) {
            result->layer = QStringLiteral("d_norm+z_gate");
        }
        return zGatePassed;
    }

    // @brief Packages state updates and generates event messages based on state transitions.
    // Maps internal state to the public result structure and determines what UI event
    // should be emitted (e.g., DOWN, UP, CLICK, LONG_PRESS).
    //
    // @param state             Pointer to the current gesture state.
    // @param prevPinching      Previous pinching state for transition detection.
    // @param prevPressStartMs  Timestamp of previous press start.
    // @param prevLongPressFired Whether long press was triggered in previous state.
    // @param timestampMs       Current timestamp in milliseconds.
    // @param result            Pointer to the result structure to populate.
    void PopulateFinalResult(PinchClassifier::State* state,
                             bool prevPinching,
                             int64_t prevPressStartMs,
                             bool prevLongPressFired,
                             int64_t timestampMs,
                             PinchClassifier::Result* result) const {
        // Update result with current state flags
        result->touched_now = state->pinching;
        result->pinching = state->pinching;
        result->dragging = state->long_press_fired;

        // Route all gesture edge events through a single field so downstream
        // consumers and logs observe the same transition stream.
        if (state->long_press_fired && !prevLongPressFired) {
            const int64_t downTs = state->press_start_ms >= 0 ? state->press_start_ms
                                                              : timestampMs;
            const int heldMs =
                    static_cast<int>(std::llround(double(timestampMs - downTs)));
            result->event_message =
                    QString("EVENT: LONG_PRESS_DOWN held_ms=%1").arg(heldMs);
        } else {
            result->event_message = updateEventState(prevPinching,
                                                     prevPressStartMs,
                                                     prevLongPressFired,
                                                     state,
                                                     timestampMs);
        }

        // Log event messages if any were generated
        if (!result->event_message.isEmpty()) {
            LOG(INFO) << result->event_message.toStdString();
        }
    }
    // Prints or logs diagnostic messages based on cadence settings.
    void LogDebugInfoIfNeeded(PinchClassifier::State* state,
                              const PinchClassifier::Result& result,
                              bool prevPinching,
                              const QVector<QVector3D>& landmarks,
                              int frameWidth,
                              int frameHeight,
                              int64_t timestampMs,
                              bool zGatePassed) const {

        LogPeriodicInfo(state, result);
        LogDetailedDebugInfo(state,
                             result,
                             prevPinching,
                             landmarks,
                             frameWidth,
                             frameHeight,
                             timestampMs,
                             zGatePassed);
    }

    // @brief Logs periodic summary information based on configured frame interval.
    // Outputs key metrics for monitoring pinch classifier performance at regular intervals.
    //
    // @param state  Pointer to the current gesture state.
    // @param result Reference to the current classification result.
    void LogPeriodicInfo(PinchClassifier::State* state, const PinchClassifier::Result& result) const {
        if ((state->frame_count % settings_.log_every_n) == 0) {
            LOG(INFO) << "PinchClassifierDebug"
                      << " state=" << (state->pinching ? "PINCH" : "OPEN")
                      << " layer=" << result.layer.toStdString()
                      << " score=" << result.effective_prob
                      << " ready=" << settings_.ready_threshold
                      << " drop=" << (settings_.ready_threshold * settings_.fast_drop_ratio)
                      << " rise=" << (settings_.ready_threshold * settings_.click_rise_ratio)
                      << " ret=" << (settings_.ready_threshold * settings_.click_return_ratio)
                      << " d_norm=" << result.d_norm
                      << " z_ratio=" << result.z_delta_ratio;
        }
    }

    // @brief Logs detailed debug information including landmark positions and computed metrics.
    // This function provides comprehensive diagnostic output for debugging pinch detection issues.
    // Logging occurs on state changes or at configured frame intervals.
    //
    // @param state       Pointer to the current gesture state.
    // @param result      Reference to the current classification result.
    // @param prevPinching Previous pinching state for change detection.
    // @param landmarks   Hand landmark coordinates.
    // @param frameWidth  Width of the input frame.
    // @param frameHeight Height of the input frame.
    void LogDetailedDebugInfo(PinchClassifier::State* state,
                              const PinchClassifier::Result& result,
                              bool prevPinching,
                              const QVector<QVector3D>& landmarks,
                              int frameWidth,
                              int frameHeight,
                              int64_t timestampMs,
                              bool zGatePassed) const {

        const bool stateChanged = (prevPinching != state->pinching);

        // Extract 2D coordinates of key landmarks for debugging
        const QPointF thumbTip = pointFromLandmark(landmarks, THUMB_TIP, frameWidth, frameHeight);
        const QPointF indexTip = pointFromLandmark(landmarks, INDEX_FINGER_TIP, frameWidth, frameHeight);
        const QPointF wrist = pointFromLandmark(landmarks, WRIST, frameWidth, frameHeight);
        const QPointF indexMcp = pointFromLandmark(landmarks, INDEX_FINGER_MCP, frameWidth, frameHeight);
        const QPointF pinkyMcp = pointFromLandmark(landmarks, PINKY_MCP, frameWidth, frameHeight);

        const QVector3D& thumbTip3D = landmarks[THUMB_TIP];
        const QVector3D& indexTip3D = landmarks[INDEX_FINGER_TIP];

        // Calculate palm reference size and tip distance for diagnostic output
        //这个参数现在不参与计算知识，只是用于调试
        const QVector3D& wrist3D = landmarks[WRIST];
        const QVector3D& indexMcp3D = landmarks[INDEX_FINGER_MCP];
        const QVector3D& pinkyMcp3D = landmarks[PINKY_MCP];
        const float palmRefNorm = std::max(std::max(std::max((indexMcp3D - pinkyMcp3D).length(),
                                                             (wrist3D - indexMcp3D).length()),
                                                    (pinkyMcp3D - wrist3D).length()),
                                           kMinPalmRefSize);
        const float tipDist = length2d(thumbTip, indexTip);
        const float tipDistNorm = (thumbTip3D - indexTip3D).length();

        dinfo("PinchClassifierDebugDetailed"
              " provider=%s"
              " ts_ms=%lld"
              " frame=%d"
              " layer=%s"
              " d_norm=%f"
              " z_delta=%f"
              " z_ratio=%f"
              " z_gate=%d"
              " classifier_prob=%f"
              " effective_prob=%f"
              " ready_th=%f"
              " direct_pinch_th=%f"
              " pinch_drop_th=%f"
              " max_z_ratio=%f"
              " fast_drop=%f"
              " relative_drop_ratio=%f"
              " click_rise=%f"
              " click_return=%f"
              " long_press_release_th=%f"
              " long_press_entry_release_delta=%f"
              " long_press_soft_release_frames=%d"
              " long_press_soft_release_th=%f"
              " fast_release_th=%f"
              " pinching=%d"
              " long_press=%d"
              " release_count=%d"
              " soft_release_count=%d"
              " press_start_ms=%lld"
              " last_d_norm=%f"
              " pinch_min_d_norm=%f"
              " thumbTip=(%f,%f,%f)"
              " indexTip=(%f,%f,%f)"
              " palmRefNorm=%f"
              " tipDist=%f"
              " tipDistNorm=%f"
              " stateChanged=%d"
              " prevPinching=%d",
              qPrintable(active_provider_),
              static_cast<long long>(timestampMs),
              state->frame_count,
              qPrintable(result.layer),
              result.d_norm,
              result.z_delta,
              result.z_delta_ratio,
              static_cast<int>(zGatePassed),
              result.classifier_prob,
              result.effective_prob,
              settings_.ready_threshold,
              settings_.direct_pinch_threshold,
              settings_.pinch_drop_threshold,
              settings_.max_z_delta_ratio,
              (settings_.ready_threshold * settings_.fast_drop_ratio),
              settings_.relative_drop_ratio,
              (settings_.ready_threshold * settings_.click_rise_ratio),
              (settings_.ready_threshold * settings_.click_return_ratio),
              settings_.long_press_release_threshold,
              settings_.long_press_entry_release_delta,
              settings_.long_press_soft_release_frames,
              settings_.long_press_soft_release_threshold,
              settings_.fast_release_threshold,
              static_cast<int>(state->pinching),
              static_cast<int>(state->long_press_fired),
              state->release_count,
              state->soft_release_count,
              static_cast<long long>(state->press_start_ms),
              state->last_d_norm,
              state->pinch_min_d_norm,
              thumbTip3D.x(),
              thumbTip3D.y(),
              thumbTip3D.z(),
              indexTip3D.x(),
              indexTip3D.y(),
              indexTip3D.z(),
              palmRefNorm,
              tipDist,
              tipDistNorm,
              static_cast<int>(stateChanged),
              static_cast<int>(prevPinching));
    }

private:
    // @brief Retrieves the AVD-specific configuration file path if available.
    // Queries the console agents for the current AVD content path and appends
    // the hand tracking configuration filename.
    //
    // @return The AVD-specific config path, or empty string if not available.
    QString getAvdOverrideConfigPath() const {
        auto* consoleAgents = getConsoleAgents();
        if (!consoleAgents || !consoleAgents->settings || !consoleAgents->settings->avdInfo()) {
            return {};
        }
        const char* avdPath = avdInfo_getContentPath(consoleAgents->settings->avdInfo());
        if (!avdPath || !*avdPath) {
            return {};
        }
        return QString::fromUtf8(avdPath) + "/handtracking.conf";
    }

    // @brief Loads classifier settings from configuration files.
    // Merges settings from default runtime config and AVD-specific override config,
    // with AVD override taking priority when present.
    void loadSettings() {
        const QString defaultConfigPath = QDir(runtime_dir_).filePath("hand_depth_runtime.conf");
        const QString overrideConfigPath = getAvdOverrideConfigPath();
        QSettings defaults(defaultConfigPath, QSettings::IniFormat);
        std::unique_ptr<QSettings> overrides;

        // Load AVD-specific override config if it exists
        if (!overrideConfigPath.isEmpty() && QFileInfo::exists(overrideConfigPath)) {
            overrides = std::make_unique<QSettings>(overrideConfigPath, QSettings::IniFormat);
        }

        // Helper lambda to merge settings with priority: override > default > fallback
        auto merged = [&](const QString& key, const QVariant& fallback) -> QVariant {
            if (overrides && overrides->contains(key)) {
                return overrides->value(key, fallback);
            }
            if (defaults.contains(key)) {
                return defaults.value(key, fallback);
            }
            return fallback;
        };

        // Apply merged settings to the settings structure
        settings_.enabled = merged("pinch_classifier/enabled", settings_.enabled).toBool();
        settings_.ready_threshold =
                merged("pinch_classifier/ready_threshold", settings_.ready_threshold).toFloat();
        settings_.direct_pinch_threshold =
                merged("pinch_classifier/direct_pinch_threshold", settings_.direct_pinch_threshold).toFloat();
        settings_.pinch_drop_threshold =
                merged("pinch_classifier/pinch_drop_threshold", settings_.pinch_drop_threshold).toFloat();
        settings_.enable_z_gate =
                merged("pinch_classifier/enable_z_gate", settings_.enable_z_gate).toBool();
        settings_.max_z_delta_ratio =
                merged("pinch_classifier/max_z_delta_ratio", settings_.max_z_delta_ratio).toFloat();
        settings_.trend_window_ms =
                std::max(1, merged("pinch_classifier/trend_window_ms", settings_.trend_window_ms).toInt());
        settings_.fast_drop_ratio =
                merged("pinch_classifier/fast_drop_ratio", settings_.fast_drop_ratio).toFloat();
        settings_.relative_drop_ratio =
                merged("pinch_classifier/relative_drop_ratio", settings_.relative_drop_ratio).toFloat();
        settings_.click_rise_ratio =
                merged("pinch_classifier/click_rise_ratio", settings_.click_rise_ratio).toFloat();
        settings_.click_return_ratio =
                merged("pinch_classifier/click_return_ratio", settings_.click_return_ratio).toFloat();
        settings_.click_window_ms =
                std::max(1, merged("pinch_classifier/click_window_ms", settings_.click_window_ms).toInt());
        settings_.long_press_stable_ms =
                std::max(1, merged("pinch_classifier/long_press_stable_ms", settings_.long_press_stable_ms).toInt());
        settings_.long_press_hold_slack_ratio =
                merged("pinch_classifier/long_press_hold_slack_ratio", settings_.long_press_hold_slack_ratio).toFloat();
        settings_.long_press_entry_release_delta =
                merged("pinch_classifier/long_press_entry_release_delta",
                       settings_.long_press_entry_release_delta).toFloat();
        settings_.long_press_release_frames =
                std::max(1, merged("pinch_classifier/long_press_release_frames",
                                   settings_.long_press_release_frames).toInt());
        settings_.long_press_release_threshold =
                merged("pinch_classifier/long_press_release_threshold",
                       settings_.long_press_release_threshold).toFloat();
        settings_.long_press_soft_release_frames =
                std::max(1, merged("pinch_classifier/long_press_soft_release_frames",
                                   settings_.long_press_soft_release_frames).toInt());
        settings_.long_press_soft_release_threshold =
                merged("pinch_classifier/long_press_soft_release_threshold",
                       settings_.long_press_soft_release_threshold).toFloat();
        settings_.fast_release_threshold =
                merged("pinch_classifier/fast_release_threshold",
                       settings_.fast_release_threshold).toFloat();
        settings_.log_debug = merged("pinch_classifier/log_debug", settings_.log_debug).toBool();
        settings_.log_every_n = std::max(1, merged("pinch_classifier/log_every_n", settings_.log_every_n).toInt());
    }

    // @brief Resets the gesture state to default idle values.
    // Used when a gesture completes or needs to be cancelled.
    //
    // @param state Pointer to the state structure to reset.
    void resetState(PinchClassifier::State* state) const {
        state->pinching = false;
        state->release_count = 0;
        state->soft_release_count = 0;
        state->last_d_norm = 1.0f;
        state->ready_peak_d_norm = 1.0f;
        state->pinch_min_d_norm = 1.0f;
        state->gesture_state = PinchClassifier::GestureState::Idle;
        state->press_start_ms = -1;
        state->ready_start_ms = -1;
        state->long_press_fired = false;
        state->suppress_next_release_click = false;
        state->d_norm_history_count = 0;
        state->d_norm_history[0] = 0;
        state->d_norm_history[1] = 0;
        state->d_norm_history[2] = 0;
    }

    // @brief Determines the appropriate event message based on state transitions.
    // Detects pinch start (DOWN) and pinch end (UP/CLICK/LONG_PRESS_UP).
    //
    // @param prevPinching      Whether the previous state was pinching.
    // @param prevPressStartMs  Timestamp when the previous press started.
    // @param prevLongPressFired Whether a long press was triggered.
    // @param state             Pointer to the current gesture state.
    // @param timestampMs       Current timestamp in milliseconds.
    // @return Event message string, or empty string if no event occurred.
    QString updateEventState(bool prevPinching,
                             int64_t prevPressStartMs,
                             bool prevLongPressFired,
                             PinchClassifier::State* state,
                             int64_t timestampMs) const {
        // Pinch start detected: transitioning from not pinching to pinching
        if (state->pinching && !prevPinching) {
            return QStringLiteral("EVENT: DOWN");
        }

        // Pinch end detected: transitioning from pinching to not pinching
        if (!state->pinching && prevPinching) {
            return GenerateReleaseEvent(prevPressStartMs, prevLongPressFired, state, timestampMs);
        }

        return {};
    }

    // @brief Generates the appropriate release event message based on gesture duration and type.
    // Determines whether the release should be classified as CLICK, LONG_PRESS_UP, or simple UP.
    //
    // @param prevPressStartMs  Timestamp when the press started.
    // @param prevLongPressFired Whether long press was triggered during this gesture.
    // @param state             Pointer to the current gesture state.
    // @param timestampMs       Current timestamp in milliseconds.
    // @return Event message string describing the release type.
    QString GenerateReleaseEvent(int64_t prevPressStartMs,
                                 bool prevLongPressFired,
                                 PinchClassifier::State* state,
                                 int64_t timestampMs) const {
        const int64_t downTs = prevPressStartMs >= 0 ? prevPressStartMs : timestampMs;
        const int durMs = static_cast<int>(std::llround(double(timestampMs - downTs)));
        const bool suppressClick = state->suppress_next_release_click;
        state->suppress_next_release_click = false;

        // Long press release takes highest priority
        if (prevLongPressFired) {
            return QString("EVENT: LONG_PRESS_UP dur_ms=%1").arg(durMs);
        }
        // Short press within click window and not suppressed becomes a CLICK
        if (!suppressClick && durMs <= settings_.click_window_ms) {
            return QString("EVENT: CLICK dur_ms=%1").arg(durMs);
        }
        // Suppressed click (e.g., due to Z-gate failure)
        if (suppressClick) {
            return QString("EVENT: UP dur_ms=%1 reason=z_gate").arg(durMs);
        }
        // Normal release
        return QString("EVENT: UP dur_ms=%1").arg(durMs);
    }

    // @brief Main state machine update function for gesture classification.
    // Routes to appropriate handlers based on Z-gate status and current pinching state.
    //
    // @param dNorm         Normalized thumb-index distance.
    // @param zGatePassed   Whether the Z-axis depth constraint is satisfied.
    // @param state         Pointer to the gesture state to update.
    // @param timestampMs   Current timestamp in milliseconds.
    void updateState(float dNorm,
                     bool zGatePassed,
                     PinchClassifier::State* state,
                     int64_t timestampMs) const {
        // Z-gate failed: fingers at different depths
        if (!zGatePassed) {
            HandleZGateFailure(dNorm, state);
            return;
        }

        // Not currently pinching: check for new pinch
        if (!state->pinching) {
            HandleIdleState(dNorm, timestampMs, state);
            return;
        }

        // Actively pinching: maintain or release
        HandleActivePinchState(dNorm, timestampMs, state);
    }

private:
    // @brief Handles Z-gate failure scenario where depth constraints are not met.
    // If pinch is already established, allows it to continue (Z-gate doesn't break existing pinch).
    // If trying to start new pinch, blocks it and suppresses subsequent release clicks.
    //
    // @param dNorm Normalized thumb-index distance.
    // @param state Pointer to the gesture state to update.
    void HandleZGateFailure(float dNorm, PinchClassifier::State* state) const {
        if (state->pinching) {
            // Pinch already established, Z-gate failure does not affect existing pinch
            state->last_d_norm = dNorm;
            return;
        }
        // New pinch blocked by Z-gate: reset ready state and suppress click
        state->ready_start_ms = -1;
        state->ready_peak_d_norm = 1.0f;
        state->pinch_min_d_norm = 1.0f;
        state->last_d_norm = dNorm;
        state->suppress_next_release_click = true;
    }

    // @brief Updates state when no pinch is currently active (idle state).
    // Updates distance history and checks if conditions are met to trigger a new pinch.
    //
    // @param dNorm       Normalized thumb-index distance.
    // @param timestampMs Current timestamp in milliseconds.
    // @param state       Pointer to the gesture state to update.
    void HandleIdleState(float dNorm, int64_t timestampMs, PinchClassifier::State* state) const {
        state->gesture_state = PinchClassifier::GestureState::Idle;
        UpdateDistanceHistory(dNorm, state);

        // Keep history across the ready boundary so a fast drop into the ready
        // range can start a pinch immediately.
        if (dNorm < settings_.ready_threshold) {
            CheckForNewPinch(dNorm, timestampMs, state);
        }
        state->last_d_norm = dNorm;
    }

    // @brief Maintains a short sliding window history of recent thumb-index distances.
    // Keeps track of the last 3 distance values for trend detection.
    //
    // @param dNorm Normalized thumb-index distance.
    // @param state Pointer to the gesture state to update.
    void UpdateDistanceHistory(float dNorm, PinchClassifier::State* state) const {
        if (state->d_norm_history_count < 3) {
            // Buffer not full yet, append to end
            state->d_norm_history[state->d_norm_history_count] = dNorm;
            state->d_norm_history_count++;
        } else {
            // Buffer full, shift left and add new value
            state->d_norm_history[0] = state->d_norm_history[1];
            state->d_norm_history[1] = state->d_norm_history[2];
            state->d_norm_history[2] = dNorm;
        }
    }

    // @brief Evaluates distance drops to detect intentional pinch gestures.
    // A pinch is detected if:
    // 1. Current distance falls below direct pinch threshold;
    // 2. Distance drops quickly from the previous frame into ready range; or
    // 3. Distance dropped significantly from recent history (trend detection).
    //
    // @param dNorm       Normalized thumb-index distance.
    // @param timestampMs Current timestamp in milliseconds.
    // @param state       Pointer to the gesture state to update.
    void CheckForNewPinch(float dNorm, int64_t timestampMs, PinchClassifier::State* state) const {
        bool shouldPinch = false;

        // Condition 1: Direct pinch - distance is very small
        if (dNorm < settings_.direct_pinch_threshold) {
            shouldPinch = true;
        } else if (state->d_norm_history_count >= 2) {
            // Condition 2: Fast drop into the ready range from the previous frame.取两帧前的dnorm和现在做比较
            const float prevDNorm =
                    state->d_norm_history[0];
            if (ShouldTriggerDropPinch(prevDNorm, dNorm)) {
                shouldPinch = true;
            }
        }

        // Pinch detected: update state
        if (shouldPinch) {
            state->pinching = true;
            state->press_start_ms = timestampMs;
            state->pinch_min_d_norm = dNorm;
            state->release_count = 0;
            state->soft_release_count = 0;
            state->gesture_state = PinchClassifier::GestureState::Pressed;
        }
    }

    // @brief Manages state transitions during an active pinch gesture.
    // Updates minimum distance tracking, checks for long press activation,
    // and routes to either dragging state or short press handling.
    //
    // @param dNorm       Normalized thumb-index distance.
    // @param timestampMs Current timestamp in milliseconds.
    // @param state       Pointer to the gesture state to update.
    void HandleActivePinchState(float dNorm, int64_t timestampMs, PinchClassifier::State* state) const {
        // Calculate how long the pinch has been held
        const int heldMs = state->press_start_ms >= 0
                ? static_cast<int>(std::llround(double(timestampMs - state->press_start_ms)))
                : 0;

        if (state->long_press_fired) {
            HandleDraggingState(dNorm, state);
            return;
        }

        // Track the minimum distance reached during this pinch
        state->pinch_min_d_norm = std::min(state->pinch_min_d_norm, dNorm);

        if (ShouldFastRelease(dNorm, state)) {
            resetState(state);
            return;
        }

        // Check if pinch should be promoted to long press or released as a click.
        CheckForLongPress(dNorm, heldMs, state);
        if (!state->pinching || state->long_press_fired) {
            return;
        }

        HandleShortPressState(dNorm, heldMs, state);
    }

    // @brief At the long-press decision time, either releases as a click if the
    // fingers have opened from the recorded pinch minimum, or enters long press.
    //
    // @param dNorm   Normalized thumb-index distance.
    // @param heldMs  Duration the pinch has been held in milliseconds.
    // @param state   Pointer to the gesture state to update.
    void CheckForLongPress(float dNorm, int heldMs, PinchClassifier::State* state) const {
        if (state->long_press_fired || heldMs < settings_.long_press_stable_ms) {
            return;
        }

        if ((dNorm - state->pinch_min_d_norm) > settings_.long_press_entry_release_delta) {
            resetState(state);
            return;
        }

        state->long_press_fired = true;
    }

    // @brief Releases pinch immediately when fingers open quickly past the fast release threshold.
    bool ShouldFastRelease(float dNorm, const PinchClassifier::State* state) const {
        const float fastReleaseRiseDelta = settings_.ready_threshold * settings_.click_rise_ratio;
        //张开的幅度足够大，并且速度足够快，才触发快速释放
        return dNorm > settings_.fast_release_threshold &&
               (dNorm - state->last_d_norm) >= fastReleaseRiseDelta;
    }

    bool ShouldTriggerDropPinch(float prevDNorm, float dNorm) const {
        const float drop = prevDNorm - dNorm;
        const float relativeDropThreshold = dNorm * settings_.relative_drop_ratio;
        return drop >= settings_.pinch_drop_threshold ||
               drop >= relativeDropThreshold;
    }

    // @brief Handles the dragging state after long press has been activated.
    // Monitors distance widening to detect drag release.
    //
    // @param dNorm Normalized thumb-index distance.
    // @param state Pointer to the gesture state to update.
    void HandleDraggingState(float dNorm, PinchClassifier::State* state) const {
        state->gesture_state = PinchClassifier::GestureState::Dragging;
        if (dNorm > settings_.long_press_soft_release_threshold) {
            state->soft_release_count += 1;
            if (state->soft_release_count >= settings_.long_press_soft_release_frames) {
                resetState(state);
                return;
            }
        } else {
            state->soft_release_count = 0;
        }

        // Check if fingers have moved apart enough to release drag
        if (dNorm > settings_.long_press_release_threshold) {
            state->release_count += 1;
            // Multiple consecutive release frames required to prevent accidental releases
            if (state->release_count >= settings_.long_press_release_frames) {
                resetState(state);
            }
        } else {
            // Distance still small, reset release counter
            state->release_count = 0;
        }
        state->last_d_norm = dNorm;
    }

    // @brief Handles short press state, detecting quick clicks and normal releases.
    // A click is detected if the press duration is short and distance rises quickly.
    // Otherwise, the gesture is classified as a normal release.
    //
    // @param dNorm   Normalized thumb-index distance.
    // @param heldMs  Duration the pinch has been held in milliseconds.
    // @param state   Pointer to the gesture state to update.
    void HandleShortPressState(float dNorm, int heldMs, PinchClassifier::State* state) const {
        const float clickRiseDelta = settings_.ready_threshold * settings_.click_rise_ratio;
        const float clickReturnThreshold = settings_.ready_threshold * settings_.click_return_ratio;
        const float riseFromMin = dNorm - state->pinch_min_d_norm;

        state->gesture_state = PinchClassifier::GestureState::Pressed;

        // Click detection: short press with sufficient distance rise and return
        if (heldMs <= settings_.click_window_ms &&
            riseFromMin >= clickRiseDelta &&
            dNorm >= clickReturnThreshold) {
            resetState(state);
        } else if (dNorm > settings_.ready_threshold) {
            // Distance exceeds threshold, reset state
            resetState(state);
        }
        state->last_d_norm = dNorm;
    }

    Settings settings_;
    QString runtime_dir_;
    QString active_provider_;
    bool initialized_ = false;
    bool ready_ = false;
};

PinchClassifier::PinchClassifier() : mImpl(std::make_unique<Impl>()) {}
PinchClassifier::~PinchClassifier() = default;

bool PinchClassifier::initialize(const QString& runtimeDir, QString* errorMessage) {
    return mImpl->initialize(runtimeDir, errorMessage);
}

bool PinchClassifier::isReady() const {
    return mImpl->isReady();
}

QString PinchClassifier::activeProvider() const {
    return mImpl->activeProvider();
}

PinchClassifier::Result PinchClassifier::evaluate(int frameWidth,
                                                  int frameHeight,
                                                  const QVector<QVector3D>& landmarks,
                                                  State* state,
                                                  int64_t timestampMs) const {
    return mImpl->evaluate(frameWidth, frameHeight, landmarks, state, timestampMs);
}
