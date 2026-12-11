#pragma once
#include <atomic>

class HandRuntimeConfig {
public:
    static void loadPersistentSettings();

    static void setHFovDeg(double deg) { s_hfovDeg.store(deg); }
    static double getHFovDeg() { return s_hfovDeg.load(); }

    static void setViewportSize(int w, int h) { s_viewW.store(w); s_viewH.store(h); }
    static int getViewportW() { return s_viewW.load(); }
    static int getViewportH() { return s_viewH.load(); }

    static void setHmdPos(double x, double y, double z) { s_hmdPosX.store(x); s_hmdPosY.store(y); s_hmdPosZ.store(z); }
    static void setHmdRot(double w, double x, double y, double z) { s_hmdRotW.store(w); s_hmdRotX.store(x); s_hmdRotY.store(y); s_hmdRotZ.store(z); }
    static double getHmdPosX() { return s_hmdPosX.load(); }
    static double getHmdPosY() { return s_hmdPosY.load(); }
    static double getHmdPosZ() { return s_hmdPosZ.load(); }
    static double getHmdRotW() { return s_hmdRotW.load(); }
    static double getHmdRotX() { return s_hmdRotX.load(); }
    static double getHmdRotY() { return s_hmdRotY.load(); }
    static double getHmdRotZ() { return s_hmdRotZ.load(); }

    static void setPointerDepthLeft(double v) { s_pointerDepthLeft.store(v); }
    static void setPointerDepthRight(double v) { s_pointerDepthRight.store(v); }
    static double getPointerDepthLeft() { return s_pointerDepthLeft.load(); }
    static double getPointerDepthRight() { return s_pointerDepthRight.load(); }
    static void setHandCameraDistanceLeft(double v) {
        s_handCameraDistanceLeft.store(v);
    }
    static void setHandCameraDistanceRight(double v) {
        s_handCameraDistanceRight.store(v);
    }
    static double getHandCameraDistanceLeft() {
        return s_handCameraDistanceLeft.load();
    }
    static double getHandCameraDistanceRight() {
        return s_handCameraDistanceRight.load();
    }

    static void setSourceSize(int w, int h) { s_srcW.store(w); s_srcH.store(h); }
    static int getSourceW() { return s_srcW.load(); }
    static int getSourceH() { return s_srcH.load(); }

    static void setEmulatorWindowFocused(bool focused) {
        s_emulatorWindowFocused.store(focused);
    }
    static bool isEmulatorWindowFocused() {
        return s_emulatorWindowFocused.load();
    }

    static void setHostHandtrackingEnabled(bool enabled);
    static bool isHostHandtrackingEnabled() {
        return s_hostHandtrackingEnabled.load();
    }

    static void setGuestHandtrackingEnabled(bool enabled);
    static bool isGuestHandtrackingEnabled() {
        return s_guestHandtrackingEnabled.load();
    }

    static void setShowPinchStatusOverlay(bool enabled) {
        s_showPinchStatusOverlay.store(enabled);
    }
    static bool isShowPinchStatusOverlayEnabled() {
        return s_showPinchStatusOverlay.load();
    }

    static void setHandSkeletonOverlayEnabled(bool enabled);
    static bool isHandSkeletonOverlayEnabled() {
        return s_handSkeletonOverlayEnabled.load();
    }

    static void setGazeOffsetScale(float scale);
    static float getGazeOffsetScale() {
        return s_gazeOffsetScale.load();
    }

    static void setDragSensitivity(float sensitivity);
    static float getDragSensitivity() {
        return s_dragSensitivity.load();
    }

    static void setLandmarkEmaEnabled(bool enabled);
    static bool isLandmarkEmaEnabled() {
        return s_landmarkEmaEnabled.load();
    }
    static void setLandmarkEmaAlpha(float alpha);
    static float getLandmarkEmaAlpha() {
        return s_landmarkEmaAlpha.load();
    }
    static void setWorldLandmarkEmaEnabled(bool enabled);
    static bool isWorldLandmarkEmaEnabled() {
        return s_worldLandmarkEmaEnabled.load();
    }

    static void setLeftHandPinchEnabled(bool enabled) {
        s_leftHandPinchEnabled.store(enabled);
    }
    static bool isLeftHandPinchEnabled() {
        return s_leftHandPinchEnabled.load();
    }

    static void setRightHandPinchEnabled(bool enabled) {
        s_rightHandPinchEnabled.store(enabled);
    }
    static bool isRightHandPinchEnabled() {
        return s_rightHandPinchEnabled.load();
    }

    static void setNoHandThrottleEnabled(bool enabled) {
        s_noHandThrottleEnabled.store(enabled);
    }
    static bool isNoHandThrottleEnabled() {
        return s_noHandThrottleEnabled.load();
    }

    static void setNormalFrameIntervalMs(int intervalMs) {
        s_normalFrameIntervalMs.store(intervalMs > 0 ? intervalMs : 1);
    }
    static int getNormalFrameIntervalMs() {
        return s_normalFrameIntervalMs.load();
    }

    static void setNoHandFrameIntervalMs(int intervalMs) {
        s_noHandFrameIntervalMs.store(intervalMs > 0 ? intervalMs : 1);
    }
    static int getNoHandFrameIntervalMs() {
        return s_noHandFrameIntervalMs.load();
    }

    static void setNoHandEnterThrottleFrameCount(int count) {
        s_noHandEnterThrottleFrameCount.store(count > 0 ? count : 1);
    }
    static int getNoHandEnterThrottleFrameCount() {
        return s_noHandEnterThrottleFrameCount.load();
    }

    static void setNoHandResumeHandFrameCount(int count) {
        s_noHandResumeHandFrameCount.store(count > 0 ? count : 1);
    }
    static int getNoHandResumeHandFrameCount() {
        return s_noHandResumeHandFrameCount.load();
    }

    // Preview window mode (session-only; do NOT persist here).
    // 0: show when detected, 1: always show, 2: never show
    static void setPreviewWindowMode(int mode);
    static int getPreviewWindowMode() { return s_previewWindowMode.load(); }

    // Session-only tuning knobs (do NOT persist).
    // - depth_offset_m: applied in simulator-depth domain after mapping.
    //   negative -> simulated hand closer (bigger), positive -> further (smaller)
    // - motion_scale: multiplies the depth mapping slope (bigger -> more sensitive)
    static void setHandDepthDepthOffsetM(double v) { s_handDepthOffsetM.store(v); }
    static double getHandDepthDepthOffsetM() { return s_handDepthOffsetM.load(); }
    static void setHandDepthMotionScale(double v) { s_handDepthMotionScale.store(v); }
    static double getHandDepthMotionScale() { return s_handDepthMotionScale.load(); }

    // OneEuroFilter toggle and parameters (hot-adjustable)
    static void setLandmarkFilterEnabled(bool enabled);
    static bool isLandmarkFilterEnabled() {
        return s_landmarkFilterEnabled.load();
    }
    static void setLandmarkFilterMinCutoff(float v);
    static float getLandmarkFilterMinCutoff() {
        return s_landmarkFilterMinCutoff.load();
    }
    static void setLandmarkFilterBeta(float v);
    static float getLandmarkFilterBeta() { return s_landmarkFilterBeta.load(); }
    static void setLandmarkFilterDCutoff(float v);
    static float getLandmarkFilterDCutoff() { return s_landmarkFilterDCutoff.load(); }

    // Depth filter debug tuning (session-only; do NOT persist).
    static void setDepthFilterEnabled(bool enabled);
    static bool isDepthFilterEnabled() {
        return s_depthFilterEnabled.load();
    }
    static void setDepthFilterMinCutoff(float v);
    static float getDepthFilterMinCutoff() {
        return s_depthFilterMinCutoff.load();
    }
    static void setDepthFilterBeta(float v);
    static float getDepthFilterBeta() {
        return s_depthFilterBeta.load();
    }
    static void setDepthFilterDCutoff(float v);
    static float getDepthFilterDCutoff() {
        return s_depthFilterDCutoff.load();
    }

    // MotionGate configuration
    static void setMotionGateEnabled(bool enabled) {
        s_motionGateEnabled.store(enabled);
    }
    static bool isMotionGateEnabled() {
        return s_motionGateEnabled.load();
    }
    static void setMotionGateEnterThreshold(float v) { s_motionGateEnterThreshold.store(v); }
    static float getMotionGateEnterThreshold() { return s_motionGateEnterThreshold.load(); }
    static void setMotionGateExitThreshold(float v) { s_motionGateExitThreshold.store(v); }
    static float getMotionGateExitThreshold() { return s_motionGateExitThreshold.load(); }
    static void setMotionGateHistoryFrames(int v) { s_motionGateHistoryFrames.store(v); }
    static int getMotionGateHistoryFrames() { return s_motionGateHistoryFrames.load(); }
    static void setMotionGateCooldownMs(int v) { s_motionGateCooldownMs.store(v); }
    static int getMotionGateCooldownMs() { return s_motionGateCooldownMs.load(); }
    static void setMotionGateLogDebug(bool enabled) { s_motionGateLogDebug.store(enabled); }
    static bool isMotionGateLogDebug() { return s_motionGateLogDebug.load(); }
    static void setMotionGateLogEveryN(int v) { s_motionGateLogEveryN.store(v); }
    static int getMotionGateLogEveryN() { return s_motionGateLogEveryN.load(); }

    // ZGate configuration
    static void setZGateEnabled(bool enabled) {
        s_zGateEnabled.store(enabled);
    }
    static bool isZGateEnabled() {
        return s_zGateEnabled.load();
    }
    static void setZGateThreshold(float v) { s_zGateThreshold.store(v); }
    static float getZGateThreshold() { return s_zGateThreshold.load(); }
    static void setZGateLogDebug(bool enabled) { s_zGateLogDebug.store(enabled); }
    static bool isZGateLogDebug() { return s_zGateLogDebug.load(); }
    static void setZGateLogEveryN(int v) { s_zGateLogEveryN.store(v); }
    static int getZGateLogEveryN() { return s_zGateLogEveryN.load(); }

    // Pointer sensitivity (touchpad mode)
    static void setPointerSensitivityEnabled(bool enabled) { s_pointerSensitivityEnabled.store(enabled); }
    static bool isPointerSensitivityEnabled() { return s_pointerSensitivityEnabled.load(); }
    static void setPointerSensitivityMultiplier(float v) { s_pointerSensitivityMultiplier.store(v); }
    static float getPointerSensitivityMultiplier() { return s_pointerSensitivityMultiplier.load(); }
    static void setPointerSensitivityDeadZone(float v) { s_pointerSensitivityDeadZone.store(v); }
    static float getPointerSensitivityDeadZone() { return s_pointerSensitivityDeadZone.load(); }
    static void setPointerSensitivityCurve(float v) { s_pointerSensitivityCurve.store(v); }
    static float getPointerSensitivityCurve() { return s_pointerSensitivityCurve.load(); }

    // Debug log toggle
    static void setLogHtQuat(bool enabled) { s_logHtQuat.store(enabled); }
    static bool isLogHtQuat() { return s_logHtQuat.load(); }
    static void setLogHandFrameWire(bool enabled) { s_logHandFrameWire.store(enabled); }
    static bool isLogHandFrameWire() { return s_logHandFrameWire.load(); }

private:
    static std::atomic<double> s_hfovDeg;
    static std::atomic<int> s_viewW;
    static std::atomic<int> s_viewH;
    static std::atomic<double> s_hmdPosX;
    static std::atomic<double> s_hmdPosY;
    static std::atomic<double> s_hmdPosZ;
    static std::atomic<double> s_hmdRotW;
    static std::atomic<double> s_hmdRotX;
    static std::atomic<double> s_hmdRotY;
    static std::atomic<double> s_hmdRotZ;
    static std::atomic<double> s_pointerDepthLeft;
    static std::atomic<double> s_pointerDepthRight;
    static std::atomic<double> s_handCameraDistanceLeft;
    static std::atomic<double> s_handCameraDistanceRight;
    static std::atomic<int> s_srcW;
    static std::atomic<int> s_srcH;
    static std::atomic<bool> s_emulatorWindowFocused;
    static std::atomic<bool> s_hostHandtrackingEnabled;
    static std::atomic<bool> s_guestHandtrackingEnabled;
    static std::atomic<bool> s_showPinchStatusOverlay;
    static std::atomic<bool> s_handSkeletonOverlayEnabled;
    static std::atomic<float> s_gazeOffsetScale;
    static std::atomic<float> s_dragSensitivity;
    static std::atomic<bool> s_landmarkEmaEnabled;
    static std::atomic<float> s_landmarkEmaAlpha;
    static std::atomic<bool> s_worldLandmarkEmaEnabled;
    static std::atomic<bool> s_leftHandPinchEnabled;
    static std::atomic<bool> s_rightHandPinchEnabled;
    static std::atomic<bool> s_noHandThrottleEnabled;
    static std::atomic<int> s_normalFrameIntervalMs;
    static std::atomic<int> s_noHandFrameIntervalMs;
    static std::atomic<int> s_noHandEnterThrottleFrameCount;
    static std::atomic<int> s_noHandResumeHandFrameCount;
    static std::atomic<int> s_previewWindowMode;
    static std::atomic<double> s_handDepthOffsetM;
    static std::atomic<double> s_handDepthMotionScale;
    static std::atomic<bool> s_landmarkFilterEnabled;
    static std::atomic<float> s_landmarkFilterMinCutoff;
    static std::atomic<float> s_landmarkFilterBeta;
    static std::atomic<float> s_landmarkFilterDCutoff;
    static std::atomic<bool> s_depthFilterEnabled;
    static std::atomic<float> s_depthFilterMinCutoff;
    static std::atomic<float> s_depthFilterBeta;
    static std::atomic<float> s_depthFilterDCutoff;
    static std::atomic<bool> s_motionGateEnabled;
    static std::atomic<float> s_motionGateEnterThreshold;
    static std::atomic<float> s_motionGateExitThreshold;
    static std::atomic<int> s_motionGateHistoryFrames;
    static std::atomic<int> s_motionGateCooldownMs;
    static std::atomic<bool> s_motionGateLogDebug;
    static std::atomic<int> s_motionGateLogEveryN;
    static std::atomic<bool> s_zGateEnabled;
    static std::atomic<float> s_zGateThreshold;
    static std::atomic<bool> s_zGateLogDebug;
    static std::atomic<int> s_zGateLogEveryN;
    static std::atomic<bool> s_logHtQuat;
    static std::atomic<bool> s_logHandFrameWire;

    // Pointer sensitivity (touchpad mode)
    static std::atomic<bool> s_pointerSensitivityEnabled;
    static std::atomic<float> s_pointerSensitivityMultiplier;
    static std::atomic<float> s_pointerSensitivityDeadZone;
    static std::atomic<float> s_pointerSensitivityCurve;
};
