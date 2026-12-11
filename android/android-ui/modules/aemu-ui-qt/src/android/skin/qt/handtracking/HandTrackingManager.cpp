#include "android/skin/qt/handtracking/HandTrackingManager.h"
#include "HandRuntimeConfig.h"
#include "aemu/base/StringFormat.h"
#include "android/skin/qt/handtracking/HandDebugGeometry.h"
#include "android/skin/qt/handtracking/HandDiagnosticsConfig.h"
#include "android/skin/qt/handtracking/HandDiagnosticsLogger.h"
#include "android/skin/qt/handtracking/image-converter/RawFrameConverter.h"
#include "android/skin/qt/host-idle-inhibitor.h"
#include "android/skin/qt/handtracking/utils/HandPreviewWindow.h"
#include "android/recording/VideoFrameReader.h"
#include "android/base/system/System.h"
#include "base/logging.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <chrono>
#include <cstdlib>
#include <cmath>
#include <functional>
#include <limits>
#include <mutex>
#include <new>
#include <utility>
#include <vector>

#include <QDir>
#include <QFileInfo>
#include <QDateTime>
#include <QQuaternion>
#include <QVector3D>

// @brief Minimum palm reference size to avoid division by zero in normalized distance calculations.
constexpr float kMinPalmRefSize = 1e-6f;

// @brief Maximum duration to keep one missing hand's pinch output alive.
constexpr qint64 kMissingHandPinchHoldTimeoutMs = 2000;

// @brief Grace period before a hand leaving the MediaPipe accept area is removed.
constexpr qint64 kDeadZoneSendTimeoutMs = 700;

// MediaPipe C API headers (using extern "C" to avoid name mangling issues)
extern "C" {
#include "mediapipe/tasks/c/vision/hand_landmarker/hand_landmarker.h"
#include "mediapipe/tasks/c/vision/hand_landmarker/hand_landmarker_result.h"
#include "mediapipe/tasks/c/vision/core/image.h"
}

#define DEBUG 0

HandTrackingManager* HandTrackingManager::sInstance = nullptr;
static constexpr bool kDebugBypassMediapipe = false;
static constexpr int kHandtrackingWarmupFrameCount = 3;
static constexpr qint64 kHandtrackingFirstFrameWaitTimeoutMs = 10000;
static constexpr int kDefaultHandtrackingCameraWidth = 1280;
static constexpr int kDefaultHandtrackingCameraHeight = 720;
static constexpr int kCameraReopenRetryMs = 1000;
static constexpr int kCameraFocusLossCloseDelayMs = 3000;
static std::atomic<int64_t> sDetectSubmitSeq{0};
static std::atomic<int64_t> sCaptureReadSeq{0};
static std::atomic<int64_t> sCallbackNoHandCount{0};
static std::atomic<int64_t> sWireEmitCount{0};
static std::atomic<int> sConsecutiveNoHandFrames{0};
static std::atomic<int> sConsecutiveHandFrames{0};
static std::atomic<bool> sIsNoHandState{false};
static std::atomic<bool> sNoHandThrottleActive{false};
static std::atomic<bool> sHostUserActivityActiveForHand{false};
static std::atomic<int64_t> sLastValidHostHandFrameNs{0};
static std::mutex sHostUserActivityMutex;
static constexpr size_t kMediapipeLatencyMaxSamples = 128;
static constexpr qint64 kHostUserActivityStaleTimeoutMs =
        kHandtrackingFirstFrameWaitTimeoutMs;
static constexpr qint64 kMinMouseLikeClickPulseMs = 90;
static constexpr int kPreviewModeNeverShow = 2;
static constexpr int kShortDropFrameMax = 2;
static constexpr float kRecoverBlendCurrent = 0.7f;
static constexpr float kHandVerifyExpandRatio = 0.35f;
static constexpr float kWristCacheDistanceNorm = 0.10f;
static constexpr int kAppearStreakRequired = 3;
static constexpr qint64 kTemporalStateStaleFrames = 5;
// PicoHandSkeletonView hides the red dot for palms nearer than this.
static constexpr float kDrawableGazeMinDepthM = 0.1f;

using MediapipeClock = std::chrono::steady_clock;
static std::mutex sMediapipeLatencyMutex;
static std::vector<std::pair<int64_t, MediapipeClock::time_point>>
        sMediapipeLatencySamples;

static bool EnvEqualsIgnoreCase(const char* value, const char* expected);

static void MirrorRgbaFrame(std::vector<uint8_t>* rgba,
                            int width,
                            int height) {
    if (!rgba || width <= 1 || height <= 0 ||
        rgba->size() < static_cast<size_t>(width) * height * 4) {
        return;
    }
    for (int y = 0; y < height; ++y) {
        uint8_t* row = rgba->data() + static_cast<size_t>(y) * width * 4;
        for (int left = 0, right = width - 1; left < right;
             ++left, --right) {
            for (int channel = 0; channel < 4; ++channel) {
                std::swap(row[left * 4 + channel],
                          row[right * 4 + channel]);
            }
        }
    }
}

static int64_t handtrackingSteadyNowNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
            .count();
}

static bool IsMediapipeDelegateLatencyLogEnabled() {
    const char* value = std::getenv("AEMU_HANDTRACKING_DELEGATE_LATENCY_LOG");
    if (!value || !*value) return false;
    return EnvEqualsIgnoreCase(value, "1") ||
           EnvEqualsIgnoreCase(value, "true") ||
           EnvEqualsIgnoreCase(value, "yes") ||
           EnvEqualsIgnoreCase(value, "on");
}

static void recordMediapipeSubmitTime(int64_t timestampMs) {
    std::lock_guard<std::mutex> lock(sMediapipeLatencyMutex);
    if (sMediapipeLatencySamples.size() >= kMediapipeLatencyMaxSamples) {
        sMediapipeLatencySamples.erase(sMediapipeLatencySamples.begin());
    }
    sMediapipeLatencySamples.emplace_back(timestampMs, MediapipeClock::now());
}

static void removeMediapipeSubmitTime(int64_t timestampMs) {
    std::lock_guard<std::mutex> lock(sMediapipeLatencyMutex);
    const auto it = std::find_if(
            sMediapipeLatencySamples.begin(),
            sMediapipeLatencySamples.end(),
            [timestampMs](const auto& item) { return item.first == timestampMs; });
    if (it != sMediapipeLatencySamples.end()) {
        sMediapipeLatencySamples.erase(it);
    }
}

static int64_t takeMediapipeLatencyMs(int64_t timestampMs) {
    const auto now = MediapipeClock::now();
    std::lock_guard<std::mutex> lock(sMediapipeLatencyMutex);
    const auto it = std::find_if(
            sMediapipeLatencySamples.begin(),
            sMediapipeLatencySamples.end(),
            [timestampMs](const auto& item) { return item.first == timestampMs; });
    if (it == sMediapipeLatencySamples.end()) {
        return -1;
    }
    const int64_t latencyMs =
            std::chrono::duration_cast<std::chrono::milliseconds>(
                    now - it->second).count();
    sMediapipeLatencySamples.erase(it);
    return latencyMs;
}

static void clearMediapipeLatencySamples() {
    std::lock_guard<std::mutex> lock(sMediapipeLatencyMutex);
    sMediapipeLatencySamples.clear();
}

enum class HandLabel {
    Unknown,
    Left,
    Right,
};

static bool EnvEqualsIgnoreCase(const char* value, const char* expected) {
    if (!value || !expected) {
        return false;
    }
    while (*value && *expected) {
        char lhs = *value;
        char rhs = *expected;
        if (lhs >= 'a' && lhs <= 'z') {
            lhs = static_cast<char>(lhs - 'a' + 'A');
        }
        if (rhs >= 'a' && rhs <= 'z') {
            rhs = static_cast<char>(rhs - 'a' + 'A');
        }
        if (lhs != rhs) {
            return false;
        }
        ++value;
        ++expected;
    }
    return *value == '\0' && *expected == '\0';
}

static int ReadHandtrackingIntEnv(const char* name,
                                  int defaultValue,
                                  int minValue,
                                  int maxValue) {
    const char* value = std::getenv(name);
    if (!value || !*value) {
        return defaultValue;
    }
    char* end = nullptr;
    const long parsed = std::strtol(value, &end, 10);
    if (end == value || *end != '\0' || parsed < minValue || parsed > maxValue) {
        dinfo("handtracking: ignore invalid env %s=%s default=%d",
              name, value, defaultValue);
        return defaultValue;
    }
    return static_cast<int>(parsed);
}

static int GetRequestedHandtrackingCameraWidth() {
    return ReadHandtrackingIntEnv("AEMU_HANDTRACKING_CAMERA_WIDTH",
                                  kDefaultHandtrackingCameraWidth, 1, 8192);
}

static int GetRequestedHandtrackingCameraHeight() {
    return ReadHandtrackingIntEnv("AEMU_HANDTRACKING_CAMERA_HEIGHT",
                                  kDefaultHandtrackingCameraHeight, 1, 8192);
}

static int GetHandtrackingCameraWidth() {
    const int sourceWidth = HandRuntimeConfig::getSourceW();
    return sourceWidth > 0 ? sourceWidth : GetRequestedHandtrackingCameraWidth();
}

static int GetHandtrackingCameraHeight() {
    const int sourceHeight = HandRuntimeConfig::getSourceH();
    return sourceHeight > 0 ? sourceHeight : GetRequestedHandtrackingCameraHeight();
}

static void ResizeCaptureBuffersIfNeeded(int newWidth,
                                         int newHeight,
                                         int* width,
                                         int* height,
                                         ClientFrameBuffer* buf,
                                         std::vector<uint8_t>* frameBuffer,
                                         std::vector<uint8_t>* rgbaBuffer) {
    if (newWidth <= 0 || newHeight <= 0 ||
        (newWidth == *width && newHeight == *height)) {
        return;
    }
    *width = newWidth;
    *height = newHeight;
    buf->width = *width;
    buf->height = *height;
    frameBuffer->resize(static_cast<size_t>(*width) * *height * 4);
    buf->framebuffer = frameBuffer->data();
    rgbaBuffer->resize(static_cast<size_t>(*width) * *height * 4);
    dinfo("handtracking: resized capture buffers size=%dx%d framebuffer=%p bytes=%zu",
          *width, *height, buf->framebuffer, frameBuffer->size());
}

static const char* HandtrackingDelegateName(enum Delegate delegate) {
    return delegate == GPU ? "GPU" : "CPU";
}

static enum Delegate GetHandtrackingMediapipeDelegate() {
    const char* value = std::getenv("AEMU_HANDTRACKING_MEDIAPIPE_DELEGATE");
    if (!value || !*value) {
        return GPU;
    }
    if (EnvEqualsIgnoreCase(value, "GPU") || EnvEqualsIgnoreCase(value, "1")) {
        return GPU;
    }
    if (EnvEqualsIgnoreCase(value, "CPU") || EnvEqualsIgnoreCase(value, "0")) {
        return CPU;
    }
    dinfo("handtracking: ignore invalid env AEMU_HANDTRACKING_MEDIAPIPE_DELEGATE=%s default=GPU",
          value);
    return GPU;
}

static HandLabel parseHandLabel(const Categories& categories) {
    if (!categories.categories || categories.categories_count == 0) {
        return HandLabel::Unknown;
    }
    const char* name = categories.categories[0].category_name;
    if (!name) {
        return HandLabel::Unknown;
    }
    if ((name[0] == 'R' || name[0] == 'r') &&
        (name[1] == 'i' || name[1] == 'I')) {
        return HandLabel::Right;
    }
    if ((name[0] == 'L' || name[0] == 'l') &&
        (name[1] == 'e' || name[1] == 'E')) {
        return HandLabel::Left;
    }
    return HandLabel::Unknown;
}

static float parseHandednessScore(const Categories& categories) {
    if (!categories.categories || categories.categories_count == 0) {
        return 1.0f;
    }
    return categories.categories[0].score;
}

// Drop frames that report the same handedness more than once in one MediaPipe result.
static bool hasDuplicateHandednessInFrame(
        const HandTrackingManager::HandResultData& data) {
    bool seenLeft = false;
    bool seenRight = false;
    for (const std::string& handedness : data.handedness_list) {
        const bool isRight =
                QString::fromStdString(handedness).compare("Right",
                                                           Qt::CaseInsensitive) == 0;
        bool& seen = isRight ? seenRight : seenLeft;
        if (seen) {
            return true;
        }
        seen = true;
    }
    return false;
}

static bool hasValidHostHand(const HandFrameWire& frame) {
    return (frame.has_left && frame.left.Status != 0) ||
           (frame.has_right && frame.right.Status != 0);
}

static void pauseHostUserActivityTrackingLocked() {
    if (!sHostUserActivityActiveForHand.exchange(false)) {
        return;
    }
    sLastValidHostHandFrameNs.store(0);
    PICOSetHostUserActivityActive(false);
}

// On the first no-hand frame, stop active protection and start the timeout
// leases. exchange() ensures later no-hand frames do not renew those leases.
static void pauseHostUserActivityTracking() {
    std::lock_guard<std::mutex> lock(sHostUserActivityMutex);
    pauseHostUserActivityTrackingLocked();
}

// Hand tracking is stopping, so release both active assertions and leases.
static void releaseHostIdleInhibition() {
    std::lock_guard<std::mutex> lock(sHostUserActivityMutex);
    sHostUserActivityActiveForHand.store(false);
    sLastValidHostHandFrameNs.store(0);
    PICOReleaseHostIdleInhibition();
}

// Convert the current frame's hand result into the host idle-inhibition state.
// The atomic records the cross-frame state; it is not the current frame result.
static void updateHostIdleInhibitionForFrame(
        const HandFrameWire& frame,
        const std::atomic<int64_t>& minAcceptedTimestampMs) {
    std::lock_guard<std::mutex> lock(sHostUserActivityMutex);
    // A callback may have passed resultCallback's initial timestamp gate while
    // captureLoop is exiting. Recheck while holding the activity-state mutex:
    // if exit invalidates timestamps first, this callback cannot recreate an
    // active assertion; if this callback wins, exit pauses it afterward.
    if (frame.ts_ms < minAcceptedTimestampMs.load()) {
        return;
    }
    const bool hasValidHand = hasValidHostHand(frame);
    if (hasValidHand) {
        sLastValidHostHandFrameNs.store(handtrackingSteadyNowNs());
        const bool wasActive = sHostUserActivityActiveForHand.exchange(true);
        if (!wasActive) {
            dinfo("handtracking: host user activity start ts=%lld left=%d/%d right=%d/%d",
                  static_cast<long long>(frame.ts_ms), frame.has_left,
                  frame.left.Status, frame.has_right, frame.right.Status);
        }
        PICOSetHostUserActivityActive(true);
        return;
    }

    if (!sHostUserActivityActiveForHand.load()) {
        return;
    }
    // Only the active-to-inactive edge creates the host's timeout leases.
    // Repeating this for every no-hand frame would keep extending the lease.
    dinfo("handtracking: host user activity stop ts=%lld left=%d/%d right=%d/%d",
          static_cast<long long>(frame.ts_ms), frame.has_left,
          frame.left.Status, frame.has_right, frame.right.Status);
    pauseHostUserActivityTrackingLocked();
}

static void pauseHostUserActivityTrackingIfStale() {
    std::lock_guard<std::mutex> lock(sHostUserActivityMutex);
    if (!sHostUserActivityActiveForHand.load()) {
        return;
    }
    const int64_t lastValidFrameNs = sLastValidHostHandFrameNs.load();
    if (lastValidFrameNs <= 0) {
        return;
    }
    const int64_t staleForMs =
            (handtrackingSteadyNowNs() - lastValidFrameNs) / 1000000;
    if (staleForMs < kHostUserActivityStaleTimeoutMs) {
        return;
    }
    dinfo("handtracking: host user activity stale timeout elapsed=%lldms",
          static_cast<long long>(staleForMs));
    pauseHostUserActivityTrackingLocked();
}

// Reject invalid landmark coordinates before dead-zone checks.
static bool isFiniteLandmark(const QVector3D& point) {
    return std::isfinite(point.x()) && std::isfinite(point.y()) &&
           std::isfinite(point.z());
}

// Apply the upstream MediaPipe accept window used to filter unstable edge samples.
static bool isLandmarkInMediaPipeAcceptArea(const QVector3D& point) {
    return isFiniteLandmark(point) &&
           point.x() >= kMediaPipeAcceptXMin &&
           point.x() <= kMediaPipeAcceptXMax &&
           point.y() >= kMediaPipeAcceptYMin &&
           point.y() <= kMediaPipeAcceptYMax;
}

static bool hasLandmarkOutsideMediaPipeAcceptArea(
        const QVector<QVector3D>& landmarks) {
    if (landmarks.size() <= PINKY_MCP) {
        return false;
    }
    for (int index : kMediaPipeRequiredLandmarks) {
        const QVector3D& point = landmarks[index];
        if (isFiniteLandmark(point) &&
            (point.x() < kMediaPipeAcceptXMin ||
             point.x() > kMediaPipeAcceptXMax ||
             point.y() < kMediaPipeAcceptYMin ||
             point.y() > kMediaPipeAcceptYMax)) {
            return true;
        }
    }
    return false;
}

// Keep a hand only when the selected anchor landmarks all stay inside the accept area.
static bool shouldAcceptMediaPipeLandmarks(const QVector<QVector3D>& landmarks) {
    if (landmarks.size() <= PINKY_MCP) {
        return false;
    }
    for (int index : kMediaPipeRequiredLandmarks) {
        if (!isLandmarkInMediaPipeAcceptArea(landmarks[index])) {
            return false;
        }
    }
    return true;
}

static bool isFiniteVector(const QVector3D& value) {
    return std::isfinite(value.x()) && std::isfinite(value.y()) &&
           std::isfinite(value.z());
}

static bool NeedDrawGazePoint(const HandStateForAlg& handState) {
    if (handState.Status == 0) {
        return false;
    }

    static constexpr int kPalmJointIndex =
            static_cast<int>(XrHandJointEXT::XR_HAND_JOINT_PALM_EXT);
    static_assert(kPalmJointIndex < Hand_MaxBones,
                  "palm joint must fit in HandStateForAlg::BonePose");
    const HandJointsLocation& palm = handState.BonePose[kPalmJointIndex];
    if ((palm.locationFlags & 0xF) == 0) {
        return false;
    }

    const QVector3D palmPos(palm.pose.Position.x,
                            palm.pose.Position.y,
                            palm.pose.Position.z);
    const QVector3D cameraPos(
            static_cast<float>(HandRuntimeConfig::getHmdPosX()),
            static_cast<float>(HandRuntimeConfig::getHmdPosY()),
            static_cast<float>(HandRuntimeConfig::getHmdPosZ()));
    const QQuaternion hmdRot(
            static_cast<float>(HandRuntimeConfig::getHmdRotW()),
            static_cast<float>(HandRuntimeConfig::getHmdRotX()),
            static_cast<float>(HandRuntimeConfig::getHmdRotY()),
            static_cast<float>(HandRuntimeConfig::getHmdRotZ()));
    const QVector3D cameraRight =
            hmdRot.rotatedVector(QVector3D(1.0f, 0.0f, 0.0f));
    const QVector3D cameraUp =
            hmdRot.rotatedVector(QVector3D(0.0f, 1.0f, 0.0f));
    const QVector3D cameraForward =
            hmdRot.rotatedVector(QVector3D(0.0f, 0.0f, -1.0f));
    if (!isFiniteVector(palmPos) || !isFiniteVector(cameraPos) ||
        !isFiniteVector(cameraRight) || !isFiniteVector(cameraUp) ||
        !isFiniteVector(cameraForward)) {
        return false;
    }

    const QVector3D rel = palmPos - cameraPos;
    const float camX = QVector3D::dotProduct(rel, cameraRight);
    const float camY = QVector3D::dotProduct(rel, cameraUp);
    const float camZ = QVector3D::dotProduct(rel, cameraForward);
    return std::isfinite(camX) && std::isfinite(camY) &&
           std::isfinite(camZ) && camZ > kDrawableGazeMinDepthM;
}

// Linearly remap a normalized axis from the configured source range without clamping.
static float remapNormalizedAxis(float value, float inputMin, float inputMax) {
    if (!std::isfinite(value)) {
        return 0.0f;
    }
    return (value - inputMin) / (inputMax - inputMin);
}

// Remap accepted MediaPipe landmarks into the tuned host-side coordinate range.
static QVector<QVector3D> remapMediaPipeLandmarks(
        const QVector<QVector3D>& landmarks) {
    QVector<QVector3D> remapped;
    remapped.reserve(landmarks.size());
    for (const QVector3D& point : landmarks) {
        remapped.append(QVector3D(
                remapNormalizedAxis(point.x(), kMediaPipeRemapXMin,
                                    kMediaPipeRemapXMax),
                remapNormalizedAxis(point.y(), kMediaPipeRemapYMin,
                                    kMediaPipeRemapYMax),
                point.z()));
    }
    return remapped;
}

static float distance2D(const QPointF& a, const QPointF& b) {
    return std::hypot(static_cast<float>(a.x() - b.x()),
                      static_cast<float>(a.y() - b.y()));
}

// #region debug-point C-E:frame-format-samples
static void logPackedBufferSparseSample(const char* label,
                                        const uint8_t* data,
                                        int width,
                                        int height,
                                        int bytesPerLine) {
    if (!data || width <= 0 || height <= 0 || bytesPerLine < 4) {
        dinfo("%s unavailable data=%p width=%d height=%d bytesPerLine=%d",
              label, data, width, height, bytesPerLine);
        return;
    }

    const int tlX = 0;
    const int tlY = 0;
    const int centerX = width / 2;
    const int centerY = height / 2;
    const int brX = width - 1;
    const int brY = height - 1;

    const uint8_t* tl = data + tlY * bytesPerLine + tlX * 4;
    const uint8_t* center = data + centerY * bytesPerLine + centerX * 4;
    const uint8_t* br = data + brY * bytesPerLine + brX * 4;

    dinfo("%s tl=[%u,%u,%u,%u] center=[%u,%u,%u,%u] br=[%u,%u,%u,%u]",
          label,
          tl[0], tl[1], tl[2], tl[3],
          center[0], center[1], center[2], center[3],
          br[0], br[1], br[2], br[3]);
}

// @brief Blends current normalized landmarks with previous frame landmarks using weighted interpolation.
// Used for temporal smoothing and dropout recovery to reduce jitter in hand tracking data.
//
// @param current        Current frame normalized landmarks.
// @param previous       Previous frame normalized landmarks.
// @param currentWeight  Weight factor for current frame (clamped to [0, 1]).
// @return Blended landmarks vector, or current if inputs are invalid.
static QVector<QVector3D> blendNormLandmarks(const QVector<QVector3D>& current,
                                             const QVector<QVector3D>& previous,
                                             float currentWeight) {
    // Validate input: both frames must be non-empty and same size
    if (current.isEmpty() || previous.isEmpty() || current.size() != previous.size()) {
        return current;
    }

    // Clamp current weight to valid range and compute complementary previous weight
    const float clampedCurrentWeight = std::clamp(currentWeight, 0.0f, 1.0f);
    const float previousWeight = 1.0f - clampedCurrentWeight;
    QVector<QVector3D> blended;
    blended.reserve(current.size());

    // Weighted linear interpolation for each landmark point
    for (int index = 0; index < current.size(); ++index) {
        blended.push_back((current[index] * clampedCurrentWeight) +
                          (previous[index] * previousWeight));
    }
    return blended;
}

// @brief Blends current world landmarks with previous frame landmarks using weighted interpolation.
// Operates on 3D world coordinates (in meters) for dropout recovery and temporal smoothing.
//
// @param current        Current frame world landmarks (x, y, z arrays).
// @param previous       Previous frame world landmarks (x, y, z arrays).
// @param currentWeight  Weight factor for current frame (clamped to [0, 1]).
// @return Blended world landmarks vector, or current if inputs are invalid.
static std::vector<std::array<float, 3>> blendWorldLandmarks(
        const std::vector<std::array<float, 3>>& current,
        const std::vector<std::array<float, 3>>& previous,
        float currentWeight) {
    // Validate input: both frames must be non-empty and same size
    if (current.empty() || previous.empty() || current.size() != previous.size()) {
        return current;
    }

    // Clamp current weight to valid range and compute complementary previous weight
    const float clampedCurrentWeight = std::clamp(currentWeight, 0.0f, 1.0f);
    const float previousWeight = 1.0f - clampedCurrentWeight;
    std::vector<std::array<float, 3>> blended(current.size());

    // Weighted linear interpolation for each landmark's x, y, z coordinates
    for (size_t index = 0; index < current.size(); ++index) {
        blended[index] = {
                (current[index][0] * clampedCurrentWeight) +
                        (previous[index][0] * previousWeight),
                (current[index][1] * clampedCurrentWeight) +
                        (previous[index][1] * previousWeight),
                (current[index][2] * clampedCurrentWeight) +
                        (previous[index][2] * previousWeight),
        };
    }
    return blended;
}

static void logDebugHandFrame(const char* tag,
                              const HandStateForAlg& handState,
                              float pinchDNorm) {
    if (HandRuntimeConfig::isLogHandFrameWire()) {
        const auto& wristOrient =
                handState.BonePose[(int)XrHandJointEXT::XR_HAND_JOINT_WRIST_EXT]
                        .pose.Orientation;
        const auto& palmOrient =
                handState.BonePose[(int)XrHandJointEXT::XR_HAND_JOINT_PALM_EXT]
                        .pose.Orientation;
        LOG(WARNING) << android::base::StringFormat(
                "HandFrameWire: %s status=%d type=%d clickType=%d clickStr=%.3f pinchReady[0]=%d pinchVal[0]=%.3f aimVal=%.3f pinches=%d d_norm=%.3f ts=[%lld,%lld,%lld] wrist=[%.4f,%.4f,%.4f,%.4f] palm=[%.4f,%.4f,%.4f,%.4f]",
                tag, (int)handState.Status, (int)handState.HandType,
                (int)handState.ClickType, handState.ClickStrength,
                (int)handState.PinchActionReadyOpenxr[0],
                handState.PinchActionValueOpenxr[0],
                handState.AimActionValueOpenxr, (int)handState.Pinches,
                pinchDNorm, (long long)handState.RequestedTimeStamp,
                (long long)handState.SampleTimeStamp,
                (long long)handState.OutputTimeStamp, wristOrient.x,
                wristOrient.y, wristOrient.z, wristOrient.w, palmOrient.x,
                palmOrient.y, palmOrient.z, palmOrient.w);
    }
}

static void logFinalPinchDecision(const char* handTag,
                                  const PinchClassifier::Result& result,
                                  bool effectivePinching,
                                  bool effectiveDragging,
                                  float effectiveStrength,
                                  const HandStateForAlg& handState) {
    if (!HandRuntimeConfig::isLogHandFrameWire()) {
        return;
    }

    const bool behaviorDiffers =
            effectivePinching != result.pinching ||
            effectiveDragging != result.dragging ||
            std::abs(effectiveStrength - result.effective_prob) > 1e-4f;
    if (result.event_message.isEmpty() && !behaviorDiffers) {
        return;
    }

    LOG(WARNING) << android::base::StringFormat(
            "PinchFinal: %s event=%s clsPinch=%d clsDrag=%d clsScore=%.3f effPinch=%d effDrag=%d effStr=%.3f clickType=%d clickStr=%.3f",
            handTag,
            result.event_message.isEmpty()
                    ? "-"
                    : result.event_message.toStdString().c_str(),
            (int)result.pinching,
            (int)result.dragging,
            result.effective_prob,
            (int)effectivePinching,
            (int)effectiveDragging,
            effectiveStrength,
            (int)handState.ClickType,
            handState.ClickStrength);
}

HandTrackingManager::HandTrackingManager(QObject* parent) : QObject(parent) {
    qRegisterMetaType<HandSkeletonOverlayMessage>();
    qRegisterMetaType<QVector<QVector3D>>();
    if (sInstance != nullptr && sInstance != this) {
        dinfo("HandTrackingManager: WARNING - multiple instances created! sInstance overwritten.");
    }
    sInstance = this;
}

HandTrackingManager::~HandTrackingManager() {
    stop();
    releaseHostIdleInhibition();
    sInstance = nullptr;
}

bool HandTrackingManager::isRunning() const {
    return mRunning.load();
}

void HandTrackingManager::onEmulatorWindowFocusChanged() {
    const bool focused = HandRuntimeConfig::isEmulatorWindowFocused();
    CameraDevice* camera = mCamera.load();
    dinfo("handtracking: emulator focus changed focused=%d camera=%p",
          (int)focused, (void*)camera);
    if (focused) {
        ++mFocusRestoreSeq;
    }
    mFocusChanged.notify_all();
}

bool HandTrackingManager::selectDefaultCamera() {
    CameraInfo cis[10] = {};
    int num_cameras = camera_enumerate_devices(cis, 10);
    if (num_cameras <= 0) {
        dinfo("handtracking: no cameras found");
        return false;
    }

    for (int i = 0; i < num_cameras; ++i) {
        QString displayName = cis[i].display_name
                ? QString::fromUtf8(cis[i].display_name)
                : QString();
        dinfo("handtracking: camera[%d] display=%s device=%s channel=%d source=%d format=%u sizes=%d",
              i,
              qPrintable(displayName.isEmpty() ? QString("<empty>")
                                               : displayName),
              cis[i].device_name ? cis[i].device_name : "(null)",
              cis[i].inp_channel,
              (int)cis[i].camera_source,
              (unsigned)cis[i].pixel_format,
              cis[i].frame_sizes_num);
    }

    const int selectedCameraIndex = 0;
    mCameraDeviceName = cis[selectedCameraIndex].device_name
            ? cis[selectedCameraIndex].device_name
            : "";
    mCameraInputChannel = cis[selectedCameraIndex].inp_channel;
    mCameraPixelFormat = cis[selectedCameraIndex].pixel_format;
    mCameraDirection = "front";
    dinfo("handtracking: selected camera index=%d", selectedCameraIndex);

    for (int i = 0; i < num_cameras; ++i) {
        camera_info_done(&cis[i]);
    }

    if (mCameraDeviceName.empty()) {
        dinfo("handtracking: selected camera has empty device name");
        return false;
    }
    return true;
}

bool HandTrackingManager::openCameraDevice(int width,
                                           int height,
                                           bool reportErrors) {
    if (mCamera.load()) {
        return true;
    }
    if (mCameraDeviceName.empty() && !selectDefaultCamera()) {
        if (reportErrors) {
            emit error("handtracking: no camera");
        }
        return false;
    }

    std::lock_guard<std::mutex> cameraLock(mCameraMutex);
    if (mCamera.load()) {
        return true;
    }

    // Match the legacy OpenCV path more closely by always using the selected
    // camera. The name/channel are cached so focus restore does not reload
    // MediaPipe just to reacquire the camera.
    CameraDevice* camera = camera_device_open(mCameraDeviceName.c_str(),
                                              mCameraInputChannel);
    if (!camera) {
        dinfo("handtracking: failed to open camera %s",
              mCameraDeviceName.c_str());
        if (reportErrors) {
            emit error("handtracking: camera open failed");
        }
        return false;
    }
    dinfo("handtracking: opened camera name=%s channel=%d camera=%p source_format=%u direction=%s",
          mCameraDeviceName.c_str(), mCameraInputChannel, (void*)camera,
          (unsigned)mCameraPixelFormat, mCameraDirection.c_str());

    if (camera_device_start_capturing_with_flags(
                camera, mCameraPixelFormat, width, height,
                CAMERA_START_PREFER_WIDE_ASPECT_RATIO) != 0) {
        dinfo("handtracking: failed to start capturing");
        camera_device_close(camera);
        if (reportErrors) {
            emit error("handtracking: capture start failed");
        }
        return false;
    }
    int actualWidth = width;
    int actualHeight = height;
    if (camera_device_get_capturing_frame_size(camera, &actualWidth,
                                               &actualHeight) != 0) {
        actualWidth = width;
        actualHeight = height;
    }
    mCamera.store(camera);
    dinfo("handtracking: capture started camera=%p source_format=%u target_format=%u size=%dx%d direction=%s",
          (void*)camera, (unsigned)mCameraPixelFormat,
          (unsigned)V4L2_PIX_FMT_ARGB32, actualWidth, actualHeight,
          mCameraDirection.c_str());
    HandRuntimeConfig::setSourceSize(actualWidth, actualHeight);
    return true;
}

void HandTrackingManager::closeCameraDevice() {
    std::lock_guard<std::mutex> cameraLock(mCameraMutex);
    CameraDevice* camera = mCamera.exchange(nullptr);
    if (!camera) {
        return;
    }
    dinfo("handtracking: closing camera=%p", (void*)camera);
    camera_device_stop_capturing(camera);
    camera_device_close(camera);
    ResetRawFrameConverterState();
}

void HandTrackingManager::resetInputTemporalState() {
    ResetPinchRuntimeState(false);
    ResetPinchRuntimeState(true);
    mLeftMissingPinchHold = {};
    mRightMissingPinchHold = {};
    mLeftDeadZoneSendState = {};
    mRightDeadZoneSendState = {};
    mLeftHandFilter.reset();
    mRightHandFilter.reset();
    reset_depth_filter(mPrevDepthLeft);
    reset_depth_filter(mPrevDepthRight);
    mLeftMotionGate.reset();
    mRightMotionGate.reset();
    mLeftPinchState = {};
    mRightPinchState = {};
    mLastRawLeft = {};
    mLastRawRight = {};
    mTemporalLeft = {};
    mTemporalRight = {};
    mTemporalFrameIndex = 0;
    mLastFrameWire = {};
    mLastFrameBothHandsBlank = false;
    mLeftGazeDrawable = false;
    mRightGazeDrawable = false;
    sConsecutiveNoHandFrames.store(0);
    sConsecutiveHandFrames.store(0);
    sIsNoHandState.store(false);
    sNoHandThrottleActive.store(false);
    HandDiagnosticsLogger::resetRuntimeStats();
}

#ifdef _WIN32
static DLL_DIRECTORY_COOKIE sOrtDmlDirectoryCookie = nullptr;

static void winRegisterOrtDmlSearchDir(QString dirOrtDml) {
    HMODULE kernel32 = GetModuleHandleA("kernel32.dll");
    if (!kernel32) return;
    using AddDllDirectoryFn = DLL_DIRECTORY_COOKIE(WINAPI*)(PCWSTR);
    using SetDefaultDllDirectoriesFn = BOOL(WINAPI*)(DWORD);
    const auto addDllDirectory = reinterpret_cast<AddDllDirectoryFn>(
            GetProcAddress(kernel32, "AddDllDirectory"));
    const auto setDefaultDllDirectories =
            reinterpret_cast<SetDefaultDllDirectoriesFn>(
                    GetProcAddress(kernel32, "SetDefaultDllDirectories"));
    if (!addDllDirectory || !setDefaultDllDirectories) return;
    if (!setDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS |
                                  LOAD_LIBRARY_SEARCH_USER_DIRS)) {
        return;
    }
    const std::wstring wideDir = dirOrtDml.toStdWString();
    if (wideDir.empty()) return;
    sOrtDmlDirectoryCookie = addDllDirectory(wideDir.c_str());
}

static void winEnsureOrtDmlSearchDirOnce(const QString& runtimeDir) {
    static std::once_flag sOnce;
    const QString dirOrtDml =
            QDir(runtimeDir).filePath("lib64/onnx/directml");
    if (!QFileInfo(dirOrtDml).isDir()) return;
    std::call_once(sOnce, winRegisterOrtDmlSearchDir, dirOrtDml);
}
#endif

bool HandTrackingManager::loadLibrary(const QString& libPath) {
#ifdef _WIN32
    if (mNativeLibHandle) return true;
    const QString nativeLibPath =
            QDir::toNativeSeparators(QFileInfo(libPath).absoluteFilePath());
    HMODULE handle = LoadLibraryExW(
            reinterpret_cast<LPCWSTR>(nativeLibPath.utf16()), nullptr,
            LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR |
                    LOAD_LIBRARY_SEARCH_DEFAULT_DIRS |
                    LOAD_LIBRARY_SEARCH_USER_DIRS);
    DWORD loadError = handle ? ERROR_SUCCESS : GetLastError();
    if (!handle) {
        // Fallback for older Windows loader configurations. This still puts
        // the target DLL directory ahead of system directories for dependencies.
        handle = LoadLibraryExW(
                reinterpret_cast<LPCWSTR>(nativeLibPath.utf16()), nullptr,
                LOAD_WITH_ALTERED_SEARCH_PATH);
        if (!handle) {
            const DWORD fallbackError = GetLastError();
            dinfo("handtracking: failed to load %s: winerr=%lu fallback_winerr=%lu",
                  qPrintable(nativeLibPath),
                  static_cast<unsigned long>(loadError),
                  static_cast<unsigned long>(fallbackError));
            return false;
        }
    }
    mNativeLibHandle = handle;
#define HANDTRACKING_RESOLVE_SYMBOL(name) \
    GetProcAddress(static_cast<HMODULE>(mNativeLibHandle), name)
#else
    if (mLib.isLoaded()) return true;
    mLib.setFileName(libPath);
    if (!mLib.load()) {
        dinfo("handtracking: failed to load %s: %s", qPrintable(libPath), qPrintable(mLib.errorString()));
        return false;
    }
#define HANDTRACKING_RESOLVE_SYMBOL(name) mLib.resolve(name)
#endif

    f_MpHandLandmarkerCreate = (int (*)(HandLandmarkerOptions*, MpHandLandmarkerPtr*, char**))HANDTRACKING_RESOLVE_SYMBOL("MpHandLandmarkerCreate");
    f_MpHandLandmarkerDetectImage = (int (*)(MpHandLandmarkerPtr, MpImagePtr, const ImageProcessingOptions*, HandLandmarkerResult*, char**))HANDTRACKING_RESOLVE_SYMBOL("MpHandLandmarkerDetectImage");
    f_MpHandLandmarkerDetectAsync = (int (*)(MpHandLandmarkerPtr, MpImagePtr, const ImageProcessingOptions*, int64_t, char**))HANDTRACKING_RESOLVE_SYMBOL("MpHandLandmarkerDetectAsync");
    f_MpHandLandmarkerCloseResult = (void (*)(HandLandmarkerResult*))HANDTRACKING_RESOLVE_SYMBOL("MpHandLandmarkerCloseResult");
    f_MpHandLandmarkerClose = (int (*)(MpHandLandmarkerPtr, char**))HANDTRACKING_RESOLVE_SYMBOL("MpHandLandmarkerClose");
    f_MpImageCreateFromUint8Data = (int (*)(int, int, int, const uint8_t*, int, MpImagePtr*, char**))HANDTRACKING_RESOLVE_SYMBOL("MpImageCreateFromUint8Data");
    f_MpImageDataUint8 = (int (*)(MpImagePtr, const uint8_t**, char**))HANDTRACKING_RESOLVE_SYMBOL("MpImageDataUint8");
    f_MpImageGetWidth = (int (*)(MpImagePtr))HANDTRACKING_RESOLVE_SYMBOL("MpImageGetWidth");
    f_MpImageGetHeight = (int (*)(MpImagePtr))HANDTRACKING_RESOLVE_SYMBOL("MpImageGetHeight");
    f_MpImageFree = (void (*)(MpImagePtr))HANDTRACKING_RESOLVE_SYMBOL("MpImageFree");
#undef HANDTRACKING_RESOLVE_SYMBOL

    if (!f_MpHandLandmarkerCreate || !f_MpHandLandmarkerDetectImage ||
        !f_MpHandLandmarkerDetectAsync || !f_MpHandLandmarkerCloseResult ||
        !f_MpHandLandmarkerClose || !f_MpImageCreateFromUint8Data ||
        !f_MpImageFree) {
        dinfo("handtracking: failed to resolve MediaPipe C API functions");
        unloadLibrary();
        return false;
    }
    dinfo("handtracking: resolved symbols create=%p detect_image=%p detect_async=%p close_result=%p close=%p image_create=%p image_free=%p",
          (void*)f_MpHandLandmarkerCreate,
          (void*)f_MpHandLandmarkerDetectImage,
          (void*)f_MpHandLandmarkerDetectAsync,
          (void*)f_MpHandLandmarkerCloseResult,
          (void*)f_MpHandLandmarkerClose,
          (void*)f_MpImageCreateFromUint8Data,
          (void*)f_MpImageFree);
    return true;
}

void HandTrackingManager::unloadLibrary() {
#ifdef _WIN32
    if (mNativeLibHandle) {
        FreeLibrary(static_cast<HMODULE>(mNativeLibHandle));
        mNativeLibHandle = nullptr;
    }
#else
    if (mLib.isLoaded()) {
        mLib.unload();
    }
#endif
    f_MpHandLandmarkerCreate = nullptr;
    f_MpHandLandmarkerDetectImage = nullptr;
    f_MpHandLandmarkerDetectAsync = nullptr;
    f_MpHandLandmarkerCloseResult = nullptr;
    f_MpHandLandmarkerClose = nullptr;
    f_MpImageCreateFromUint8Data = nullptr;
    f_MpImageDataUint8 = nullptr;
    f_MpImageGetWidth = nullptr;
    f_MpImageGetHeight = nullptr;
    f_MpImageFree = nullptr;
}

bool HandTrackingManager::createMainLandmarker() {
    if (kDebugBypassMediapipe) {
        return true;
    }
    if (!f_MpHandLandmarkerCreate || mLandmarkerModelPathUtf8.isEmpty()) {
        derror("handtracking: cannot create main landmarker without API and model");
        return false;
    }

    HandLandmarkerOptions options = {0};
    options.base_options.model_asset_path =
            mLandmarkerModelPathUtf8.constData();
    const enum Delegate requestedDelegate =
            GetHandtrackingMediapipeDelegate();
    options.base_options.delegate = requestedDelegate;
    options.running_mode = LIVE_STREAM;
    options.num_hands = 2;
    options.min_hand_detection_confidence = 0.5f;
    options.min_hand_presence_confidence = 0.5f;
    options.min_tracking_confidence = 0.5f;
    options.result_callback =
            (HandLandmarkerOptions::result_callback_fn)&
                    HandTrackingManager::resultCallback;
    dinfo("handtracking: mediapipe delegate=%s",
          HandtrackingDelegateName(requestedDelegate));

    char* errorMessage = nullptr;
    int status = f_MpHandLandmarkerCreate(
            &options, &mLandmarker, &errorMessage);
    if ((status != kMpOk || !mLandmarker) && requestedDelegate == GPU) {
        dinfo("handtracking: mediapipe GPU init failed, fallback CPU: %s",
              errorMessage ? errorMessage : "unknown");
        if (errorMessage) {
            free(errorMessage);
            errorMessage = nullptr;
        }
        mLandmarker = nullptr;
        options.base_options.delegate = CPU;
        status = f_MpHandLandmarkerCreate(
                &options, &mLandmarker, &errorMessage);
        if (status == kMpOk && mLandmarker) {
            dinfo("handtracking: mediapipe delegate=CPU fallback active");
        }
    }
    if (status != kMpOk || !mLandmarker) {
        derror("handtracking: failed to create landmarker delegate=%s: %s",
               HandtrackingDelegateName(options.base_options.delegate),
               errorMessage ? errorMessage : "unknown");
        if (errorMessage) {
            free(errorMessage);
        }
        mLandmarker = nullptr;
        return false;
    }
    if (errorMessage) {
        free(errorMessage);
    }
    return true;
}

bool HandTrackingManager::recreateMainLandmarker() {
    if (kDebugBypassMediapipe) {
        return true;
    }

    mMinAcceptedTimestampMs.store(std::numeric_limits<int64_t>::max());
    clearMediapipeLatencySamples();
    if (mLandmarker) {
        char* errorMessage = nullptr;
        const int status =
                f_MpHandLandmarkerClose(mLandmarker, &errorMessage);
        if (status != kMpOk) {
            dwarning("handtracking: close main landmarker for input reset "
                     "failed status=%d error=%s",
                     status, errorMessage ? errorMessage : "unknown");
        }
        if (errorMessage) {
            free(errorMessage);
        }
        mLandmarker = nullptr;
    }
    return createMainLandmarker();
}

void HandTrackingManager::start() {
    if (isRunning()) return;
    dinfo("handtracking: start");
    mMinAcceptedTimestampMs.store(0);
    clearMediapipeLatencySamples();
    sConsecutiveNoHandFrames.store(0);
    sConsecutiveHandFrames.store(0);
    sIsNoHandState.store(false);
    sNoHandThrottleActive.store(false);
    releaseHostIdleInhibition();
    mLeftHandFilter.reset();
    mRightHandFilter.reset();
    mTemporalLeft = {};
    mTemporalRight = {};
    mTemporalFrameIndex = 0;

    const QString launcherDir = QString::fromStdString(
            android::base::System::get()->getLauncherDirectory());
    if (launcherDir.isEmpty() ||
        launcherDir == QStringLiteral("<unknown-launcher-dir>")) {
        dinfo("handtracking: launcher directory is unavailable");
        return;
    }
    const QString runtimeDir = launcherDir;
    dinfo("handtracking: launcherDir=%s", qPrintable(runtimeDir));

    const QString dirHandtracking = QDir(runtimeDir).filePath("handtracking");
    const QString dirLib64 = QDir(runtimeDir).filePath("lib64");
    const QString dirArchivesHandtracking =
            QDir(runtimeDir).filePath("archives/handtracking");
    const QString dirHandtrackingMediapipeMac =
            dirHandtracking + "/mediapipe/mac";
    const QString dirHandtrackingMediapipeWindows =
            dirHandtracking + "/mediapipe/windows";
    QList<QString> candidates{dirHandtracking, dirLib64};
    candidates.insert(1, dirArchivesHandtracking);
    QString chosenDir;
    QString modelPath;

    for (const auto& d : candidates) {
        const QString mp = d + "/hand_landmarker.task";
        dinfo("handtracking: probe model dir=%s file=%s exists=%d",
              qPrintable(d), qPrintable(mp), (int)QFileInfo(mp).exists());
        if (QFileInfo(mp).exists()) {
            chosenDir = d;
            modelPath = mp;
            break;
        }
    }

    if (chosenDir.isEmpty()) {
        dinfo("handtracking: hand_landmarker.task missing launcherDir=%s",
              qPrintable(runtimeDir));
        emit error("handtracking: assets missing");
        return;
    }
    dinfo("handtracking: chosen model dir=%s model=%s",
          qPrintable(chosenDir), qPrintable(modelPath));

    if (!mPinchClassifier) {
        mPinchClassifier = std::make_unique<PinchClassifier>();
    }
    QString pinchInitError;
    if (mPinchClassifier->initialize(chosenDir, &pinchInitError)) {
        dwarning("handtracking: pinch classifier ready provider=%s",
              qPrintable(mPinchClassifier->activeProvider()));
    } else {
        dwarning("handtracking: pinch classifier unavailable: %s",
              qPrintable(pinchInitError));
    }

    // Load dynamic library
#if defined(Q_OS_WIN)
    QString libName = "libhand_landmarker.dll";
#elif defined(Q_OS_MAC)
    QString libName = "libhand_landmarker.dylib";
#else
    QString libName = "libhand_landmarker.so";
#endif

    if (kDebugBypassMediapipe) {
        dinfo("handtracking: debug bypass mediapipe enabled; camera-only isolation mode");
    } else {
        QString libPath;
        QList<QString> libCandidates;
#if defined(Q_OS_MAC)
        libCandidates.push_back(dirHandtrackingMediapipeMac);
#endif
#if defined(Q_OS_WIN)
        libCandidates.push_back(dirHandtrackingMediapipeWindows);
#endif
        for (const auto& d : candidates) {
            libCandidates.push_back(d);
        }
        for (const auto& d : libCandidates) {
            QString lp = QDir(d).filePath(libName);
            dinfo("handtracking: probe lib path=%s exists=%d",
                  qPrintable(lp), (int)QFileInfo(lp).exists());
            if (QFileInfo(lp).exists()) {
                libPath = lp;
                break;
            }
        }

#ifdef _WIN32
        winEnsureOrtDmlSearchDirOnce(runtimeDir);
#endif

        if (libPath.isEmpty() || !loadLibrary(libPath)) {
            dinfo("handtracking: could not find or load %s launcherDir=%s",
                  qPrintable(libName), qPrintable(runtimeDir));
            emit error("handtracking: library missing");
            return;
        }
        dinfo("handtracking: chosen lib=%s", qPrintable(libPath));

        QByteArray modelPathUtf8 = modelPath.toUtf8();
        mLandmarkerModelPathUtf8 = modelPathUtf8;
        if (!createMainLandmarker()) {
            emit error("handtracking: init failed");
            return;
        }

        HandLandmarkerOptions verifierOptions = {0};
        verifierOptions.base_options.model_asset_path = modelPathUtf8.constData();
        verifierOptions.base_options.delegate = CPU;
        verifierOptions.running_mode = IMAGE;
        verifierOptions.num_hands = 1;
        verifierOptions.min_hand_detection_confidence = 0.5f;
        verifierOptions.min_hand_presence_confidence = 0.5f;
        verifierOptions.min_tracking_confidence = 0.5f;
        verifierOptions.result_callback = nullptr;

        char* error_msg = nullptr;
        int status = f_MpHandLandmarkerCreate(&verifierOptions,
                                              &mVerifierLandmarker,
                                              &error_msg);
        dinfo("handtracking: create verifier status=%d landmarker=%p model=%s",
              status, (void*)mVerifierLandmarker, qPrintable(modelPath));
        if (status != kMpOk || !mVerifierLandmarker) {
            dinfo("handtracking: failed to create verifier: %s",
                  error_msg ? error_msg : "unknown");
            if (error_msg) {
                free(error_msg);
            }
            if (mLandmarker) {
                char* close_error = nullptr;
                f_MpHandLandmarkerClose(mLandmarker, &close_error);
                if (close_error) {
                    free(close_error);
                }
                mLandmarker = nullptr;
            }
            emit error("handtracking: verifier init failed");
            return;
        }
        if (error_msg) {
            free(error_msg);
        }
    }

    const bool videoInputEnabled =
            HandDiagnosticsConfig::isVideoInputEnabled();
    const bool focusedAtStart =
            HandRuntimeConfig::isEmulatorWindowFocused();
    if (!videoInputEnabled && !selectDefaultCamera()) {
        emit error("handtracking: no camera");
        return;
    }
    if (!videoInputEnabled && focusedAtStart) {
        if (!openCameraDevice(GetRequestedHandtrackingCameraWidth(),
                              GetRequestedHandtrackingCameraHeight(),
                              true)) {
            return;
        }
    } else if (!videoInputEnabled) {
        dinfo("handtracking: camera open deferred until emulator window focus returns");
    }
    mRunning.store(true);
    dinfo("handtracking: creating capture thread running=%d", (int)mRunning.load());
    mCaptureThread = std::thread(&HandTrackingManager::captureLoop, this);
    dinfo("handtracking: capture threadcreated joinable=%d", (int)mCaptureThread.joinable());

    emit started();
}

void HandTrackingManager::stop() {
    CameraDevice* camera = mCamera.load();
    dinfo("handtracking: stop begin running=%d landmarker=%p camera=%p",
          (int)mRunning.load(), (void*)mLandmarker, (void*)camera);
    mMinAcceptedTimestampMs.store(std::numeric_limits<int64_t>::max());
    clearMediapipeLatencySamples();
    if (mRunning.load()) {
        mRunning.store(false);
        mFocusChanged.notify_all();
        // Break the blocking capture loop before joining the thread
#if !defined(Q_OS_WIN)
        {
            std::lock_guard<std::mutex> cameraLock(mCameraMutex);
            camera = mCamera.load();
            if (camera) {
                dinfo("handtracking: stopping camera=%p to break capture loop",
                      (void*)camera);
                camera_device_stop_capturing(camera);
            }
        }
#endif

        if (mCaptureThread.joinable()) {
            dinfo("handtracking: waiting capture thread join");
            mCaptureThread.join();
            dinfo("handtracking: capture thread joined");
        }

    }

    closeCameraDevice();

    if (mLandmarker) {
        char* error_msg = nullptr;
        dinfo("handtracking: closing landmarker=%p", (void*)mLandmarker);
        f_MpHandLandmarkerClose(mLandmarker, &error_msg);
        dinfo("handtracking: close landmarker done error=%s", error_msg ? error_msg : "null");
        if (error_msg) free(error_msg);
        mLandmarker = nullptr;
    }

    if (mVerifierLandmarker) {
        char* error_msg = nullptr;
        dinfo("handtracking: closing verifier=%p", (void*)mVerifierLandmarker);
        f_MpHandLandmarkerClose(mVerifierLandmarker, &error_msg);
        dinfo("handtracking: close verifier done error=%s", error_msg ? error_msg : "null");
        if (error_msg) free(error_msg);
        mVerifierLandmarker = nullptr;
    }

    dinfo("handtracking: unload library begin");
    unloadLibrary();
    mLandmarkerModelPathUtf8.clear();
    // Clear every per-hand pinch helper, not only the classifier state, so the
    // next start cannot inherit an active click pulse or drag baseline.
    ResetPinchRuntimeState(false);
    ResetPinchRuntimeState(true);
    mLeftMissingPinchHold = {};
    mRightMissingPinchHold = {};
    mLeftDeadZoneSendState = {};
    mRightDeadZoneSendState = {};
    mLeftHandFilter.reset();
    mRightHandFilter.reset();
    mLastRawLeft = {};
    mLastRawRight = {};
    mTemporalLeft = {};
    mTemporalRight = {};
    mTemporalFrameIndex = 0;
    mLastFrameWire = {};
    mLastFrameBothHandsBlank = false;
    mLeftGazeDrawable = false;
    mRightGazeDrawable = false;
    ResetRawFrameConverterState();
    // Closing the landmarker drains its asynchronous callbacks. Release again
    // so a callback that passed the timestamp gate before stop() cannot leave a
    // new assertion behind.
    releaseHostIdleInhibition();
    dinfo("handtracking: stop end");
    emit stopped();
}

bool HandTrackingManager::shouldResumeCaptureAfterFocusLoss() const {
    return !mRunning.load() ||
           HandRuntimeConfig::isEmulatorWindowFocused() ||
           HandDiagnosticsConfig::isVideoInputEnabled();
}

void HandTrackingManager::captureLoop() {
    CameraDevice* camera = mCamera.load();
    int width = GetHandtrackingCameraWidth();
    int height = GetHandtrackingCameraHeight();
    dinfo("handtracking: captureLoop enter camera=%p running=%d size=%dx%d",
          (void*)camera, (int)mRunning.load(), width, height);

    ClientFrameBuffer buf;
    buf.pixel_format = V4L2_PIX_FMT_ARGB32;
    buf.width = width;
    buf.height = height;
    std::vector<uint8_t> frameBuffer(width * height * 4);
    buf.framebuffer = frameBuffer.data();
    uint8_t* stagingBuffer = nullptr;
    size_t stagingBufferSize = 0;
    bool hasDeliveredFrame = false;
    int warmupFramesRemaining = kHandtrackingWarmupFrameCount;
    qint64 lastSubmittedTs = 0;
    qint64 firstFrameWaitStartMs = QDateTime::currentMSecsSinceEpoch();
    bool firstFrameTimeoutLogged = false;
    std::vector<uint8_t> rgbaBuffer(width * height * 4);
    bool lastFocusedState = HandRuntimeConfig::isEmulatorWindowFocused();
    dinfo("handtracking: captureLoop framebuffer=%p bytes=%d",
          buf.framebuffer, width * height * 4);

    ClientFrame frame;
    frame.framebuffers_count = 1;
    frame.framebuffers = &buf;
    frame.staging_framebuffer = &stagingBuffer;
    frame.staging_framebuffer_size = &stagingBufferSize;

    std::unique_ptr<android::recording::VideoFrameReader> videoReader;
    android::recording::DecodedVideoFrame videoFrame;
    bool hasPendingVideoFrame = false;
    bool videoCycleHasFrame = false;
    bool videoClockInitialized = false;
    bool videoWasPlaying = false;
    bool landmarkerHasInputHistory = false;
    uint64_t activeVideoGeneration = UINT64_MAX;
    qint64 videoTimestampBaseMs = 0;
    std::chrono::steady_clock::time_point videoClockBase;

    while (mRunning.load()) {
        pauseHostUserActivityTrackingIfStale();
        const bool focused = HandRuntimeConfig::isEmulatorWindowFocused();
        camera = mCamera.load();
        if (focused != lastFocusedState) {
            dinfo("handtracking: captureLoop focus changed focused=%d camera=%p",
                  (int)focused, (void*)camera);
            lastFocusedState = focused;
        }
        if (!focused && !HandDiagnosticsConfig::isVideoInputEnabled()) {
            pauseHostUserActivityTracking();
            if (camera) {
                // Keep the camera alive for short focus gaps so quick app
                // switches do not pay the camera backend restart cost.
                const int64_t focusRestoreSeq = mFocusRestoreSeq.load();
                dinfo("handtracking: focus lost; delay camera close delay_ms=%d camera=%p",
                      kCameraFocusLossCloseDelayMs, (void*)camera);
                std::unique_lock<std::mutex> lock(mFocusMutex);
                mFocusChanged.wait_for(
                        lock,
                        std::chrono::milliseconds(kCameraFocusLossCloseDelayMs),
                        [this, focusRestoreSeq]() {
                            return !mRunning.load() ||
                                   HandRuntimeConfig::isEmulatorWindowFocused() ||
                                   mFocusRestoreSeq.load() != focusRestoreSeq;
                        });
                if (!mRunning.load()) {
                    continue;
                }
                // If focus was restored at least once during the delay, discard
                // this focus-loss window and let the next loop start a fresh timer.
                const bool restoredDuringDelay =
                        mFocusRestoreSeq.load() != focusRestoreSeq;
                if (HandRuntimeConfig::isEmulatorWindowFocused() ||
                    restoredDuringDelay) {
                    dinfo("handtracking: focus restored before camera close; "
                          "keep camera=%p restored_seq=%d",
                          (void*)camera, (int)restoredDuringDelay);
                    continue;
                }
            }
            closeCameraDevice();

            hasDeliveredFrame = false;
            warmupFramesRemaining = kHandtrackingWarmupFrameCount;
            lastSubmittedTs = 0;
            firstFrameWaitStartMs = QDateTime::currentMSecsSinceEpoch();
            firstFrameTimeoutLogged = false;
            videoClockInitialized = false;
            videoWasPlaying = false;
            // Once the camera is closed, park the capture thread until focus
            // returns. MediaPipe instances stay loaded for a warm resume.
            std::unique_lock<std::mutex> lock(mFocusMutex);
            mFocusChanged.wait_for(
                    lock, std::chrono::milliseconds(kCameraReopenRetryMs),
                    std::bind(
                            &HandTrackingManager::
                                    shouldResumeCaptureAfterFocusLoss,
                            this));
            continue;
        }

        const bool videoInputEnabled =
                HandDiagnosticsConfig::isVideoInputEnabled();
        if (videoInputEnabled) {
            if (camera) {
                closeCameraDevice();
                camera = nullptr;
            }

            const uint64_t generation =
                    HandDiagnosticsConfig::getVideoInputGeneration();
            if (generation != activeVideoGeneration) {
                activeVideoGeneration = generation;
                videoReader.reset();
                hasPendingVideoFrame = false;
                videoCycleHasFrame = false;
                videoClockInitialized = false;
                videoWasPlaying = false;
                mMinAcceptedTimestampMs.store(
                        std::numeric_limits<int64_t>::max());
                const bool landmarkerReset =
                        (mLandmarker && !landmarkerHasInputHistory) ||
                        recreateMainLandmarker();
                landmarkerHasInputHistory = false;
                resetInputTemporalState();
                warmupFramesRemaining = 0;
                if (!landmarkerReset) {
                    HandDiagnosticsConfig::setVideoInputPlaying(false);
                    emit error(
                            "handtracking: MediaPipe input reset failed");
                    std::this_thread::sleep_for(
                            std::chrono::milliseconds(10));
                    continue;
                }

                const std::string path =
                        HandDiagnosticsConfig::getVideoInputPath();
                if (path.empty()) {
                    dinfo("handtracking: video input enabled without a file");
                    HandDiagnosticsConfig::setVideoInputPlaying(false);
                } else {
                    std::string errorMessage;
                    videoReader =
                            android::recording::VideoFrameReader::create(
                                    path, &errorMessage);
                    if (!videoReader) {
                        derror("handtracking: video input open failed path=%s error=%s",
                               path.c_str(), errorMessage.c_str());
                        HandDiagnosticsConfig::setVideoInputPlaying(false);
                        emit error(QStringLiteral(
                                "handtracking: video input open failed: %1")
                                           .arg(QString::fromStdString(
                                                   errorMessage)));
                    } else {
                        dinfo("handtracking: video input opened path=%s fps=%.2f",
                              path.c_str(), videoReader->nominalFps());
                    }
                }
            }

            const bool playing =
                    HandDiagnosticsConfig::isVideoInputPlaying();
            if (!videoReader || !playing) {
                videoWasPlaying = false;
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                continue;
            }
            if (!videoWasPlaying) {
                videoClockInitialized = false;
                videoWasPlaying = true;
            }

            if (!hasPendingVideoFrame) {
                std::string errorMessage;
                const auto readResult =
                        videoReader->readNext(&videoFrame, &errorMessage);
                if (readResult ==
                    android::recording::VideoFrameReader::ReadResult::Error) {
                    derror("handtracking: video input decode failed: %s",
                           errorMessage.c_str());
                    HandDiagnosticsConfig::setVideoInputPlaying(false);
                    emit error(QStringLiteral(
                            "handtracking: video decode failed: %1")
                                       .arg(QString::fromStdString(
                                               errorMessage)));
                    continue;
                }
                if (readResult ==
                    android::recording::VideoFrameReader::ReadResult::
                            EndOfStream) {
                    if (!videoCycleHasFrame) {
                        HandDiagnosticsConfig::setVideoInputPlaying(false);
                        emit error(
                                "handtracking: video has no decodable frames");
                        continue;
                    }
                    if (!HandDiagnosticsConfig::isVideoInputLooping()) {
                        HandDiagnosticsConfig::setVideoInputPlaying(false);
                        dinfo("handtracking: video input reached end of stream");
                        continue;
                    }
                    if (!videoReader->rewind(&errorMessage)) {
                        derror("handtracking: video input rewind failed: %s",
                               errorMessage.c_str());
                        HandDiagnosticsConfig::setVideoInputPlaying(false);
                        continue;
                    }
                    videoCycleHasFrame = false;
                    mMinAcceptedTimestampMs.store(
                            std::numeric_limits<int64_t>::max());
                    const bool landmarkerReset =
                            (mLandmarker && !landmarkerHasInputHistory) ||
                            recreateMainLandmarker();
                    landmarkerHasInputHistory = false;
                    resetInputTemporalState();
                    if (!landmarkerReset) {
                        HandDiagnosticsConfig::setVideoInputPlaying(false);
                        emit error(
                                "handtracking: MediaPipe loop reset failed");
                        continue;
                    }
                    videoClockInitialized = false;
                    hasPendingVideoFrame = false;
                    continue;
                }
                hasPendingVideoFrame = true;
                videoCycleHasFrame = true;
            }

            const auto now = std::chrono::steady_clock::now();
            if (!videoClockInitialized) {
                videoClockBase =
                        now - std::chrono::microseconds(videoFrame.ptsUs);
                videoTimestampBaseMs = std::max(
                        QDateTime::currentMSecsSinceEpoch(),
                        lastSubmittedTs + 1);
                mMinAcceptedTimestampMs.store(videoTimestampBaseMs);
                videoClockInitialized = true;
            }
            const auto targetTime =
                    videoClockBase +
                    std::chrono::microseconds(videoFrame.ptsUs);
            if (now < targetTime) {
                const auto maxWait =
                        std::chrono::duration_cast<
                                std::chrono::steady_clock::duration>(
                                std::chrono::milliseconds(10));
                const auto waitTime =
                        std::min(targetTime - now, maxWait);
                std::this_thread::sleep_for(waitTime);
                continue;
            }

            if (HandDiagnosticsConfig::isVideoInputMirrored()) {
                MirrorRgbaFrame(&videoFrame.rgba, videoFrame.width,
                                videoFrame.height);
            }
            HandRuntimeConfig::setSourceSize(videoFrame.width,
                                             videoFrame.height);
            qint64 ts = videoTimestampBaseMs + videoFrame.ptsUs / 1000;
            if (ts <= lastSubmittedTs) {
                ts = lastSubmittedTs + 1;
            }
            lastSubmittedTs = ts;

            const bool pipelineLatencyStatsEnabled =
                    HandDiagnosticsConfig::isPipelineLatencyStatsEnabled() &&
                    HandRuntimeConfig::isGuestHandtrackingEnabled();
            const int64_t pipelineFrameReadyNs =
                    pipelineLatencyStatsEnabled
                            ? handtrackingSteadyNowNs()
                            : 0;
            MpImagePtr mpImage = nullptr;
            char* errorMessage = nullptr;
            int status = f_MpImageCreateFromUint8Data(
                    kMpImageFormatSrgba, videoFrame.width,
                    videoFrame.height, videoFrame.rgba.data(),
                    static_cast<int>(videoFrame.rgba.size()),
                    &mpImage, &errorMessage);
            if (status == kMpOk && mpImage) {
                if (pipelineLatencyStatsEnabled) {
                    HandDiagnosticsLogger::recordPipelineFrameReady(
                            ts, pipelineFrameReadyNs);
                    HandDiagnosticsLogger::recordPipelineDetectSubmit(ts);
                }
                status = f_MpHandLandmarkerDetectAsync(
                        mLandmarker, mpImage, nullptr, ts, &errorMessage);
                if (status == kMpOk) {
                    landmarkerHasInputHistory = true;
                }
                if (pipelineLatencyStatsEnabled && status != kMpOk) {
                    HandDiagnosticsLogger::discardPipelineFrame(ts);
                }
                f_MpImageFree(mpImage);
            } else {
                derror("handtracking: video image create failed status=%d error=%s",
                       status, errorMessage ? errorMessage : "null");
            }
            if (errorMessage) {
                free(errorMessage);
            }
            hasPendingVideoFrame = false;
            continue;
        }

        if (videoReader || activeVideoGeneration != UINT64_MAX) {
            videoReader.reset();
            hasPendingVideoFrame = false;
            videoCycleHasFrame = false;
            videoClockInitialized = false;
            videoWasPlaying = false;
            activeVideoGeneration = UINT64_MAX;
            mMinAcceptedTimestampMs.store(
                    std::numeric_limits<int64_t>::max());
            const bool landmarkerReset =
                    (mLandmarker && !landmarkerHasInputHistory) ||
                    recreateMainLandmarker();
            landmarkerHasInputHistory = false;
            resetInputTemporalState();
            if (!landmarkerReset) {
                emit error("handtracking: MediaPipe input reset failed");
                break;
            }
            mMinAcceptedTimestampMs.store(
                    QDateTime::currentMSecsSinceEpoch());
            warmupFramesRemaining = kHandtrackingWarmupFrameCount;
        }

        if (!camera) {
            // Startup may be deferred while unfocused, or the camera may have
            // been closed after a sustained focus loss. Video-first startup
            // also defers camera selection until the source changes.
            if (mCameraDeviceName.empty() && !selectDefaultCamera()) {
                dinfo("handtracking: no camera available; retry after %d ms",
                      kCameraReopenRetryMs);
                std::this_thread::sleep_for(
                        std::chrono::milliseconds(kCameraReopenRetryMs));
                continue;
            }
            if (!openCameraDevice(GetRequestedHandtrackingCameraWidth(),
                                  GetRequestedHandtrackingCameraHeight())) {
                dinfo("handtracking: camera reopen failed; retry after %d ms",
                      kCameraReopenRetryMs);
                std::unique_lock<std::mutex> lock(mFocusMutex);
                mFocusChanged.wait_for(
                        lock, std::chrono::milliseconds(kCameraReopenRetryMs),
                        [this]() {
                            return !mRunning.load() ||
                                   !HandRuntimeConfig::isEmulatorWindowFocused();
                        });
                continue;
            }
            camera = mCamera.load();
            ResizeCaptureBuffersIfNeeded(HandRuntimeConfig::getSourceW(),
                                         HandRuntimeConfig::getSourceH(),
                                         &width, &height, &buf, &frameBuffer,
                                         &rgbaBuffer);

            hasDeliveredFrame = false;
            warmupFramesRemaining = kHandtrackingWarmupFrameCount;
            lastSubmittedTs = 0;
            firstFrameWaitStartMs = QDateTime::currentMSecsSinceEpoch();
            firstFrameTimeoutLogged = false;
        }

        if (!HandRuntimeConfig::isEmulatorWindowFocused()) {
            pauseHostUserActivityTracking();
            continue;
        }

        auto frameStartTime = std::chrono::steady_clock::now();
        int frameWidth = width;
        int frameHeight = height;
        bool usedRawFrame = false;
        const void* cameraFramePtr = buf.framebuffer;
        const bool pipelineLatencyStatsEnabled =
                HandDiagnosticsConfig::isPipelineLatencyStatsEnabled() &&
                HandRuntimeConfig::isGuestHandtrackingEnabled();
        int64_t pipelineFrameReadyNs = 0;

        int64_t readSeq = ++sCaptureReadSeq;
        if (readSeq <= 5) {
            dinfo("handtracking: read seq=%lld before camera read camera=%p direction=%s",
                  (long long)readSeq, (void*)camera, mCameraDirection.c_str());
        }
        int ret = -1;
        CameraRawFrame rawFrame = {};
        ret = camera_device_read_frame_raw(camera, &rawFrame,
                                           mCameraDirection.c_str());
        if (ret == 0) {
            frameWidth = rawFrame.width;
            frameHeight = rawFrame.height;
            cameraFramePtr = rawFrame.framebuffer;
            if (pipelineLatencyStatsEnabled) {
                pipelineFrameReadyNs = handtrackingSteadyNowNs();
            }
            if (ConvertMirroredRawFrameToRgba(rawFrame, &rgbaBuffer)) {
                usedRawFrame = true;
                HandRuntimeConfig::setSourceSize(frameWidth, frameHeight);
            } else {
                dwarning(
                        "handtracking: unsupported raw pixel format=%.4s stride=%d size=%zu frame=%dx%d; fallback to no-rotation frame read",
                        (const char*)&rawFrame.pixel_format, rawFrame.stride,
                        rawFrame.size, frameWidth, frameHeight);
                ret = camera_device_read_frame_no_rotation(camera, &frame,
                                                           1.0f, 1.0f, 1.0f,
                                                           1.0f,
                                                           mCameraDirection
                                                                   .c_str());
                if (ret == 0) {
                    cameraFramePtr = buf.framebuffer;
                    frameWidth = width;
                    frameHeight = height;
                    if (pipelineLatencyStatsEnabled) {
                        pipelineFrameReadyNs = handtrackingSteadyNowNs();
                    }
                }
            }
        } else if (ret < 0) {
            dinfo("handtracking: raw camera read failed ret=%d", ret);
        }
        if (readSeq <= 5) {
            dinfo("handtracking: read seq=%lld after camera read ret=%d raw=%d framebuffer=%p staging=%p staging_size=%zu size=%dx%d",
                  (long long)readSeq, ret, (int)usedRawFrame, cameraFramePtr, stagingBuffer,
                  stagingBufferSize, frameWidth, frameHeight);
        }

        if (ret == 0) {
            // Success
            qint64 rawTs = QDateTime::currentMSecsSinceEpoch();
            int64_t submitSeq = ++sDetectSubmitSeq;
            hasDeliveredFrame = true;
            firstFrameWaitStartMs = rawTs;

            if (!usedRawFrame) {
                HandRuntimeConfig::setSourceSize(frameWidth, frameHeight);
                rgbaBuffer.resize(static_cast<size_t>(frameWidth) * static_cast<size_t>(frameHeight) * 4);
                ConvertMirroredArgbToRgba(reinterpret_cast<const uint8_t*>(buf.framebuffer),
                                          rgbaBuffer.data(),
                                          frameWidth,
                                          frameHeight);
            }

            if (submitSeq <= 3) {
                logPackedBufferSparseSample("handtracking: mediapipe_rgba_sparse",
                                            rgbaBuffer.data(),
                                            frameWidth,
                                            frameHeight,
                                            frameWidth * 4);
            }

            if (warmupFramesRemaining > 0) {
                if (warmupFramesRemaining == kHandtrackingWarmupFrameCount) {
                    dinfo("handtracking: skipping %d warmup frames before detect",
                          kHandtrackingWarmupFrameCount);
                }
                --warmupFramesRemaining;
                continue;
            }

            qint64 ts = rawTs;
            if (ts <= lastSubmittedTs) {
                ts = lastSubmittedTs + 1;
            }
            lastSubmittedTs = ts;

            if (kDebugBypassMediapipe || !mLandmarker) {
                if (submitSeq <= 10) {
                    dinfo("handtracking: camera-only frame seq=%lld ts=%lld framebuffer=%p raw=%d size=%dx%d",
                          (long long)submitSeq, (long long)ts, cameraFramePtr,
                          (int)usedRawFrame, frameWidth, frameHeight);
                }
                continue;
            }

            MpImagePtr mp_image = nullptr;
            char* error_msg = nullptr;
            int status = f_MpImageCreateFromUint8Data(kMpImageFormatSrgba, frameWidth, frameHeight,
                                                           rgbaBuffer.data(), frameWidth * frameHeight * 4,
                                                           &mp_image, &error_msg);

            if (status == kMpOk && mp_image) {
                const bool logDelegateLatency =
                        IsMediapipeDelegateLatencyLogEnabled();
                if (logDelegateLatency) {
                    recordMediapipeSubmitTime(ts);
                }
                if (pipelineLatencyStatsEnabled &&
                    pipelineFrameReadyNs > 0) {
                    HandDiagnosticsLogger::recordPipelineFrameReady(
                            ts, pipelineFrameReadyNs);
                    HandDiagnosticsLogger::recordPipelineDetectSubmit(ts);
                }
                status = f_MpHandLandmarkerDetectAsync(mLandmarker,
                                                       mp_image,
                                                       nullptr,
                                                       ts,
                                                       &error_msg);
                if (status == kMpOk) {
                    landmarkerHasInputHistory = true;
                }
                if (logDelegateLatency && status != kMpOk) {
                    removeMediapipeSubmitTime(ts);
                }
                if (pipelineLatencyStatsEnabled && status != kMpOk) {
                    HandDiagnosticsLogger::discardPipelineFrame(ts);
                }
                f_MpImageFree(mp_image);
            } else {
                dinfo("handtracking: image_create failed status=%d error=%s",
                      status, error_msg ? error_msg : "null");
            }

            if (error_msg) {
                free(error_msg);
            }
        } else if (ret == 1) {
            qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
            if (!hasDeliveredFrame &&
                !firstFrameTimeoutLogged &&
                nowMs - firstFrameWaitStartMs >= kHandtrackingFirstFrameWaitTimeoutMs) {
                dinfo("handtracking: first frame still unavailable after %lld ms; keep waiting",
                      (long long)(nowMs - firstFrameWaitStartMs));
                firstFrameTimeoutLogged = true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        } else {
            if (!HandRuntimeConfig::isEmulatorWindowFocused()) {
                pauseHostUserActivityTracking();
                continue;
            }
            dinfo("handtracking: camera read error ret=%d", ret);
            break;
        }

        // Framerate control: dynamic throttling based on hand presence
        int intervalMs = std::max(1, HandRuntimeConfig::getNormalFrameIntervalMs());
        if (HandRuntimeConfig::isNoHandThrottleEnabled() &&
            sIsNoHandState.load()) {
            intervalMs = std::max(1, HandRuntimeConfig::getNoHandFrameIntervalMs());
        }

        auto frameEndTime = std::chrono::steady_clock::now();
        auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(frameEndTime - frameStartTime).count();
        if (elapsedMs < intervalMs) {
            std::this_thread::sleep_for(std::chrono::milliseconds(intervalMs - elapsedMs));
        }
    }
    // A capture error can exit the loop without producing a final no-hand
    // result. Reject queued callbacks before converting active assertions to
    // timeout leases, because this thread no longer runs the stale watchdog.
    mMinAcceptedTimestampMs.store(std::numeric_limits<int64_t>::max());
    pauseHostUserActivityTracking();
    dinfo("handtracking: captureLoop exit running=%d staging=%p staging_size=%zu",
          (int)mRunning.load(), stagingBuffer, stagingBufferSize);
    free(stagingBuffer);
}

// Static callback from MediaPipe C API
void HandTrackingManager::resultCallback(int status, const HandLandmarkerResult* result, MpImagePtr image, int64_t timestamp_ms) {
    HandTrackingManager* instance = sInstance;
    if (instance &&
        timestamp_ms < instance->mMinAcceptedTimestampMs.load()) {
        removeMediapipeSubmitTime(timestamp_ms);
        HandDiagnosticsLogger::discardPipelineFrame(timestamp_ms);
        return;
    }
    const bool pipelineLatencyStatsEnabled =
            HandDiagnosticsConfig::isPipelineLatencyStatsEnabled();
    if (pipelineLatencyStatsEnabled) {
        HandDiagnosticsLogger::recordPipelineCallback(timestamp_ms);
    }
    if (IsMediapipeDelegateLatencyLogEnabled()) {
        const int64_t latencyMs = takeMediapipeLatencyMs(timestamp_ms);
        if (latencyMs >= 0) {
            dinfo("handtracking: mediapipe delegate ms=%lld",
                  (long long)latencyMs);
        }
    }
    if (status == kMpOk && result && instance) {
        HandResultData data;
        int missingFramesBefore = 0;

        if (result->handedness_count == 0) {
            int64_t noHandCount = ++sCallbackNoHandCount;
            (void)noHandCount;
            sConsecutiveHandFrames.store(0);
            const int consecutiveNoHandFrames =
                    sConsecutiveNoHandFrames.fetch_add(1) + 1;
            if (!HandRuntimeConfig::isNoHandThrottleEnabled()) {
                sIsNoHandState.store(false);
                sNoHandThrottleActive.store(false);
            } else {
                const int enterFrameCount =
                        HandRuntimeConfig::getNoHandEnterThrottleFrameCount() > 0
                                ? HandRuntimeConfig::getNoHandEnterThrottleFrameCount()
                                : 1;
                if (consecutiveNoHandFrames >= enterFrameCount &&
                    !sNoHandThrottleActive.exchange(true)) {
                    sIsNoHandState.store(true);
                    const int noHandIntervalMs =
                            std::max(1, HandRuntimeConfig::getNoHandFrameIntervalMs());
                    dinfo("handtracking: switch detect cadence to no-hand mode target_fps=%d interval_ms=%d",
                          1000 / noHandIntervalMs,
                          noHandIntervalMs);
                } else if (consecutiveNoHandFrames >= enterFrameCount) {
                    sIsNoHandState.store(true);
                }
            }
            // Guest handtracking requires no-hand frames to also enter ProcessData,
            // so that SendToGuestFrameIfNeeded can fill both hands with zero poses and emit.
            data.timestamp_ms = timestamp_ms;
            data.missing_frames_before = consecutiveNoHandFrames;
            instance->ProcessData(data);
            return;
        }

        sConsecutiveNoHandFrames.store(0);
        if (!HandRuntimeConfig::isNoHandThrottleEnabled()) {
            sIsNoHandState.store(false);
            sNoHandThrottleActive.store(false);
            sConsecutiveHandFrames.store(0);
        } else if (sIsNoHandState.load()) {
            const int resumeFrameCount =
                    HandRuntimeConfig::getNoHandResumeHandFrameCount() > 0
                            ? HandRuntimeConfig::getNoHandResumeHandFrameCount()
                            : 1;
            const int consecutiveHandFrames =
                    sConsecutiveHandFrames.fetch_add(1) + 1;
            if (consecutiveHandFrames >= resumeFrameCount) {
                sConsecutiveHandFrames.store(0);
                sIsNoHandState.store(false);
                if (sNoHandThrottleActive.exchange(false)) {
                    const int normalIntervalMs =
                            std::max(1, HandRuntimeConfig::getNormalFrameIntervalMs());
                    dinfo("handtracking: restore normal detect cadence target_fps=%d interval_ms=%d after %d consecutive hand frames",
                          1000 / normalIntervalMs,
                          normalIntervalMs,
                          consecutiveHandFrames);
                }
            }
        } else {
            sConsecutiveHandFrames.store(0);
        }

        for (uint32_t i = 0; i < result->handedness_count; ++i) {
            const HandLabel handLabel = parseHandLabel(result->handedness[i]);
            if (handLabel == HandLabel::Unknown) {
                continue;
            }

            data.handedness_list.emplace_back(
                    handLabel == HandLabel::Right ? "Left" : "Right");
            data.handedness_score_list.emplace_back(
                    parseHandednessScore(result->handedness[i]));

            data.hands_world_landmarks.emplace_back();
            if (i < result->hand_world_landmarks_count) {
                const auto& wlm = result->hand_world_landmarks[i];
                auto& world_lms = data.hands_world_landmarks.back();
                world_lms.reserve(wlm.landmarks_count);
                for (uint32_t j = 0; j < wlm.landmarks_count; ++j) {
                    world_lms.push_back({wlm.landmarks[j].x, wlm.landmarks[j].y, wlm.landmarks[j].z});
                }
            }

            data.hands_norm_landmarks.emplace_back();
            if (i < result->hand_landmarks_count) {
                const auto& nlm = result->hand_landmarks[i];
                auto& norm_lms = data.hands_norm_landmarks.back();
                norm_lms.reserve(nlm.landmarks_count);
                for (uint32_t j = 0; j < nlm.landmarks_count; ++j) {
                    norm_lms.append(QVector3D(nlm.landmarks[j].x,
                                              nlm.landmarks[j].y,
                                              nlm.landmarks[j].z));
                }
            }
        }

        if (image && instance->f_MpImageDataUint8 &&
            instance->f_MpImageGetWidth && instance->f_MpImageGetHeight) {
            const int imageWidth = instance->f_MpImageGetWidth(image);
            const int imageHeight = instance->f_MpImageGetHeight(image);
            const uint8_t* imageData = nullptr;
            char* imageError = nullptr;
            if (imageWidth > 0 && imageHeight > 0 &&
                instance->f_MpImageDataUint8(image, &imageData, &imageError) == kMpOk &&
                imageData) {
                data.frame_width = imageWidth;
                data.frame_height = imageHeight;
                data.rgba_frame = QByteArray(reinterpret_cast<const char*>(imageData),
                                             imageWidth * imageHeight * 4);
            }
            if (imageError) {
                free(imageError);
            }
        }
        data.timestamp_ms = timestamp_ms;
        data.missing_frames_before = missingFramesBefore;
        instance->ProcessData(data);
    } else {
        if (pipelineLatencyStatsEnabled) {
            HandDiagnosticsLogger::discardPipelineFrame(timestamp_ms);
        }
        if (status != kMpOk) {
            static std::atomic<int64_t> sCallbackErrorCount{0};
            int64_t errorCount = ++sCallbackErrorCount;
            // if (errorCount <= 5 || (errorCount % 50) == 0) {
            //     dinfo("handtracking: callback status=%d count=%lld result=%p image=%p ts=%lld",
            //           status, (long long)errorCount, (const void*)result, (void*)image, (long long)timestamp_ms);
            // }
        }
    }
}

// @brief Resets all pinch output fields in hand state to default idle values.
// Clears pinch strength, click type, and pinch flags for all supported pinch types.
//
// @param handState Reference to the hand state structure to reset.
void HandTrackingManager::ResetPinchOutput(HandStateForAlg& handState) const {
    handState.Pinches = 0;
    for (int k = 0; k < Hand_MaxPinch; ++k) {
        handState.PinchStrength[k] = 0.0f;
    }
    for (int k = 0; k < Hand_Pinch_Num; ++k) {
        handState.PinchActionReadyOpenxr[k] = false;
        handState.PinchActionValueOpenxr[k] = 0.0f;
    }
    handState.ClickType = (int16_t)ClickType::nullClick;
    handState.ClickStrength = 0.0f;
    handState.AimActionValueOpenxr = 0.0f;
}

// Validate pinch-classifier preconditions and clear output when pinch is disabled.
bool HandTrackingManager::IsPinchClassifierInputReady(bool isRightHand,
                                                      const HandResultData& data,
                                                      HandStateForAlg& handState) const {
    const bool pinchEnabled = isRightHand
                                      ? HandRuntimeConfig::isRightHandPinchEnabled()
                                      : HandRuntimeConfig::isLeftHandPinchEnabled();
    if (!pinchEnabled) {
        ResetPinchOutput(handState);
        return false;
    }
    return mPinchClassifier && mPinchClassifier->isReady() &&
           data.frame_width > 0 &&
           data.frame_height > 0 &&
           !data.rgba_frame.isEmpty();
}

// Compute a normalized palm scale used by motion gating.
float HandTrackingManager::CalculatePalmReferenceNorm(const QVector<QVector3D>& normLandmarks) const {
    if (normLandmarks.size() <= PINKY_MCP) {
        return 0.0f;
    }
    const QVector3D& wrist = normLandmarks[WRIST];
    const QVector3D& indexMcp = normLandmarks[INDEX_FINGER_MCP];
    const QVector3D& pinkyMcp = normLandmarks[PINKY_MCP];
    const float d5_17 = std::sqrt((indexMcp.x() - pinkyMcp.x()) * (indexMcp.x() - pinkyMcp.x()) +
                                  (indexMcp.y() - pinkyMcp.y()) * (indexMcp.y() - pinkyMcp.y()));
    const float d0_5 = std::sqrt((wrist.x() - indexMcp.x()) * (wrist.x() - indexMcp.x()) +
                                 (wrist.y() - indexMcp.y()) * (wrist.y() - indexMcp.y()));
    return std::max({d5_17, d0_5, kMinPalmRefSize});
}

// Check whether the three-finger motion gate should suppress new pinch triggers.
bool HandTrackingManager::CheckMotionGate(bool isRightHand,
                                          const QVector<QVector3D>& normLandmarks,
                                          float palmRefNorm,
                                          qint64 timestampMs,
                                          bool* alreadyPinching) {
    if (!alreadyPinching) {
        derror("handtracking: CheckMotionGate alreadyPinching is null");
        return false;
    }
    *alreadyPinching = false;

    FingerMotionGate& motionGate = isRightHand ? mRightMotionGate : mLeftMotionGate;
    motionGate.enterThreshold = HandRuntimeConfig::getMotionGateEnterThreshold();
    motionGate.exitThreshold = HandRuntimeConfig::getMotionGateExitThreshold();
    motionGate.historyFrames = HandRuntimeConfig::getMotionGateHistoryFrames();
    motionGate.cooldownMs = HandRuntimeConfig::getMotionGateCooldownMs();

    if (!HandRuntimeConfig::isMotionGateEnabled()) {
        return false;
    }

    PinchClassifier::State& pinchState = isRightHand ? mRightPinchState : mLeftPinchState;
    *alreadyPinching = pinchState.pinching || pinchState.long_press_fired;
    const auto [isMoving, motionAmount] =
            motionGate.update(normLandmarks, palmRefNorm, timestampMs);
    const bool motionBlocked = isMoving && !(*alreadyPinching);

    if (HandRuntimeConfig::isMotionGateLogDebug()) {
        static int motionDebugCounter = 0;
        const int logEveryN = std::max(1, HandRuntimeConfig::getMotionGateLogEveryN());
        if (++motionDebugCounter % logEveryN == 0) {
            const bool inCooldown = (!isMoving && motionGate.exitTimestampMs >= 0 &&
                                     (timestampMs - motionGate.exitTimestampMs) < motionGate.cooldownMs);
            dinfo("[MotionGate] hand=%s moving=%d blocked=%d alreadyPinching=%d "
                  "motion=%.4f palmRef=%.4f enterThr=%.2f exitThr=%.2f cooldown=%dms inCooldown=%d",
                  isRightHand ? "RIGHT" : "LEFT",
                  isMoving, motionBlocked, *alreadyPinching,
                  motionAmount, palmRefNorm,
                  motionGate.enterThreshold, motionGate.exitThreshold,
                  motionGate.cooldownMs, inCooldown);
        }
    }
    return motionBlocked;
}

// Check whether the Z-depth gate should suppress new pinch triggers.
bool HandTrackingManager::CheckZGate(bool isRightHand,
                                     const QVector<QVector3D>& normLandmarks,
                                     bool alreadyPinching) const {
    if (!HandRuntimeConfig::isZGateEnabled() || normLandmarks.size() <= 8) {
        return false;
    }

    const QVector3D& thumbTip = normLandmarks[THUMB_TIP];
    const QVector3D& indexTip = normLandmarks[INDEX_FINGER_TIP];
    const float zDiff = indexTip.z() - thumbTip.z();
    const float zThreshold = HandRuntimeConfig::getZGateThreshold();
    const bool zGateBlocked = std::abs(zDiff) > zThreshold;

    if (HandRuntimeConfig::isZGateLogDebug()) {
        static int zGateDebugCounter = 0;
        const int logEveryN = std::max(1, HandRuntimeConfig::getZGateLogEveryN());
        if (++zGateDebugCounter % logEveryN == 0) {
            dinfo("[ZGate] hand=%s blocked=%d zDiff=%.4f absZDiff=%.4f threshold=%.2f alreadyPinching=%d",
                  isRightHand ? "RIGHT" : "LEFT",
                  zGateBlocked, zDiff, std::abs(zDiff), zThreshold, alreadyPinching);
        }
    }
    return zGateBlocked;
}

// Copy classifier output into local working values and refresh debug state.
void HandTrackingManager::UpdateEffectivePinchResult(bool isRightHand,
                                                     const PinchClassifier::Result& result,
                                                     bool* effectivePinching,
                                                     bool* effectiveDragging,
                                                     float* effectiveStrength) {
    if (!effectivePinching || !effectiveDragging || !effectiveStrength) {
        derror("handtracking: UpdateEffectivePinchResult output param is null");
        return;
    }

    *effectivePinching = result.pinching;
    *effectiveDragging = result.dragging;
    *effectiveStrength = result.effective_prob;

    if (isRightHand) {
        mLastPinchDNormRight = result.d_norm;
    } else {
        mLastPinchDNormLeft = result.d_norm;
    }
}

// Extend short click events into a short pinch pulse for mouse-like interaction.
void HandTrackingManager::ApplyClickPulseState(bool isRightHand,
                                               const HandResultData& data,
                                               const PinchClassifier::Result& result,
                                               bool effectiveDragging,
                                               bool* effectivePinching,
                                               float* effectiveStrength) {
    if (!effectivePinching || !effectiveStrength) {
        derror("handtracking: ApplyClickPulseState output param is null");
        return;
    }

    // Keep a separate short-click pulse state for each hand.
    qint64& forcePinchUntilMs = isRightHand ? mRightClickPulseForcePinchUntilMs : mLeftClickPulseForcePinchUntilMs;
    const bool clickEvent = result.event_message.startsWith(QStringLiteral("EVENT: CLICK"));
    const bool longPressDownEvent =
            result.event_message.startsWith(QStringLiteral("EVENT: LONG_PRESS_DOWN"));

    // A short click should remain visible for a minimum duration so frame-based
    // consumers can observe a stable pinch state. Long press takes over and
    // clears the short-click pulse.
    if (clickEvent) {
        forcePinchUntilMs = data.timestamp_ms + kMinMouseLikeClickPulseMs;
    } else if (longPressDownEvent) {
        forcePinchUntilMs = -1;
    }

    // Do not inject a mouse-like pulse while dragging. Otherwise, keep forcing
    // pinch until the pulse timeout expires.
    const bool forceMouseLikePulse =
            !effectiveDragging &&
            forcePinchUntilMs >= 0 &&
            data.timestamp_ms <= forcePinchUntilMs;

    // Drop the pulse state once its validity window has passed.
    if (!forceMouseLikePulse &&
        forcePinchUntilMs >= 0 &&
        data.timestamp_ms > forcePinchUntilMs) {
        forcePinchUntilMs = -1;
    }

    // Merge the synthetic short-click pulse into the final pinch result and
    // raise strength to a full press for click/drag style interactions.
    *effectivePinching = *effectivePinching || forceMouseLikePulse;
    *effectiveStrength = *effectivePinching
                                 ? std::max(*effectiveStrength,
                                            (forceMouseLikePulse || effectiveDragging) ? 1.0f : 0.0f)
                                 : *effectiveStrength;
}

// Write the final pinch-related values into the hand wire state.
void HandTrackingManager::FillPinchOutput(HandStateForAlg* handState,
                                          bool effectivePinching,
                                          float effectiveStrength) const {
    if (!handState) {
        derror("handtracking: FillPinchOutput handState is null");
        return;
    }

    ResetPinchOutput(*handState);
    handState->PinchStrength[0] = std::clamp(effectiveStrength, 0.0f, 1.0f);
    handState->ClickStrength = handState->PinchStrength[0];
    handState->AimActionValueOpenxr = handState->PinchStrength[0];
    handState->PinchActionValueOpenxr[0] = handState->PinchStrength[0];
    handState->PinchActionReadyOpenxr[0] = effectivePinching;
    handState->ClickType = effectivePinching ? (int16_t)ClickType::pinchClick
                                             : (int16_t)ClickType::nullClick;
    if (effectivePinching) {
        handState->Pinches = ( handState->Pinches | HandPinch_Index );
    }
}

// Pinch is evaluated only when two preconditions are satisfied:
// 1) thumb/index Z delta is not excessively large;
// 2) fingers other than thumb/index are not moving too much.
// If a gate is hit before a pinch has started, the function skips the
// classifier entirely and leaves pinch output cleared for this frame.
void HandTrackingManager::applyPinchClassifier(HandStateForAlg& handState,
                                               bool isRightHand,
                                               const HandResultData& data,
                                               const QVector<QVector3D>& normLandmarks) {
    bool& gazeDrawable = isRightHand ? mRightGazeDrawable : mLeftGazeDrawable;
    gazeDrawable = NeedDrawGazePoint(handState);
    if (!gazeDrawable) {
        ResetPinchOutput(handState);
        PinchClassifier::State& pinchState =
                isRightHand ? mRightPinchState : mLeftPinchState;
        pinchState = {};
        qint64& forcePinchUntilMs =
                isRightHand ? mRightClickPulseForcePinchUntilMs
                            : mLeftClickPulseForcePinchUntilMs;
        forcePinchUntilMs = -1;
        return;
    }

    if (!IsPinchClassifierInputReady(isRightHand, data, handState)) {
        return;
    }

    bool alreadyPinching = false;
    float palmRefNorm = 0.0f;
    bool motionBlocked = false;
    bool zGateBlocked = false;
    bool blockedByGate = false;
    PinchClassifier::State& pinchState = isRightHand ? mRightPinchState : mLeftPinchState;
    PinchClassifier::Result result{};
    bool effectivePinching = false;
    bool effectiveDragging = false;
    float effectiveStrength = 0.0f;

    palmRefNorm = CalculatePalmReferenceNorm(normLandmarks);
    motionBlocked = CheckMotionGate(isRightHand,
                                    normLandmarks,
                                    palmRefNorm,
                                    data.timestamp_ms,
                                    &alreadyPinching);

    // Gate is only for entry check, already pinching/dragging should bypass it
    if (alreadyPinching) {
        motionBlocked = false;
    }

    zGateBlocked = CheckZGate(isRightHand, normLandmarks, alreadyPinching);
    if (alreadyPinching) {
        zGateBlocked = false;
    }

    if ((motionBlocked || zGateBlocked) && !alreadyPinching) {
        ResetPinchOutput(handState);
        pinchState.pinching = false;
        return;
    }

    result = mPinchClassifier->evaluate(data.frame_width,
                                        data.frame_height,
                                        normLandmarks,
                                        &pinchState,
                                        data.timestamp_ms);
    if (!result.ready || !result.used) {
        return;
    }
    UpdateEffectivePinchResult(isRightHand,
                               result,
                               &effectivePinching,
                               &effectiveDragging,
                               &effectiveStrength);
    ApplyClickPulseState(isRightHand,
                         data,
                         result,
                         effectiveDragging,
                         &effectivePinching,
                         &effectiveStrength);
    FillPinchOutput(&handState, effectivePinching, effectiveStrength);

    logFinalPinchDecision(isRightHand ? "RIGHT" : "LEFT",
                          result,
                          effectivePinching,
                          effectiveDragging,
                          effectiveStrength,
                          handState);
}

// Lazily create the preview window only when it is needed by the current mode.
HandPreviewWindow* HandTrackingManager::GetOrCreatePreviewWindow() {
    if (!mPreviewWindow) {
        mPreviewWindow = new (std::nothrow) HandPreviewWindow();
        if (!mPreviewWindow) {
            derror("handtracking: failed to allocate HandPreviewWindow");
            return nullptr;
        }
        mPreviewWindow->setAttribute(Qt::WA_Moved, true);
        dinfo("[HandPreview] Window created, will position on first show");
    }
    return mPreviewWindow;
}

// Convert the RGBA camera buffer carried by a MediaPipe result into an owning
// QImage for the optional preview window. The temporary QImage references
// HandResultData::rgba_frame memory, so copy it before storing it outside this
// call.
static QImage cameraFrameImageFromResult(
        const HandTrackingManager::HandResultData& data) {
    if (data.frame_width <= 0 || data.frame_height <= 0 ||
        data.rgba_frame.isEmpty()) {
        return {};
    }

    const QImage tmp(reinterpret_cast<const uchar*>(data.rgba_frame.constData()),
                     data.frame_width,
                     data.frame_height,
                     QImage::Format_RGBA8888);
    return tmp.copy();
}

// Refresh preview content using the current frame and cached landmarks.
void HandTrackingManager::UpdatePreviewWindow(const HandResultData& data,
                                              const HandFrameWire& currentFrame) {
    const int mode = HandRuntimeConfig::getPreviewWindowMode();
    if (mode == kPreviewModeNeverShow && !mPreviewWindow) {
        return;
    }

    HandPreviewWindow* previewWindow = GetOrCreatePreviewWindow();
    previewWindow->setMode(mode);

    const QImage frameImage = cameraFrameImageFromResult(data);

    const bool hasHand = currentFrame.has_left || currentFrame.has_right;
    const bool showRight = currentFrame.has_right;
    const bool isRight = showRight;
    const HandStateForAlg* handState = nullptr;
    const QVector<QVector3D>* landmarks = nullptr;
    if (hasHand) {
        if (showRight) {
            handState = &currentFrame.right;
            landmarks = &mLastRawRight.norm_landmarks;
        } else {
            handState = &currentFrame.left;
            landmarks = &mLastRawLeft.norm_landmarks;
        }
    }

    const bool pinchActive =
            handState && handState->ClickType == (int16_t)ClickType::pinchClick;
    const float pinchStrength = handState ? handState->PinchStrength[0] : 0.0f;
    previewWindow->updateData(frameImage,
                              landmarks ? *landmarks : QVector<QVector3D>(),
                              isRight,
                              pinchActive,
                              pinchStrength,
                              hasHand);
}

// Treat any active pinch-facing output as holdable. Different downstream paths
// may observe ClickType, Pinches, or OpenXR action readiness independently.
static bool isHoldablePinchOutput(const HandStateForAlg& handState) {
    return handState.ClickType == (int16_t)ClickType::pinchClick ||
           (handState.Pinches & HandPinch_Index) != 0 ||
           handState.PinchActionReadyOpenxr[0];
}

// A held hand is synthetic for this frame, so refresh timestamps to the current
// callback time while keeping the previous pose and pinch payload unchanged.
static void refreshHeldHandTimestamps(HandStateForAlg* handState,
                                      qint64 timestampMs) {
    if (!handState) {
        return;
    }
    handState->RequestedTimeStamp = timestampMs;
    handState->SampleTimeStamp = timestampMs;
    handState->OutputTimeStamp = timestampMs;
}

// Reset all runtime state that can keep a pinch alive for one hand.
void HandTrackingManager::ResetPinchRuntimeState(bool isRightHand) {
    PinchClassifier::State& pinchState =
            isRightHand ? mRightPinchState : mLeftPinchState;
    FingerMotionGate& motionGate =
            isRightHand ? mRightMotionGate : mLeftMotionGate;
    qint64& forcePinchUntilMs =
            isRightHand ? mRightClickPulseForcePinchUntilMs
                        : mLeftClickPulseForcePinchUntilMs;
    bool& dragInitialized =
            isRightHand ? mRightGuestDragInitialized
                        : mLeftGuestDragInitialized;

    pinchState = {};
    motionGate.reset();
    forcePinchUntilMs = -1;
    dragInitialized = false;
    if (isRightHand) {
        mLastPinchDNormRight = 0.0f;
    } else {
        mLastPinchDNormLeft = 0.0f;
    }
}

// Reuse only the missing hand's previous pinch output during short tracking
// gaps. This keeps a drag from being released by a one-hand dropout without
// restoring stale raw landmarks or host overlay points.
bool HandTrackingManager::TryFillMissingHandPinchHold(const HandResultData& data,
                                                      bool isRightHand,
                                                      HandStateForAlg* handState) {
    if (!handState) {
        derror("handtracking: TryFillMissingHandPinchHold handState is null");
        return false;
    }

    const bool pinchEnabled = isRightHand
                                      ? HandRuntimeConfig::isRightHandPinchEnabled()
                                      : HandRuntimeConfig::isLeftHandPinchEnabled();
    MissingHandPinchHoldState& holdState =
            isRightHand ? mRightMissingPinchHold : mLeftMissingPinchHold;
    if (!pinchEnabled) {
        holdState = {};
        ResetPinchRuntimeState(isRightHand);
        return false;
    }

    const bool previousHasHand =
            isRightHand ? mLastFrameWire.has_right : mLastFrameWire.has_left;
    const HandStateForAlg& previousHand =
            isRightHand ? mLastFrameWire.right : mLastFrameWire.left;
    const PinchClassifier::State& pinchState =
            isRightHand ? mRightPinchState : mLeftPinchState;
    const bool previousPinchActive =
            pinchState.pinching || pinchState.long_press_fired;
    // The classifier state alone is not enough; the last emitted hand must also
    // contain a pinch payload that downstream guest consumers can observe.
    if (!previousHasHand || !previousPinchActive ||
        !isHoldablePinchOutput(previousHand)) {
        holdState = {};
        return false;
    }

    if (!holdState.active) {
        holdState.active = true;
        holdState.start_ms = data.timestamp_ms;
    } else if (data.timestamp_ms < holdState.start_ms) {
        holdState.start_ms = data.timestamp_ms;
    }

    // After the timeout, force a full reset so a sustained disappearance turns
    // into a normal pinch release instead of an indefinitely held click.
    if ((data.timestamp_ms - holdState.start_ms) >
        kMissingHandPinchHoldTimeoutMs) {
        holdState = {};
        ResetPinchRuntimeState(isRightHand);
        return false;
    }

    *handState = previousHand;
    handState->HandType = isRightHand ? HandRight : HandLeft;
    refreshHeldHandTimestamps(handState, data.timestamp_ms);
    return true;
}

// Process each side separately so one valid hand can keep updating while the
// other side briefly preserves only its pinch state.
void HandTrackingManager::ApplyMissingHandPinchHold(
        const HandResultData& data,
        bool suppressLeftPinchHold,
        bool suppressRightPinchHold,
        HandFrameWire* frame) {
    if (!frame) {
        derror("handtracking: ApplyMissingHandPinchHold frame is null");
        return;
    }

    if (frame->has_left) {
        mLeftMissingPinchHold = {};
    } else if (suppressLeftPinchHold) {
        mLeftMissingPinchHold = {};
        mLastRawLeft.valid = false;
        mLeftHandFilter.reset();
        ResetPinchRuntimeState(false);
    } else {
        // Mark raw data invalid even when pinch hold succeeds; host overlay must
        // clear a missing hand instead of rendering the previous skeleton.
        mLastRawLeft.valid = false;
        mLeftHandFilter.reset();
        if (TryFillMissingHandPinchHold(data, false, &frame->left)) {
            frame->has_left = 1;
        }
    }

    if (frame->has_right) {
        mRightMissingPinchHold = {};
    } else if (suppressRightPinchHold) {
        mRightMissingPinchHold = {};
        mLastRawRight.valid = false;
        mRightHandFilter.reset();
        ResetPinchRuntimeState(true);
    } else {
        // Same as the left side: preserve guest pinch output only, never stale
        // overlay landmarks.
        mLastRawRight.valid = false;
        mRightHandFilter.reset();
        if (TryFillMissingHandPinchHold(data, true, &frame->right)) {
            frame->has_right = 1;
        }
    }
}

bool HandTrackingManager::UpdateDeadZoneSendState(bool isRightHand,
                                                   bool isInDeadZone,
                                                   bool canStartGracePeriod,
                                                   qint64 timestampMs) {
    DeadZoneSendState& state =
            isRightHand ? mRightDeadZoneSendState : mLeftDeadZoneSendState;
    if (!isInDeadZone) {
        // Re-entering MediaPipe's accepted area re-arms the next dead-zone
        // grace period for this hand.
        state = {};
        return true;
    }
    if (state.expired) {
        // Do not restart the grace period while the hand remains in the
        // dead zone. It must first re-enter the accepted area above.
        return false;
    }
    if (!state.active) {
        if (!canStartGracePeriod) {
            return false;
        }
        // Start sending real-time dead-zone landmarks for a bounded interval
        // only when this hand was accepted on a preceding frame.
        state.active = true;
        state.start_ms = timestampMs;
    } else if (timestampMs < state.start_ms) {
        // Keep elapsed-time calculations valid if the producer timestamp
        // moves backwards.
        state.start_ms = timestampMs;
    }
    if ((timestampMs - state.start_ms) >= kDeadZoneSendTimeoutMs) {
        // Mark the interval terminal so continued dead-zone frames cannot
        // repeatedly start new grace periods.
        state.active = false;
        state.expired = true;
        return false;
    }
    return true;
}

void HandTrackingManager::ExpireDeadZoneSendStateIfNeeded(bool isRightHand,
                                                           qint64 timestampMs) {
    DeadZoneSendState& state =
            isRightHand ? mRightDeadZoneSendState : mLeftDeadZoneSendState;
    if (state.active &&
        (timestampMs - state.start_ms) >= kDeadZoneSendTimeoutMs) {
        // MediaPipe did not report this hand this frame, so no call to
        // UpdateDeadZoneSendState() can expire its in-flight grace period.
        state.active = false;
        state.expired = true;
    }
}

bool HandTrackingManager::VerifyHandWithCrop(const QByteArray& frameRgba,
                                             int frameWidth,
                                             int frameHeight,
                                             const QVector<QVector3D>& landmarks) {
    if (!mVerifierLandmarker || !f_MpHandLandmarkerDetectImage ||
        !f_MpHandLandmarkerCloseResult || !f_MpImageCreateFromUint8Data ||
        !f_MpImageFree || frameWidth <= 0 || frameHeight <= 0 ||
        frameRgba.size() < frameWidth * frameHeight * 4 ||
        landmarks.size() <= WRIST) {
        return false;
    }

    // Build a tight normalized landmark bbox from the first pass. The expanded
    // crop is intentionally used as a second opinion: real hands should still
    // be detected in this local image, while face/skin false positives are more
    // likely to fail when the verifier sees only the candidate region.
    float minX = 1.0f;
    float minY = 1.0f;
    float maxX = 0.0f;
    float maxY = 0.0f;
    for (const QVector3D& landmark : landmarks) {
        if (!isFiniteLandmark(landmark)) {
            return false;
        }
        minX = std::min(minX, landmark.x());
        minY = std::min(minY, landmark.y());
        maxX = std::max(maxX, landmark.x());
        maxY = std::max(maxY, landmark.y());
    }

    int x1 = std::clamp(static_cast<int>(minX * frameWidth), 0, frameWidth - 1);
    int y1 = std::clamp(static_cast<int>(minY * frameHeight), 0, frameHeight - 1);
    int x2 = std::clamp(static_cast<int>(maxX * frameWidth), 0, frameWidth - 1);
    int y2 = std::clamp(static_cast<int>(maxY * frameHeight), 0, frameHeight - 1);
    const int boxWidth = std::max(1, x2 - x1);
    const int boxHeight = std::max(1, y2 - y1);
    const int padX = static_cast<int>(boxWidth * kHandVerifyExpandRatio);
    const int padY = static_cast<int>(boxHeight * kHandVerifyExpandRatio);
    x1 = std::max(0, x1 - padX);
    y1 = std::max(0, y1 - padY);
    x2 = std::min(frameWidth - 1, x2 + padX);
    y2 = std::min(frameHeight - 1, y2 + padY);
    if (x2 <= x1 || y2 <= y1) {
        return false;
    }

    // Copy the expanded candidate crop into a compact RGBA buffer before
    // passing it to MediaPipe. The verifier runs in IMAGE mode and consumes a
    // standalone image, so it cannot reference strided rows inside the full
    // callback frame directly.
    const int cropWidth = x2 - x1;
    const int cropHeight = y2 - y1;
    std::vector<uint8_t> crop(static_cast<size_t>(cropWidth) * cropHeight * 4);
    const uint8_t* src = reinterpret_cast<const uint8_t*>(frameRgba.constData());
    for (int y = 0; y < cropHeight; ++y) {
        const uint8_t* srcRow =
                src + (static_cast<size_t>(y1 + y) * frameWidth + x1) * 4;
        uint8_t* dstRow = crop.data() + static_cast<size_t>(y) * cropWidth * 4;
        std::copy(srcRow, srcRow + cropWidth * 4, dstRow);
    }

    const int verifyWidth = cropWidth;
    const int verifyHeight = cropHeight;

    MpImagePtr mpImage = nullptr;
    char* errorMsg = nullptr;
    int status = f_MpImageCreateFromUint8Data(kMpImageFormatSrgba,
                                              verifyWidth,
                                              verifyHeight,
                                              crop.data(),
                                              verifyWidth * verifyHeight * 4,
                                              &mpImage,
                                              &errorMsg);
    if (status != kMpOk || !mpImage) {
        if (errorMsg) {
            free(errorMsg);
        }
        return false;
    }

    HandLandmarkerResult verifyResult = {};
    status = f_MpHandLandmarkerDetectImage(mVerifierLandmarker,
                                           mpImage,
                                           nullptr,
                                           &verifyResult,
                                           &errorMsg);
    const bool verified =
            status == kMpOk && verifyResult.hand_landmarks_count > 0;
    f_MpHandLandmarkerCloseResult(&verifyResult);
    f_MpImageFree(mpImage);
    if (errorMsg) {
        free(errorMsg);
    }
    return verified;
}

bool HandTrackingManager::PassTemporalHandGate(const QString& handedness,
                                               const QVector<QVector3D>& rawNormLandmarks,
                                               const HandResultData& data) {
    if (rawNormLandmarks.size() <= WRIST) {
        return false;
    }
    const bool isRightHand = handedness.compare("Right", Qt::CaseInsensitive) == 0;
    HandTemporalState& state = isRightHand ? mTemporalRight : mTemporalLeft;
    HandTemporalState& otherState = isRightHand ? mTemporalLeft : mTemporalRight;
    const QPointF currWrist(rawNormLandmarks[WRIST].x(),
                            rawNormLandmarks[WRIST].y());
    const qint64 frameIndex = mTemporalFrameIndex;

    // Once a hand has passed the second verifier, subsequent frames can reuse
    // that decision while the wrist remains close. This avoids running the
    // expensive IMAGE-mode verifier on every frame of a stable hand.
    auto canUseCachedState = [frameIndex](const HandTemporalState& candidate,
                                          const QPointF& wrist) {
        return candidate.last_verified &&
               candidate.has_prev_wrist &&
               (frameIndex - candidate.last_seen_frame) <= kTemporalStateStaleFrames &&
               distance2D(wrist, candidate.prev_wrist) <= kWristCacheDistanceNorm;
    };

    // Prefer the same handedness cache. If MediaPipe flips handedness briefly,
    // allow a nearby recently verified hand of the other label to keep the hand
    // alive rather than forcing another verifier pass immediately.
    HandTemporalState* cachedState = nullptr;
    if (canUseCachedState(state, currWrist)) {
        cachedState = &state;
    } else if (canUseCachedState(otherState, currWrist)) {
        cachedState = &otherState;
    }

    // A new or relocated candidate must pass the second verifier before it can
    // build up an appearance streak. Stable cached hands skip this branch.
    bool verified = false;
    if (cachedState) {
        verified = true;
        state.appear_streak = std::max(state.appear_streak,
                                       cachedState->appear_streak);
    } else {
        verified = VerifyHandWithCrop(data.rgba_frame,
                                      data.frame_width,
                                      data.frame_height,
                                      rawNormLandmarks);
    }

    // Do not expose a newly appearing candidate immediately. Requiring several
    // verified frames filters out MediaPipe bursts where a face is reported as a
    // hand for only a short run of frames.
    bool accepted = false;
    if (verified) {
        ++state.appear_streak;
        if (state.visible || state.appear_streak >= kAppearStreakRequired) {
            state.visible = true;
            state.last_verified = true;
            accepted = true;
        }
    } else {
        state.appear_streak = 0;
        state.visible = false;
        state.last_verified = false;
    }

    state.has_prev_wrist = true;
    state.prev_wrist = currWrist;
    state.last_seen_frame = frameIndex;
    return accepted;
}

// Read one hand input bundle from result data and normalize handedness.
// Extract raw hand landmarks from MediaPipe results and apply temporal smoothing.
bool HandTrackingManager::ExtractAndSmoothHandLandmarks(const HandResultData& data,
                                                        size_t handIndex,
                                                        qint64 timestampMs,
                                                        int missingFramesBefore,
                                                        bool allowOutsideAcceptArea,
                                                        QString* handedness,
                                                        bool* isRightHand,
                                                        QVector<QVector3D>* rawNormLandmarks,
                                                        QVector<QVector3D>* normLandmarks,
                                                        std::vector<std::array<float, 3>>* worldLandmarks) {
    if (!handedness || !isRightHand || !rawNormLandmarks ||
        !normLandmarks || !worldLandmarks) {
        derror("handtracking: ExtractAndSmoothHandLandmarks output param is null");
        return false;
    }

    const size_t handCount = std::min({data.hands_world_landmarks.size(),
                                       data.handedness_list.size(),
                                       data.hands_norm_landmarks.size()});
    if (handIndex >= handCount) {
        return false;
    }

    *handedness = QString::fromStdString(data.handedness_list[handIndex]);
    *isRightHand = handedness->compare("Right", Qt::CaseInsensitive) == 0;

    RawHandCache& cache = *isRightHand ? mLastRawRight : mLastRawLeft;
    HandOneEuroFilter& handFilter = *isRightHand ? mRightHandFilter
                                                 : mLeftHandFilter;

    *rawNormLandmarks = data.hands_norm_landmarks[handIndex];
    if (rawNormLandmarks->isEmpty()) {
        cache.valid = false;
        handFilter.reset();
        return false;
    }
    if (!shouldAcceptMediaPipeLandmarks(*rawNormLandmarks) &&
        !allowOutsideAcceptArea) {
        cache.valid = false;
        handFilter.reset();
        return false;
    }
    if (!PassTemporalHandGate(*handedness, *rawNormLandmarks, data)) {
        cache.valid = false;
        handFilter.reset();
        return false;
    }

    *rawNormLandmarks = remapMediaPipeLandmarks(*rawNormLandmarks);
    *normLandmarks = *rawNormLandmarks;
    *worldLandmarks = data.hands_world_landmarks[handIndex];

    if (cache.valid &&
        missingFramesBefore > 0 &&
        missingFramesBefore <= kShortDropFrameMax) {
        *normLandmarks = blendNormLandmarks(*normLandmarks,
                                            cache.norm_landmarks,
                                            kRecoverBlendCurrent);
        *worldLandmarks = blendWorldLandmarks(*worldLandmarks,
                                              cache.world_landmarks,
                                              kRecoverBlendCurrent);
    }
    if (cache.valid && HandRuntimeConfig::isLandmarkEmaEnabled()) {
        const bool worldEmaEnabled =
                HandRuntimeConfig::isWorldLandmarkEmaEnabled();
        const float emaAlpha = HandRuntimeConfig::getLandmarkEmaAlpha();
        *normLandmarks = blendNormLandmarks(*normLandmarks,
                                            cache.norm_landmarks,
                                            emaAlpha);
        if (worldEmaEnabled) {
            *worldLandmarks = blendWorldLandmarks(*worldLandmarks,
                                                  cache.world_landmarks,
                                                  emaAlpha);
        }
    } else if (cache.valid && HandRuntimeConfig::isWorldLandmarkEmaEnabled()) {
        const float emaAlpha = HandRuntimeConfig::getLandmarkEmaAlpha();
        *worldLandmarks = blendWorldLandmarks(*worldLandmarks,
                                              cache.world_landmarks,
                                              emaAlpha);
    }

    cache.valid = true;
    cache.timestamp_ms = timestampMs;
    cache.norm_landmarks = *normLandmarks;
    cache.world_landmarks = *worldLandmarks;

    return true;
}

// Update pointer depth cache and runtime config for the specified hand.
float HandTrackingManager::UpdatePointerDepth(bool isRightHand,
                                              const QVector<QVector3D>& normLandmarks,
                                              const std::vector<std::array<float, 3>>& worldLandmarks) {
    float& prevDepth = isRightHand ? mPrevDepthRight : mPrevDepthLeft;
    float cameraDistanceMeters = 0.0f;
    const float depthMeters = calculate_depth_meters(normLandmarks,
                                                     worldLandmarks,
                                                     prevDepth,
                                                     &cameraDistanceMeters);
    if (isRightHand) {
        HandRuntimeConfig::setPointerDepthRight(depthMeters);
        HandRuntimeConfig::setHandCameraDistanceRight(cameraDistanceMeters);
        mPrevDepthRight = depthMeters;
    } else {
        HandRuntimeConfig::setPointerDepthLeft(depthMeters);
        HandRuntimeConfig::setHandCameraDistanceLeft(cameraDistanceMeters);
        mPrevDepthLeft = depthMeters;
    }
    return depthMeters;
}

// Convert one tracked hand into wire output and merge it into the frame buffer.
void HandTrackingManager::MergeTrackedHandFrame(const HandResultData& data,
                                                const QString& handedness,
                                                const QVector<QVector3D>& rawNormLandmarks,
                                                const QVector<QVector3D>& normLandmarks,
                                                const std::vector<std::array<float, 3>>& worldLandmarks,
                                                float depthMeters,
                                                HandFrameWire* frame,
                                                const HandProcessorDiagnosticsContext* diagnostics) {
    if (!frame) {
        derror("handtracking: MergeTrackedHandFrame frame is null");
        return;
    }

    std::vector<std::vector<std::array<float, 3>>> handsOne{worldLandmarks};
    reverse_z_coords(handsOne[0]);
    std::vector<std::array<float, 3>> rawWorldForStats;
    HandProcessorDiagnosticsContext normalizedDiagnostics;
    const HandProcessorDiagnosticsContext* diagnosticsForProcessor = nullptr;
    if (diagnostics && diagnostics->raw_world_landmarks_for_stats) {
        rawWorldForStats = *diagnostics->raw_world_landmarks_for_stats;
        reverse_z_coords(rawWorldForStats);
        normalizedDiagnostics.raw_world_landmarks_for_stats = &rawWorldForStats;
        normalizedDiagnostics.has_raw_palm_center_for_stats =
                diagnostics->has_raw_palm_center_for_stats;
        normalizedDiagnostics.raw_palm_center_for_stats =
                diagnostics->raw_palm_center_for_stats;
        normalizedDiagnostics.has_raw_depth_meters_for_stats =
                diagnostics->has_raw_depth_meters_for_stats;
        normalizedDiagnostics.raw_depth_meters_for_stats =
                diagnostics->raw_depth_meters_for_stats;
        diagnosticsForProcessor = &normalizedDiagnostics;
    }

    const QVector3D palmCenter = calculate_palm_center(normLandmarks);
    const bool isRightHand = handedness.compare("Right", Qt::CaseInsensitive) == 0;
    HandOneEuroFilter* handFilter = isRightHand ? &mRightHandFilter
                                                : &mLeftHandFilter;
    HandFrameWire one{};
    HandStateForAlg oneState{};
    bool oneIsRight = false;
    if (process_single_hand_result_wire(handsOne[0],
                                        handedness.toStdString(),
                                        &mLastFrameWire,
                                        data.timestamp_ms,
                                        palmCenter,
                                        handFilter,
                                        &oneState,
                                        &oneIsRight,
                                        diagnosticsForProcessor)) {
        if (oneIsRight) {
            one.has_right = 1;
            one.right = oneState;
        } else {
            one.has_left = 1;
            one.left = oneState;
        }
    }

    if (one.has_left) {
        applyPinchClassifier(one.left, false, data, rawNormLandmarks);
        frame->has_left = 1;
        frame->left = one.left;
    }
    if (one.has_right) {
        applyPinchClassifier(one.right, true, data, rawNormLandmarks);
        frame->has_right = 1;
        frame->right = one.right;
    }
}

// Build the wire frame by processing each tracked hand independently.
void HandTrackingManager::BuildHandFrame(const HandResultData& data,
                                         HandFrameWire* frame) {
    if (!frame) {
        derror("handtracking: BuildHandFrame frame is null");
        return;
    }

    frame->ts_ms = data.timestamp_ms;
    mLeftGazeDrawable = false;
    mRightGazeDrawable = false;
    const size_t handCount = std::min({data.hands_world_landmarks.size(),
                                       data.handedness_list.size(),
                                       data.hands_norm_landmarks.size()});
    bool sawLeft = false;
    bool sawRight = false;
    for (size_t handIndex = 0; handIndex < handCount; ++handIndex) {
        const QString rawHandedness =
                QString::fromStdString(data.handedness_list[handIndex]);
        const bool rawIsRight =
                rawHandedness.compare("Right", Qt::CaseInsensitive) == 0;
        sawRight = sawRight || rawIsRight;
        sawLeft = sawLeft || !rawIsRight;
        const QVector<QVector3D>& rawLandmarks =
                data.hands_norm_landmarks[handIndex];
        const bool isInDeadZone =
                hasLandmarkOutsideMediaPipeAcceptArea(rawLandmarks);
        const bool wasPreviouslyAccepted =
                rawIsRight ? mLastRawRight.valid : mLastRawLeft.valid;
        const bool deadZoneSendAllowed =
                UpdateDeadZoneSendState(rawIsRight,
                                        isInDeadZone,
                                        wasPreviouslyAccepted,
                                        data.timestamp_ms);
        if (!shouldAcceptMediaPipeLandmarks(rawLandmarks) &&
            !deadZoneSendAllowed) {
            if (rawIsRight) {
                mLastRawRight.valid = false;
                mRightHandFilter.reset();
            } else {
                mLastRawLeft.valid = false;
                mLeftHandFilter.reset();
            }
            continue;
        }

        QString handedness;
        bool isRightHand = false;
        QVector<QVector3D> rawNormLandmarks;
        QVector<QVector3D> normLandmarks;
        std::vector<std::array<float, 3>> worldLandmarks;
        if (!ExtractAndSmoothHandLandmarks(data,
                                           handIndex,
                                           data.timestamp_ms,
                                           data.missing_frames_before,
                                           deadZoneSendAllowed,
                                           &handedness,
                                           &isRightHand,
                                           &rawNormLandmarks,
                                           &normLandmarks,
                                           &worldLandmarks)) {
            continue;
        }

        const bool xyMotionLagStatsEnabled =
                HandDiagnosticsConfig::isFilterStatsEnabled();
        const bool zMotionLagStatsEnabled =
                HandDiagnosticsConfig::isZFilterStatsEnabled();
        float rawDepthMeters = 0.0f;
        float preDepthFilterMeters = 0.0f;
        bool hasRawDepthMeters = false;
        bool hasPreDepthFilterMeters = false;
        if (xyMotionLagStatsEnabled || zMotionLagStatsEnabled) {
            hasRawDepthMeters = calculate_raw_depth_meters(
                    rawNormLandmarks,
                    data.hands_world_landmarks[handIndex],
                    &rawDepthMeters);
        }
        if (zMotionLagStatsEnabled) {
            hasPreDepthFilterMeters = calculate_raw_depth_meters(
                    normLandmarks,
                    worldLandmarks,
                    &preDepthFilterMeters);
        }
        const float depthMeters = UpdatePointerDepth(
                isRightHand,
                normLandmarks,
                worldLandmarks);
        if (zMotionLagStatsEnabled &&
            hasRawDepthMeters &&
            hasPreDepthFilterMeters) {
            HandDiagnosticsLogger::recordDepthStabilityStats(
                    isRightHand,
                    data.timestamp_ms,
                    rawDepthMeters,
                    preDepthFilterMeters,
                    depthMeters);
        }
        HandProcessorDiagnosticsContext diagnostics;
        const HandProcessorDiagnosticsContext* diagnosticsPtr = nullptr;
        if (xyMotionLagStatsEnabled || zMotionLagStatsEnabled) {
            diagnostics.raw_world_landmarks_for_stats =
                    &data.hands_world_landmarks[handIndex];
            diagnostics.has_raw_palm_center_for_stats = true;
            diagnostics.raw_palm_center_for_stats =
                    calculate_palm_center(rawNormLandmarks);
            if (hasRawDepthMeters &&
                rawDepthMeters > 0.0f &&
                std::isfinite(rawDepthMeters)) {
                diagnostics.has_raw_depth_meters_for_stats = true;
                diagnostics.raw_depth_meters_for_stats = rawDepthMeters;
            }
            diagnosticsPtr = &diagnostics;
        }
        MergeTrackedHandFrame(data,
                              handedness,
                              rawNormLandmarks,
                              normLandmarks,
                              worldLandmarks,
                              depthMeters,
                              frame,
                              diagnosticsPtr);
    }

    auto resetIfStale = [this](HandTemporalState* state) {
        if (!state) {
            return;
        }
        if ((mTemporalFrameIndex - state->last_seen_frame) > kTemporalStateStaleFrames) {
            *state = {};
        }
    };
    if (!sawLeft) {
        resetIfStale(&mTemporalLeft);
    }
    if (!sawRight) {
        resetIfStale(&mTemporalRight);
    }
    if (!sawLeft) {
        ExpireDeadZoneSendStateIfNeeded(false, data.timestamp_ms);
    }
    if (!sawRight) {
        ExpireDeadZoneSendStateIfNeeded(true, data.timestamp_ms);
    }
    // Apply the per-hand hold after all tracked hands are merged so the current
    // frame always wins when MediaPipe still sees that side. Only an active
    // dead-zone grace period suppresses stale pinch output; after it expires,
    // the existing pinch-only hold must preserve an active pinch.
    ApplyMissingHandPinchHold(data,
                              sawLeft &&
                                      mLeftDeadZoneSendState.active,
                              sawRight &&
                                      mRightDeadZoneSendState.active,
                              frame);
}

// Emit debug wire logs only when explicitly requested or when a hand exists.
void HandTrackingManager::LogFrameIfNeeded(const HandFrameWire& frame) const {
    if (DEBUG || frame.has_right || frame.has_left) {
        if (frame.has_right) {
            logDebugHandFrame("RIGHT", frame.right, mLastPinchDNormRight);
        }
        if (frame.has_left) {
            logDebugHandFrame("LEFT", frame.left, mLastPinchDNormLeft);
        }
    }
}

// Stabilize hand identity using position consistency and minimum frame counts.
HandFrameWire HandTrackingManager::StabilizeHandIdentity(const HandFrameWire& frame) {
    HandFrameWire stableFrame = frame;
    static QVector3D lastLeftPos(0.0f, 0.0f, 0.0f);
    static QVector3D lastRightPos(0.0f, 0.0f, 0.0f);
    static qint64 lastLeftTs = 0;
    static qint64 lastRightTs = 0;
    static int consecutiveLeftFrames = 0;
    const float kDistThresh = 0.2f;
    const qint64 kTimeOut = 500;
    const qint64 ts = stableFrame.ts_ms;
    const bool rightRecentlyTracked = (ts - lastRightTs) < kTimeOut;
    bool rawSingleLeftAccepted = false;
    bool correctedFromRightToLeft = false;

    auto handPos = [](const HandStateForAlg& hand) {
        return QVector3D(hand.RootPose.pose.Position.x,
                         hand.RootPose.pose.Position.y,
                         hand.RootPose.pose.Position.z);
    };
    auto isRecentAndClose = [&](const QVector3D& curr,
                                const QVector3D& last,
                                qint64 lastTs) {
        return (ts - lastTs < kTimeOut) &&
               (curr - last).length() < kDistThresh;
    };

    if (stableFrame.has_left && stableFrame.has_right) {
        consecutiveLeftFrames = 0;
        lastLeftPos = handPos(stableFrame.left);
        lastRightPos = handPos(stableFrame.right);
        lastLeftTs = ts;
        lastRightTs = ts;
    } else if (stableFrame.has_right) {
        consecutiveLeftFrames = 0;
        const QVector3D currPos = handPos(stableFrame.right);
        const bool closeToLeft = isRecentAndClose(currPos, lastLeftPos, lastLeftTs);
        const bool closeToRight = isRecentAndClose(currPos, lastRightPos, lastRightTs);
        if (closeToLeft && !closeToRight) {
            stableFrame.left = stableFrame.right;
            stableFrame.has_left = 1;
            stableFrame.has_right = 0;
            stableFrame.left.HandType = HandLeft;
            correctedFromRightToLeft = true;
            lastLeftPos = currPos;
            lastLeftTs = ts;
        } else {
            lastRightPos = currPos;
            lastRightTs = ts;
        }
    } else if (stableFrame.has_left) {
        const QVector3D currPos = handPos(stableFrame.left);
        const bool closeToLeft = isRecentAndClose(currPos, lastLeftPos, lastLeftTs);
        const bool closeToRight = isRecentAndClose(currPos, lastRightPos, lastRightTs);
        if (closeToRight && !closeToLeft && !rightRecentlyTracked) {
            stableFrame.right = stableFrame.left;
            stableFrame.has_right = 1;
            stableFrame.has_left = 0;
            stableFrame.right.HandType = HandRight;
            lastRightPos = currPos;
            lastRightTs = ts;
        } else {
            lastLeftPos = currPos;
            lastLeftTs = ts;
            rawSingleLeftAccepted = true;
        }
    }

    if (rawSingleLeftAccepted) {
        ++consecutiveLeftFrames;
        if (!rightRecentlyTracked && consecutiveLeftFrames < 5) {
            stableFrame.has_left = 0;
        }
    }
    if (correctedFromRightToLeft) {
        stableFrame.has_left = 0;
        stableFrame.left.HandType = HandLeft;
    }

    if (!stableFrame.has_left) {
        ClearMissingHandState(&stableFrame.left, false);
        stableFrame.has_left = 1;
    }
    if (!stableFrame.has_right) {
        ClearMissingHandState(&stableFrame.right, true);
        stableFrame.has_right = 1;
    }

    return stableFrame;
}

void HandTrackingManager::ClearMissingHandState(HandStateForAlg* handState, bool isRightHand) {
    if (!handState) {
        return;
    }

    const Pose_f rootCollapsedPose = {
        { 0.0000f, 0.0000f, 0.0000f, 1.0000f },
        { 0.0000f, 0.0000f, 0.0000f }
    };
    const Pose_f pointerCollapsedPose = {
        { 0.0000f, 0.0000f, 0.0000f, 1.0000f },
        { 0.0000f, 0.0000f, 0.0000f }
    };

    handState->Status = 0;
    handState->HandConfidence = confidence_LOW;
    handState->HandType = isRightHand ? HandRight : HandLeft;
    handState->Pinches = 0;
    handState->ClickStrength = 0.0f;
    handState->ClickType = (int16_t)ClickType::nullClick;
    handState->RootPose.locationFlags = 0;
    handState->RootPose.radius = 0.0f;
    handState->RootPose.pose = rootCollapsedPose;
    handState->PointerPose = pointerCollapsedPose;
    handState->AimPoseOpenxr = rootCollapsedPose;
    handState->PokePoseOpenxr = rootCollapsedPose;
    handState->GripPoseOpenxr = rootCollapsedPose;
    handState->GripSurfacePoseOpenxr = rootCollapsedPose;

    for (int i = 0; i < Hand_MaxFingers; ++i) {
        handState->FingerConfidence[i] = confidence_LOW;
    }
    for (int i = 0; i < Hand_MaxBones; ++i) {
        handState->BonePose[i].locationFlags = 0;
        handState->BonePose[i].radius = 0.0f;
        handState->BonePose[i].pose = rootCollapsedPose;
    }
    for (int i = 0; i < Hand_MaxPinch; ++i) {
        handState->PinchStrength[i] = 0.0f;
    }
    for (int i = 0; i < Hand_Pinch_Num; ++i) {
        handState->PinchActionReadyOpenxr[i] = false;
        handState->PinchActionValueOpenxr[i] = 0.0f;
        handState->PinchPoseOpenxr[i] = rootCollapsedPose;
    }
    handState->AimActionReadyOpenxr = false;
    handState->GripActionReadyOpenxr = false;
    handState->AimActionValueOpenxr = 0.0f;
    handState->GripActionValueOpenxr = 0.0f;
}

void HandTrackingManager::applyGuestDragSensitivity(HandStateForAlg* handState,
                                                    bool isRight) {
    if (!handState) {
        return;
    }
    const bool pinchActive =
            (handState->Pinches & HandPinch_Index) != 0;
    Vect_f& dragStartRaw =
            isRight ? mRightGuestDragStartRaw : mLeftGuestDragStartRaw;
    Vect_f& dragStartOut =
            isRight ? mRightGuestDragStartOut : mLeftGuestDragStartOut;
    bool& dragInitialized =
            isRight ? mRightGuestDragInitialized
                    : mLeftGuestDragInitialized;
    if (!pinchActive) {
        dragInitialized = false;
        return;
    }

    const float dragMoveScale = HandRuntimeConfig::getDragSensitivity();
    const Vect_f raw = handState->PointerPose.Position;
    if (!dragInitialized) {
        dragInitialized = true;
        dragStartRaw = raw;
        dragStartOut = raw;
    }
    const Vect_f scaled = {
            dragStartOut.x + (raw.x - dragStartRaw.x) * dragMoveScale,
            dragStartOut.y + (raw.y - dragStartRaw.y) * dragMoveScale,
            dragStartOut.z + (raw.z - dragStartRaw.z) * dragMoveScale,
    };
    const Vect_f delta = {
            scaled.x - raw.x,
            scaled.y - raw.y,
            scaled.z - raw.z,
    };
    handState->PointerPose.Position = scaled;
    for (int i = 0; i < Hand_Pinch_Num; ++i) {
        handState->PinchPoseOpenxr[i].Position.x += delta.x;
        handState->PinchPoseOpenxr[i].Position.y += delta.y;
        handState->PinchPoseOpenxr[i].Position.z += delta.z;
    }
}

void HandTrackingManager::SendToGuestFrameIfNeeded(const HandFrameWire& frame) {
    const bool pipelineLatencyStatsEnabled =
            HandDiagnosticsConfig::isPipelineLatencyStatsEnabled();
    if (!HandRuntimeConfig::isGuestHandtrackingEnabled()) {
        if (pipelineLatencyStatsEnabled) {
            HandDiagnosticsLogger::discardPipelineFrame(frame.ts_ms);
        }
        return;
    }
    HandFrameWire stableFrame = StabilizeHandIdentity(frame);
    applyGuestDragSensitivity(&stableFrame.left, false);
    applyGuestDragSensitivity(&stableFrame.right, true);
    const bool rightDown =
            stableFrame.right.ClickType == (int16_t)ClickType::pinchClick;
    const bool suppressBlankEmit =
            mLastFrameBothHandsBlank &&
            stableFrame.left.Status == 0 &&
            stableFrame.right.Status == 0;
    if (suppressBlankEmit) {
        mLastFrameBothHandsBlank = true;
        if (pipelineLatencyStatsEnabled) {
            HandDiagnosticsLogger::discardPipelineFrame(stableFrame.ts_ms);
        }
        return;
    }
    mLastFrameBothHandsBlank =
            (stableFrame.left.Status == 0 && stableFrame.right.Status == 0);
    const QByteArray bin(reinterpret_cast<const char*>(&stableFrame),
                         sizeof(HandFrameWire));
    if (pipelineLatencyStatsEnabled) {
        HandDiagnosticsLogger::recordPipelineGuestEmit(stableFrame.ts_ms);
    }
    emit handStateWireReady(bin);
}

// Emit overlay points for host-side visualization.
void HandTrackingManager::SendOverlayIfNeeded(const HandResultData& data,
                                              const HandFrameWire& frame) {
    if (!HandRuntimeConfig::isHostHandtrackingEnabled() &&
        !HandRuntimeConfig::isGuestHandtrackingEnabled()) {
        return;
    }
    bool leftDebugLandmarksVisible = false;
    bool rightDebugLandmarksVisible = false;
    // `data.handedness_list` has already been converted to host-side handedness
    // in `resultCallback()`, so overlay can consume it directly.
    // The hand count is bounded by whichever input vector is shorter.
    // Missing hands emit an empty message every frame to clear host-side caches;
    // held guest pinch output must not keep skeletons or gaze dots visible.
    auto clearOverlayIfMissing = [this, &data](bool isRight,
                                               const RawHandCache& cache) {
        if (cache.valid) {
            return;
        }
        HandSkeletonOverlayMessage message;
        message.isRight = isRight;
        message.timestampMs = data.timestamp_ms;
        emit skeletonOverlayPoints(message);
    };
    clearOverlayIfMissing(false, mLastRawLeft);
    clearOverlayIfMissing(true, mLastRawRight);

    const int hostHandCount = std::min({
            static_cast<int>(data.hands_norm_landmarks.size()),
            static_cast<int>(data.handedness_list.size()),
            static_cast<int>(data.handedness_score_list.size()),
    });
    for (int i = 0; i < hostHandCount; ++i) {
        const QString handedness = QString::fromStdString(data.handedness_list[i]);
        const bool isRight = handedness.compare("Right", Qt::CaseInsensitive) == 0;
        const float handednessScore = data.handedness_score_list[i];
        const RawHandCache& cache = isRight ? mLastRawRight : mLastRawLeft;
        const DeadZoneSendState& deadZoneState =
                isRight ? mRightDeadZoneSendState : mLeftDeadZoneSendState;
        const auto& rawDebugLandmarks = data.hands_norm_landmarks[i];
        // Publish raw debug landmarks only after this hand passes the complete
        // processing gate. Keep them live during the same dead-zone grace
        // period used by the guest wire, then explicitly clear them on expiry.
        if (cache.valid &&
            (shouldAcceptMediaPipeLandmarks(rawDebugLandmarks) ||
             deadZoneState.active)) {
            emit rawDebugLandmarksReady(rawDebugLandmarks,
                                        handednessScore,
                                        isRight);
            if (isRight) {
                rightDebugLandmarksVisible = true;
            } else {
                leftDebugLandmarksVisible = true;
            }
        }
        // If the per-hand hold invalidated raw landmarks, skip normal overlay
        // rendering after the explicit clear message above.
        if (!cache.valid) {
            continue;
        }
        const auto& normLandmarks = cache.norm_landmarks;
        if (normLandmarks.isEmpty()) {
            continue;
        }

        const HandStateForAlg* overlayHandState =
                isRight ? (frame.has_right ? &frame.right : nullptr)
                        : (frame.has_left ? &frame.left : nullptr);
        if (!overlayHandState || overlayHandState->Status == 0) {
            continue;
        }
        const bool pinchActive =
                overlayHandState &&
                overlayHandState->ClickType == (int16_t)ClickType::pinchClick;
        const float pinchStrength =
                overlayHandState ? overlayHandState->PinchStrength[0] : 0.0f;
        // Keep runtime depth aligned with the side currently used by overlay rendering.
        const double overlayDepth = isRight ? mPrevDepthRight : mPrevDepthLeft;
        if (isRight) {
            HandRuntimeConfig::setPointerDepthRight(overlayDepth);
        } else {
            HandRuntimeConfig::setPointerDepthLeft(overlayDepth);
        }
        HandSkeletonOverlayMessage message;
        message.normalizedLandmarks = normLandmarks;
        message.isRight = isRight;
        message.timestampMs = data.timestamp_ms;
        message.pinchActive = pinchActive;
        message.pinchStrength = pinchStrength;
        message.gazeDrawable = isRight ? mRightGazeDrawable
                                       : mLeftGazeDrawable;
        emit skeletonOverlayPoints(message);
    }

    // Explicitly clear a dead-zone hand only after its send grace period
    // expires instead of waiting for the UI-side landmark timeout.
    if (mLeftDebugLandmarksVisible && !leftDebugLandmarksVisible) {
        emit rawDebugLandmarksReady({}, 1.0f, false);
    }
    if (mRightDebugLandmarksVisible && !rightDebugLandmarksVisible) {
        emit rawDebugLandmarksReady({}, 1.0f, true);
    }
    mLeftDebugLandmarksVisible = leftDebugLandmarksVisible;
    mRightDebugLandmarksVisible = rightDebugLandmarksVisible;
}

// Main result-processing entry: reuse dropout frame if possible, otherwise build a new one.
void HandTrackingManager::ProcessData(const HandTrackingManager::HandResultData& data) {
    // Camera input stops at captureLoop on focus loss. Keep this guard for
    // in-flight callbacks, while diagnostic video remains focus-independent.
    if (!HandRuntimeConfig::isEmulatorWindowFocused() &&
        !HandDiagnosticsConfig::isVideoInputEnabled()) {
        if (HandDiagnosticsConfig::isPipelineLatencyStatsEnabled()) {
            HandDiagnosticsLogger::discardPipelineFrame(data.timestamp_ms);
        }
        return;
    }
    if (data.frame_width > 0 && data.frame_height > 0) {
        const bool cameraFrameSizeChanged =
                data.frame_width != mLastNotifiedCameraFrameWidth ||
                data.frame_height != mLastNotifiedCameraFrameHeight;
        if (cameraFrameSizeChanged) {
            mLastNotifiedCameraFrameWidth = data.frame_width;
            mLastNotifiedCameraFrameHeight = data.frame_height;
            HandRuntimeConfig::setSourceSize(data.frame_width,
                                             data.frame_height);
            emit cameraFrameSizeReady(data.frame_width,
                                      data.frame_height);
        }
    }
    ++mTemporalFrameIndex;
    HandFrameWire frame{};
    frame.ts_ms = data.timestamp_ms;

    if (hasDuplicateHandednessInFrame(data)) {
        if (HandDiagnosticsConfig::isPipelineLatencyStatsEnabled()) {
            HandDiagnosticsLogger::discardPipelineFrame(data.timestamp_ms);
        }
        return;
    }
    BuildHandFrame(data, &frame);
    updateHostIdleInhibitionForFrame(frame, mMinAcceptedTimestampMs);
    LogFrameIfNeeded(frame);
    mLastFrameWire = frame;
    SendToGuestFrameIfNeeded(frame);
    SendOverlayIfNeeded(data, frame);
    UpdatePreviewWindow(data, frame);
}
