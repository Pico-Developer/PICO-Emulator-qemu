#ifndef SYNTHETIC_HAND_INPUT_H
#define SYNTHETIC_HAND_INPUT_H

#if ENABLE_HANDTRACKING
#include "android/skin/qt/handtracking/HandAlgWire.h"

#include <QElapsedTimer>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QPointF>
#include <QPointer>
#include <QQuaternion>
#include <QSize>
#include <QStringList>
#include <QTimer>
#include <QVector>
#include <QVector3D>

#include <array>
#include <memory>

class EmulatorQtWindow;
class PicoUiCommandHandle;

// Runtime ownership, sampling, submission and release of synthetic input.
class SyntheticHandInput : public QObject {
public:
    enum class Gesture {
        Open,
        Pinch,
        Release,
    };

    enum class SequenceStage {
        Idle,
        Running,
        Releasing,
        Completed,
        Failed,
    };

    struct JointPose {
        QVector3D position;
        QQuaternion rotation;
    };
    using JointPoses = std::array<JointPose, Hand_MaxBones>;

    struct RootTransform {
        QVector3D translation;
        QQuaternion rotation;
        int pivotJoint = 1;
    };

    struct Keyframe {
        int atMs = 0;
        QPointF normalizedPosition{0.5, 0.5};
        float depthMeters = 0.5f;
        Gesture gesture = Gesture::Open;
        // Shared immutable keyframe data; sampling writes only currentJoints.
        std::shared_ptr<const JointPoses> joints;
        RootTransform rootTransform;
    };

    struct Track {
        bool rightHand = true;
        QVector<Keyframe> keyframes;
        std::shared_ptr<const JointPoses> referenceSkeleton;
        QString referencePoseId;
        QString referenceVersion;
    };

    struct GazeKeyframe {
        int atMs = 0;
        QPointF normalizedPosition{0.5, 0.5};
        float depthMeters = 2.0f;
    };

    struct TrackedHandState {
        bool active = false;
        bool rightHand = true;
        Gesture gesture = Gesture::Release;
        QPointF normalizedPosition{0.5, 0.5};
        float depthMeters = 0.5f;
        bool customJoints = false;
    };

    struct SequenceAction {
        quint64 actionId = 0;
        SequenceStage stage = SequenceStage::Idle;
        int elapsedMs = 0;
        int durationMs = 0;
        int trackCount = 0;
        QString trajectory;
        bool customJoints = false;
        bool gaze = false;
        QString gazeFollow;
        QString error;
        QString endReason;
        QStringList cleanupErrors;
        QJsonObject diagnostics;
        QJsonArray referenceSkeletons;
        // Coarse host-side timing for aligning captures with the action.  These
        // are Host apply instants only; Guest/ROM delivery latency is excluded.
        qint64 startedHostMs = 0;
        int appliedKeyframeCount = 0;
        int lastKeyframeTimelineMs = -1;
        qint64 lastKeyframeApplyHostMs = 0;
    };

    struct State {
        bool active = false;
        bool rightHand = true;
        Gesture gesture = Gesture::Release;
        QPointF normalizedPosition{0.5, 0.5};
        float depthMeters = 0.5f;
        int leaseRemainingMs = 0;
        bool sequenceActive = false;
        QVector<TrackedHandState> hands;
        SequenceAction sequenceAction;
        QString error;
    };

    SyntheticHandInput(EmulatorQtWindow* emulatorWindow,
                       PicoUiCommandHandle* commandHandle);
    ~SyntheticHandInput() override;

    bool setGaze(const QPointF& position,
                 float depthMeters,
                 int leaseMs,
                 QString* error);
    bool releaseGaze(QString* error);
    QJsonObject gazeState() const;
    bool inputActive() const { return mActive; }
    bool gazeActive() const { return mGazeActive; }
    bool setGesture(bool rightHand,
                    Gesture gesture,
                    const QPointF& normalizedPosition,
                    float depthMeters,
                    int leaseMs,
                    QString* error,
                    std::shared_ptr<const JointPoses> customJoints = nullptr);
    bool release(bool rightHand, QString* error);
    bool startSequence(const QVector<Track>& tracks,
                       const QString& trajectory,
                       const QVector<GazeKeyframe>& gaze,
                       const QString& gazeFollow,
                       quint64* actionId,
                       QString* error,
                       double playbackRate = 1.0,
                       bool recordDiagnostics = false);
    bool sequenceAction(quint64 actionId, SequenceAction* action) const;
    bool stopAction(quint64 actionId, QString* error);
    static bool validateSequence(const QVector<Track>& tracks, QString* error);
    void stop();
    State state() const;

private:
    enum class InputMode {
        None,
        Gaze,
        Gesture,
        Sequence,
    };

    struct RuntimeTrack {
        Track track;
        TrackedHandState current;
        JointPoses currentJoints;
        int segmentIndex = 1;
        int nextTimingKeyframeIndex = 1;
        int releaseFramesSent = 0;
    };

    bool begin(QString* error);
    bool eventFilter(QObject* watched, QEvent* event) override;
    bool sendGazeFrame(QString* error);
    bool sendGazeFrameForTarget(const QVector3D& target, QString* error);
    bool indexTipTarget(const HandFrameWire& frame,
                        QVector3D* target,
                        QString* error) const;
    void acquireGaze();
    void sampleGaze(int elapsedMs);
    void finishGaze();
    bool sendCurrentFrame(QString* error);
    bool sendFrame(const HandFrameWire& frame, QString* error);
    void recordHandSubmission(const HandFrameWire& frame, bool submitted,
                              const QString& error);
    QJsonObject sequenceDiagnostics() const;
    bool beginRelease(QString* error);
    bool validateSequenceRuntime(QString* error) const;
    bool validateSequenceTiming(int elapsedMs, QString* error) const;
    bool sendSequenceFrame(int elapsedMs, QString* error);
    bool sampleSequenceTrack(RuntimeTrack* track, int elapsedMs, QString* error);
    int nextSequenceFrameDelay(int elapsedMs) const;
    bool sequenceTracksReleased() const;
    void failSequence(const QString& error);
    void finishSequence(bool completed, const QString& error);
    void rememberSequenceResult();
    void advanceSequenceActionId();
    void finishRelease();
    void onFrameTimer();
    void setRuntimeHandtrackingSuppressed(bool suppressed);
    HandFrameWire buildFrame(Gesture gesture) const;
    HandFrameWire buildSequenceFrame() const;
    HandFrameWire buildSequenceReleaseFrame() const;
    HandFrameWire buildBlankFrame() const;
    HandStateForAlg buildHandState(bool rightHand,
                                   Gesture gesture,
                                   const QPointF& normalizedPosition,
                                   float depthMeters,
                                   qint64 timestampMs,
                                   const JointPoses* joints = nullptr) const;
    SequenceAction currentSequenceAction() const;

    QPointer<EmulatorQtWindow> mEmulatorWindow;
    QPointer<PicoUiCommandHandle> mCommandHandle;
    QTimer mFrameTimer;
    QElapsedTimer mLeaseClock;
    QElapsedTimer mSequenceClock;
    InputMode mMode = InputMode::None;
    bool mActive = false;
    bool mRightHand = true;
    Gesture mGesture = Gesture::Release;
    // Optional exact 26-joint pose for the immediate set_synthetic_hand_frame
    // lease path. Null keeps the preset open/pinch offsets used by
    // set_hand_gesture. Cleared whenever the gesture lease is released.
    std::shared_ptr<const JointPoses> mGestureJoints;
    QPointF mNormalizedPosition{0.5, 0.5};
    QSize mViewportSize;
    float mDepthMeters = 0.5f;
    int mLeaseMs = 0;
    int mReleaseFramesRemaining = 0;
    QVector<RuntimeTrack> mSequenceTracks;
    SequenceStage mSequenceStage = SequenceStage::Idle;
    quint64 mSequenceActionId = 0;
    int mSequenceElapsedMs = 0;
    // Agent-facing rate control: wall-clock sequence progress is multiplied by
    // this so callers can request deterministic slow motion (<1) / fast (>1).
    double mSequencePlaybackRate = 1.0;
    int mSequenceDurationMs = 0;
    int mSequenceTrackCount = 0;
    qint64 mSequenceStartedHostMs = 0;
    int mSequenceAppliedKeyframeCount = 0;
    int mSequenceLastKeyframeTimelineMs = -1;
    qint64 mSequenceLastKeyframeApplyHostMs = 0;
    QString mSequenceTrajectory;
    bool mSequenceCustomJoints = false;
    bool mSequenceHasGaze = false;
    QString mSequenceGazeFollow;
    bool mGazeActive = false;
    QPointF mGazePosition{0.5, 0.5};
    float mGazeDepthMeters = 2.0f;
    QElapsedTimer mGazeLeaseClock;
    int mGazeLeaseMs = 0;
    QVector<GazeKeyframe> mGazeKeyframes;
    QString mSequenceError;
    QString mSequenceEndReason;
    QStringList mSequenceCleanupErrors;
    bool mRecordDiagnostics = false;
    int mSendAttempts = 0;
    int mSubmittedFrames = 0;
    int mLocalSendFailures = 0;
    qint64 mLastSubmitNs = -1;
    qint64 mMaxSubmitGapNs = 0;
    QJsonArray mSendDetails;
    QJsonArray mSequenceReferenceSkeletons;
    bool mSendDetailsTruncated = false;
    QHash<quint64, SequenceAction> mSequenceHistory;
    QList<quint64> mSequenceHistoryOrder;
    QString mLastError;
};

namespace synthetic_hand {

QString syntheticGestureName(SyntheticHandInput::Gesture gesture);
bool syntheticGestureFromName(const QString& name,
                              SyntheticHandInput::Gesture* gesture);

}  // namespace synthetic_hand

#endif  // ENABLE_HANDTRACKING

#endif  // SYNTHETIC_HAND_INPUT_H
