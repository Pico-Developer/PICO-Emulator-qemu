#include "android/skin/qt/hand-input/synthetic-hand-input.h"

#if ENABLE_HANDTRACKING
#include "android/console.h"
#include "android/skin/qt/emulator-qt-window.h"
#include "android/skin/qt/handtracking/HandRuntimeConfig.h"
#include "android/skin/qt/pico-eyehand-simulator.h"
#include "android/skin/qt/pico-hmd-simulator.h"
#include "android/skin/qt/pico-ui-command-handle.h"
#include "android/skin/qt/hand-input/synthetic-hand-constants.h"
#include "android/skin/qt/hand-input/synthetic-hand-pose.h"

#include <QApplication>
#include <QDateTime>
#include <QEvent>
#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

using namespace synthetic_hand;

namespace {

Pose_f makePose(const QVector3D& position, const QQuaternion& orientation) {
    return {
            {orientation.x(), orientation.y(), orientation.z(),
             orientation.scalar()},
            {position.x(), position.y(), position.z()},
    };
}

void clearHandState(HandStateForAlg* handState, bool rightHand) {
    if (!handState) {
        return;
    }
    *handState = {};
    handState->HandType = rightHand ? HandRight : HandLeft;
    handState->HandConfidence = confidence_LOW;
    handState->ClickType = static_cast<int16_t>(ClickType::nullClick);
    handState->RootPose.pose.Orientation.w = 1.0f;
    handState->PointerPose.Orientation.w = 1.0f;
    handState->AimPoseOpenxr.Orientation.w = 1.0f;
    handState->PokePoseOpenxr.Orientation.w = 1.0f;
    handState->GripPoseOpenxr.Orientation.w = 1.0f;
    handState->GripSurfacePoseOpenxr.Orientation.w = 1.0f;
    for (int index = 0; index < Hand_MaxBones; ++index) {
        handState->BonePose[index].pose.Orientation.w = 1.0f;
    }
    for (int index = 0; index < Hand_Pinch_Num; ++index) {
        handState->PinchPoseOpenxr[index].Orientation.w = 1.0f;
    }
}

}  // namespace

namespace synthetic_hand {

QString syntheticGestureName(SyntheticHandInput::Gesture gesture) {
    switch (gesture) {
        case SyntheticHandInput::Gesture::Open:
            return "open";
        case SyntheticHandInput::Gesture::Pinch:
            return "pinch";
        case SyntheticHandInput::Gesture::Release:
            return "release";
    }
    return "release";
}

bool syntheticGestureFromName(const QString& name,
                              SyntheticHandInput::Gesture* gesture) {
    if (name == "open") {
        *gesture = SyntheticHandInput::Gesture::Open;
        return true;
    }
    if (name == "pinch") {
        *gesture = SyntheticHandInput::Gesture::Pinch;
        return true;
    }
    if (name == "release") {
        *gesture = SyntheticHandInput::Gesture::Release;
        return true;
    }
    return false;
}

}  // namespace synthetic_hand

SyntheticHandInput::SyntheticHandInput(EmulatorQtWindow* emulatorWindow,
                                       PicoUiCommandHandle* commandHandle)
    : mEmulatorWindow(emulatorWindow), mCommandHandle(commandHandle) {
    mFrameTimer.setInterval(kSyntheticFrameIntervalMs);
    mFrameTimer.setTimerType(Qt::PreciseTimer);
    connect(&mFrameTimer, &QTimer::timeout, this,
            &SyntheticHandInput::onFrameTimer);
}

SyntheticHandInput::~SyntheticHandInput() {
    stop();
}

void SyntheticHandInput::setRuntimeHandtrackingSuppressed(bool suppressed) {
    if (!mEmulatorWindow) {
        return;
    }
    if (!suppressed &&
        (!mCommandHandle ||
         mCommandHandle->trackingMode() != TrackingMode::EYE_HAND_TRACKING)) {
        return;
    }
    mEmulatorWindow->setRuntimeHandtrackingSuppressed(suppressed);
}

bool SyntheticHandInput::begin(QString* error) {
    if (!mEmulatorWindow || !mCommandHandle) {
        *error = "synthetic hand input unavailable";
        return false;
    }
    if (!mCommandHandle->hmdSimulator() ||
        mEmulatorWindow->size().width() < 2 ||
        mEmulatorWindow->size().height() < 2) {
        *error = "synthetic hand viewport unavailable";
        return false;
    }
    if (mCommandHandle->trackingMode() != TrackingMode::EYE_HAND_TRACKING) {
        *error = "eye-hand tracking mode is not active";
        return false;
    }
    if (!getConsoleAgents() || !getConsoleAgents()->settings ||
        !getConsoleAgents()->settings->guest_boot_completed()) {
        *error = "guest is not boot completed";
        return false;
    }
    if (!getConsoleAgents()->picopipe) {
        *error = "guest hand tracking pipe unavailable";
        return false;
    }
    if (!mActive) {
        if (QGuiApplication::mouseButtons() != Qt::NoButton ||
            QGuiApplication::keyboardModifiers() != Qt::NoModifier) {
            *error = "release host mouse buttons and modifiers before "
                     "acquiring synthetic input";
            return false;
        }
        QEvent leave(QEvent::Leave);
        mCommandHandle->hmdSimulator()->handleQtLeaveEvent(&leave);
        qApp->installEventFilter(this);
        setRuntimeHandtrackingSuppressed(true);
        mActive = true;
    }
    return true;
}

bool SyntheticHandInput::eventFilter(QObject* watched, QEvent* event) {
    Q_UNUSED(watched);
    if (!mActive) {
        return false;
    }
    // Stop native mouse/keyboard paths before they can emit eye or hand data
    // that would interleave with the synthetic transaction.
    switch (event->type()) {
        case QEvent::MouseMove:
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonRelease:
        case QEvent::MouseButtonDblClick:
        case QEvent::Wheel:
        case QEvent::KeyPress:
        case QEvent::Shortcut:
        case QEvent::ShortcutOverride:
        case QEvent::TouchBegin:
        case QEvent::TouchUpdate:
        case QEvent::TouchEnd:
        case QEvent::Gesture:
        case QEvent::GestureOverride:
        case QEvent::NativeGesture:
        case QEvent::TabletMove:
        case QEvent::TabletPress:
        case QEvent::TabletRelease:
        case QEvent::TabletEnterProximity:
        case QEvent::TabletLeaveProximity:
            event->accept();
            return true;
        default:
            // Let key-up events balance keys pressed before input acquisition.
            return false;
    }
}

bool SyntheticHandInput::setGaze(const QPointF& position,
                                 float depthMeters,
                                 int leaseMs,
                                 QString* error) {
    if (mMode == InputMode::Sequence ||
        (mMode == InputMode::Gesture && mGesture == Gesture::Release)) {
        *error = "cannot replace gaze during a sequence or hand release";
        return false;
    }
    if (mActive && !validateSequenceRuntime(error)) {
        return false;
    }
    if (!begin(error)) {
        return false;
    }
    if (mMode == InputMode::None) {
        mMode = InputMode::Gaze;
        mViewportSize = mEmulatorWindow->size();
    }
    mGazePosition = position;
    mGazeDepthMeters = depthMeters;
    mGazeLeaseMs = leaseMs;
    mGazeLeaseClock.start();
    mLastError.clear();
    acquireGaze();
    if (!sendGazeFrame(error)) {
        mLastError = *error;
        stop();
        return false;
    }
    if (mMode == InputMode::Gaze) {
        mFrameTimer.start(kSyntheticFrameIntervalMs);
    }
    return true;
}

void SyntheticHandInput::acquireGaze() {
    mGazeActive = true;
}

bool SyntheticHandInput::releaseGaze(QString* error) {
    if (!mGazeActive) {
        return true;
    }
    if (mMode == InputMode::Gesture || mMode == InputMode::Sequence) {
        *error = "release hands before releasing gaze";
        return false;
    }
    finishRelease();
    return true;
}

bool SyntheticHandInput::sendGazeFrame(QString* error) {
    if (!mGazeActive) {
        return true;
    }
    if (!mEmulatorWindow || !mCommandHandle ||
        !mCommandHandle->hmdSimulator()) {
        *error = "guest gaze pipe unavailable";
        return false;
    }
    PicoHMDSimulator* hmd = mCommandHandle->hmdSimulator();
    const QSize viewport = mEmulatorWindow->size();
    const QPoint logical(qRound(mGazePosition.x() * (viewport.width() - 1)),
                         qRound(mGazePosition.y() * (viewport.height() - 1)));
    const QVector3D target =
            hmd->spatialPointFromMouse(logical, mGazeDepthMeters);
    return sendGazeFrameForTarget(target, error);
}

bool SyntheticHandInput::sendGazeFrameForTarget(const QVector3D& target,
                                                QString* error) {
    if (!mGazeActive) {
        return true;
    }
    if (!mEmulatorWindow || !mCommandHandle ||
        !mCommandHandle->hmdSimulator() || !getConsoleAgents() ||
        !getConsoleAgents()->settings ||
        !getConsoleAgents()->settings->guest_boot_completed() ||
        !getConsoleAgents()->picopipe) {
        *error = "guest gaze pipe unavailable";
        return false;
    }
    PicoHMDSimulator* hmd = mCommandHandle->hmdSimulator();
    const QQuaternion inverse = hmd->hmdOrientation().normalized().conjugated();
    const bool rightEye =
            mCommandHandle->displayMode() == DisplayMode::RIGHT_EYE;
    const bool leftEye = mCommandHandle->displayMode() == DisplayMode::LEFT_EYE;
    const QVector3D leftDirection = target - hmd->leftEyePosition();
    const QVector3D rightDirection = target - hmd->rightEyePosition();
    const QVector3D combinedDirection =
            rightEye ? rightDirection
                     : (leftEye ? leftDirection : target - hmd->hmdPosition());
    for (int axis = 0; axis < 3; ++axis) {
        if (!std::isfinite(target[axis]) ||
            !std::isfinite(leftDirection[axis]) ||
            !std::isfinite(rightDirection[axis]) ||
            !std::isfinite(combinedDirection[axis])) {
            *error = "gaze projection is not finite";
            return false;
        }
    }
    if (leftDirection.lengthSquared() <=
                kSyntheticGazeDirectionMinLengthSquared ||
        rightDirection.lengthSquared() <=
                kSyntheticGazeDirectionMinLengthSquared ||
        combinedDirection.lengthSquared() <=
                kSyntheticGazeDirectionMinLengthSquared) {
        *error = "gaze target is too close to an eye origin";
        return false;
    }
    const QVector3D left = inverse.rotatedVector(leftDirection).normalized();
    const QVector3D right = inverse.rotatedVector(rightDirection).normalized();
    const QVector3D combined =
            inverse.rotatedVector(combinedDirection).normalized();
    EyeTrackResult frame{};
    frame.leftEyeGazePoint[0] = -hmd->eyeOffset() / 2.0;
    frame.rightEyeGazePoint[0] = hmd->eyeOffset() / 2.0;
    frame.combinedEyeGazePoint[0] =
            rightEye ? frame.rightEyeGazePoint[0]
                     : (leftEye ? frame.leftEyeGazePoint[0] : 0.0);
    for (int axis = 0; axis < 3; ++axis) {
        if (!std::isfinite(left[axis]) || !std::isfinite(right[axis]) ||
            !std::isfinite(combined[axis])) {
            *error = "gaze projection is not finite";
            return false;
        }
        frame.leftEyeGazeVector[axis] = left[axis];
        frame.rightEyeGazeVector[axis] = right[axis];
        frame.combinedEyeGazeVector[axis] = combined[axis];
        frame.foveatedGazeDirection[axis] = target[axis];
    }
    frame.timestamp_us = QDateTime::currentMSecsSinceEpoch() * 1000;
    getConsoleAgents()->picopipe->sendGuestPicoemuContents(
            "emueyetrack", reinterpret_cast<const uint8_t*>(&frame),
            sizeof(frame));
    return true;
}

bool SyntheticHandInput::indexTipTarget(const HandFrameWire& frame,
                                        QVector3D* target,
                                        QString* error) const {
    if (!target || mSequenceTracks.size() != 1) {
        *error = "gazeFollow requires exactly one hand track";
        return false;
    }
    const RuntimeTrack& track = mSequenceTracks.first();
    const HandStateForAlg& handState =
            track.current.rightHand ? frame.right : frame.left;
    const HandJointsLocation& indexTip = handState.BonePose[static_cast<int>(
            XrHandJointEXT::XR_HAND_JOINT_INDEX_TIP_EXT)];
    if (!track.current.active || indexTip.locationFlags == 0) {
        *error = "gazeFollow index tip is unavailable";
        return false;
    }
    *target = QVector3D(indexTip.pose.Position.x, indexTip.pose.Position.y,
                        indexTip.pose.Position.z);
    return true;
}

void SyntheticHandInput::sampleGaze(int elapsedMs) {
    if (mGazeKeyframes.isEmpty()) {
        return;
    }
    const GazeKeyframe* previous = &mGazeKeyframes.first();
    mGazePosition = previous->normalizedPosition;
    mGazeDepthMeters = previous->depthMeters;
    for (int index = 1; index < mGazeKeyframes.size(); ++index) {
        const GazeKeyframe& next = mGazeKeyframes[index];
        if (elapsedMs < next.atMs) {
            const float progress =
                    static_cast<float>(elapsedMs - previous->atMs) /
                    (next.atMs - previous->atMs);
            mGazePosition = previous->normalizedPosition * (1.0f - progress) +
                            next.normalizedPosition * progress;
            mGazeDepthMeters = previous->depthMeters * (1.0f - progress) +
                               next.depthMeters * progress;
            return;
        }
        previous = &next;
        mGazePosition = next.normalizedPosition;
        mGazeDepthMeters = next.depthMeters;
    }
}

void SyntheticHandInput::finishGaze() {
    const bool restore = mGazeActive;
    mGazeActive = false;
    mGazeLeaseMs = 0;
    mGazeKeyframes.clear();
    if (qApp) {
        qApp->removeEventFilter(this);
    }
    const bool canRestore = mCommandHandle && mCommandHandle->eyeHandSimulator() &&
        mCommandHandle->trackingMode() == TrackingMode::EYE_HAND_TRACKING &&
        getConsoleAgents() && getConsoleAgents()->settings &&
        getConsoleAgents()->settings->guest_boot_completed() &&
        getConsoleAgents()->picopipe;
    if (restore && canRestore) {
        mCommandHandle->eyeHandSimulator()->resetEyePose();
    } else if (restore && mMode == InputMode::Sequence) {
        mSequenceCleanupErrors.append("gaze: reset unavailable; downstream state unconfirmed");
    }
}

QJsonObject SyntheticHandInput::gazeState() const {
    const bool sequence = mGazeActive && mMode == InputMode::Sequence;
    const bool follow = sequence && !mSequenceGazeFollow.isEmpty();
    QJsonObject result{
            {"supported", true},
            {"active", mGazeActive},
            {"mode", mGazeActive ? (follow ? "follow"
                                           : (sequence ? "sequence" : "fixed"))
                                 : "idle"},
            {"coordinateSpace", "normalized"},
            {"x", mGazePosition.x()},
            {"y", mGazePosition.y()},
            {"depthMeters", mGazeDepthMeters},
            {"leaseRemainingMs",
             mGazeActive && !sequence
                     ? static_cast<int>(std::max<qint64>(
                               0, mGazeLeaseMs - mGazeLeaseClock.elapsed()))
                     : 0},
            {"guestPipe", "emueyetrack"},
            {"guestResultAvailable", false}};
    if (follow) {
        result.insert("gazeFollow", mSequenceGazeFollow);
        result.remove("x");
        result.remove("y");
        result.remove("depthMeters");
    }
    if (!mLastError.isEmpty()) {
        result.insert("error", mLastError);
    }
    return result;
}

bool SyntheticHandInput::setGesture(
        bool rightHand,
        Gesture gesture,
        const QPointF& normalizedPosition,
        float depthMeters,
        int leaseMs,
        QString* error,
        std::shared_ptr<const JointPoses> customJoints) {
    if (gesture == Gesture::Release) {
        *error = "release must use the active synthetic hand";
        return false;
    }
    if (mActive && mMode == InputMode::Sequence) {
        *error = "a synthetic hand sequence is active";
        return false;
    }
    if (mActive && mMode == InputMode::Gesture &&
        mGesture == Gesture::Release) {
        *error = "synthetic hand release is in progress";
        return false;
    }
    if (mActive && mMode == InputMode::Gesture && rightHand != mRightHand) {
        *error = "another synthetic hand is active";
        return false;
    }
    if (mGazeActive && (!validateSequenceRuntime(error) ||
                        mGazeLeaseClock.elapsed() >= mGazeLeaseMs)) {
        if (error->isEmpty()) {
            *error = "gaze lease expired before hand gesture";
        }
        return false;
    }
    if (!begin(error)) {
        return false;
    }

    mMode = InputMode::Gesture;
    mRightHand = rightHand;
    mGesture = gesture;
    mGestureJoints = std::move(customJoints);
    mNormalizedPosition = normalizedPosition;
    mViewportSize = mEmulatorWindow->size();
    mDepthMeters = depthMeters;
    mLeaseMs = leaseMs;
    mReleaseFramesRemaining = 0;
    mLastError.clear();
    mLeaseClock.start();
    if (!sendCurrentFrame(error)) {
        mLastError = *error;
        stop();
        return false;
    }
    mFrameTimer.start(kSyntheticFrameIntervalMs);
    return true;
}

bool SyntheticHandInput::release(bool rightHand, QString* error) {
    if (!mActive || mMode == InputMode::Gaze) {
        *error = "no synthetic hand is active";
        return false;
    }
    if (mMode == InputMode::Sequence) {
        *error = "a synthetic hand sequence is active";
        return false;
    }
    if (rightHand != mRightHand) {
        *error = "active synthetic hand does not match request";
        return false;
    }
    return beginRelease(error);
}

bool SyntheticHandInput::validateSequence(const QVector<Track>& tracks,
                                          QString* error) {
    if (tracks.isEmpty() || tracks.size() > kSyntheticHandSequenceMaxTracks) {
        *error = "hand sequence must contain one or two tracks";
        return false;
    }

    bool hasLeft = false;
    bool hasRight = false;
    for (const Track& track : tracks) {
        if (!validateHandTrackGeometry(track, error)) {
            return false;
        }
        if (track.keyframes.size() < 2) {
            *error = "each hand sequence track must contain at least two "
                     "keyframes";
            return false;
        }
        if ((track.rightHand && hasRight) || (!track.rightHand && hasLeft)) {
            *error = "hand sequence tracks must use unique hands";
            return false;
        }
        hasRight = hasRight || track.rightHand;
        hasLeft = hasLeft || !track.rightHand;
        if (track.keyframes.first().atMs != 0 ||
            track.keyframes.first().gesture == Gesture::Release) {
            *error = "each hand sequence track must start at atMs=0 with open "
                     "or pinch";
            return false;
        }
        if (track.keyframes.last().gesture != Gesture::Release) {
            *error = "each hand sequence track must end with release";
            return false;
        }
        const bool customJoints = bool(track.keyframes.first().joints);
        for (int index = 1; index < track.keyframes.size(); ++index) {
            if (bool(track.keyframes[index].joints) != customJoints) {
                *error = "joints must be present on every keyframe of a custom "
                         "track";
                return false;
            }
            if (track.keyframes[index].atMs <=
                track.keyframes[index - 1].atMs) {
                *error = "hand sequence keyframe atMs must increase strictly";
                return false;
            }
        }
    }
    return true;
}

void SyntheticHandInput::advanceSequenceActionId() {
    if (mSequenceActionId >= kMaxSyntheticHandActionId) {
        mSequenceActionId = 1;
        mSequenceHistory.clear();
        mSequenceHistoryOrder.clear();
        return;
    }
    ++mSequenceActionId;
}

bool SyntheticHandInput::startSequence(const QVector<Track>& tracks,
                                       const QString& trajectory,
                                       const QVector<GazeKeyframe>& gaze,
                                       const QString& gazeFollow,
                                       quint64* actionId,
                                       QString* error,
                                       double playbackRate,
                                       bool recordDiagnostics) {
    if (mActive && mMode != InputMode::Gaze) {
        *error = "another synthetic hand input is active";
        return false;
    }
    if (!gazeFollow.isEmpty() &&
        (gazeFollow != "index_tip" || tracks.size() != 1 || !gaze.isEmpty())) {
        *error = "gazeFollow index_tip requires one hand track and no gaze";
        return false;
    }
    if (mGazeActive && (!validateSequenceRuntime(error) ||
                        mGazeLeaseClock.elapsed() >= mGazeLeaseMs)) {
        if (error->isEmpty()) {
            *error = "gaze lease expired before hand sequence";
        }
        return false;
    }
    if (!validateSequence(tracks, error) || !begin(error)) {
        return false;
    }

    mMode = InputMode::Sequence;
    mSequenceTracks.clear();
    mSequenceTracks.reserve(tracks.size());
    mSequenceReferenceSkeletons = QJsonArray();
    mSequenceDurationMs = 0;
    mSequenceCustomJoints = false;
    for (const Track& track : tracks) {
        RuntimeTrack runtimeTrack;
        runtimeTrack.track = track;
        if (track.referenceSkeleton) {
            mSequenceReferenceSkeletons.append(handSkeletonReferenceJson(track));
        }
        runtimeTrack.current.active = true;
        runtimeTrack.current.rightHand = track.rightHand;
        runtimeTrack.current.gesture = track.keyframes.first().gesture;
        runtimeTrack.current.normalizedPosition =
                track.keyframes.first().normalizedPosition;
        runtimeTrack.current.depthMeters = track.keyframes.first().depthMeters;
        runtimeTrack.current.customJoints =
                bool(track.keyframes.first().joints);
        // Geometry was validated before begin(). Seed every release pose even
        // if the first gaze/hand submission fails before a full frame is sent.
        HandPoseSample initial;
        evaluateHandTrack(track, 0, &initial, error);
        runtimeTrack.currentJoints = initial.joints;
        mSequenceCustomJoints |= runtimeTrack.current.customJoints;
        mSequenceDurationMs =
                std::max(mSequenceDurationMs, track.keyframes.last().atMs);
        mSequenceTracks.append(runtimeTrack);
    }

    advanceSequenceActionId();
    mSequenceStage = SequenceStage::Running;
    mSequenceElapsedMs = 0;
    mSequencePlaybackRate = qBound(kSyntheticHandSequenceMinPlaybackRate,
                                   playbackRate,
                                   kSyntheticHandSequenceMaxPlaybackRate);
    mSequenceTrackCount = tracks.size();
    mSequenceStartedHostMs = QDateTime::currentMSecsSinceEpoch();
    // Keyframe 0 of every track is the active pose at timeline 0.
    mSequenceAppliedKeyframeCount = tracks.size();
    mSequenceLastKeyframeTimelineMs = 0;
    mSequenceLastKeyframeApplyHostMs = mSequenceStartedHostMs;
    mSequenceTrajectory = trajectory;
    mSequenceGazeFollow = gazeFollow;
    mSequenceHasGaze =
            !gaze.isEmpty() || !mSequenceGazeFollow.isEmpty() || mGazeActive;
    mGazeKeyframes = gaze;
    if (mSequenceHasGaze) {
        // A pre-existing fixed gaze is adopted for the complete hand action.
        mGazeLeaseMs = 0;
        acquireGaze();
    }
    mSequenceError.clear();
    mSequenceEndReason.clear();
    mSequenceCleanupErrors.clear();
    mRecordDiagnostics = recordDiagnostics;
    mSendAttempts = 0;
    mSubmittedFrames = 0;
    mLocalSendFailures = 0;
    mLastSubmitNs = -1;
    mMaxSubmitGapNs = 0;
    mSendDetails = QJsonArray();
    mSendDetailsTruncated = false;
    mLastError.clear();
    mViewportSize = mEmulatorWindow->size();
    mSequenceClock.start();
    if (!sendSequenceFrame(0, error)) {
        failSequence(*error);
        return false;
    }
    mFrameTimer.start(nextSequenceFrameDelay(0));
    if (actionId) {
        *actionId = mSequenceActionId;
    }
    return true;
}

bool SyntheticHandInput::beginRelease(QString* error) {
    // Keep exact geometry until Release and no-hand have both been sent.
    mGesture = Gesture::Release;
    mReleaseFramesRemaining = kSyntheticReleaseFrames;
    if (!sendCurrentFrame(error)) {
        mLastError = *error;
        finishRelease();
        return false;
    }
    --mReleaseFramesRemaining;
    mFrameTimer.start(kSyntheticFrameIntervalMs);
    return true;
}

void SyntheticHandInput::finishRelease() {
    mFrameTimer.stop();
    QString ignored;
    if (mMode != InputMode::Gaze) {
        sendFrame(buildBlankFrame(), &ignored);
    }
    if (!ignored.isEmpty()) {
        mLastError = ignored;
    }
    mActive = false;
    mMode = InputMode::None;
    mGesture = Gesture::Release;
    mGestureJoints.reset();
    mLeaseMs = 0;
    mReleaseFramesRemaining = 0;
    finishGaze();
    setRuntimeHandtrackingSuppressed(false);
}

void SyntheticHandInput::stop() {
    if (!mActive) {
        return;
    }
    if (mMode == InputMode::Sequence) {
        failSequence("synthetic hand input stopped");
        return;
    }
    if (mMode == InputMode::Gaze) {
        finishRelease();
        return;
    }
    mFrameTimer.stop();
    mGesture = Gesture::Release;
    QString ignored;
    for (int frame = 0; frame < kSyntheticReleaseFrames; ++frame) {
        sendCurrentFrame(&ignored);
    }
    finishRelease();
}

void SyntheticHandInput::onFrameTimer() {
    if (!mActive) {
        mFrameTimer.stop();
        return;
    }

    QString error;
    if (mMode == InputMode::Gaze) {
        if (!validateSequenceRuntime(&error) ||
            mGazeLeaseClock.elapsed() >= mGazeLeaseMs) {
            mLastError = error;
            finishRelease();
            return;
        }
        setRuntimeHandtrackingSuppressed(true);
        if (!sendGazeFrame(&error)) {
            mLastError = error;
            finishRelease();
        }
        return;
    }
    if (mMode == InputMode::Sequence) {
        if (mCommandHandle &&
            mCommandHandle->trackingMode() == TrackingMode::EYE_HAND_TRACKING) {
            setRuntimeHandtrackingSuppressed(true);
        }
        if (!validateSequenceRuntime(&error)) {
            failSequence(error);
            return;
        }
        // Map host wall clock onto the authored keyframe timeline using the
        // caller-requested rate.  At rate 1.0 this is exactly the previous
        // direct wall-clock behaviour; <1 slows fast beats down so an external
        // agent can capture them frame-by-frame, >1 fast-forwards.
        const double playbackRate = mSequencePlaybackRate > 0.0
                                            ? mSequencePlaybackRate
                                            : 1.0;
        const qint64 timelineMs =
                qRound64(static_cast<double>(mSequenceClock.elapsed()) *
                          playbackRate);
        const int elapsedMs = static_cast<int>(
                std::min<qint64>(timelineMs, mSequenceDurationMs));
        if (!validateSequenceTiming(elapsedMs, &error) ||
            !sendSequenceFrame(elapsedMs, &error)) {
            failSequence(error);
            return;
        }
        if (sequenceTracksReleased()) {
            finishSequence(true, QString());
        } else {
            mFrameTimer.start(nextSequenceFrameDelay(elapsedMs));
        }
        return;
    }

    if (mGesture == Gesture::Release) {
        if (mReleaseFramesRemaining > 0 && !sendCurrentFrame(&error)) {
            mLastError = error;
            finishRelease();
            return;
        }
        --mReleaseFramesRemaining;
        if (mReleaseFramesRemaining <= 0) {
            finishRelease();
        }
        return;
    }

    if (!mEmulatorWindow || mEmulatorWindow->size() != mViewportSize ||
        !mCommandHandle ||
        mCommandHandle->trackingMode() != TrackingMode::EYE_HAND_TRACKING) {
        if (!beginRelease(&error)) {
            mLastError = error;
        }
        return;
    }

    setRuntimeHandtrackingSuppressed(true);
    if (!mLeaseClock.isValid() || mLeaseClock.elapsed() >= mLeaseMs ||
        (mGazeActive && mGazeLeaseClock.elapsed() >= mGazeLeaseMs)) {
        if (!beginRelease(&error)) {
            mLastError = error;
        }
        return;
    }
    if (!sendCurrentFrame(&error)) {
        mLastError = error;
        finishRelease();
    }
}

bool SyntheticHandInput::validateSequenceRuntime(QString* error) const {
    if (!mEmulatorWindow || !mCommandHandle ||
        !mCommandHandle->hmdSimulator()) {
        *error = "synthetic hand input unavailable";
        return false;
    }
    if (mEmulatorWindow->size() != mViewportSize) {
        *error = "guest viewport changed during hand sequence";
        return false;
    }
    if (mCommandHandle->trackingMode() != TrackingMode::EYE_HAND_TRACKING) {
        *error = "eye-hand tracking mode is not active";
        return false;
    }
    if (!getConsoleAgents() || !getConsoleAgents()->settings ||
        !getConsoleAgents()->settings->guest_boot_completed() ||
        !getConsoleAgents()->picopipe) {
        *error = "guest hand tracking pipe unavailable";
        return false;
    }
    return true;
}

bool SyntheticHandInput::validateSequenceTiming(int elapsedMs,
                                                QString* error) const {
    for (const RuntimeTrack& track : mSequenceTracks) {
        Gesture gesture = track.current.gesture;
        int transitions = 0;
        const auto& keyframes = track.track.keyframes;
        for (int index = track.segmentIndex; index < keyframes.size();
             ++index) {
            const Keyframe& frame = keyframes[index];
            if (frame.atMs > elapsedMs) {
                break;
            }
            if (frame.atMs > mSequenceElapsedMs && frame.gesture != gesture) {
                gesture = frame.gesture;
                if (++transitions > 1) {
                    *error = "hand sequence timing overrun skipped a gesture";
                    return false;
                }
            }
        }
    }
    return true;
}

bool SyntheticHandInput::sampleSequenceTrack(RuntimeTrack* runtimeTrack,
                                             int elapsedMs, QString* error) {
    if (!runtimeTrack || runtimeTrack->track.keyframes.size() < 2) {
        *error = "runtime hand track is incomplete";
        return false;
    }

    const QVector<Keyframe>& keyframes = runtimeTrack->track.keyframes;
    while (runtimeTrack->segmentIndex < keyframes.size() - 1 &&
           elapsedMs >= keyframes[runtimeTrack->segmentIndex].atMs) {
        ++runtimeTrack->segmentIndex;
    }

    HandPoseSample sample;
    if (!evaluateHandTrack(runtimeTrack->track, elapsedMs, &sample, error)) {
        return false;
    }
    // Timing includes the final boundary; the interpolation cursor stops one
    // element earlier. Keep a separate cursor so release frames do not recount.
    const qint64 boundaryApplyHostMs = QDateTime::currentMSecsSinceEpoch();
    while (runtimeTrack->nextTimingKeyframeIndex < keyframes.size() &&
           elapsedMs >= keyframes[runtimeTrack->nextTimingKeyframeIndex].atMs) {
        const int atMs = keyframes[runtimeTrack->nextTimingKeyframeIndex++].atMs;
        ++mSequenceAppliedKeyframeCount;
        mSequenceLastKeyframeTimelineMs =
                std::max(mSequenceLastKeyframeTimelineMs, atMs);
        mSequenceLastKeyframeApplyHostMs = boundaryApplyHostMs;
    }
    runtimeTrack->current = sample.hand;
    runtimeTrack->currentJoints = sample.joints;
    runtimeTrack->current.active =
            runtimeTrack->releaseFramesSent < kSyntheticReleaseFrames;
    return true;
}

int SyntheticHandInput::nextSequenceFrameDelay(int elapsedMs) const {
    // All candidate gaps are expressed on the authored keyframe timeline.
    // Scale the per-frame step with the rate, clamp to the nearest upcoming
    // boundary, then convert the chosen timeline delta back to a host-wall
    // timer interval.  At rate 1.0 this reduces to the original behaviour.
    const double playbackRate = mSequencePlaybackRate > 0.0
                                        ? mSequencePlaybackRate
                                        : 1.0;
    double timelineDelayMs =
            static_cast<double>(kSyntheticFrameIntervalMs) * playbackRate;
    for (const GazeKeyframe& frame : mGazeKeyframes) {
        if (frame.atMs > elapsedMs) {
            timelineDelayMs = std::min(
                    timelineDelayMs,
                    static_cast<double>(frame.atMs - elapsedMs));
            break;
        }
    }
    for (const RuntimeTrack& track : mSequenceTracks) {
        const auto& keyframes = track.track.keyframes;
        for (int index = track.segmentIndex; index < keyframes.size();
             ++index) {
            const Keyframe& keyframe = keyframes[index];
            if (keyframe.atMs > elapsedMs) {
                timelineDelayMs = std::min(
                        timelineDelayMs,
                        static_cast<double>(keyframe.atMs - elapsedMs));
                break;
            }
        }
    }
    return std::max(1, qRound(timelineDelayMs / playbackRate));
}

bool SyntheticHandInput::sendSequenceFrame(int elapsedMs, QString* error) {
    mSequenceElapsedMs = elapsedMs;
    mSequenceStage = elapsedMs >= mSequenceDurationMs ? SequenceStage::Releasing
                                                      : SequenceStage::Running;
    sampleGaze(elapsedMs);
    for (RuntimeTrack& track : mSequenceTracks) {
        if (!sampleSequenceTrack(&track, elapsedMs, error)) {
            return false;
        }
    }
    if (!mSequenceTracks.isEmpty()) {
        const TrackedHandState& first = mSequenceTracks.first().current;
        mRightHand = first.rightHand;
        mGesture = first.gesture;
        mNormalizedPosition = first.normalizedPosition;
        mDepthMeters = first.depthMeters;
    }
    const HandFrameWire handFrame = buildSequenceFrame();
    if (!mSequenceGazeFollow.isEmpty()) {
        QVector3D target;
        if (!indexTipTarget(handFrame, &target, error) ||
            !sendGazeFrameForTarget(target, error)) {
            return false;
        }
    } else if (!sendGazeFrame(error)) {
        return false;
    }
    if (!sendFrame(handFrame, error)) {
        return false;
    }

    for (RuntimeTrack& track : mSequenceTracks) {
        if (elapsedMs >= track.track.keyframes.last().atMs &&
            track.releaseFramesSent < kSyntheticReleaseFrames) {
            ++track.releaseFramesSent;
            if (track.releaseFramesSent >= kSyntheticReleaseFrames) {
                track.current.active = false;
            }
        }
    }
    return true;
}

bool SyntheticHandInput::sequenceTracksReleased() const {
    if (mSequenceTracks.isEmpty()) {
        return false;
    }
    for (const RuntimeTrack& track : mSequenceTracks) {
        if (track.releaseFramesSent < kSyntheticReleaseFrames) {
            return false;
        }
    }
    return true;
}

void SyntheticHandInput::failSequence(const QString& error) {
    mFrameTimer.stop();
    QString releaseError;
    if (mEmulatorWindow && mCommandHandle && mCommandHandle->hmdSimulator()) {
        for (int frame = 0; frame < kSyntheticReleaseFrames; ++frame) {
            if (!sendFrame(buildSequenceReleaseFrame(), &releaseError)) {
                break;
            }
        }
    } else {
        releaseError = "synthetic hand dependencies unavailable";
    }
    QString failure = error;
    if (!releaseError.isEmpty() && releaseError != failure) {
        failure += QString("; release failed: %1").arg(releaseError);
    }
    if (!releaseError.isEmpty()) {
        mSequenceCleanupErrors.append("release: " + releaseError);
    }
    if (mSequenceEndReason.isEmpty()) {
        mSequenceEndReason = "failed";
    }
    finishSequence(false, failure);
}

void SyntheticHandInput::finishSequence(bool completed, const QString& error) {
    mFrameTimer.stop();
    QString blankError;
    sendFrame(buildBlankFrame(), &blankError);
    finishGaze();

    mSequenceError = error;
    if (!blankError.isEmpty()) {
        mSequenceCleanupErrors.append("no-hand: " + blankError);
        if (!mSequenceError.isEmpty()) {
            mSequenceError += QString("; no-hand failed: %1").arg(blankError);
        } else {
            mSequenceError = QString("no-hand failed: %1").arg(blankError);
        }
    }
    if (mSequenceError.isEmpty() && !mSequenceCleanupErrors.isEmpty()) {
        mSequenceError = mSequenceCleanupErrors.join("; ");
    }
    mSequenceStage = completed && mSequenceError.isEmpty()
                             ? SequenceStage::Completed
                             : SequenceStage::Failed;
    if (mSequenceEndReason.isEmpty()) {
        mSequenceEndReason = mSequenceStage == SequenceStage::Completed ?
                (mSequenceTrajectory == "synthetic_hand_frame" ?
                         "lease_expired" : "completed") : "failed";
    }
    mLastError = mSequenceError;
    mActive = false;
    mMode = InputMode::None;
    mGesture = Gesture::Release;
    mSequenceElapsedMs = std::min(mSequenceElapsedMs, mSequenceDurationMs);
    setRuntimeHandtrackingSuppressed(false);
    rememberSequenceResult();
    mSequenceTracks.clear();
}

SyntheticHandInput::SequenceAction SyntheticHandInput::currentSequenceAction()
        const {
    SequenceAction action;
    action.actionId = mSequenceActionId;
    action.stage = mSequenceStage;
    action.elapsedMs = mSequenceElapsedMs;
    action.durationMs = mSequenceDurationMs;
    action.trackCount = mSequenceTrackCount;
    action.trajectory = mSequenceTrajectory;
    action.customJoints = mSequenceCustomJoints;
    action.gaze = mSequenceHasGaze;
    action.gazeFollow = mSequenceGazeFollow;
    action.error = mSequenceError;
    action.endReason = mSequenceEndReason;
    action.cleanupErrors = mSequenceCleanupErrors;
    action.diagnostics = sequenceDiagnostics();
    action.referenceSkeletons = mSequenceReferenceSkeletons;
    action.startedHostMs = mSequenceStartedHostMs;
    action.appliedKeyframeCount = mSequenceAppliedKeyframeCount;
    action.lastKeyframeTimelineMs = mSequenceLastKeyframeTimelineMs;
    action.lastKeyframeApplyHostMs = mSequenceLastKeyframeApplyHostMs;
    return action;
}

void SyntheticHandInput::rememberSequenceResult() {
    if (mSequenceActionId == 0 || (mSequenceStage != SequenceStage::Completed &&
                                   mSequenceStage != SequenceStage::Failed)) {
        return;
    }
    if (!mSequenceHistory.contains(mSequenceActionId)) {
        mSequenceHistoryOrder.append(mSequenceActionId);
    }
    mSequenceHistory.insert(mSequenceActionId, currentSequenceAction());
    while (mSequenceHistoryOrder.size() > kSyntheticSequenceHistoryCapacity) {
        const quint64 expiredActionId = mSequenceHistoryOrder.takeFirst();
        mSequenceHistory.remove(expiredActionId);
    }
}

bool SyntheticHandInput::sequenceAction(quint64 actionId,
                                        SequenceAction* action) const {
    if (!action) {
        return false;
    }
    if (actionId == 0 || actionId == mSequenceActionId) {
        *action = currentSequenceAction();
        return actionId == 0 || mSequenceActionId != 0;
    }
    const auto history = mSequenceHistory.constFind(actionId);
    if (history == mSequenceHistory.cend()) {
        return false;
    }
    *action = history.value();
    return true;
}

bool SyntheticHandInput::stopAction(quint64 actionId, QString* error) {
    SequenceAction action;
    if (actionId == 0 || !sequenceAction(actionId, &action)) {
        *error = "unknown actionId";
        return false;
    }
    // A retained terminal action must never stop a newer owner.
    if (actionId != mSequenceActionId || action.stage != SequenceStage::Running) {
        return true;
    }
    mSequenceEndReason = "stopped";
    failSequence("synthetic hand action stopped");
    return true;
}

void SyntheticHandInput::recordHandSubmission(
        const HandFrameWire& frame, bool submitted, const QString& error) {
    if (mMode != InputMode::Sequence || !mSequenceClock.isValid()) {
        return;
    }
    const qint64 elapsedNs = mSequenceClock.nsecsElapsed();
    ++mSendAttempts;
    if (submitted) {
        ++mSubmittedFrames;
        if (mLastSubmitNs >= 0) {
            mMaxSubmitGapNs = std::max(mMaxSubmitGapNs, elapsedNs - mLastSubmitNs);
        }
        mLastSubmitNs = elapsedNs;
    } else {
        ++mLocalSendFailures;
    }
    if (!mRecordDiagnostics) {
        return;
    }
    const int tracked = static_cast<int>(HandTrackingStatus::HandTracked);
    const int release = static_cast<int>(HandTrackingStatus::ReleaseGesture);
    QString kind = "sample";
    if (!(frame.left.Status & tracked) && !(frame.right.Status & tracked)) {
        kind = "no-hand";
    } else if ((frame.left.Status & release) || (frame.right.Status & release)) {
        kind = "release";
    }
    QJsonObject item{
            {"sequence", mSendAttempts}, {"actionTimeMs", mSequenceElapsedMs},
            {"monotonicMs", elapsedNs / 1000000.0}, {"frameKind", kind},
            {"localResult", submitted ? "submitted" : "failed"}};
    if (!error.isEmpty()) {
        item.insert("error", error);
    }
    if (mSendDetails.size() == kHandDiagnosticCapacity) {
        mSendDetails.removeAt(0);
        mSendDetailsTruncated = true;
    }
    mSendDetails.append(item);
}

QJsonObject SyntheticHandInput::sequenceDiagnostics() const {
    return QJsonObject{
            {"clock", "monotonic_since_action_start"},
            {"sendAttempts", mSendAttempts},
            {"submittedFrames", mSubmittedFrames},
            {"localSendFailures", mLocalSendFailures},
            {"localActionError", mSequenceError},
            {"lastSubmittedMonotonicMs", mLastSubmitNs < 0 ?
                    QJsonValue(QJsonValue::Null) : QJsonValue(mLastSubmitNs / 1000000.0)},
            {"maxSubmissionIntervalMs", mMaxSubmitGapNs / 1000000.0},
            {"recordDetails", mRecordDiagnostics},
            {"detailCapacity", kHandDiagnosticCapacity},
            {"detailsTruncated", mSendDetailsTruncated},
            {"details", mSendDetails},
            {"guestAcknowledged", false}};
}

bool SyntheticHandInput::sendCurrentFrame(QString* error) {
    if (!mEmulatorWindow || !mCommandHandle ||
        !mCommandHandle->hmdSimulator()) {
        *error = "synthetic hand input unavailable";
        return false;
    }
    // Gaze transport failure must never prevent the hand release frame.
    if (mGesture == Gesture::Release) {
        return sendFrame(buildFrame(mGesture), error);
    }
    return sendGazeFrame(error) && sendFrame(buildFrame(mGesture), error);
}

bool SyntheticHandInput::sendFrame(const HandFrameWire& frame, QString* error) {
    if (!mActive || !getConsoleAgents() || !getConsoleAgents()->settings ||
        !getConsoleAgents()->settings->guest_boot_completed() ||
        !getConsoleAgents()->picopipe) {
        *error = "guest hand tracking pipe unavailable";
        recordHandSubmission(frame, false, *error);
        return false;
    }
    getConsoleAgents()->picopipe->sendGuestPicoemuContents(
            "handstrack", reinterpret_cast<const uint8_t*>(&frame),
            sizeof(frame));
    recordHandSubmission(frame, true, QString());
    return true;
}

HandFrameWire SyntheticHandInput::buildFrame(Gesture gesture) const {
    HandFrameWire frame = buildBlankFrame();
    frame.ts_ms = QDateTime::currentMSecsSinceEpoch();
    // The immediate set_synthetic_hand_frame lease installs exact joints; the
    // ordinary set_hand_gesture path leaves the pointer null and keeps preset
    // open/pinch offsets.
    const JointPoses* gestureJoints =
            mGestureJoints ? mGestureJoints.get() : nullptr;
    HandStateForAlg handState =
            buildHandState(mRightHand, gesture, mNormalizedPosition,
                           mDepthMeters, frame.ts_ms, gestureJoints);
    if (mRightHand) {
        frame.right = handState;
    } else {
        frame.left = handState;
    }
    return frame;
}

HandFrameWire SyntheticHandInput::buildSequenceFrame() const {
    HandFrameWire frame = buildBlankFrame();
    frame.ts_ms = QDateTime::currentMSecsSinceEpoch();
    for (const RuntimeTrack& track : mSequenceTracks) {
        if (!track.current.active) {
            continue;
        }
        HandStateForAlg handState = buildHandState(
                track.current.rightHand, track.current.gesture,
                track.current.normalizedPosition, track.current.depthMeters,
                frame.ts_ms,
                track.current.customJoints ? &track.currentJoints : nullptr);
        if (track.current.rightHand) {
            frame.right = handState;
        } else {
            frame.left = handState;
        }
    }
    return frame;
}

HandFrameWire SyntheticHandInput::buildSequenceReleaseFrame() const {
    HandFrameWire frame = buildBlankFrame();
    frame.ts_ms = QDateTime::currentMSecsSinceEpoch();
    for (const RuntimeTrack& track : mSequenceTracks) {
        if (!track.current.active) {
            continue;
        }
        HandStateForAlg handState = buildHandState(
                track.current.rightHand, Gesture::Release,
                track.current.normalizedPosition, track.current.depthMeters,
                frame.ts_ms,
                track.current.customJoints ? &track.currentJoints : nullptr);
        if (track.current.rightHand) {
            frame.right = handState;
        } else {
            frame.left = handState;
        }
    }
    return frame;
}

HandFrameWire SyntheticHandInput::buildBlankFrame() const {
    HandFrameWire frame{};
    frame.ts_ms = QDateTime::currentMSecsSinceEpoch();
    frame.has_left = 1;
    frame.has_right = 1;
    clearHandState(&frame.left, false);
    clearHandState(&frame.right, true);
    return frame;
}

HandStateForAlg SyntheticHandInput::buildHandState(
        bool rightHand,
        Gesture gesture,
        const QPointF& normalizedPosition,
        float depthMeters,
        qint64 timestampMs,
        const JointPoses* joints) const {
    HandStateForAlg handState{};
    const bool pinching = gesture == Gesture::Pinch;
    const auto& offsets = pinching ? kPinchHandOffsets : kOpenHandOffsets;
    PicoHMDSimulator* hmdSimulator = mCommandHandle->hmdSimulator();
    const HandCoordinateContext context = captureHandContext(
            hmdSimulator, mEmulatorWindow->size());
    const QVector3D rootPosition = handAnchorWorld(context, normalizedPosition, depthMeters);
    const QQuaternion orientation = context.orientation;
    const float mirror = rightHand ? 1.0f : -1.0f;

    handState.Status = static_cast<int16_t>(
            static_cast<int>(HandTrackingStatus::HandTracked) |
            static_cast<int>(HandTrackingStatus::InputStateValid) |
            static_cast<int>(HandTrackingStatus::RayValid));
    if (gesture == Gesture::Release) {
        handState.Status = static_cast<int16_t>(
                handState.Status |
                static_cast<int>(HandTrackingStatus::ReleaseGesture));
    }
    handState.HandType = rightHand ? HandRight : HandLeft;
    handState.HandScale = 1.0f;
    handState.HandConfidence = confidence_HIGH;
    handState.PoseType = static_cast<int16_t>(HandPoseType::normal_pose);
    handState.ClickType = static_cast<int16_t>(pinching ? ClickType::pinchClick
                                                        : ClickType::nullClick);
    handState.RequestedTimeStamp = timestampMs;
    handState.SampleTimeStamp = timestampMs;
    handState.OutputTimeStamp = timestampMs;

    for (int index = 0; index < Hand_MaxFingers; ++index) {
        handState.FingerConfidence[index] = confidence_HIGH;
    }
    for (int index = 0; index < Hand_MaxBones; ++index) {
        const Vect_f& offset = offsets[index];
        const QVector3D localOffset =
                joints ? (*joints)[index].position
                       : QVector3D(mirror * offset.x, offset.y, offset.z);
        const QQuaternion jointOrientation =
                joints ? (orientation * (*joints)[index].rotation).normalized()
                       : orientation;
        HandJointsLocation& joint = handState.BonePose[index];
        joint.locationFlags = kTrackedLocationFlags;
        joint.radius = kJointRadiusMeters;
        joint.pose =
                makePose(handLocalToWorld(context, rootPosition, localOffset),
                         jointOrientation);
    }

    handState.RootPose = handState.BonePose[static_cast<int>(
            XrHandJointEXT::XR_HAND_JOINT_PALM_EXT)];
    handState.PointerPose = joints ? handState.RootPose.pose
                                   : makePose(rootPosition, orientation);
    handState.AimPoseOpenxr = handState.PointerPose;
    handState.PokePoseOpenxr =
            handState
                    .BonePose[static_cast<int>(
                            XrHandJointEXT::XR_HAND_JOINT_INDEX_TIP_EXT)]
                    .pose;
    handState.GripPoseOpenxr = handState.RootPose.pose;
    handState.GripSurfacePoseOpenxr = handState.GripPoseOpenxr;
    for (int index = 0; index < Hand_Pinch_Num; ++index) {
        handState.PinchPoseOpenxr[index] = handState.PointerPose;
    }

    handState.AimActionReadyOpenxr = true;
    handState.GripActionReadyOpenxr = true;
    handState.AimActionValueOpenxr = pinching ? 1.0f : 0.0f;
    if (pinching) {
        handState.Pinches = static_cast<int16_t>(HandPinch_Index);
        handState.PinchStrength[0] = 1.0f;
        handState.ClickStrength = 1.0f;
        handState.PinchActionReadyOpenxr[0] = true;
        handState.PinchActionValueOpenxr[0] = 1.0f;
        const HandJointsLocation& thumbTip =
                handState.BonePose[static_cast<int>(
                        XrHandJointEXT::XR_HAND_JOINT_THUMB_TIP_EXT)];
        const HandJointsLocation& indexTip =
                handState.BonePose[static_cast<int>(
                        XrHandJointEXT::XR_HAND_JOINT_INDEX_TIP_EXT)];
        const QVector3D pinchPosition(
                (thumbTip.pose.Position.x + indexTip.pose.Position.x) * 0.5f,
                (thumbTip.pose.Position.y + indexTip.pose.Position.y) * 0.5f,
                (thumbTip.pose.Position.z + indexTip.pose.Position.z) * 0.5f);
        handState.PinchPoseOpenxr[0] = makePose(pinchPosition, orientation);
        if (joints) {
            handState.PinchPoseOpenxr[0].Orientation =
                    indexTip.pose.Orientation;
        }
    }
    return handState;
}

SyntheticHandInput::State SyntheticHandInput::state() const {
    State result;
    result.active = mActive && mMode != InputMode::Gaze;
    result.rightHand = mRightHand;
    result.gesture = mGesture;
    result.normalizedPosition = mNormalizedPosition;
    result.depthMeters = mDepthMeters;
    result.error = mLastError;
    result.sequenceActive = mActive && mMode == InputMode::Sequence;
    result.sequenceAction = currentSequenceAction();
    if (mActive && mMode == InputMode::Gesture) {
        TrackedHandState hand;
        hand.active = true;
        hand.rightHand = mRightHand;
        hand.gesture = mGesture;
        hand.normalizedPosition = mNormalizedPosition;
        hand.depthMeters = mDepthMeters;
        hand.customJoints = bool(mGestureJoints);
        result.hands.append(hand);
    } else if (result.sequenceActive) {
        for (const RuntimeTrack& track : mSequenceTracks) {
            result.hands.append(track.current);
        }
    }
    if (mActive && mMode == InputMode::Gesture &&
        mGesture != Gesture::Release && mLeaseClock.isValid()) {
        result.leaseRemainingMs =
                std::max(0, mLeaseMs - static_cast<int>(mLeaseClock.elapsed()));
    }
    return result;
}

#endif  // ENABLE_HANDTRACKING
