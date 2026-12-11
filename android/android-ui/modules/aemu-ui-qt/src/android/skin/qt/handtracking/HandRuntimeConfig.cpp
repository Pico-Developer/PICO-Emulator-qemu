#include "android/skin/qt/handtracking/HandRuntimeConfig.h"
#include "HandAlgWire.h"
#include "android/avd/info.h"
#include "android/console.h"
#include "android/skin/qt/qt-settings.h"

#include <QSettings>
#include <QString>

#include <cmath>
#include <mutex>

namespace {

constexpr char kHandTrackingGroup[] = "HandTracking";
constexpr char kGuestEnabledKey[] = "guestEnabled";
constexpr char kSkeletonOverlayEnabledKey[] = "skeletonOverlayEnabled";
constexpr char kGazeOffsetScaleKey[] = "gazeOffsetScale";
constexpr char kDragSensitivityKey[] = "dragSensitivity";

// Store runtime handtracking options alongside other controller settings in
// the AVD content directory.
QString handTrackingSettingsPath() {
    auto* consoleAgents = getConsoleAgents();
    if (!consoleAgents || !consoleAgents->settings ||
        !consoleAgents->settings->avdInfo()) {
        return {};
    }
    const char* avdPath =
            avdInfo_getContentPath(consoleAgents->settings->avdInfo());
    if (!avdPath || !*avdPath) {
        return {};
    }
    return QString::fromUtf8(avdPath) +
           QString(Ui::Settings::PER_CONTROLLER_SETTINGS_NAME);
}

// Keep UI-configurable values within the ranges supported by runtime logic.
float clampGazeOffsetScale(float scale) {
    if (scale < 0.0f) {
        return 0.0f;
    }
    if (scale > 1.0f) {
        return 1.0f;
    }
    return scale;
}

float clampDragSensitivity(float sensitivity) {
    if (sensitivity < 0.2f) {
        return 0.2f;
    }
    if (sensitivity > 1.0f) {
        return 1.0f;
    }
    return sensitivity;
}

float roundToTwoDecimals(float value) {
    return std::round(value * 100.0f) / 100.0f;
}

float clampLandmarkEmaAlpha(float alpha) {
    if (alpha < 0.0f) {
        return 0.0f;
    }
    if (alpha > 1.0f) {
        return 1.0f;
    }
    return alpha;
}

float clampFilterCutoff(float cutoff) {
    if (cutoff < 0.1f) {
        return 0.1f;
    }
    if (cutoff > 20.0f) {
        return 20.0f;
    }
    return cutoff;
}

float clampFilterBeta(float beta) {
    if (beta < 0.0f) {
        return 0.0f;
    }
    if (beta > 100.0f) {
        return 100.0f;
    }
    return beta;
}

// Persist only baseline handtracking UI state. Filter tuning knobs are
// intentionally session-only and reset to defaults after restart.
void persistHandTrackingSettings(bool guestEnabled,
                                 bool skeletonOverlayEnabled,
                                 float gazeOffsetScale,
                                 float dragSensitivity) {
    const QString settingsPath = handTrackingSettingsPath();
    if (settingsPath.isEmpty()) {
        return;
    }

    QSettings settings(settingsPath, QSettings::IniFormat);
    settings.beginGroup(kHandTrackingGroup);
    settings.setValue(kGuestEnabledKey, guestEnabled);
    settings.setValue(kSkeletonOverlayEnabledKey, skeletonOverlayEnabled);
    settings.setValue(kGazeOffsetScaleKey,
                      QString::number(roundToTwoDecimals(gazeOffsetScale),
                                      'f', 2));
    settings.setValue(kDragSensitivityKey,
                      QString::number(roundToTwoDecimals(dragSensitivity),
                                      'f', 2));
    settings.endGroup();
    settings.sync();
}

// Load defaults from disk once per process, and serialize later writes to
// avoid racing QSettings updates from different UI entry points.
std::once_flag sPersistentSettingsOnce;
std::mutex sPersistentSettingsMutex;

}  // namespace

std::atomic<double> HandRuntimeConfig::s_hfovDeg{90.0};
std::atomic<int> HandRuntimeConfig::s_viewW{1920};
std::atomic<int> HandRuntimeConfig::s_viewH{1080};
std::atomic<double> HandRuntimeConfig::s_hmdPosX{0.0};
std::atomic<double> HandRuntimeConfig::s_hmdPosY{0.0};
std::atomic<double> HandRuntimeConfig::s_hmdPosZ{0.0};
std::atomic<double> HandRuntimeConfig::s_hmdRotW{1.0};
std::atomic<double> HandRuntimeConfig::s_hmdRotX{0.0};
std::atomic<double> HandRuntimeConfig::s_hmdRotY{0.0};
std::atomic<double> HandRuntimeConfig::s_hmdRotZ{0.0};
std::atomic<double> HandRuntimeConfig::s_pointerDepthLeft{0.5};
std::atomic<double> HandRuntimeConfig::s_pointerDepthRight{0.5};
std::atomic<double> HandRuntimeConfig::s_handCameraDistanceLeft{0.0};
std::atomic<double> HandRuntimeConfig::s_handCameraDistanceRight{0.0};
std::atomic<int> HandRuntimeConfig::s_srcW{0};
std::atomic<int> HandRuntimeConfig::s_srcH{0};
std::atomic<bool> HandRuntimeConfig::s_emulatorWindowFocused{true};
std::atomic<bool> HandRuntimeConfig::s_hostHandtrackingEnabled{false};
std::atomic<bool> HandRuntimeConfig::s_guestHandtrackingEnabled{false};
std::atomic<bool> HandRuntimeConfig::s_showPinchStatusOverlay{false};
std::atomic<bool> HandRuntimeConfig::s_handSkeletonOverlayEnabled{true};
std::atomic<float> HandRuntimeConfig::s_gazeOffsetScale{0.5f};
std::atomic<float> HandRuntimeConfig::s_dragSensitivity{1.0f};
std::atomic<bool> HandRuntimeConfig::s_landmarkEmaEnabled{true};
std::atomic<float> HandRuntimeConfig::s_landmarkEmaAlpha{0.80f};
std::atomic<bool> HandRuntimeConfig::s_worldLandmarkEmaEnabled{false};
std::atomic<bool> HandRuntimeConfig::s_leftHandPinchEnabled{true};
std::atomic<bool> HandRuntimeConfig::s_rightHandPinchEnabled{true};
std::atomic<bool> HandRuntimeConfig::s_noHandThrottleEnabled{true};
std::atomic<int> HandRuntimeConfig::s_normalFrameIntervalMs{33};
std::atomic<int> HandRuntimeConfig::s_noHandFrameIntervalMs{200};
std::atomic<int> HandRuntimeConfig::s_noHandEnterThrottleFrameCount{30};
std::atomic<int> HandRuntimeConfig::s_noHandResumeHandFrameCount{2};
std::atomic<int> HandRuntimeConfig::s_previewWindowMode{2};
std::atomic<double> HandRuntimeConfig::s_handDepthOffsetM{0.0};
std::atomic<double> HandRuntimeConfig::s_handDepthMotionScale{1.0};
std::atomic<bool> HandRuntimeConfig::s_landmarkFilterEnabled{true};
std::atomic<float> HandRuntimeConfig::s_landmarkFilterMinCutoff{3.0f};
std::atomic<float> HandRuntimeConfig::s_landmarkFilterBeta{20.0f};
std::atomic<float> HandRuntimeConfig::s_landmarkFilterDCutoff{2.0f};
std::atomic<bool> HandRuntimeConfig::s_depthFilterEnabled{true};
std::atomic<float> HandRuntimeConfig::s_depthFilterMinCutoff{8.0f};
std::atomic<float> HandRuntimeConfig::s_depthFilterBeta{0.02f};
std::atomic<float> HandRuntimeConfig::s_depthFilterDCutoff{1.0f};
std::atomic<bool> HandRuntimeConfig::s_motionGateEnabled{true};
std::atomic<float> HandRuntimeConfig::s_motionGateEnterThreshold{0.1f};
std::atomic<float> HandRuntimeConfig::s_motionGateExitThreshold{0.02f};
std::atomic<int> HandRuntimeConfig::s_motionGateHistoryFrames{4};
std::atomic<int> HandRuntimeConfig::s_motionGateCooldownMs{200};
std::atomic<bool> HandRuntimeConfig::s_motionGateLogDebug{false};
std::atomic<int> HandRuntimeConfig::s_motionGateLogEveryN{10};
std::atomic<bool> HandRuntimeConfig::s_zGateEnabled{true};
std::atomic<float> HandRuntimeConfig::s_zGateThreshold{0.1f};
std::atomic<bool> HandRuntimeConfig::s_zGateLogDebug{false};
std::atomic<int> HandRuntimeConfig::s_zGateLogEveryN{30};
std::atomic<bool> HandRuntimeConfig::s_logHtQuat{false};
std::atomic<bool> HandRuntimeConfig::s_logHandFrameWire{false};
std::atomic<bool> HandRuntimeConfig::s_pointerSensitivityEnabled{false};
std::atomic<float> HandRuntimeConfig::s_pointerSensitivityMultiplier{2.0f};
std::atomic<float> HandRuntimeConfig::s_pointerSensitivityDeadZone{0.002f};
std::atomic<float> HandRuntimeConfig::s_pointerSensitivityCurve{2.0f};

void HandRuntimeConfig::setPreviewWindowMode(int mode) {
    if (mode < 0 || mode > 2) {
        mode = 2;
    }
    s_previewWindowMode.store(mode);
}

void HandRuntimeConfig::loadPersistentSettings() {
    // Runtime config is process-global. Initialize it from disk once so later
    // reads can stay on the atomic fast path.
    std::call_once(sPersistentSettingsOnce, []() {
        std::lock_guard<std::mutex> lock(sPersistentSettingsMutex);
        const QString settingsPath = handTrackingSettingsPath();
        if (settingsPath.isEmpty()) {
            return;
        }

        // Use current in-memory values as fallbacks, then write them back if
        // the file does not contain the corresponding keys yet.
        const bool defaultGuestEnabled = s_guestHandtrackingEnabled.load();
        const bool defaultSkeletonOverlayEnabled =
                s_handSkeletonOverlayEnabled.load();
        const float defaultGazeOffsetScale =
                clampGazeOffsetScale(s_gazeOffsetScale.load());
        const float defaultDragSensitivity =
                clampDragSensitivity(s_dragSensitivity.load());

        QSettings settings(settingsPath, QSettings::IniFormat);
        settings.beginGroup(kHandTrackingGroup);
        const bool guestEnabled = settings.value(kGuestEnabledKey,
                                                 defaultGuestEnabled).toBool();
        const bool skeletonOverlayEnabled =
                settings.value(kSkeletonOverlayEnabledKey,
                               defaultSkeletonOverlayEnabled).toBool();
        const float gazeOffsetScale = roundToTwoDecimals(clampGazeOffsetScale(
                settings.value(kGazeOffsetScaleKey,
                               defaultGazeOffsetScale).toFloat()));
        const float dragSensitivity = roundToTwoDecimals(clampDragSensitivity(
                settings.value(kDragSensitivityKey,
                               defaultDragSensitivity).toFloat()));

        s_guestHandtrackingEnabled.store(guestEnabled);
        s_hostHandtrackingEnabled.store(guestEnabled);
        s_handSkeletonOverlayEnabled.store(skeletonOverlayEnabled);
        s_gazeOffsetScale.store(gazeOffsetScale);
        s_dragSensitivity.store(dragSensitivity);

        // Materialize only persistent baseline keys. Filter tuning knobs are
        // session-only and intentionally never written to settings.
        if (!settings.contains(kGuestEnabledKey)) {
            settings.setValue(kGuestEnabledKey, guestEnabled);
        }
        if (!settings.contains(kSkeletonOverlayEnabledKey)) {
            settings.setValue(kSkeletonOverlayEnabledKey, skeletonOverlayEnabled);
        }
        if (!settings.contains(kGazeOffsetScaleKey)) {
            settings.setValue(kGazeOffsetScaleKey,
                              QString::number(gazeOffsetScale, 'f', 2));
        }
        if (!settings.contains(kDragSensitivityKey)) {
            settings.setValue(kDragSensitivityKey,
                              QString::number(dragSensitivity, 'f', 2));
        }
        settings.endGroup();
        settings.sync();
    });
}

void HandRuntimeConfig::setHostHandtrackingEnabled(bool enabled) {
    // Host enablement now follows the same persisted switch as guest enablement.
    setGuestHandtrackingEnabled(enabled);
}

void HandRuntimeConfig::setGuestHandtrackingEnabled(bool enabled) {
    // Guest and host handtracking now share one persisted switch so the
    // experimental page and runtime startup observe the same state.
    s_guestHandtrackingEnabled.store(enabled);
    s_hostHandtrackingEnabled.store(enabled);
    std::lock_guard<std::mutex> lock(sPersistentSettingsMutex);
    persistHandTrackingSettings(
            s_guestHandtrackingEnabled.load(),
            s_handSkeletonOverlayEnabled.load(),
            clampGazeOffsetScale(s_gazeOffsetScale.load()),
            clampDragSensitivity(s_dragSensitivity.load()));
}

void HandRuntimeConfig::setHandSkeletonOverlayEnabled(bool enabled) {
    // Overlay-related options are persisted immediately so the page reflects
    // the last user choice after restart.
    s_handSkeletonOverlayEnabled.store(enabled);
    std::lock_guard<std::mutex> lock(sPersistentSettingsMutex);
    persistHandTrackingSettings(
            s_guestHandtrackingEnabled.load(),
            s_handSkeletonOverlayEnabled.load(),
            clampGazeOffsetScale(s_gazeOffsetScale.load()),
            clampDragSensitivity(s_dragSensitivity.load()));
}

void HandRuntimeConfig::setGazeOffsetScale(float scale) {
    // Clamp before both storing and writing to disk to keep memory and file
    // state identical.
    s_gazeOffsetScale.store(roundToTwoDecimals(clampGazeOffsetScale(scale)));
    std::lock_guard<std::mutex> lock(sPersistentSettingsMutex);
    persistHandTrackingSettings(
            s_guestHandtrackingEnabled.load(),
            s_handSkeletonOverlayEnabled.load(),
            clampGazeOffsetScale(s_gazeOffsetScale.load()),
            clampDragSensitivity(s_dragSensitivity.load()));
}

void HandRuntimeConfig::setDragSensitivity(float sensitivity) {
    // Persist the sanitized value instead of the raw UI input for the same
    // reason as gaze offset.
    s_dragSensitivity.store(
            roundToTwoDecimals(clampDragSensitivity(sensitivity)));
    std::lock_guard<std::mutex> lock(sPersistentSettingsMutex);
    persistHandTrackingSettings(
            s_guestHandtrackingEnabled.load(),
            s_handSkeletonOverlayEnabled.load(),
            clampGazeOffsetScale(s_gazeOffsetScale.load()),
            clampDragSensitivity(s_dragSensitivity.load()));
}

void HandRuntimeConfig::setLandmarkEmaEnabled(bool enabled) {
    s_landmarkEmaEnabled.store(enabled);
}

void HandRuntimeConfig::setLandmarkEmaAlpha(float alpha) {
    s_landmarkEmaAlpha.store(
            roundToTwoDecimals(clampLandmarkEmaAlpha(alpha)));
}

void HandRuntimeConfig::setWorldLandmarkEmaEnabled(bool enabled) {
    s_worldLandmarkEmaEnabled.store(enabled);
}

void HandRuntimeConfig::setLandmarkFilterEnabled(bool enabled) {
    s_landmarkFilterEnabled.store(enabled);
}

void HandRuntimeConfig::setLandmarkFilterMinCutoff(float value) {
    s_landmarkFilterMinCutoff.store(
            roundToTwoDecimals(clampFilterCutoff(value)));
}

void HandRuntimeConfig::setLandmarkFilterBeta(float value) {
    s_landmarkFilterBeta.store(roundToTwoDecimals(clampFilterBeta(value)));
}

void HandRuntimeConfig::setLandmarkFilterDCutoff(float value) {
    s_landmarkFilterDCutoff.store(
            roundToTwoDecimals(clampFilterCutoff(value)));
}

void HandRuntimeConfig::setDepthFilterEnabled(bool enabled) {
    s_depthFilterEnabled.store(enabled);
}

void HandRuntimeConfig::setDepthFilterMinCutoff(float value) {
    s_depthFilterMinCutoff.store(
            roundToTwoDecimals(clampFilterCutoff(value)));
}

void HandRuntimeConfig::setDepthFilterBeta(float value) {
    s_depthFilterBeta.store(roundToTwoDecimals(clampFilterBeta(value)));
}

void HandRuntimeConfig::setDepthFilterDCutoff(float value) {
    s_depthFilterDCutoff.store(
            roundToTwoDecimals(clampFilterCutoff(value)));
}
