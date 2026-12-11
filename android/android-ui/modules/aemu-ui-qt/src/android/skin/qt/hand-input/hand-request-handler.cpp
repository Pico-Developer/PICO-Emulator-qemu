#include "android/skin/qt/emulator-test-server.h"
#include "android/skin/qt/hand-input/hand-request-handler.h"
#include "android/skin/qt/emulator-test-server-utils.h"
#include "android/skin/qt/emulator-qt-window.h"
#include "android/skin/qt/pico-ui-command-handle.h"
#include "android/skin/qt/hand-input/synthetic-hand-actions.h"
#include "android/skin/qt/hand-input/synthetic-hand-constants.h"
#include "android/skin/qt/hand-input/synthetic-hand-pose.h"

#if ENABLE_HANDTRACKING
#include "android/skin/qt/handtracking/HandRuntimeConfig.h"
#endif

#include <QCryptographicHash>
#include <QDateTime>
#include <QJsonDocument>
#include <QSet>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <utility>

using namespace emulator_test_server;
using namespace synthetic_hand;

namespace {

#if ENABLE_HANDTRACKING
QString syntheticSequenceStageName(SyntheticHandInput::SequenceStage stage) {
    switch (stage) {
        case SyntheticHandInput::SequenceStage::Idle:
            return "idle";
        case SyntheticHandInput::SequenceStage::Running:
            return "running";
        case SyntheticHandInput::SequenceStage::Releasing:
            return "releasing";
        case SyntheticHandInput::SequenceStage::Completed:
            return "completed";
        case SyntheticHandInput::SequenceStage::Failed:
            return "failed";
    }
    return "failed";
}
bool readGazeTrack(const QJsonObject& request,
                   int durationMs,
                   QVector<SyntheticHandInput::GazeKeyframe>* frames,
                   QString* error) {
    if (!request.contains("gaze")) {
        return true;
    }
    const QJsonValue value = request.value("gaze");
    const QJsonObject object = value.toObject();
    const QJsonValue keyframes = object.value("keyframes");
    if (!value.isObject() || object.size() != 1 || !keyframes.isArray() ||
        keyframes.toArray().isEmpty() ||
        keyframes.toArray().size() > kSyntheticHandSequenceMaxKeyframes) {
        *error = "gaze requires keyframes with between 1 and 128 items";
        return false;
    }
    int previousAtMs = -1;
    for (const QJsonValue& item : keyframes.toArray()) {
        const QJsonObject frame = item.toObject();
        int atMs = 0;
        double x = 0.0, y = 0.0, depth = 0.0;
        if (!item.isObject() || frame.size() != 4 || !frame.contains("atMs") ||
            !frame.contains("x") || !frame.contains("y") ||
            !frame.contains("depthMeters")) {
            *error = "gaze keyframes require only atMs, x, y and depthMeters";
            return false;
        }
        if (!readBoundedInteger(frame, "atMs", 0, 0, durationMs, &atMs,
                                error) ||
            !readBoundedNumber(frame, "x", 0.0, 0.0, 1.0, &x, error) ||
            !readBoundedNumber(frame, "y", 0.0, 0.0, 1.0, &y, error) ||
            !readBoundedNumber(frame, "depthMeters", 2.0,
                               kSyntheticGazeMinDepthMeters,
                               kSyntheticGazeMaxDepthMeters, &depth, error)) {
            return false;
        }
        if ((frames->isEmpty() && atMs != 0) || atMs <= previousAtMs) {
            *error = "gaze atMs must start at zero and increase strictly";
            return false;
        }
        SyntheticHandInput::GazeKeyframe result;
        result.atMs = atMs;
        result.normalizedPosition = QPointF(x, y);
        result.depthMeters = static_cast<float>(depth);
        frames->append(result);
        previousAtMs = atMs;
    }
    return true;
}

bool readGazeFollow(const QJsonObject& request,
                    int trackCount,
                    QString* gazeFollow,
                    QString* error) {
    if (!request.contains("gazeFollow")) {
        return true;
    }
    if (request.contains("gaze")) {
        *error = "gaze and gazeFollow are mutually exclusive";
        return false;
    }
    const QJsonValue value = request.value("gazeFollow");
    if (!value.isString() || value.toString() != "index_tip") {
        *error = "gazeFollow must be index_tip";
        return false;
    }
    if (trackCount != 1) {
        *error = "gazeFollow requires exactly one hand track";
        return false;
    }
    *gazeFollow = value.toString();
    return true;
}
void purgeExpiredHandPoses(QHash<QString, HandPoseEntry>& poses, qint64 nowMs) {
    for (auto it = poses.begin(); it != poses.end();) {
        if (nowMs - it->lastAccessMs > kHandPoseIdleTtlMs) {
            it = poses.erase(it);
        } else {
            ++it;
        }
    }
}

void evictOldestHandPoseIfNeeded(QHash<QString, HandPoseEntry>& poses) {
    while (poses.size() > kHandPoseMaxEntries) {
        auto oldest = poses.begin();
        for (auto it = poses.begin(); it != poses.end(); ++it) {
            if (it->lastAccessMs < oldest->lastAccessMs) {
                oldest = it;
            }
        }
        poses.erase(oldest);
    }
}

QString hashHandJoints(const QJsonValue& jointsValue) {
    const QByteArray compact =
            QJsonDocument(jointsValue.toArray()).toJson(QJsonDocument::Compact);
    return QStringLiteral("ph_") +
           QString::fromLatin1(
                   QCryptographicHash::hash(compact, QCryptographicHash::Sha1)
                           .toHex());
}

// Resolve an inline "joints" array or a "poseId" reference found on the same
// JSON object (a one-shot sequence keyframe, a chunked timeline keyframe, or
// the set_synthetic_hand_frame request).  The two forms are mutually
// exclusive.  With neither present, *out is reset to null so preset
// open/pinch tracks keep working.
bool resolveJointsOrPoseRef(
        const QHash<QString, HandPoseEntry>& poses,
        const QJsonObject& object,
        std::shared_ptr<const SyntheticHandInput::JointPoses>* out,
        QString* error) {
    out->reset();
    const bool hasJoints = object.contains("joints");
    const bool hasPoseId = object.contains("poseId");
    if (hasJoints && hasPoseId) {
        *error = "provide either inline joints or a poseId, not both";
        return false;
    }
    if (hasJoints) {
        return readHandJoints(object.value("joints"), out, error);
    }
    if (!hasPoseId) {
        return true;
    }
    const QString poseId = object.value("poseId").toString();
    if (poseId.isEmpty() || poseId.size() > kHandPoseIdMaxLength) {
        *error = QString("poseId must be a non-empty string up to %1 chars")
                         .arg(kHandPoseIdMaxLength);
        return false;
    }
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    auto it = poses.constFind(poseId);
    if (it == poses.cend() ||
        nowMs - it->lastAccessMs > kHandPoseIdleTtlMs) {
        *error = QString("unknown or expired poseId '%1'; call hand_pose/put "
                         "first")
                         .arg(poseId);
        return false;
    }
    // Resolution is read-only: previews and rejected transactions cannot
    // renew a cache lease or alter usage counters.
    *out = it->poses;
    return true;
}

// Only accepted writes renew pose references. Parsing and preview stay pure.
void touchHandPoseReferences(QHash<QString, HandPoseEntry>& poses,
                            const QJsonObject& object, qint64 nowMs) {
    for (const char* key : {"poseId", "referencePoseId"}) {
        auto it = poses.find(object.value(key).toString());
        if (it != poses.end()) {
            it->lastAccessMs = nowMs;
            if (it->useCount < std::numeric_limits<int>::max()) {
                ++it->useCount;
            }
        }
    }
    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        if (it.value().isObject()) {
            touchHandPoseReferences(poses, it.value().toObject(), nowMs);
        } else if (it.value().isArray()) {
            for (const QJsonValue& value : it.value().toArray()) {
                if (value.isObject()) {
                    touchHandPoseReferences(poses, value.toObject(), nowMs);
                }
            }
        }
    }
}
bool readSkeletonConstraint(const QHash<QString, HandPoseEntry>& poses,
                            const QJsonObject& object,
                            SyntheticHandInput::Track* track,
                            QString* error) {
    if (!object.contains("skeletonConstraint")) {
        return true;
    }
    const QJsonValue value = object.value("skeletonConstraint");
    const QJsonObject constraint = value.toObject();
    if (!value.isObject() || constraint.size() != 2 ||
        constraint.value("mode").toString() != "fixed_bone_lengths" ||
        !constraint.value("referencePoseId").isString()) {
        *error = "skeletonConstraint requires mode=fixed_bone_lengths and referencePoseId";
        return false;
    }
    const QString id = constraint.value("referencePoseId").toString();
    const auto reference = poses.constFind(id);
    const QString hand = track->rightHand ? "right" : "left";
    if (reference == poses.cend() || reference->hand != hand ||
        QDateTime::currentMSecsSinceEpoch() - reference->lastAccessMs >
                kHandPoseIdleTtlMs) {
        *error = "reference skeleton must be an unexpired pose labelled with the same hand";
        return false;
    }
    for (int joint = 0; joint < Hand_MaxBones; ++joint) {
        const int parent = kHandJointParents[joint];
        if (parent >= 0 &&
            ((*reference->poses)[joint].position -
             (*reference->poses)[parent].position).length() < kMinHandBoneLength) {
            *error = QString("reference skeleton has a degenerate bone at joint %1").arg(joint);
            return false;
        }
    }
    track->referenceSkeleton = reference->poses;
    track->referencePoseId = id;
    track->referenceVersion = reference->version;
    return true;
}
QJsonObject handPlanMetadata(const HandTimelineSession& session, double rate) {
    QJsonArray references;
    for (const QString& side : {QStringLiteral("left"), QStringLiteral("right")}) {
        const auto it = session.tracks.constFind(side);
        if (it != session.tracks.cend() && it->referenceSkeleton) {
            references.append(handSkeletonReferenceJson(it.value()));
        }
    }
    return QJsonObject{
            {"timelineId", session.id},
            {"planId", session.id + ":" + QString::number(session.revision)},
            {"playbackRate", rate}, {"referenceSkeletons", references}};
}

bool readProjectedHand(const QHash<QString, HandPoseEntry>& poses,
                       const QJsonObject& object, HandPoseSample* sample,
                       QString* poseSpace, QString* error) {
    *poseSpace = object.value("poseSpace").toString("hmd_relative").toLower();
    if (*poseSpace != "hmd_relative" && *poseSpace != "anchor_local" &&
        *poseSpace != "world_absolute") {
        *error = "poseSpace must be hmd_relative, anchor_local or world_absolute";
        return false;
    }
    const QString side = object.value("hand").toString("right").toLower();
    if (side != "left" && side != "right") {
        *error = "hand must be left or right";
        return false;
    }
    SyntheticHandInput::Track track;
    track.rightHand = side == "right";
    SyntheticHandInput::Keyframe frame;
    if (object.contains("joints") && object.contains("poseId")) {
        *error = "provide either joints or poseId";
        return false;
    }
    if (object.contains("poseId")) {
        if (!resolveJointsOrPoseRef(poses, object, &frame.joints, error)) {
            return false;
        }
    } else {
        const QJsonValue value = object.value("joints");
        if (!value.isArray() || value.toArray().size() != Hand_MaxBones) {
            *error = "joints must contain 26 OpenXR entries";
            return false;
        }
        auto joints = std::make_shared<SyntheticHandInput::JointPoses>();
        int index = 0;
        for (const QJsonValue& item : value.toArray()) {
            const QJsonObject joint = item.toObject();
            double position[3], rotation[4] = {0, 0, 0, 1};
            if (!item.isObject() ||
                !readJointComponents(joint.value("position"), 3, 1e12, position, error) ||
                (joint.contains("rotation") &&
                 !readJointComponents(joint.value("rotation"), 4, 1e12, rotation, error))) {
                return false;
            }
            (*joints)[index].position = QVector3D(position[0], position[1], position[2]);
            const QQuaternion q(rotation[3], rotation[0], rotation[1], rotation[2]);
            if (q.length() < kSyntheticHandMinQuaternionNorm) {
                *error = "projection quaternion must have a nonzero norm";
                return false;
            }
            (*joints)[index++].rotation = q.normalized();
        }
        frame.joints = joints;
    }
    double x = 0.5, y = 0.5, depth = 0.6;
    const char* depthField = object.contains("depthMeters") ? "depthMeters" : "depth";
    if (!readBoundedNumber(object, "x", x, 0, 1, &x, error) ||
        !readBoundedNumber(object, "y", y, 0, 1, &y, error) ||
        !readBoundedNumber(object, depthField, depth, 0.05, 5, &depth, error) ||
        !readRootTransform(object, &frame.rootTransform, error)) {
        return false;
    }
    frame.normalizedPosition = QPointF(x, y);
    frame.depthMeters = depth;
    track.keyframes.append(frame);
    // Legacy projections accept world positions, which need not fit the
    // injection local-space bound. New transformed/local pose refs do.
    return evaluateHandTrack(track, 0, sample, error,
                             object.contains("rootTransform") || object.contains("poseId"));
}
void purgeExpiredHandTimelineSessions(
        QHash<QString, HandTimelineSession>& sessions, qint64 nowMs) {
    for (auto it = sessions.begin(); it != sessions.end();) {
        if (nowMs - it->lastAccessMs > kHandTimelineIdleTtlMs) {
            it = sessions.erase(it);
        } else {
            ++it;
        }
    }
}

// Parse one frame without enforcing track ordering or endpoint gestures.
bool readHandKeyframe(
        const QHash<QString, HandPoseEntry>& poses,
        const QJsonValue& value,
        const QString& path,
        int maxAtMs,
        SyntheticHandInput::Gesture inheritedGesture,
        SyntheticHandInput::Keyframe* keyframe,
        QString* error) {
    if (!value.isObject()) {
        *error = path + " must be an object";
        return false;
    }
    const QJsonObject object = value.toObject();
    if (!object.contains("atMs") || !object.contains("x") ||
        !object.contains("y") || !object.contains("depthMeters")) {
        *error = path + " requires atMs, x, y, and depthMeters";
        return false;
    }

    QString parseError;
    double x = 0.0;
    double y = 0.0;
    double depthMeters = 0.0;
    if (!readBoundedInteger(object, "atMs", 0, 0, maxAtMs,
                            &keyframe->atMs, &parseError) ||
        !readBoundedNumber(object, "x", 0.0, 0.0, 1.0, &x, &parseError) ||
        !readBoundedNumber(object, "y", 0.0, 0.0, 1.0, &y, &parseError) ||
        !readBoundedNumber(object, "depthMeters",
                           kSyntheticHandDefaultDepthMeters,
                           kSyntheticHandMinDepthMeters,
                           kSyntheticHandMaxDepthMeters, &depthMeters,
                           &parseError)) {
        *error = path + ": " + parseError;
        return false;
    }
    keyframe->normalizedPosition = QPointF(x, y);
    keyframe->depthMeters = static_cast<float>(depthMeters);
    keyframe->gesture = inheritedGesture;
    const QJsonValue gestureValue = object.value("gesture");
    if (!gestureValue.isUndefined() &&
        (!gestureValue.isString() ||
         !syntheticGestureFromName(gestureValue.toString(), &keyframe->gesture))) {
        *error = path + ".gesture must be open, pinch, or release";
        return false;
    }
    if (!resolveJointsOrPoseRef(poses, object, &keyframe->joints, &parseError) ||
        !readRootTransform(object, &keyframe->rootTransform, &parseError)) {
        *error = path + ": " + parseError;
        return false;
    }
    if (object.contains("rootTransform") && !keyframe->joints) {
        *error = "rootTransform requires joints or poseId";
        return false;
    }
    return true;
}

// Parse one append chunk for a single hand.  `existing` is the session's
// merged tracks, used to continue atMs ordering and gesture inheritance
// across chunk boundaries.  `chunkTrack` holds only this chunk's keyframes;
// the caller merges them into the session.
bool readHandTimelineChunkTrack(
        const QHash<QString, HandPoseEntry>& poses,
        const QJsonObject& trackObject,
        const QHash<QString, SyntheticHandInput::Track>& existing,
        QString* handId,
        SyntheticHandInput::Track* chunkTrack,
        int* addedKeyframes,
        QString* error) {
    const QString hand = trackObject.value("hand").toString();
    if (hand != "left" && hand != "right") {
        *error = "tracks[].hand must be left or right";
        return false;
    }
    *handId = hand;

    const QJsonValue keyframesValue = trackObject.value("keyframes");
    if (!keyframesValue.isArray()) {
        *error = QString("tracks[%1].keyframes must be an array").arg(hand);
        return false;
    }
    const QJsonArray keyframesArray = keyframesValue.toArray();
    if (keyframesArray.isEmpty() ||
        keyframesArray.size() > kHandTimelineAppendMaxKeyframes) {
        *error = QString("tracks[%1].keyframes chunk must contain between 1 "
                         "and %2 keyframes")
                         .arg(hand)
                         .arg(kHandTimelineAppendMaxKeyframes);
        return false;
    }

    const bool merging = existing.contains(hand);
    int previousAtMs = -1;
    SyntheticHandInput::Gesture inheritedGesture =
            SyntheticHandInput::Gesture::Open;
    if (merging) {
        const QVector<SyntheticHandInput::Keyframe>& stored =
                existing.value(hand).keyframes;
        if (!stored.isEmpty()) {
            previousAtMs = stored.last().atMs;
            inheritedGesture = stored.last().gesture;
        }
        if (stored.size() + keyframesArray.size() >
            kHandTimelineMaxKeyframesPerHand) {
            *error = QString("hand timeline %1 exceeds %2 keyframes for one "
                             "hand")
                             .arg(hand)
                             .arg(kHandTimelineMaxKeyframesPerHand);
            return false;
        }
    }

    QVector<SyntheticHandInput::Keyframe> keyframes;
    keyframes.reserve(keyframesArray.size());
    for (int index = 0; index < keyframesArray.size(); ++index) {
        const QJsonValue keyframeValue = keyframesArray.at(index);
        const QString path = QString("tracks[%1].keyframes[%2]")
                                     .arg(hand).arg(index);
        SyntheticHandInput::Keyframe keyframe;
        if (!readHandKeyframe(poses, keyframeValue, path,
                              kHandTimelineSessionDurationMs, inheritedGesture,
                              &keyframe, error)) {
            return false;
        }
        if (!merging && index == 0 && keyframe.atMs != 0) {
            *error = QString("the first chunk for hand %1 must start at "
                             "atMs=0")
                             .arg(hand);
            return false;
        }
        if (keyframe.atMs <= previousAtMs) {
            *error = QString("tracks[%1].keyframes[%2].atMs must increase "
                             "strictly across and within chunks")
                             .arg(hand)
                             .arg(index);
            return false;
        }

        if (!merging && index == 0 &&
            keyframeValue.toObject().value("gesture").isUndefined()) {
            *error = QString("the first keyframe for hand %1 requires an "
                             "explicit gesture (open or pinch)")
                             .arg(hand);
            return false;
        }
        if (!merging && index == 0 &&
            keyframe.gesture == SyntheticHandInput::Gesture::Release) {
            *error = QString("the first keyframe for hand %1 must start with "
                             "open or pinch")
                             .arg(hand);
            return false;
        }

        keyframes.append(keyframe);
        previousAtMs = keyframe.atMs;
        inheritedGesture = keyframe.gesture;
    }

    chunkTrack->rightHand = (hand == "right");
    chunkTrack->keyframes = std::move(keyframes);
    *addedKeyframes = chunkTrack->keyframes.size();
    return true;
}
#endif  // ENABLE_HANDTRACKING

QJsonObject handCatalogOperation(const QString& name,
                                 const QString& layer,
                                 const QString& status,
                                 const QString& capability,
                                 bool agentSelectable,
                                 const QString& summary) {
    QJsonObject item;
    item.insert("name", name);
    item.insert("layer", layer);
    item.insert("status", status);
    item.insert("agentSelectable", agentSelectable);
    item.insert("summary", summary);
    if (!capability.isEmpty()) {
        item.insert("capability", capability);
    }
    return item;
}

}  // namespace

void EmulatorTestServer::purgeHandAuthoringCache() {
#if ENABLE_HANDTRACKING
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    purgeExpiredHandPoses(mHandAuthoringStore->poses, nowMs);
    purgeExpiredHandTimelineSessions(mHandAuthoringStore->timelines, nowMs);
#endif
}

bool EmulatorTestServer::syntheticHandInputActive() const {
#if ENABLE_HANDTRACKING
    return mSyntheticHandInput && mSyntheticHandInput->inputActive();
#else
    return false;
#endif
}

bool EmulatorTestServer::syntheticGazeInputActive() const {
#if ENABLE_HANDTRACKING
    return mSyntheticHandInput && mSyntheticHandInput->gazeActive();
#else
    return false;
#endif
}

QJsonObject EmulatorTestServer::gazeState() const {
#if ENABLE_HANDTRACKING
    if (mSyntheticHandInput) {
        return mSyntheticHandInput->gazeState();
    }
#endif
    return QJsonObject{{"supported", false}, {"active", false}};
}

QJsonObject EmulatorTestServer::setGaze(const QJsonObject& request) {
#if !ENABLE_HANDTRACKING
    return errorResponse(request, "synthetic gaze unavailable in this build");
#else
    if (!mSyntheticHandInput || guestPointerActionActive()) {
        return errorResponse(request, "gaze unavailable during pointer input");
    }
    const QSet<QString> allowed{"op",        "action",          "version",
                                "requestId", "coordinateSpace", "x",
                                "y",         "depthMeters",     "leaseMs"};
    for (auto it = request.begin(); it != request.end(); ++it) {
        if (!allowed.contains(it.key())) {
            return errorResponse(request, "unexpected gaze field: " + it.key());
        }
    }
    if (!request.contains("x") || !request.contains("y") ||
        (request.contains("coordinateSpace") &&
         request.value("coordinateSpace") != QJsonValue("normalized"))) {
        return errorResponse(request, "gaze requires normalized x and y");
    }
    double x = 0.0, y = 0.0, depth = 0.0;
    int lease = 0;
    QString error;
    if (!readBoundedNumber(request, "x", 0.0, 0.0, 1.0, &x, &error) ||
        !readBoundedNumber(request, "y", 0.0, 0.0, 1.0, &y, &error) ||
        !readBoundedNumber(request, "depthMeters",
                           kSyntheticGazeDefaultDepthMeters,
                           kSyntheticGazeMinDepthMeters,
                           kSyntheticGazeMaxDepthMeters, &depth, &error) ||
        !readBoundedInteger(request, "leaseMs", kSyntheticHandDefaultLeaseMs,
                            kSyntheticHandMinLeaseMs, kSyntheticHandMaxLeaseMs,
                            &lease, &error) ||
        !mSyntheticHandInput->setGaze(QPointF(x, y), static_cast<float>(depth),
                                      lease, &error)) {
        return errorResponse(request, error);
    }
    QJsonObject data = gazeState();
    data.insert("accepted", true);
    data.insert("guestAcknowledged", false);
    return successResponse(request, data);
#endif
}

QJsonObject EmulatorTestServer::releaseGaze(const QJsonObject& request) {
#if !ENABLE_HANDTRACKING
    return errorResponse(request, "synthetic gaze unavailable in this build");
#else
    const QSet<QString> allowed{"op", "action", "version", "requestId"};
    for (auto it = request.begin(); it != request.end(); ++it) {
        if (!allowed.contains(it.key())) {
            return errorResponse(request, "release_gaze accepts no parameters");
        }
    }
    QString error;
    if (!mSyntheticHandInput || !mSyntheticHandInput->releaseGaze(&error)) {
        return errorResponse(request,
                             error.isEmpty() ? "gaze unavailable" : error);
    }
    QJsonObject data = gazeState();
    data.insert("accepted", true);
    data.insert("guestAcknowledged", false);
    return successResponse(request, data);
#endif
}

QJsonObject EmulatorTestServer::syntheticHandState() const {
    QJsonObject data;
#if ENABLE_HANDTRACKING
    data.insert("supported", true);
    data.insert("guestHandtrackingEnabled", true);
    data.insert("runtimeGuestHandtrackingEnabled",
                HandRuntimeConfig::isGuestHandtrackingEnabled());
    if (!mSyntheticHandInput) {
        data.insert("active", false);
        return data;
    }

    const SyntheticHandInput::State state = mSyntheticHandInput->state();
    data.insert("active", state.active);
    data.insert("source", "synthetic");
    data.insert("mode", state.sequenceActive
                                ? "sequence"
                                : (state.active ? "gesture" : "idle"));
    data.insert("hand", state.hands.size() > 1
                                ? "both"
                                : (state.rightHand ? "right" : "left"));
    data.insert("gesture", syntheticGestureName(state.gesture));
    data.insert("coordinateSpace", "normalized");
    QJsonObject normalized;
    normalized.insert("x", state.normalizedPosition.x());
    normalized.insert("y", state.normalizedPosition.y());
    data.insert("normalized", normalized);
    data.insert("depthMeters", state.depthMeters);
    data.insert("leaseRemainingMs", state.leaseRemainingMs);
    QJsonArray hands;
    for (const SyntheticHandInput::TrackedHandState& hand : state.hands) {
        QJsonObject item;
        item.insert("active", hand.active);
        item.insert("hand", hand.rightHand ? "right" : "left");
        item.insert("gesture", syntheticGestureName(hand.gesture));
        QJsonObject handPosition;
        handPosition.insert("x", hand.normalizedPosition.x());
        handPosition.insert("y", hand.normalizedPosition.y());
        item.insert("normalized", handPosition);
        item.insert("depthMeters", hand.depthMeters);
        item.insert("poseSource", hand.customJoints ? "joints" : "template");
        hands.append(item);
    }
    data.insert("hands", hands);
    data.insert("sequenceAction", handActionState(0));
    data.insert("frameFormat", "HandFrameWire");
    data.insert("guestPipe", "handstrack");
    data.insert("guestResultAvailable", false);
    if (!state.error.isEmpty()) {
        data.insert("error", state.error);
    }
#else
    data.insert("supported", false);
    data.insert("active", false);
#endif
    return data;
}

QJsonObject EmulatorTestServer::handActionState(quint64 actionId) const {
    QJsonObject data;
#if ENABLE_HANDTRACKING
    if (!mSyntheticHandInput) {
        return data;
    }
    SyntheticHandInput::SequenceAction action;
    if (!mSyntheticHandInput->sequenceAction(actionId, &action)) {
        return data;
    }
    const QString state = syntheticSequenceStageName(action.stage);
    data.insert("actionId", static_cast<double>(action.actionId));
    data.insert("state", state);
    data.insert("active",
                action.stage == SyntheticHandInput::SequenceStage::Running ||
                        action.stage ==
                                SyntheticHandInput::SequenceStage::Releasing);
    data.insert("type", action.trajectory.isEmpty() ? "hand_sequence"
                                                    : "hand_trajectory");
    if (!action.trajectory.isEmpty()) {
        data.insert("trajectory", action.trajectory);
    }
    data.insert("trackCount", action.trackCount);
    data.insert("customJoints", action.customJoints);
    if (!action.referenceSkeletons.isEmpty()) {
        data.insert("referenceSkeletons", action.referenceSkeletons);
    }
    if (!action.endReason.isEmpty()) {
        data.insert("endReason", action.endReason);
    }
    if (!action.cleanupErrors.isEmpty()) {
        data.insert("cleanupErrors", QJsonArray::fromStringList(action.cleanupErrors));
    }
    data.insert("gaze", action.gaze);
    if (!action.gazeFollow.isEmpty()) {
        data.insert("gazeFollow", action.gazeFollow);
    }
    if (action.customJoints) {
        data.insert("jointSpace", "anchor_local");
        data.insert("jointOrder", "openxr");
    }
    data.insert("elapsedMs", action.elapsedMs);
    data.insert("durationMs", action.durationMs);
    QJsonObject hostTiming;
    const qint64 hostNowMs = QDateTime::currentMSecsSinceEpoch();
    hostTiming.insert("hostNowMs", static_cast<double>(hostNowMs));
    hostTiming.insert("startedHostMs",
                      static_cast<double>(action.startedHostMs));
    hostTiming.insert(
            "hostElapsedMs",
            static_cast<double>(std::max<qint64>(
                    0, hostNowMs - action.startedHostMs)));
    hostTiming.insert("appliedKeyframeCount", action.appliedKeyframeCount);
    hostTiming.insert("lastKeyframeTimelineMs",
                      action.lastKeyframeTimelineMs);
    hostTiming.insert("lastKeyframeApplyHostMs",
                      static_cast<double>(action.lastKeyframeApplyHostMs));
    hostTiming.insert("clockBasis",
                      "host QDateTime wall ms; Guest/ROM latency excluded");
    data.insert("hostTiming", hostTiming);
    data.insert("dispatchScope", "host");
    data.insert("guestResultAvailable", false);
    data.insert("cancelSupported", true);
    if (!action.error.isEmpty()) {
        data.insert("error", action.error);
    }
#else
    Q_UNUSED(actionId);
#endif
    return data;
}

QJsonObject EmulatorTestServer::setHandGesture(const QJsonObject& request) {
#if !ENABLE_HANDTRACKING
    return errorResponse(request,
                         "synthetic hand input unavailable in this build");
#else
    if (!mSyntheticHandInput || !m_pCmdHandle) {
        return errorResponse(request, "synthetic hand input unavailable");
    }
    if (guestPointerActionActive()) {
        return errorResponse(
                request,
                "cannot change hand gesture while a pointer action is active");
    }
    if (m_pCmdHandle->trackingMode() != TrackingMode::EYE_HAND_TRACKING) {
        return errorResponse(request, "eye-hand tracking mode is not active");
    }

    const QString hand = request.value("hand").toString();
    if (hand != "left" && hand != "right") {
        return errorResponse(request, "hand must be left or right");
    }
    const bool rightHand = hand == "right";
    const QString gesture = request.value("gesture").toString();
    QString error;
    bool accepted = false;
    if (gesture == "release") {
        if (request.contains("coordinateSpace") || request.contains("x") ||
            request.contains("y") || request.contains("depthMeters") ||
            request.contains("leaseMs")) {
            return errorResponse(
                    request,
                    "release does not accept position, depth, or lease fields");
        }
        accepted = mSyntheticHandInput->release(rightHand, &error);
    } else {
        SyntheticHandInput::Gesture gestureValue;
        if (gesture == "open") {
            gestureValue = SyntheticHandInput::Gesture::Open;
        } else if (gesture == "pinch") {
            gestureValue = SyntheticHandInput::Gesture::Pinch;
        } else {
            return errorResponse(request,
                                 "gesture must be open, pinch, or release");
        }

        const QString coordinateSpace =
                request.value("coordinateSpace").toString("normalized");
        if (coordinateSpace != "normalized") {
            return errorResponse(request, "coordinateSpace must be normalized");
        }

        const SyntheticHandInput::State previous = mSyntheticHandInput->state();
        double x = previous.active ? previous.normalizedPosition.x() : 0.5;
        double y = previous.active ? previous.normalizedPosition.y() : 0.5;
        double depthMeters = previous.active ? previous.depthMeters
                                             : kSyntheticHandDefaultDepthMeters;
        int leaseMs = kSyntheticHandDefaultLeaseMs;
        if (!readBoundedNumber(request, "x", x, 0.0, 1.0, &x, &error) ||
            !readBoundedNumber(request, "y", y, 0.0, 1.0, &y, &error) ||
            !readBoundedNumber(request, "depthMeters", depthMeters,
                               kSyntheticHandMinDepthMeters,
                               kSyntheticHandMaxDepthMeters, &depthMeters,
                               &error) ||
            !readBoundedInteger(request, "leaseMs",
                                kSyntheticHandDefaultLeaseMs,
                                kSyntheticHandMinLeaseMs,
                                kSyntheticHandMaxLeaseMs, &leaseMs, &error)) {
            return errorResponse(request, error);
        }

        accepted = mSyntheticHandInput->setGesture(
                rightHand, gestureValue, QPointF(x, y),
                static_cast<float>(depthMeters), leaseMs, &error);
    }
    if (!accepted) {
        return errorResponse(request, error);
    }

    QJsonObject data = syntheticHandState();
    data.insert("accepted", true);
    data.insert("guestAcknowledged", false);
    return successResponse(request, data);
#endif
}

QJsonObject EmulatorTestServer::setSyntheticHandFrame(
        const QJsonObject& request) {
#if !ENABLE_HANDTRACKING
    return errorResponse(request,
                         "synthetic hand input unavailable in this build");
#else
    if (request.contains("hands")) {
        return setSyntheticHandFrames(request);
    }
    if (request.contains("recordDiagnostics")) {
        return errorResponse(request, "recordDiagnostics requires the action-based hands form");
    }
    if (!mSyntheticHandInput || !m_pCmdHandle) {
        return errorResponse(request, "synthetic hand input unavailable");
    }
    if (guestPointerActionActive()) {
        return errorResponse(
                request,
                "cannot set a synthetic hand frame while a pointer action "
                "is active");
    }
    if (m_pCmdHandle->trackingMode() != TrackingMode::EYE_HAND_TRACKING) {
        return errorResponse(request, "eye-hand tracking mode is not active");
    }

    const QString hand = request.value("hand").toString();
    if (hand != "left" && hand != "right") {
        return errorResponse(request, "hand must be left or right");
    }
    const bool rightHand = hand == "right";

    const QString coordinateSpace =
            request.value("coordinateSpace").toString("normalized");
    if (coordinateSpace != "normalized") {
        return errorResponse(request, "coordinateSpace must be normalized");
    }

    // Gesture is only an auxiliary interaction semantic; the supplied 26
    // joints fully determine the rendered hand pose.
    SyntheticHandInput::Gesture gestureValue =
            SyntheticHandInput::Gesture::Pinch;
    const QJsonValue gestureJson = request.value("gesture");
    if (!gestureJson.isUndefined()) {
        const QString gesture = gestureJson.toString();
        if (gesture == "open") {
            gestureValue = SyntheticHandInput::Gesture::Open;
        } else if (gesture == "pinch") {
            gestureValue = SyntheticHandInput::Gesture::Pinch;
        } else {
            return errorResponse(
                    request,
                    "gesture must be open or pinch; use set_hand_gesture "
                    "with gesture=release to clear a held frame");
        }
    }

    QString error;
    std::shared_ptr<const SyntheticHandInput::JointPoses> joints;
    if (!resolveJointsOrPoseRef(mHandAuthoringStore->poses, request, &joints,
                               &error) || !joints) {
        return errorResponse(
                request,
                QString("set_synthetic_hand_frame requires either inline 26 "
                        "joint poses or a previously stored poseId: %1")
                        .arg(error));
    }
    SyntheticHandInput::Keyframe poseFrame;
    poseFrame.joints = joints;
    if (!readRootTransform(request, &poseFrame.rootTransform, &error)) {
        return errorResponse(request, error);
    }
    SyntheticHandInput::Track poseTrack;
    poseTrack.rightHand = rightHand;
    poseTrack.keyframes.append(poseFrame);
    HandPoseSample poseSample;
    if (!evaluateHandTrack(poseTrack, 0, &poseSample, &error)) {
        return errorResponse(request, error);
    }
    joints = std::make_shared<const SyntheticHandInput::JointPoses>(poseSample.joints);

    // Position/depth default to the currently active hand anchor, matching
    // set_hand_gesture so interactive callers can update only the joints.
    const SyntheticHandInput::State previous = mSyntheticHandInput->state();
    double x = previous.active ? previous.normalizedPosition.x() : 0.5;
    double y = previous.active ? previous.normalizedPosition.y() : 0.5;
    double depthMeters = previous.active ? previous.depthMeters
                                         : kSyntheticHandDefaultDepthMeters;
    int leaseMs = kSyntheticHandDefaultLeaseMs;
    if (!readBoundedNumber(request, "x", x, 0.0, 1.0, &x, &error) ||
        !readBoundedNumber(request, "y", y, 0.0, 1.0, &y, &error) ||
        !readBoundedNumber(request, "depthMeters", depthMeters,
                           kSyntheticHandMinDepthMeters,
                           kSyntheticHandMaxDepthMeters, &depthMeters,
                           &error) ||
        !readBoundedInteger(request, "leaseMs",
                            kSyntheticHandDefaultLeaseMs,
                            kSyntheticHandMinLeaseMs,
                            kSyntheticHandMaxLeaseMs, &leaseMs, &error)) {
        return errorResponse(request, error);
    }

    if (!mSyntheticHandInput->setGesture(
                rightHand, gestureValue, QPointF(x, y),
                static_cast<float>(depthMeters), leaseMs, &error, joints)) {
        return errorResponse(request, error);
    }
    touchHandPoseReferences(mHandAuthoringStore->poses, request,
                            QDateTime::currentMSecsSinceEpoch());

    QJsonObject data = syntheticHandState();
    data.insert("accepted", true);
    data.insert("op", QStringLiteral("set_synthetic_hand_frame"));
    data.insert("hand", hand);
    data.insert("leaseMs", leaseMs);
    data.insert("jointCount", static_cast<int>(Hand_MaxBones));
    data.insert("guestAcknowledged", false);
    return successResponse(request, data);
#endif
}

QJsonObject EmulatorTestServer::setSyntheticHandFrames(
        const QJsonObject& request) {
#if !ENABLE_HANDTRACKING
    return errorResponse(request, "synthetic hand input unavailable in this build");
#else
    if (!mSyntheticHandInput || !m_pCmdHandle) {
        return errorResponse(request, "synthetic hand input unavailable");
    }
    if (guestPointerActionActive()) {
        return errorResponse(request, "another input action is active");
    }
    for (const char* field : {"hand", "joints", "poseId", "gesture", "x", "y",
                              "depthMeters", "rootTransform"}) {
        if (request.contains(field)) {
            return errorResponse(request, "hands cannot be combined with single-hand fields");
        }
    }
    if (request.value("coordinateSpace").toString("normalized") != "normalized") {
        return errorResponse(request, "coordinateSpace must be normalized");
    }
    QString error;
    int leaseMs = kSyntheticHandDefaultLeaseMs;
    bool recordDiagnostics = false;
    if (!readBoundedInteger(request, "leaseMs", kSyntheticHandDefaultLeaseMs,
                             kSyntheticHandMinLeaseMs, kSyntheticHandMaxLeaseMs,
                             &leaseMs, &error) ||
        !readTrajectoryBool(request, "recordDiagnostics", false,
                            &recordDiagnostics, &error)) {
        return errorResponse(request, error);
    }
    const QJsonValue handsValue = request.value("hands");
    if (!handsValue.isArray() || handsValue.toArray().size() != 2) {
        return errorResponse(request, "hands requires exactly left and right entries");
    }
    QVector<SyntheticHandInput::Track> tracks;
    for (const QJsonValue& value : handsValue.toArray()) {
        const QJsonObject hand = value.toObject();
        const QString side = hand.value("hand").toString();
        if (!value.isObject() || (side != "left" && side != "right")) {
            return errorResponse(request, "hands[].hand must be left or right");
        }
        SyntheticHandInput::Track track;
        track.rightHand = side == "right";
        SyntheticHandInput::Keyframe frame;
        const QString gesture = hand.value("gesture").toString("pinch");
        if ((gesture != "pinch" && gesture != "open") ||
            !syntheticGestureFromName(gesture, &frame.gesture)) {
            return errorResponse(request, "hands[].gesture must be open or pinch");
        }
        double x = 0.5, y = 0.5, depth = kSyntheticHandDefaultDepthMeters;
        if (!readBoundedNumber(hand, "x", 0.5, 0, 1, &x, &error) ||
            !readBoundedNumber(hand, "y", 0.5, 0, 1, &y, &error) ||
            !readBoundedNumber(hand, "depthMeters", depth,
                               kSyntheticHandMinDepthMeters,
                               kSyntheticHandMaxDepthMeters, &depth, &error) ||
            !resolveJointsOrPoseRef(mHandAuthoringStore->poses, hand, &frame.joints, &error) ||
            !readRootTransform(hand, &frame.rootTransform, &error)) {
            return errorResponse(request, error);
        }
        if (!frame.joints) {
            return errorResponse(request, "each held hand requires joints or poseId");
        }
        frame.normalizedPosition = QPointF(x, y);
        frame.depthMeters = float(depth);
        track.keyframes.append(frame);
        frame.atMs = leaseMs;
        frame.gesture = SyntheticHandInput::Gesture::Release;
        track.keyframes.append(frame);
        tracks.append(track);
    }
    quint64 actionId = 0;
    if (!mSyntheticHandInput->startSequence(
                tracks, "synthetic_hand_frame", {}, QString(), &actionId, &error,
                1.0, recordDiagnostics)) {
        return errorResponse(request, error);
    }
    touchHandPoseReferences(mHandAuthoringStore->poses, request,
                            QDateTime::currentMSecsSinceEpoch());
    QJsonObject data = handActionState(actionId);
    data.insert("accepted", true);
    data.insert("op", "set_synthetic_hand_frame");
    data.insert("hand", "both");
    data.insert("leaseMs", leaseMs);
    data.insert("guestAcknowledged", false);
    return successResponse(request, data);
#endif
}

QJsonObject EmulatorTestServer::handTimelineCreate(
        const QJsonObject& request) {
#if !ENABLE_HANDTRACKING
    return errorResponse(request,
                         "synthetic hand input unavailable in this build");
#else
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    purgeHandAuthoringCache();
    if (mHandAuthoringStore->timelines.size() >= kHandTimelineMaxSessions) {
        return errorResponse(request, "hand timeline session capacity reached");
    }

    double playbackRate = 1.0;
    QString error;
    if (request.contains("playbackRate") &&
        !readBoundedNumber(request, "playbackRate", 1.0,
                           kSyntheticHandSequenceMinPlaybackRate,
                           kSyntheticHandSequenceMaxPlaybackRate,
                           &playbackRate, &error)) {
        return errorResponse(request, error);
    }

    HandTimelineSession session;
    session.id = QString("htl_%1_%2").arg(nowMs).arg(
            ++mHandAuthoringStore->timelineSerial);
    session.playbackRate = playbackRate;
    session.createdAtMs = nowMs;
    session.lastAccessMs = nowMs;
    mHandAuthoringStore->timelines.insert(session.id, session);

    QJsonObject limits;
    limits.insert("maxTracks", kHandTimelineMaxTracks);
    limits.insert("appendMaxKeyframesPerHandChunk",
                  kHandTimelineAppendMaxKeyframes);
    limits.insert("maxKeyframesPerHand", kHandTimelineMaxKeyframesPerHand);
    limits.insert("maxTotalKeyframes", kHandTimelineMaxTotalKeyframes);
    limits.insert("maxDurationMs", kHandTimelineSessionDurationMs);
    limits.insert("idleTtlMs", static_cast<int>(kHandTimelineIdleTtlMs));
    limits.insert("requestTransportBytes", 65536);
    limits.insert("maxSessions", kHandTimelineMaxSessions);
    limits.insert("cacheMaxKeyframes", kHandTimelineCacheMaxKeyframes);
    limits.insert("purgeIntervalMs", kHandAuthoringPurgeIntervalMs);

    QJsonObject data;
    data.insert("accepted", true);
    data.insert("timelineId", session.id);
    data.insert("playbackRate", playbackRate);
    data.insert("limits", limits);
    data.insert("guestAcknowledged", false);
    return successResponse(request, data);
#endif
}

QJsonObject EmulatorTestServer::handTimelineAppend(
        const QJsonObject& request) {
#if !ENABLE_HANDTRACKING
    return errorResponse(request,
                         "synthetic hand input unavailable in this build");
#else
    const QString timelineId = request.value("timelineId").toString();
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    purgeHandAuthoringCache();
    auto sessionIt = mHandAuthoringStore->timelines.find(timelineId);
    if (timelineId.isEmpty() ||
        sessionIt == mHandAuthoringStore->timelines.end() ||
        nowMs - sessionIt->lastAccessMs > kHandTimelineIdleTtlMs) {
        return errorResponse(
                request,
                "unknown or expired timelineId; call hand_timeline/create "
                "first");
    }
    // Parse against a private candidate; any rejected hand leaves the builder
    // (including its TTL and counters) exactly as it was before this request.
    HandTimelineSession session = sessionIt.value();

    const QJsonValue tracksValue = request.value("tracks");
    if (!tracksValue.isArray() || tracksValue.toArray().isEmpty() ||
        tracksValue.toArray().size() > kHandTimelineMaxTracks) {
        return errorResponse(
                request,
                QString("tracks must contain between 1 and %1 hand chunks")
                        .arg(kHandTimelineMaxTracks));
    }

    QSet<QString> seenHands;
    QJsonObject handCounts;
    int appendedTotal = 0;
    const QJsonArray tracksArray = tracksValue.toArray();
    for (const QJsonValue& trackValue : tracksArray) {
        if (!trackValue.isObject()) {
            return errorResponse(request, "tracks[] must be objects");
        }
        const QJsonObject trackObject = trackValue.toObject();
        QString handId;
        SyntheticHandInput::Track chunk;
        int added = 0;
        QString parseError;
        if (!readHandTimelineChunkTrack(mHandAuthoringStore->poses,
                                        trackObject, session.tracks, &handId,
                                        &chunk, &added, &parseError)) {
            return errorResponse(request, parseError);
        }
        if (seenHands.contains(handId)) {
            return errorResponse(
                    request, "one append request must use unique hands");
        }
        if (session.totalKeyframes + added >
            kHandTimelineMaxTotalKeyframes) {
            return errorResponse(
                    request,
                    QString("hand timeline exceeds %1 total keyframes")
                            .arg(kHandTimelineMaxTotalKeyframes));
        }
        seenHands.insert(handId);
        if (session.tracks.contains(handId)) {
            if (trackObject.contains("skeletonConstraint")) {
                return errorResponse(request, "skeletonConstraint is fixed by the first chunk");
            }
            session.tracks[handId].keyframes += chunk.keyframes;
        } else {
            if (!readSkeletonConstraint(mHandAuthoringStore->poses,
                                        trackObject, &chunk, &parseError)) {
                return errorResponse(request, parseError);
            }
            session.tracks.insert(handId, chunk);
        }
        if (!validateHandTrackGeometry(session.tracks[handId], &parseError)) {
            return errorResponse(request, parseError);
        }
        session.totalKeyframes += added;
        appendedTotal += added;
    }
    if (mHandAuthoringStore->totalKeyframes() + appendedTotal >
        kHandTimelineCacheMaxKeyframes) {
        return errorResponse(request, "hand timeline cache keyframe budget exceeded");
    }
    session.lastAccessMs = nowMs;
    ++session.revision;
    sessionIt.value() = session;
    touchHandPoseReferences(mHandAuthoringStore->poses, request, nowMs);

    for (auto it = session.tracks.constBegin();
         it != session.tracks.constEnd(); ++it) {
        handCounts.insert(it.key(),
                          static_cast<int>(it.value().keyframes.size()));
    }

    QJsonObject data;
    data.insert("accepted", true);
    data.insert("timelineId", timelineId);
    data.insert("appendedKeyframes", appendedTotal);
    data.insert("handKeyframeCounts", handCounts);
    data.insert("totalKeyframes", session.totalKeyframes);
    data.insert("planId", session.id + ":" + QString::number(session.revision));
    data.insert("idleTtlMs", static_cast<int>(kHandTimelineIdleTtlMs));
    data.insert("guestAcknowledged", false);
    return successResponse(request, data);
#endif
}

QJsonObject EmulatorTestServer::handTimelineCommit(
        const QJsonObject& request) {
#if !ENABLE_HANDTRACKING
    return errorResponse(request,
                         "synthetic hand input unavailable in this build");
#else
    bool dryRun = false;
    QString error;
    if (!readTrajectoryBool(request, "dryRun", false, &dryRun, &error)) {
        return errorResponse(request, error);
    }
    const QString timelineId = request.value("timelineId").toString();
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    auto sessionIt = mHandAuthoringStore->timelines.find(timelineId);
    if (timelineId.isEmpty() ||
        sessionIt == mHandAuthoringStore->timelines.end() ||
        nowMs - sessionIt->lastAccessMs > kHandTimelineIdleTtlMs) {
        return errorResponse(
                request,
                "unknown or expired timelineId; call hand_timeline/create "
                "first");
    }
    HandTimelineSession& session = sessionIt.value();

    double playbackRate = session.playbackRate;
    if (request.contains("playbackRate") &&
        !readBoundedNumber(request, "playbackRate", session.playbackRate,
                           kSyntheticHandSequenceMinPlaybackRate,
                           kSyntheticHandSequenceMaxPlaybackRate,
                           &playbackRate, &error)) {
        return errorResponse(request, error);
    }

    if (session.tracks.isEmpty() ||
        session.tracks.size() > kHandTimelineMaxTracks) {
        return errorResponse(request,
                             "hand timeline must contain one or two hands");
    }

    QVector<SyntheticHandInput::Track> tracks;
    tracks.reserve(session.tracks.size());
    int durationMs = 0;
    int committedKeyframes = 0;
    for (const QString& side : {QStringLiteral("left"), QStringLiteral("right")}) {
        const auto it = session.tracks.constFind(side);
        if (it == session.tracks.cend()) {
            continue;
        }
        const SyntheticHandInput::Track& track = it.value();
        const QVector<SyntheticHandInput::Keyframe>& keyframes =
                track.keyframes;
        if (keyframes.size() < 2) {
            return errorResponse(
                    request,
                    QString("hand timeline %1 needs at least two keyframes "
                            "ending in release")
                            .arg(it.key()));
        }
        if (keyframes.first().atMs != 0 ||
            keyframes.first().gesture ==
                    SyntheticHandInput::Gesture::Release) {
            return errorResponse(
                    request,
                    QString("hand timeline %1 must start at atMs=0 with open "
                            "or pinch")
                            .arg(it.key()));
        }
        if (keyframes.last().gesture !=
            SyntheticHandInput::Gesture::Release) {
            return errorResponse(
                    request,
                    QString("hand timeline %1 final keyframe must explicitly "
                            "use gesture=release before commit")
                            .arg(it.key()));
        }
        durationMs = std::max(durationMs, keyframes.last().atMs);
        committedKeyframes += keyframes.size();
        tracks.append(track);
    }
    if (durationMs < kSyntheticHandSequenceMinDurationMs) {
        return errorResponse(
                request,
                QString("hand timeline duration must be at least %1 ms")
                        .arg(kSyntheticHandSequenceMinDurationMs));
    }
    if (durationMs > kHandTimelineSessionDurationMs) {
        return errorResponse(
                request,
                QString("hand timeline duration exceeds %1 ms")
                        .arg(kHandTimelineSessionDurationMs));
    }

    quint64 actionId = 0;
    QVector<SyntheticHandInput::GazeKeyframe> gaze;
    bool recordDiagnostics = false;
    if (!readTrajectoryBool(request, "recordDiagnostics", false,
                            &recordDiagnostics, &error)) {
        return errorResponse(request, error);
    }
    if (!SyntheticHandInput::validateSequence(tracks, &error)) {
        return errorResponse(request, error);
    }
    QJsonObject plan = handPlanMetadata(session, playbackRate);
    QJsonObject checks;
    if (dryRun || request.contains("checks")) {
        HandCoordinateContext context;
        if (!readHandContext(request, m_pCmdHandle ? m_pCmdHandle->hmdSimulator() : nullptr,
                             m_pEmulatorWindow ? m_pEmulatorWindow->size() : QSize(),
                             &context, &error) ||
            !checkHandPlan(tracks, request, playbackRate, context, &checks, &error)) {
            return errorResponse(request, error);
        }
        plan.insert("context", handContextJson(context));
        plan.insert("checks", checks);
    } else if (request.contains("context")) {
        return errorResponse(request, "context requires dryRun or checks");
    }
    if (dryRun) {
        plan.insert("dryRun", true);
        plan.insert("valid", !checks.value("rejectedByPolicy").toBool());
        plan.insert("accepted", false);
        plan.insert("trackCount", tracks.size());
        plan.insert("keyframeCount", committedKeyframes);
        plan.insert("durationMs", durationMs);
        plan.insert("dispatchScope", "none");
        plan.insert("guestResultAvailable", false);
        return successResponse(request, plan);
    }
    if (checks.value("rejectedByPolicy").toBool()) {
        QJsonObject response = errorResponse(request, "hand plan rejected by checks.policy");
        response.insert("data", plan);
        return response;
    }
    if (!mSyntheticHandInput || !m_pCmdHandle) {
        return errorResponse(request, "synthetic hand input unavailable");
    }
    if (guestPointerActionActive() || mSyntheticHandInput->state().active) {
        return errorResponse(request, "another input action is active");
    }
    if (!mSyntheticHandInput->startSequence(
                tracks, QStringLiteral("hand_timeline"), gaze, QString(),
                &actionId, &error, playbackRate, recordDiagnostics)) {
        return errorResponse(request, error);
    }
    // The engine copies the tracks into its runtime state; drop the builder.
    mHandAuthoringStore->timelines.erase(sessionIt);

    QJsonObject data = handActionState(actionId);
    data.insert("accepted", true);
    data.insert("coordinateSpace", "normalized");
    data.insert("playbackRate", playbackRate);
    QJsonObject timelineInfo;
    timelineInfo.insert("timelineId", timelineId);
    timelineInfo.insert("trackCount", tracks.size());
    timelineInfo.insert("keyframeCount", committedKeyframes);
    timelineInfo.insert("durationMs", durationMs);
    data.insert("handTimeline", timelineInfo);
    data.insert("plan", plan);
    data.insert("guestAcknowledged", false);
    return successResponse(request, data);
#endif
}

QJsonObject EmulatorTestServer::handTimelineDiscard(
        const QJsonObject& request) {
#if !ENABLE_HANDTRACKING
    return errorResponse(request,
                         "synthetic hand input unavailable in this build");
#else
    const QString timelineId = request.value("timelineId").toString();
    purgeHandAuthoringCache();
    const bool discarded = mHandAuthoringStore->timelines.remove(timelineId) > 0;
    QJsonObject data;
    data.insert("accepted", true);
    data.insert("timelineId", timelineId);
    data.insert("discarded", discarded);
    return successResponse(request, data);
#endif
}

QJsonObject EmulatorTestServer::handPosePut(const QJsonObject& request) {
#if !ENABLE_HANDTRACKING
    return errorResponse(request,
                         "synthetic hand input unavailable in this build");
#else
    if (!request.contains("joints")) {
        return errorResponse(
                request,
                "hand_pose/put requires a joints array of 26 OpenXR-order "
                "poses");
    }
    QString error;
    std::shared_ptr<const SyntheticHandInput::JointPoses> poses;
    if (!readHandJoints(request.value("joints"), &poses, &error)) {
        return errorResponse(request,
                              QString("hand_pose/put joints: %1").arg(error));
    }

    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    purgeHandAuthoringCache();

    QString poseId = request.value("poseId").toString().trimmed();
    if (poseId.size() > kHandPoseIdMaxLength) {
        return errorResponse(
                request,
                QString("poseId must be at most %1 chars")
                        .arg(kHandPoseIdMaxLength));
    }
    if (poseId.isEmpty()) {
        // Stable content id: re-uploading identical joints dedups to one id.
        poseId = hashHandJoints(request.value("joints"));
    }
    const QString hand = request.value("hand").toString();
    if (!hand.isEmpty() && hand != "left" && hand != "right") {
        return errorResponse(request,
                             "hand metadata must be left, right, or omitted");
    }

    const bool alreadyStored = mHandAuthoringStore->poses.contains(poseId);
    HandPoseEntry& entry = mHandAuthoringStore->poses[poseId];
    entry.poseId = poseId;
    entry.hand = hand;
    entry.poses = std::move(poses);
    entry.version = hashHandJoints(request.value("joints"));
    if (entry.createdAtMs == 0) {
        entry.createdAtMs = nowMs;
    }
    entry.lastAccessMs = nowMs;
    evictOldestHandPoseIfNeeded(mHandAuthoringStore->poses);

    QJsonObject data;
    data.insert("accepted", true);
    data.insert("poseId", poseId);
    data.insert("hand", hand);
    data.insert("version", hashHandJoints(request.value("joints")));
    data.insert("jointCount", static_cast<int>(Hand_MaxBones));
    data.insert("alreadyStored", alreadyStored);
    data.insert("storedCount", mHandAuthoringStore->poses.size());
    data.insert("capacity", kHandPoseMaxEntries);
    data.insert("guestAcknowledged", false);
    return successResponse(request, data);
#endif
}

QJsonObject EmulatorTestServer::handPoseGet(const QJsonObject& request) {
#if !ENABLE_HANDTRACKING
    return errorResponse(request,
                         "synthetic hand input unavailable in this build");
#else
    const QString poseId = request.value("poseId").toString();
    if (poseId.isEmpty()) {
        return errorResponse(request, "hand_pose/get requires poseId");
    }
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    purgeHandAuthoringCache();
    auto it = mHandAuthoringStore->poses.find(poseId);
    if (it == mHandAuthoringStore->poses.end() ||
        nowMs - it->lastAccessMs > kHandPoseIdleTtlMs) {
        return errorResponse(
                request,
                QString("unknown or expired poseId '%1'").arg(poseId));
    }
    it->lastAccessMs = nowMs;
    ++it->useCount;

    QJsonArray jointsArray;
    if (it->poses) {
        for (const SyntheticHandInput::JointPose& pose : *it->poses) {
            QJsonArray position;
            position.append(pose.position.x());
            position.append(pose.position.y());
            position.append(pose.position.z());
            QJsonArray rotation;  // schema/wire order x,y,z,w
            rotation.append(pose.rotation.x());
            rotation.append(pose.rotation.y());
            rotation.append(pose.rotation.z());
            rotation.append(pose.rotation.scalar());
            QJsonObject joint;
            joint.insert("position", position);
            joint.insert("rotation", rotation);
            jointsArray.append(joint);
        }
    }

    QJsonObject data;
    data.insert("accepted", true);
    data.insert("poseId", it->poseId);
    data.insert("hand", it->hand);
    data.insert("version", it->version);
    data.insert("jointCount", jointsArray.size());
    data.insert("useCount", it->useCount);
    data.insert("createdAtMs", static_cast<double>(it->createdAtMs));
    data.insert("joints", jointsArray);
    return successResponse(request, data);
#endif
}

QJsonObject EmulatorTestServer::handPoseList(const QJsonObject& request) {
#if !ENABLE_HANDTRACKING
    return errorResponse(request,
                         "synthetic hand input unavailable in this build");
#else
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    purgeHandAuthoringCache();

    QStringList ids = mHandAuthoringStore->poses.keys();
    std::sort(ids.begin(), ids.end());
    QJsonArray poses;
    for (const QString& id : ids) {
        const HandPoseEntry& entry = mHandAuthoringStore->poses.value(id);
        QJsonObject summary;
        summary.insert("poseId", entry.poseId);
        summary.insert("hand", entry.hand);
        summary.insert("version", entry.version);
        summary.insert("useCount", entry.useCount);
        summary.insert("ageMs",
                       static_cast<double>(nowMs - entry.createdAtMs));
        poses.append(summary);
    }

    QJsonObject data;
    data.insert("accepted", true);
    data.insert("count", poses.size());
    data.insert("capacity", kHandPoseMaxEntries);
    data.insert("poses", poses);
    return successResponse(request, data);
#endif
}

QJsonObject EmulatorTestServer::handPoseDelete(const QJsonObject& request) {
#if !ENABLE_HANDTRACKING
    return errorResponse(request,
                         "synthetic hand input unavailable in this build");
#else
    const QString poseId = request.value("poseId").toString();
    if (poseId.isEmpty()) {
        return errorResponse(request, "hand_pose/delete requires poseId");
    }
    const bool deleted = mHandAuthoringStore->poses.remove(poseId) > 0;
    QJsonObject data;
    data.insert("accepted", true);
    data.insert("poseId", poseId);
    data.insert("deleted", deleted);
    data.insert("storedCount", mHandAuthoringStore->poses.size());
    return successResponse(request, data);
#endif
}

QJsonObject EmulatorTestServer::startHandSequence(const QJsonObject& request) {
#if !ENABLE_HANDTRACKING
    return errorResponse(request,
                         "synthetic hand input unavailable in this build");
#else
    if (!mSyntheticHandInput || !m_pCmdHandle) {
        return errorResponse(request, "synthetic hand input unavailable");
    }
    if (guestPointerActionActive() || mSyntheticHandInput->state().active) {
        return errorResponse(request, "another input action is active");
    }
    if (m_pCmdHandle->trackingMode() != TrackingMode::EYE_HAND_TRACKING) {
        return errorResponse(request, "eye-hand tracking mode is not active");
    }

    const QString coordinateSpace =
            request.value("coordinateSpace").toString("normalized");
    if (coordinateSpace != "normalized") {
        return errorResponse(request, "coordinateSpace must be normalized");
    }
    const QJsonValue tracksValue = request.value("tracks");
    if (!tracksValue.isArray()) {
        return errorResponse(request, "tracks must be an array");
    }
    const QJsonArray tracksArray = tracksValue.toArray();
    if (tracksArray.isEmpty() ||
        tracksArray.size() > kSyntheticHandSequenceMaxTracks) {
        return errorResponse(
                request, QString("tracks must contain between 1 and %1 items")
                                 .arg(kSyntheticHandSequenceMaxTracks));
    }

    QVector<SyntheticHandInput::Track> tracks;
    tracks.reserve(tracksArray.size());
    QSet<QString> seenHands;
    for (int trackIndex = 0; trackIndex < tracksArray.size(); ++trackIndex) {
        const QJsonValue trackValue = tracksArray.at(trackIndex);
        if (!trackValue.isObject()) {
            return errorResponse(
                    request,
                    QString("tracks[%1] must be an object").arg(trackIndex));
        }
        const QJsonObject trackObject = trackValue.toObject();
        const QString hand = trackObject.value("hand").toString();
        if (hand != "left" && hand != "right") {
            return errorResponse(
                    request, QString("tracks[%1].hand must be left or right")
                                     .arg(trackIndex));
        }
        if (seenHands.contains(hand)) {
            return errorResponse(request,
                                 "hand sequence tracks must use unique hands");
        }
        seenHands.insert(hand);

        const QJsonValue keyframesValue = trackObject.value("keyframes");
        if (!keyframesValue.isArray()) {
            return errorResponse(
                    request, QString("tracks[%1].keyframes must be an array")
                                     .arg(trackIndex));
        }
        const QJsonArray keyframesArray = keyframesValue.toArray();
        if (keyframesArray.size() < 2 ||
            keyframesArray.size() > kSyntheticHandSequenceMaxKeyframes) {
            return errorResponse(
                    request,
                    QString("tracks[%1].keyframes must contain between 2 and "
                            "%2 items")
                            .arg(trackIndex)
                            .arg(kSyntheticHandSequenceMaxKeyframes));
        }

        SyntheticHandInput::Track track;
        track.rightHand = hand == "right";
        QString constraintError;
        if (!readSkeletonConstraint(mHandAuthoringStore->poses, trackObject,
                                    &track, &constraintError)) {
            return errorResponse(request, constraintError);
        }
        track.keyframes.reserve(keyframesArray.size());
        SyntheticHandInput::Gesture inheritedGesture =
                SyntheticHandInput::Gesture::Open;
        int previousAtMs = -1;
        for (int keyframeIndex = 0; keyframeIndex < keyframesArray.size();
             ++keyframeIndex) {
            const QJsonValue keyframeValue = keyframesArray.at(keyframeIndex);
            const QString path = QString("tracks[%1].keyframes[%2]")
                                         .arg(trackIndex).arg(keyframeIndex);
            SyntheticHandInput::Keyframe keyframe;
            QString error;
            if (!readHandKeyframe(mHandAuthoringStore->poses, keyframeValue,
                                  path, kSyntheticHandSequenceMaxDurationMs,
                                  inheritedGesture, &keyframe, &error)) {
                return errorResponse(request, error);
            }
            if ((keyframeIndex == 0 && keyframe.atMs != 0) ||
                (keyframeIndex > 0 && keyframe.atMs <= previousAtMs)) {
                return errorResponse(
                        request,
                        keyframeIndex == 0
                                ? QString("tracks[%1] must start at atMs=0")
                                          .arg(trackIndex)
                                : QString("tracks[%1] keyframe atMs must "
                                          "increase strictly")
                                          .arg(trackIndex));
            }

            const QJsonValue gestureValue =
                    keyframeValue.toObject().value("gesture");
            if (keyframeIndex == 0 && gestureValue.isUndefined()) {
                return errorResponse(
                        request,
                        QString("tracks[%1] first keyframe requires gesture")
                                .arg(trackIndex));
            }
            if (keyframeIndex == 0 &&
                keyframe.gesture == SyntheticHandInput::Gesture::Release) {
                return errorResponse(
                        request,
                        QString("tracks[%1] must start with open or pinch")
                                .arg(trackIndex));
            }
            if (keyframeIndex == keyframesArray.size() - 1 &&
                (!gestureValue.isString() ||
                 keyframe.gesture != SyntheticHandInput::Gesture::Release)) {
                return errorResponse(
                        request,
                        QString("tracks[%1] final keyframe must explicitly use "
                                "release")
                                .arg(trackIndex));
            }

            track.keyframes.append(keyframe);
            previousAtMs = keyframe.atMs;
            inheritedGesture = keyframe.gesture;
        }
        if (track.keyframes.last().atMs < kSyntheticHandSequenceMinDurationMs) {
            return errorResponse(
                    request,
                    QString("tracks[%1] duration must be at least %2 ms")
                            .arg(trackIndex)
                            .arg(kSyntheticHandSequenceMinDurationMs));
        }
        tracks.append(track);
    }

    QString error;
    quint64 actionId = 0;
    int durationMs = 0;
    for (const auto& track : tracks) {
        durationMs = std::max(durationMs, track.keyframes.last().atMs);
    }
    double playbackRate = 1.0;
    if (!readBoundedNumber(request, "playbackRate", 1.0,
                           kSyntheticHandSequenceMinPlaybackRate,
                           kSyntheticHandSequenceMaxPlaybackRate,
                           &playbackRate, &error)) {
        return errorResponse(request, error);
    }
    QVector<SyntheticHandInput::GazeKeyframe> gaze;
    QString gazeFollow;
    bool recordDiagnostics = false;
    if (!readTrajectoryBool(request, "recordDiagnostics", false, &recordDiagnostics, &error) ||
        !readGazeTrack(request, durationMs, &gaze, &error) ||
        !readGazeFollow(request, tracks.size(), &gazeFollow, &error) ||
        !mSyntheticHandInput->startSequence(tracks, QString(), gaze, gazeFollow,
                                            &actionId, &error, playbackRate,
                                            recordDiagnostics)) {
        return errorResponse(request, error);
    }
    touchHandPoseReferences(mHandAuthoringStore->poses, request,
                            QDateTime::currentMSecsSinceEpoch());
    QJsonObject data = handActionState(actionId);
    data.insert("accepted", true);
    data.insert("coordinateSpace", "normalized");
    data.insert("playbackRate", playbackRate);
    data.insert("guestAcknowledged", false);
    return successResponse(request, data);
#endif
}

QJsonObject EmulatorTestServer::startHandTrajectory(
        const QJsonObject& request) {
#if !ENABLE_HANDTRACKING
    return errorResponse(request,
                         "synthetic hand input unavailable in this build");
#else
    if (!mSyntheticHandInput || !m_pCmdHandle) {
        return errorResponse(request, "synthetic hand input unavailable");
    }
    if (guestPointerActionActive() || mSyntheticHandInput->state().active) {
        return errorResponse(request, "another input action is active");
    }
    if (m_pCmdHandle->trackingMode() != TrackingMode::EYE_HAND_TRACKING) {
        return errorResponse(request, "eye-hand tracking mode is not active");
    }

    const QString coordinateSpace =
            request.value("coordinateSpace").toString("normalized");
    if (coordinateSpace != "normalized") {
        return errorResponse(request, "coordinateSpace must be normalized");
    }
    const QJsonValue trajectoryValue = request.value("trajectory");
    if (!trajectoryValue.isObject()) {
        return errorResponse(request, "trajectory must be an object");
    }

    QVector<SyntheticHandInput::Track> tracks;
    QString trajectoryType;
    QString error;
    if (!buildHandTrajectory(trajectoryValue.toObject(), &trajectoryType,
                             &tracks, &error)) {
        return errorResponse(request, error);
    }

    quint64 actionId = 0;
    int durationMs = 0;
    for (const auto& track : tracks) {
        durationMs = std::max(durationMs, track.keyframes.last().atMs);
    }
    QVector<SyntheticHandInput::GazeKeyframe> gaze;
    QString gazeFollow;
    bool recordDiagnostics = false;
    if (!readTrajectoryBool(request, "recordDiagnostics", false, &recordDiagnostics, &error) ||
        !readGazeTrack(request, durationMs, &gaze, &error) ||
        !readGazeFollow(request, tracks.size(), &gazeFollow, &error) ||
        !mSyntheticHandInput->startSequence(tracks, trajectoryType, gaze,
                                            gazeFollow, &actionId, &error, 1.0,
                                            recordDiagnostics)) {
        return errorResponse(request, error);
    }
    int keyframeCount = 0;
    for (const SyntheticHandInput::Track& track : tracks) {
        keyframeCount += track.keyframes.size();
    }
    QJsonObject data = handActionState(actionId);
    data.insert("accepted", true);
    data.insert("coordinateSpace", "normalized");
    data.insert("generatedKeyframes", keyframeCount);
    data.insert("guestAcknowledged", false);
    return successResponse(request, data);
#endif
}

QJsonObject EmulatorTestServer::getHandAction(
        const QJsonObject& request) const {
#if !ENABLE_HANDTRACKING
    return errorResponse(request,
                         "synthetic hand input unavailable in this build");
#else
    if (!mSyntheticHandInput) {
        return errorResponse(request, "synthetic hand input unavailable");
    }
    const QJsonValue actionIdValue = request.value("actionId");
    quint64 actionId = 0;
    if (!actionIdValue.isUndefined()) {
        const double number = actionIdValue.toDouble(-1.0);
        if (!actionIdValue.isDouble() || !std::isfinite(number) ||
            std::floor(number) != number || number < 1.0 ||
            number > static_cast<double>(kMaxSyntheticHandActionId)) {
            return errorResponse(request, "unknown actionId");
        }
        actionId = static_cast<quint64>(number);
    }

    QJsonObject data = handActionState(actionId);
    if (data.isEmpty() ||
        (!actionIdValue.isUndefined() &&
         data.value("actionId").toDouble() != static_cast<double>(actionId))) {
        return errorResponse(request, "unknown actionId");
    }
    bool diagnostics = false;
    int maxDetails = 0;
    QString error;
    if (!readTrajectoryBool(request, "diagnostics", false, &diagnostics, &error) ||
        !readBoundedInteger(request, "maxDetails", 0, 0,
                             kHandDiagnosticCapacity, &maxDetails, &error)) {
        return errorResponse(request, error);
    }
    if (maxDetails > 0 && !diagnostics) {
        return errorResponse(request, "maxDetails requires diagnostics=true");
    }
    if (diagnostics) {
        SyntheticHandInput::SequenceAction action;
        mSyntheticHandInput->sequenceAction(actionId, &action);
        QJsonObject details = action.diagnostics;
        QJsonArray entries = details.value("details").toArray();
        const bool queryTruncated = entries.size() > maxDetails;
        while (entries.size() > maxDetails) {
            entries.removeAt(0);
        }
        details.insert("details", entries);
        details.insert("queryTruncated", queryTruncated);
        data.insert("diagnostics", details);
    }
    return successResponse(request, data);
#endif
}

QJsonObject EmulatorTestServer::stopHandAction(const QJsonObject& request) {
#if !ENABLE_HANDTRACKING
    return errorResponse(request, "synthetic hand input unavailable in this build");
#else
    const QJsonValue value = request.value("actionId");
    const double id = value.toDouble();
    if (!value.isDouble() || !std::isfinite(id) || id < 1 ||
        id > double(kMaxSyntheticHandActionId) || std::floor(id) != id) {
        return errorResponse(request, "unknown actionId");
    }
    QString error;
    if (!mSyntheticHandInput ||
        !mSyntheticHandInput->stopAction(quint64(id), &error)) {
        return errorResponse(request, error.isEmpty() ?
                "synthetic hand input unavailable" : error);
    }
    return successResponse(request, handActionState(quint64(id)));
#endif
}

QJsonObject EmulatorTestServer::projectHandPose(
        const QJsonObject& request) {
#if !ENABLE_HANDTRACKING
    return errorResponse(request,
                         "hand tracking unavailable in this build");
#else
    QString error;
    HandCoordinateContext context;
    if (!readHandContext(request, m_pCmdHandle ? m_pCmdHandle->hmdSimulator() : nullptr,
                         m_pEmulatorWindow ? m_pEmulatorWindow->size() : QSize(),
                         &context, &error)) {
        return errorResponse(request, error);
    }
    const bool timeline = request.contains("timelineId");
    const bool batch = request.contains("poses");
    if (timeline || batch) {
        for (const char* field : {"hand", "joints", "poseId", "x", "y", "depthMeters",
                                  "depth", "rootTransform", "poseSpace"}) {
            if (request.contains(field)) {
                return errorResponse(request, "timeline/poses cannot include single-pose fields");
            }
        }
    }
    if ((timeline && batch) || (!timeline && request.contains("sampleTimesMs"))) {
        return errorResponse(request, "sampleTimesMs requires timelineId, exclusive of poses");
    }
    QJsonObject data;
    QVector<QVector3D> extras;
    if (!readHandExtraPoints(request, &extras, &error)) {
        return errorResponse(request, error);
    }
    if (timeline) {
        const auto it = mHandAuthoringStore->timelines.constFind(request.value("timelineId").toString());
        if (it == mHandAuthoringStore->timelines.cend() ||
            QDateTime::currentMSecsSinceEpoch() - it->lastAccessMs > kHandTimelineIdleTtlMs) {
            return errorResponse(request, "unknown or expired timelineId");
        }
        const QJsonValue times = request.value("sampleTimesMs");
        if (!times.isArray() || times.toArray().isEmpty() ||
            times.toArray().size() > kHandPreviewMaxSamples || it->tracks.isEmpty()) {
            return errorResponse(request, "sampleTimesMs requires 1..16 times and a nonempty timeline");
        }
        int duration = 0;
        for (const auto& track : it->tracks) {
            duration = std::max(duration, track.keyframes.last().atMs);
        }
        QJsonArray samples;
        for (const QJsonValue& time : times.toArray()) {
            const double at = time.toDouble(-1);
            if (!time.isDouble() || !std::isfinite(at) || at < 0 ||
                at > duration || std::floor(at) != at) {
                return errorResponse(request, "sampleTimesMs must be integer authored times within the timeline");
            }
            QJsonArray hands;
            for (const QString& side : {QStringLiteral("left"), QStringLiteral("right")}) {
                const auto track = it->tracks.constFind(side);
                if (track == it->tracks.cend()) {
                    continue;
                }
                HandPoseSample sample;
                if (!evaluateHandTrack(track.value(), int(at), &sample, &error)) {
                    return errorResponse(request, error);
                }
                hands.append(projectHandSample(sample, context, "hmd_relative", extras));
            }
            samples.append(QJsonObject{{"atMs", at}, {"hands", hands}});
        }
        data = handPlanMetadata(it.value(), it->playbackRate);
        data.insert("samples", samples);
    } else if (batch) {
        const QJsonValue poses = request.value("poses");
        if (!poses.isArray() || poses.toArray().isEmpty() ||
            poses.toArray().size() > kHandPreviewMaxSamples) {
            return errorResponse(request, "poses must contain 1..16 pose objects");
        }
        QJsonArray samples;
        for (const QJsonValue& value : poses.toArray()) {
            HandPoseSample sample;
            QString space;
            QVector<QVector3D> localExtras;
            if (!value.isObject() ||
                !readProjectedHand(mHandAuthoringStore->poses, value.toObject(),
                                   &sample, &space, &error) ||
                !readHandExtraPoints(value.toObject(), &localExtras, &error)) {
                return errorResponse(request, error.isEmpty() ? "invalid pose object" : error);
            }
            samples.append(projectHandSample(sample, context, space,
                    value.toObject().contains("extraPoints") ? localExtras : extras));
        }
        data.insert("poses", samples);
    } else {
        HandPoseSample sample;
        QString space;
        if (!readProjectedHand(mHandAuthoringStore->poses, request, &sample, &space, &error)) {
            return errorResponse(request, error);
        }
        data = projectHandSample(sample, context, space, extras);
    }
    data.insert("context", handContextJson(context));
    data.insert("dispatchScope", "none");
    data.insert("guestResultAvailable", false);
    // Retain the legacy context fields on the single-pose response.
    data.insert("hmdOrientation", QJsonObject{{"x", context.orientation.x()},
            {"y", context.orientation.y()}, {"z", context.orientation.z()},
            {"w", context.orientation.scalar()}});
    data.insert("cameraPosition", QJsonObject{{"x", context.camera.x()},
            {"y", context.camera.y()}, {"z", context.camera.z()}});
    data.insert("viewport", QJsonObject{{"width", context.viewport.width()},
            {"height", context.viewport.height()}, {"horizontalFov", context.horizontalFov},
            {"verticalFov", context.verticalFov}});
    if (QJsonDocument(data).toJson(QJsonDocument::Compact).size() > kHandPreviewMaxResponseBytes) {
        return errorResponse(request, "projection response exceeds byte budget; use fewer samples or points");
    }
    return successResponse(request, data);
#endif  // ENABLE_HANDTRACKING
}

QJsonObject EmulatorTestServer::getHandCatalog(
        const QJsonObject& request) const {
    QJsonObject data;
    data.insert("catalogVersion", "hand-catalog/v1");
    data.insert("catalogSource", "server-builtin");
    data.insert("protocolVersion", kProtocolVersion);
    data.insert("rawOperationsSupported", true);
    data.insert("semanticFacadeOptional", true);
    data.insert("progressiveDisclosure",
                "projections_may_group_but_catalog_lists_all_supported_ops");
    data.insert("capabilities", capabilitiesState());
    data.insert("handInput", syntheticHandState());
    data.insert("gazeInput", gazeState());
    data.insert("handModel", m_pCmdHandle->handModelVisibilityState());

    QJsonObject limits;
#if ENABLE_HANDTRACKING
    limits.insert("frameIntervalMs", kSyntheticFrameIntervalMs);
    limits.insert("releaseFrames", kSyntheticReleaseFrames);
    limits.insert("historyCapacity", kSyntheticSequenceHistoryCapacity);
    limits.insert("timelineMaxSessions", kHandTimelineMaxSessions);
    limits.insert("timelineCacheMaxKeyframes", kHandTimelineCacheMaxKeyframes);
    limits.insert("timelineMaxKeyframesPerHand", kHandTimelineMaxKeyframesPerHand);
    limits.insert("timelineMaxTotalKeyframes", kHandTimelineMaxTotalKeyframes);
    limits.insert("timelineAppendMaxKeyframesPerHand", kHandTimelineAppendMaxKeyframes);
    limits.insert("timelineIdleTtlMs", int(kHandTimelineIdleTtlMs));
    limits.insert("poseMaxEntries", kHandPoseMaxEntries);
    limits.insert("poseIdleTtlMs", int(kHandPoseIdleTtlMs));
    limits.insert("purgeIntervalMs", kHandAuthoringPurgeIntervalMs);
    limits.insert("previewMaxSamples", kHandPreviewMaxSamples);
    limits.insert("previewMaxExtraPoints", kHandPreviewMaxExtraPoints);
    limits.insert("previewMaxResponseBytes", kHandPreviewMaxResponseBytes);
    limits.insert("checkMaxSamples", kHandCheckMaxSamples);
    limits.insert("checkMaxIssues", kHandCheckMaxIssues);
    limits.insert("diagnosticCapacity", kHandDiagnosticCapacity);
#else
    limits.insert("frameIntervalMs", 33);
    limits.insert("releaseFrames", 2);
    limits.insert("historyCapacity", 16);
#endif
    limits.insert("sequenceMinDurationMs",
                  kSyntheticHandSequenceMinDurationMs);
    limits.insert("sequenceMaxDurationMs",
                  kSyntheticHandSequenceMaxDurationMs);
    limits.insert("sequenceMaxKeyframes",
                  kSyntheticHandSequenceMaxKeyframes);
    limits.insert("sequenceMaxTracks", kSyntheticHandSequenceMaxTracks);
    limits.insert("handDepthMetersMin", kSyntheticHandMinDepthMeters);
    limits.insert("handDepthMetersMax", kSyntheticHandMaxDepthMeters);
    limits.insert("requestMaxBytes", 65536);
    data.insert("limits", limits);

    QJsonArray operations;
    operations.append(handCatalogOperation(
            "get_state", "state", "stable", "", true,
            "Read complete runtime, capability, mode and input state."));
    operations.append(handCatalogOperation(
            "get_hand_catalog", "catalog", "stable", "", true,
            "Read this full hand interface, action and profile catalog."));
    operations.append(handCatalogOperation(
            "get_hand_model_visibility", "environment", "stable",
            "hand_model_visibility_control_v1", true,
            "Read system hand model display permission and tracking flags."));
    operations.append(handCatalogOperation(
            "set_hand_model_visibility", "environment", "stable",
            "hand_model_visibility_control_v1", true,
            "Override display permission with auto, show or hide without starting tracking."));
    operations.append(handCatalogOperation(
            "set_interaction_mode", "environment", "stable",
            "interaction_mode_control_v1", true,
            "Switch between controller and eye-hand tracking modes."));
    operations.append(handCatalogOperation(
            "set_hand_gesture", "raw_continuous_gesture", "stable",
            "spatial_hand_input_v1", true,
            "Hold an open, pinch or release hand pose with a lease."));
    operations.append(handCatalogOperation(
            "set_gaze", "raw_gaze", "stable", "gaze_input_v1", true,
            "Set an independent normalized gaze target."));
    operations.append(handCatalogOperation(
            "release_gaze", "raw_gaze", "stable", "gaze_input_v1", true,
            "Release an independent gaze target."));
    operations.append(handCatalogOperation(
            "inject_hand_sequence", "raw_keyframe_program", "stable",
            "spatial_hand_input_v1", true,
            "Submit one or two complete hand keyframe tracks, optional joints and gaze."));
    operations.append(handCatalogOperation(
            "inject_hand_trajectory", "raw_motion_preset", "stable",
            "spatial_hand_input_v1", true,
            "Generate line, circle, spiral, push-pull or two-hand-scale tracks."));
    operations.append(handCatalogOperation(
            "get_hand_action", "action_state", "stable",
            "spatial_hand_input_v1", true,
            "Query current or recent sequence/trajectory action state."));
    operations.append(handCatalogOperation(
            "stop_hand_action", "action_control", "stable",
            "hand_action_stop_v1", true, "Stop only the specified hand action and release input."));
    operations.append(handCatalogOperation(
            "run_hand_action", "semantic_facade", "stable",
            "spatial_hand_input_v1", true,
            "Compile a named agent action into the existing hand execution path."));
    operations.append(handCatalogOperation(
            "inject_guest_tap", "guest_pointer", "stable",
            "guest_pointer_tap_v1", true,
            "Inject a Guest viewport pointer tap rather than a spatial hand."));
    operations.append(handCatalogOperation(
            "inject_guest_drag", "guest_pointer", "stable",
            "guest_pointer_drag_v1", true,
            "Inject a Guest viewport pointer drag rather than a spatial hand."));
    operations.append(handCatalogOperation(
            "get_input_action", "action_state", "stable", "", true,
            "Query Guest pointer tap/drag action state."));
    operations.append(handCatalogOperation(
            "set_synthetic_hand_frame", "raw_pose", "stable",
            "spatial_hand_input_v1", true, "Hold exact joints under a finite lease."));
    operations.append(handCatalogOperation(
            "project_hand_pose", "geometry", "stable",
            "spatial_hand_input_v1", true, "Read hand geometry without acquiring input."));
    for (const char* op : {"hand_pose/put", "hand_pose/get",
                           "hand_pose/list", "hand_pose/delete"}) {
        operations.append(handCatalogOperation(
                QString::fromLatin1(op), "pose_library", "stable",
                "spatial_hand_input_v1", true, "Manage bounded immutable hand poses."));
    }
    for (const char* op : {"hand_timeline/create", "hand_timeline/append",
                           "hand_timeline/commit", "hand_timeline/discard"}) {
        operations.append(handCatalogOperation(
                QString::fromLatin1(op), "timeline", "stable",
                "spatial_hand_input_v1", true, "Build and submit a bounded hand timeline."));
    }
    data.insert("operations", operations);

    QJsonArray actions;
    const std::array<const char*, 6> actionNames = {{
            "point", "pinch_click", "long_pinch", "pinch_drag",
            "two_hand_scale", "two_hand_transform",
    }};
    for (const char* name : actionNames) {
        QJsonObject action;
        action.insert("type", QString::fromLatin1(name));
        action.insert("status", "stable");
        action.insert("compilerVersion", "hand-action-facade/v1-p0");
        actions.append(action);
    }
    data.insert("semanticActions", actions);

    QJsonArray profiles;
    const std::array<const char*, 5> profileNames = {{
            "point-default", "p0-default", "system_long_press",
            "linear_slow_drag", "bimanual_smooth",
    }};
    for (const char* name : profileNames) {
        QJsonObject profile;
        profile.insert("id", QString::fromLatin1(name));
        profile.insert("version", "p0");
        profile.insert("stability", "builtin");
        profiles.append(profile);
    }
    data.insert("profiles", profiles);
    return successResponse(request, data);
}

QJsonObject EmulatorTestServer::runHandAction(const QJsonObject& request) {
#if !ENABLE_HANDTRACKING
    return errorResponse(request,
                         "hand action facade unavailable in this build");
#else
    const QString modePolicy =
            request.value("modePolicy").toString("require_current");
    if (modePolicy != "require_current" && modePolicy != "ensure_eye_hand") {
        return errorResponse(
                request,
                "modePolicy must be require_current or ensure_eye_hand");
    }
    if (modePolicy == "ensure_eye_hand" && m_pCmdHandle &&
        m_pCmdHandle->trackingMode() != TrackingMode::EYE_HAND_TRACKING) {
        QJsonObject modeRequest;
        modeRequest.insert("version", kProtocolVersion);
        if (request.contains("requestId")) {
            modeRequest.insert("requestId", request.value("requestId"));
        }
        modeRequest.insert("op", "set_interaction_mode");
        modeRequest.insert("mode", "eye_hand");
        QJsonObject modeResponse = setInteractionMode(modeRequest);
        if (!modeResponse.value("ok").toBool()) {
            return modeResponse;
        }
    }

    QJsonObject compiled;
    QJsonObject plan;
    QString canonicalOp;
    QString error;
    if (!compileHandActionRequest(request, &compiled, &canonicalOp, &plan,
                                  &error)) {
        return errorResponse(request, error);
    }
    if (request.contains("recordDiagnostics")) {
        compiled.insert("recordDiagnostics", request.value("recordDiagnostics"));
    }

    QJsonObject response = canonicalOp == "inject_hand_trajectory"
                                   ? startHandTrajectory(compiled)
                                   : startHandSequence(compiled);
    if (response.value("ok").toBool()) {
        QJsonObject data = response.value("data").toObject();
        data.insert("facadeOp", "run_hand_action");
        data.insert("canonicalOp", canonicalOp);
        data.insert("modePolicy", modePolicy);
        data.insert("compiledPlan", plan);
        response.insert("data", data);
        response.insert("result", data);
    }
    return response;
#endif
}
