#pragma once

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <QObject>
#include <QMetaType>
#include <QString>
#include <QByteArray>
#include <QVector>
#include <QVector3D>
#include <QPointF>
#include <QLibrary>
#include <QMutex>

#include "android/utils/debug.h"
#include "android/skin/qt/pico-common.h"
#include "android/cmdline-option.h"
#include "android/console.h"
#include "android/camera/camera-capture.h"

#include "android/skin/qt/handtracking/HandAlgParms.h"
#include "android/skin/qt/handtracking/HandAlgWire.h"
#include "android/skin/qt/handtracking/HandDataProcessor.h"
#include "android/skin/qt/handtracking/PinchClassifier.h"
#include "android/skin/qt/handtracking/HandRuntimeConfig.h"
#include "android/skin/qt/handtracking/utils/FingerMotionGate.h"
#include "android/skin/qt/handtracking/HandOneEuroFilter.h"

// MediaPipe C API Forward Declarations
struct HandLandmarkerOptions;
struct HandLandmarkerResult;
struct MpImageInternal;
typedef struct MpImageInternal* MpImagePtr;
struct ImageProcessingOptions;
class HandPreviewWindow;

typedef struct MpHandLandmarkerInternal* MpHandLandmarkerPtr;
typedef void (*MpHandLandmarkerResultCallback)(int status, const HandLandmarkerResult* result, MpImagePtr image, int64_t timestamp_ms);

struct HandSkeletonOverlayMessage {
    QVector<QVector3D> normalizedLandmarks;
    bool isRight = false;
    qint64 timestampMs = 0;
    bool pinchActive = false;
    float pinchStrength = 0.0f;
    bool gazeDrawable = false;
};

Q_DECLARE_METATYPE(HandSkeletonOverlayMessage)

class HandTrackingManager : public QObject {
    Q_OBJECT
public:
    /**
     * @brief Constructs a HandTrackingManager instance.
     * @param parent The parent QObject for memory management.
     */
    explicit HandTrackingManager(QObject* parent = nullptr);

    /**
     * @brief Destroys the HandTrackingManager and releases resources.
     */
    ~HandTrackingManager();

    /**
     * @brief Starts the hand tracking pipeline, including camera capture and MediaPipe inference.
     */
    void start();

    /**
     * @brief Stops the hand tracking pipeline and cleans up resources.
     */
    void stop();

    /**
     * @brief Notifies the capture loop that emulator window focus changed.
     *
     * Sustained focus loss releases only the camera device after a short delay;
     * MediaPipe models stay loaded until stop() tears down the full pipeline.
     */
    void onEmulatorWindowFocusChanged();

    /**
     * @brief Checks if the hand tracking manager is currently running.
     * @return true if the tracking loop is active, false otherwise.
     */
    bool isRunning() const;

    /**
     * @brief Structure to hold hand tracking result data from MediaPipe.
     */
    struct HandResultData {
        std::vector<std::vector<std::array<float,3>>> hands_world_landmarks;  ///< World coordinates of hand landmarks
        std::vector<std::string> handedness_list;                              ///< Left/Right hand classification
        std::vector<float> handedness_score_list;                              ///< MediaPipe handedness confidence score
        std::vector<QVector<QVector3D>> hands_norm_landmarks;                  ///< Normalized 3D hand landmarks
        QByteArray rgba_frame;                                                 ///< RGBA camera frame data
        int frame_width = 0;                                                   ///< Frame width in pixels
        int frame_height = 0;                                                  ///< Frame height in pixels
        qint64 timestamp_ms;                                                   ///< Frame timestamp in milliseconds
        int missing_frames_before = 0;                                         ///< Number of consecutive frames with no hand detected
    };

signals:
    /**
     * @brief Emitted when hand state wire data is ready for guest consumption.
     * @param bytes Serialized hand state data.
     */
    void handStateWireReady(const QByteArray& bytes);

    /**
     * @brief Emitted to provide hand skeleton overlay data for visualization.
     */
    void skeletonOverlayPoints(const HandSkeletonOverlayMessage& message);

    void rawDebugLandmarksReady(const QVector<QVector3D>& normalized_landmarks,
                                float handedness_score,
                                bool isRight);

    void cameraFrameSizeReady(int frame_width, int frame_height);

    /**
     * @brief Emitted when the preview window is closed by the user.
     */
    void windowClosedByUser();

    /**
     * @brief Emitted when the hand tracking manager starts successfully.
     */
    void started();

    /**
     * @brief Emitted when the hand tracking manager stops.
     */
    void stopped();

    /**
     * @brief Emitted when an error occurs during hand tracking.
     * @param message Error description.
     */
    void error(const QString& message);

private:
    /// Timestamp until which pinch should be forced active (for left/right hand)
    qint64 mLeftClickPulseForcePinchUntilMs = -1;
    qint64 mRightClickPulseForcePinchUntilMs = -1;
    Vect_f mLeftGuestDragStartRaw{};
    Vect_f mRightGuestDragStartRaw{};
    Vect_f mLeftGuestDragStartOut{};
    Vect_f mRightGuestDragStartOut{};
    bool mLeftGuestDragInitialized = false;
    bool mRightGuestDragInitialized = false;

    /// Main capture loop that runs in a separate thread to process camera frames.
    void captureLoop();
    bool shouldResumeCaptureAfterFocusLoss() const;
    void resetInputTemporalState();
    bool createMainLandmarker();
    bool recreateMainLandmarker();

    /**
     * @brief Static callback invoked by MediaPipe when hand detection results are available.
     * @param status Detection status code.
     * @param result Pointer to hand landmarker results.
     * @param image Pointer to the input image.
     * @param timestamp_ms Timestamp of the frame in milliseconds.
     */
    static void resultCallback(int status, const HandLandmarkerResult* result, MpImagePtr image, int64_t timestamp_ms);

    /**
     * @brief Processes hand tracking result data and builds the output frame.
     * @param data The hand result data from MediaPipe detection.
     */
    void ProcessData(const HandResultData& data);

    /**
     * @brief Applies the pinch classifier to determine pinch gesture state.
     * @param handState The hand state to update with pinch information.
     * @param isRightHand true if processing right hand, false for left hand.
     * @param data The current hand result data.
     * @param normLandmarks Normalized hand landmarks.
     */
    void applyPinchClassifier(HandStateForAlg& handState,
                              bool isRightHand,
                              const HandResultData& data,
                              const QVector<QVector3D>& normLandmarks);

    /**
     * @brief Resets the pinch output state for a hand.
     * @param handState The hand state to reset.
     */
    void ResetPinchOutput(HandStateForAlg& handState) const;

    /**
     * @brief Checks if the pinch classifier has sufficient input data to make a decision.
     * @param isRightHand true if checking right hand, false for left hand.
     * @param data The current hand result data.
     * @param handState The current hand state.
     * @return true if the classifier input is ready, false otherwise.
     */
    bool IsPinchClassifierInputReady(bool isRightHand,
                                     const HandResultData& data,
                                     HandStateForAlg& handState) const;

    /**
     * @brief Calculates the palm reference normalization value for gesture detection.
     * @param normLandmarks Normalized hand landmarks.
     * @return The calculated palm reference norm value.
     */
    float CalculatePalmReferenceNorm(const QVector<QVector3D>& normLandmarks) const;

    /**
     * @brief Checks the finger motion gate to determine if movement is significant enough for pinch.
     * @param isRightHand true if checking right hand, false for left hand.
     * @param normLandmarks Normalized hand landmarks.
     * @param palmRefNorm The palm reference normalization value.
     * @param timestampMs Current frame timestamp.
     * @param alreadyPinching Output parameter indicating if already in pinch state.
     * @return true if motion gate is passed, false otherwise.
     */
    bool CheckMotionGate(bool isRightHand,
                         const QVector<QVector3D>& normLandmarks,
                         float palmRefNorm,
                         qint64 timestampMs,
                         bool* alreadyPinching);

    /**
     * @brief Checks the Z-axis gate for pinch detection based on depth.
     * @param isRightHand true if checking right hand, false for left hand.
     * @param normLandmarks Normalized hand landmarks.
     * @param alreadyPinching Whether the hand is already in pinch state.
     * @return true if Z gate is passed, false otherwise.
     */
    bool CheckZGate(bool isRightHand,
                    const QVector<QVector3D>& normLandmarks,
                    bool alreadyPinching) const;

    /**
     * @brief Updates the effective pinch result combining classifier output and pulse state.
     * @param isRightHand true if updating right hand, false for left hand.
     * @param result The pinch classifier result.
     * @param effectivePinching Output: final pinch active state.
     * @param effectiveDragging Output: final dragging state.
     * @param effectiveStrength Output: final pinch strength value.
     */
    void UpdateEffectivePinchResult(bool isRightHand,
                                    const PinchClassifier::Result& result,
                                    bool* effectivePinching,
                                    bool* effectiveDragging,
                                    float* effectiveStrength);

    /**
     * @brief Applies click pulse state to extend pinch duration for click gestures.
     * @param isRightHand true if applying to right hand, false for left hand.
     * @param data The current hand result data.
     * @param result The pinch classifier result.
     * @param effectiveDragging Current dragging state.
     * @param effectivePinching Output: updated pinch active state.
     * @param effectiveStrength Output: updated pinch strength.
     */
    void ApplyClickPulseState(bool isRightHand,
                              const HandResultData& data,
                              const PinchClassifier::Result& result,
                              bool effectiveDragging,
                              bool* effectivePinching,
                              float* effectiveStrength);

    /**
     * @brief Fills the pinch output state into the hand state structure.
     * @param handState Pointer to the hand state to update.
     * @param effectivePinching Whether pinch is effectively active.
     * @param effectiveStrength The effective pinch strength value.
     */
    void FillPinchOutput(HandStateForAlg* handState,
                         bool effectivePinching,
                         float effectiveStrength) const;

    /**
     * @brief Gets or creates the hand preview window for visualization.
     * @return Pointer to the preview window instance.
     */
    HandPreviewWindow* GetOrCreatePreviewWindow();

    /**
     * @brief Updates the preview window with the latest frame data.
     * @param data The hand result data.
     * @param currentFrame The current hand frame wire data.
     */
    void UpdatePreviewWindow(const HandResultData& data,
                             const HandFrameWire& currentFrame);

    /**
     * @brief Holds the last pinching output for hands that are temporarily missing.
     * @param data The current hand result data.
     * @param frame Output frame built from currently accepted hands.
     */
    void ApplyMissingHandPinchHold(const HandResultData& data,
                                   bool suppressLeftPinchHold,
                                   bool suppressRightPinchHold,
                                   HandFrameWire* frame);

    /**
     * @brief Starts or clears the dead-zone send grace period for one hand.
     * @param canStartGracePeriod Whether this hand was accepted before leaving
     *        the MediaPipe accept area.
     * @return true when the current out-of-area frame may still be processed.
     */
    bool UpdateDeadZoneSendState(bool isRightHand,
                                 bool isInDeadZone,
                                 bool canStartGracePeriod,
                                 qint64 timestampMs);

    /**
     * @brief Advances an active dead-zone grace period for a hand that was not
     *        detected in the current callback.
     */
    void ExpireDeadZoneSendStateIfNeeded(bool isRightHand,
                                         qint64 timestampMs);

    /**
     * @brief Fills one missing hand slot from the previous pinching output.
     * @param data The current hand result data.
     * @param isRightHand true for right hand, false for left hand.
     * @param handState Output hand state to populate when hold is active.
     * @return true if a held pinch state was written.
     */
    bool TryFillMissingHandPinchHold(const HandResultData& data,
                                     bool isRightHand,
                                     HandStateForAlg* handState);

    /**
     * @brief Clears pinch-related runtime state for one hand.
     * @param isRightHand true for right hand, false for left hand.
     */
    void ResetPinchRuntimeState(bool isRightHand);

    /**
     * @brief Extracts raw hand landmarks from MediaPipe results and applies temporal smoothing.
     * @param data The hand result data.
     * @param handIndex Index of the hand to process.
     * @param timestampMs Current frame timestamp in milliseconds.
     * @param missingFramesBefore Number of consecutive frames without hand detection.
     * @param allowOutsideAcceptArea Whether the current out-of-area frame is
     *        still within the dead-zone send grace period.
     * @param handedness Output: the host-side handedness string.
     * @param isRightHand Output: whether this is the right hand.
     * @param rawNormLandmarks Output: raw normalized landmarks before smoothing.
     * @param normLandmarks Output: smoothed normalized landmarks.
     * @param worldLandmarks Output: smoothed world coordinate landmarks.
     * @return true if hand input was successfully built and smoothed, false otherwise.
     */
    bool ExtractAndSmoothHandLandmarks(const HandResultData& data,
                                       size_t handIndex,
                                       qint64 timestampMs,
                                       int missingFramesBefore,
                                       bool allowOutsideAcceptArea,
                                       QString* handedness,
                                       bool* isRightHand,
                                       QVector<QVector3D>* rawNormLandmarks,
                                       QVector<QVector3D>* normLandmarks,
                                       std::vector<std::array<float, 3>>* worldLandmarks);

    /**
     * @brief Runs the second-pass hand verifier on an expanded hand crop.
     * @param frameRgba Full RGBA frame copied from MediaPipe callback.
     * @param frameWidth Frame width in pixels.
     * @param frameHeight Frame height in pixels.
     * @param landmarks Raw normalized landmarks from the first pass.
     * @return true if the verifier detects a hand inside the crop.
     */
    bool VerifyHandWithCrop(const QByteArray& frameRgba,
                            int frameWidth,
                            int frameHeight,
                            const QVector<QVector3D>& landmarks);

    /**
     * @brief Applies the Python demo temporal gate before accepting a raw hand.
     * @param handedness Host-side handedness string.
     * @param rawNormLandmarks Raw normalized landmarks from MediaPipe.
     * @param data Current frame data, including callback image for verification.
     * @return true when the hand can enter the downstream wire/pinch pipeline.
     */
    bool PassTemporalHandGate(const QString& handedness,
                              const QVector<QVector3D>& rawNormLandmarks,
                              const HandResultData& data);

    /**
     * @brief Updates the pointer finger depth value for pinch detection.
     * @param isRightHand true if updating right hand, false for left hand.
     * @param normLandmarks Normalized hand landmarks.
     * @param worldLandmarks World coordinate hand landmarks.
     * @return The updated depth value in meters.
     */
    float UpdatePointerDepth(bool isRightHand,
                             const QVector<QVector3D>& normLandmarks,
                             const std::vector<std::array<float, 3>>& worldLandmarks);

    /**
     * @brief Merges tracked hand data into the output frame structure.
     * @param data The hand result data.
     * @param handedness The host-side handedness string.
     * @param rawNormLandmarks Raw normalized landmarks.
     * @param normLandmarks Processed normalized landmarks.
     * @param worldLandmarks World coordinate landmarks.
     * @param depthMeters Pointer finger depth in meters.
     * @param frame Output: the frame to populate.
     */
    void MergeTrackedHandFrame(const HandResultData& data,
                               const QString& handedness,
                               const QVector<QVector3D>& rawNormLandmarks,
                               const QVector<QVector3D>& normLandmarks,
                               const std::vector<std::array<float, 3>>& worldLandmarks,
                               float depthMeters,
                               HandFrameWire* frame,
                               const HandProcessorDiagnosticsContext*
                                       diagnostics = nullptr);

    /**
     * @brief Builds the complete hand frame from detection results.
     * @param data The hand result data from MediaPipe.
     * @param frame Output: the built hand frame.
     */
    void BuildHandFrame(const HandResultData& data,
                        HandFrameWire* frame);

    /**
     * @brief Logs frame data for debugging if logging is enabled.
     * @param frame The hand frame to potentially log.
     */
    void LogFrameIfNeeded(const HandFrameWire& frame) const;

    /**
     * @brief Stabilizes hand identity across frames using position consistency
     *        and enforces minimum frame counts for single-hand detection.
     * @param frame Input frame to stabilize (may be modified in place).
     * @return Stabilized hand frame.
     */
    HandFrameWire StabilizeHandIdentity(const HandFrameWire& frame);

    /**
     * @brief Fills a missing hand state with zero/collapsed pose values
     *        so the guest does not receive stale last-frame data.
     * @param handState Pointer to the hand state to zero out.
     * @param isRightHand true if this is the right hand slot.
     */
    static void ClearMissingHandState(HandStateForAlg* handState, bool isRightHand);

    void applyGuestDragSensitivity(HandStateForAlg* handState, bool isRight);

    /**
     * @brief Sends frame data to the guest emulator if needed.
     * @param frame The hand frame to send.
     */
    void SendToGuestFrameIfNeeded(const HandFrameWire& frame);

    /**
     * @brief Sends skeleton overlay data for visualization if needed.
     * @param data The hand result data.
     * @param frame The current hand frame.
     */
    void SendOverlayIfNeeded(const HandResultData& data,
                             const HandFrameWire& frame);

    /**
     * @brief Loads the MediaPipe hand landmarker shared library.
     * @param libPath Path to the shared library file.
     * @return true if library was loaded successfully, false otherwise.
     */
    bool loadLibrary(const QString& libPath);

    /**
     * @brief Unloads the MediaPipe shared library and releases resources.
     */
    void unloadLibrary();

    bool selectDefaultCamera();
    bool openCameraDevice(int width, int height, bool reportErrors = false);
    void closeCameraDevice();

    float mPrevDepthLeft{0};
    float mPrevDepthRight{0};
    bool mLeftGazeDrawable = false;
    bool mRightGazeDrawable = false;
    bool mLeftDebugLandmarksVisible = false;
    bool mRightDebugLandmarksVisible = false;
    HandFrameWire mLastFrameWire;
    bool mLastFrameBothHandsBlank = false;
    int mLastNotifiedCameraFrameWidth = 0;
    int mLastNotifiedCameraFrameHeight = 0;
    HandPreviewWindow* mPreviewWindow = nullptr;

    struct RawHandCache {
        bool valid = false;
        qint64 timestamp_ms = 0;
        QVector<QVector3D> norm_landmarks;
        std::vector<std::array<float,3>> world_landmarks;
    };
    RawHandCache mLastRawLeft;
    RawHandCache mLastRawRight;

    struct MissingHandPinchHoldState {
        bool active = false;
        qint64 start_ms = 0;
    };
    MissingHandPinchHoldState mLeftMissingPinchHold;
    MissingHandPinchHoldState mRightMissingPinchHold;

    struct DeadZoneSendState {
        bool active = false;
        bool expired = false;
        qint64 start_ms = 0;
    };
    DeadZoneSendState mLeftDeadZoneSendState;
    DeadZoneSendState mRightDeadZoneSendState;

    // Per-handedness state for the temporal hand gate. This mirrors the Python
    // demo: cache the last verified wrist, reuse verification while the wrist
    // stays nearby, and require a new candidate to be verified for several
    // consecutive frames before it becomes visible downstream.
    struct HandTemporalState {
        // Whether prev_wrist contains a usable normalized image-space wrist.
        bool has_prev_wrist = false;
        // Last wrist position from the first-pass landmarks, in normalized 2D
        // frame coordinates.
        QPointF prev_wrist;
        // Gate frame index when this hand label was last observed.
        qint64 last_seen_frame = -9999;
        // True only after the latest accepted verifier or cache decision.
        bool last_verified = false;
        // True after the candidate has passed the required appearance streak.
        bool visible = false;
        // Consecutive verified frames for a candidate that has not become
        // visible yet.
        int appear_streak = 0;
    };
    HandTemporalState mTemporalLeft;
    HandTemporalState mTemporalRight;
    qint64 mTemporalFrameIndex = 0;
    HandOneEuroFilter mLeftHandFilter;
    HandOneEuroFilter mRightHandFilter;
    std::unique_ptr<PinchClassifier> mPinchClassifier;
    PinchClassifier::State mLeftPinchState;
    PinchClassifier::State mRightPinchState;
    float mLastPinchDNormLeft{0.0f};
    float mLastPinchDNormRight{0.0f};
    FingerMotionGate mLeftMotionGate;
    FingerMotionGate mRightMotionGate;

    std::atomic<bool> mRunning{false};
    std::atomic<int64_t> mMinAcceptedTimestampMs{0};
    std::thread mCaptureThread;
    std::mutex mFocusMutex;
    std::condition_variable mFocusChanged;
    std::atomic<int64_t> mFocusRestoreSeq{0};
    // Protects backend open/stop/close calls so the UI-thread shutdown path
    // cannot race with capture-thread focus-loss teardown on mCamera lifetime.
    std::mutex mCameraMutex;
    std::atomic<CameraDevice*> mCamera{nullptr};
    std::string mCameraDeviceName;
    int mCameraInputChannel{0};
    uint32_t mCameraPixelFormat{V4L2_PIX_FMT_ARGB32};
    std::string mCameraDirection{"front"};

    QLibrary mLib;
#ifdef _WIN32
    void* mNativeLibHandle{nullptr};
#endif
    MpHandLandmarkerPtr mLandmarker{nullptr};
    MpHandLandmarkerPtr mVerifierLandmarker{nullptr};
    QByteArray mLandmarkerModelPathUtf8;

    // C API Pointers
    int (*f_MpHandLandmarkerCreate)(HandLandmarkerOptions*, MpHandLandmarkerPtr*, char**) = nullptr;
    // Synchronous IMAGE-mode inference used by the second-pass crop verifier.
    int (*f_MpHandLandmarkerDetectImage)(MpHandLandmarkerPtr, MpImagePtr, const ImageProcessingOptions*, HandLandmarkerResult*, char**) = nullptr;
    int (*f_MpHandLandmarkerDetectAsync)(MpHandLandmarkerPtr, MpImagePtr, const ImageProcessingOptions*, int64_t, char**) = nullptr;
    // Releases heap allocations owned by a HandLandmarkerResult returned from
    // DetectImage/DetectForVideo. It does not close the landmarker instance.
    void (*f_MpHandLandmarkerCloseResult)(HandLandmarkerResult*) = nullptr;
    int (*f_MpHandLandmarkerClose)(MpHandLandmarkerPtr, char**) = nullptr;
    int (*f_MpImageCreateFromUint8Data)(int, int, int, const uint8_t*, int, MpImagePtr*, char**) = nullptr;
    int (*f_MpImageDataUint8)(MpImagePtr, const uint8_t**, char**) = nullptr;
    int (*f_MpImageGetWidth)(MpImagePtr) = nullptr;
    int (*f_MpImageGetHeight)(MpImagePtr) = nullptr;
    void (*f_MpImageFree)(MpImagePtr) = nullptr;

    static HandTrackingManager* sInstance; // for callback routing
};
