#include "android/skin/qt/hand-input/synthetic-hand-pose.h"

#if ENABLE_HANDTRACKING
#include "android/skin/qt/emulator-test-server-utils.h"
#include "android/skin/qt/hand-input/synthetic-hand-constants.h"
#include "android/skin/qt/pico-hmd-simulator.h"

#include <QSet>
#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <utility>

using namespace emulator_test_server;

namespace synthetic_hand {

bool readJointComponents(const QJsonValue& value,
                         int count,
                         double limit,
                         double* components,
                         QString* error) {
    if (!value.isArray() || value.toArray().size() != count) {
        *error = QString("expected an array of %1 numbers").arg(count);
        return false;
    }
    const QJsonArray array = value.toArray();
    for (int index = 0; index < count; ++index) {
        const QJsonValue component = array.at(index);
        const double number = component.toDouble();
        if (!component.isDouble() || !std::isfinite(number) ||
            number < -limit || number > limit) {
            *error = QString("component %1 must be finite within [%2,%3]")
                             .arg(index)
                             .arg(-limit)
                             .arg(limit);
            return false;
        }
        components[index] = number;
    }
    return true;
}

bool readHandJoints(
        const QJsonValue& value,
        std::shared_ptr<const SyntheticHandInput::JointPoses>* result,
        QString* error) {
    if (!value.isArray() || value.toArray().size() != Hand_MaxBones) {
        *error = "joints must contain exactly 26 joint poses in OpenXR order";
        return false;
    }
    const QJsonArray joints = value.toArray();
    auto poses = std::make_shared<SyntheticHandInput::JointPoses>();
    for (int index = 0; index < Hand_MaxBones; ++index) {
        if (!joints.at(index).isObject()) {
            *error = QString("joints[%1] must be an object").arg(index);
            return false;
        }
        const QJsonObject joint = joints.at(index).toObject();
        if (joint.size() != 2 || !joint.contains("position") ||
            !joint.contains("rotation")) {
            *error = QString("joints[%1] requires only position and rotation")
                             .arg(index);
            return false;
        }
        double position[3];
        double rotation[4];
        if (!readJointComponents(joint.value("position"), 3,
                                 kSyntheticHandJointPositionLimitMeters,
                                 position, error)) {
            *error = QString("joints[%1].position: %2").arg(index).arg(*error);
            return false;
        }
        if (!readJointComponents(joint.value("rotation"), 4, 1.0, rotation,
                                 error)) {
            *error = QString("joints[%1].rotation: %2").arg(index).arg(*error);
            return false;
        }
        const double norm = std::sqrt(
                rotation[0] * rotation[0] + rotation[1] * rotation[1] +
                rotation[2] * rotation[2] + rotation[3] * rotation[3]);
        if (norm < kSyntheticHandMinQuaternionNorm) {
            *error = QString("joints[%1].rotation norm must be at least %2")
                             .arg(index)
                             .arg(kSyntheticHandMinQuaternionNorm);
            return false;
        }
        auto& pose = (*poses)[index];
        pose.position = QVector3D(position[0], position[1], position[2]);
        // Wire order is x,y,z,w; QQuaternion constructor is w,x,y,z.
        pose.rotation = QQuaternion(rotation[3] / norm, rotation[0] / norm,
                                    rotation[1] / norm, rotation[2] / norm);
    }
    *result = std::move(poses);
    return true;
}
static bool boundedHandPosition(const QVector3D& position) {
    for (int axis = 0; axis < 3; ++axis) {
        if (!std::isfinite(position[axis]) ||
            std::abs(position[axis]) > kSyntheticHandJointPositionLimitMeters) {
            return false;
        }
    }
    return true;
}

bool readRootTransform(const QJsonObject& object,
                       SyntheticHandInput::RootTransform* root,
                       QString* error) {
    if (!object.contains("rootTransform")) {
        return true;
    }
    const QJsonValue value = object.value("rootTransform");
    if (!value.isObject()) {
        *error = "rootTransform must be an object";
        return false;
    }
    const QJsonObject transform = value.toObject();
    for (auto it = transform.begin(); it != transform.end(); ++it) {
        if (it.key() != "translationMeters" && it.key() != "rotation" &&
            it.key() != "pivotJoint") {
            *error = "unknown rootTransform field: " + it.key();
            return false;
        }
    }
    double translation[3] = {0, 0, 0};
    double rotation[4] = {0, 0, 0, 1};
    if ((transform.contains("translationMeters") &&
         !readJointComponents(transform.value("translationMeters"), 3, 2.0,
                              translation, error)) ||
        (transform.contains("rotation") &&
         !readJointComponents(transform.value("rotation"), 4, 1.0,
                              rotation, error))) {
        return false;
    }
    const QJsonValue pivot = transform.value("pivotJoint");
    if (pivot.isString() && pivot.toString() == "wrist") {
        root->pivotJoint = 1;
    } else if (!readBoundedInteger(transform, "pivotJoint", 1, 0,
                                    Hand_MaxBones - 1, &root->pivotJoint, error)) {
        return false;
    }
    const QQuaternion quaternion(rotation[3], rotation[0], rotation[1], rotation[2]);
    if (quaternion.length() < kSyntheticHandMinQuaternionNorm) {
        *error = "rootTransform.rotation must have a nonzero norm";
        return false;
    }
    root->translation = QVector3D(translation[0], translation[1], translation[2]);
    root->rotation = quaternion.normalized();
    return true;
}

static QVector3D transformHandPoint(const QVector3D& point,
                            const QVector3D& pivot,
                            const SyntheticHandInput::RootTransform& root) {
    return pivot + root.rotation.rotatedVector(point - pivot) + root.translation;
}
HandCoordinateContext captureHandContext(PicoHMDSimulator* hmd, const QSize& viewport) {
    HandCoordinateContext context;
    context.viewport = viewport;
    context.orientation = hmd->hmdOrientation();
    context.camera = hmd->cameraPosition();
    context.horizontalFov = hmd->horizontalFov();
    context.verticalFov = hmd->verticalFov();
    return context;
}

// Match spatialPointFromMouse, including the integer logical pixel center
// used for odd viewport sizes. Device pixel ratio never enters this mapping.
QVector3D handAnchorWorld(const HandCoordinateContext& context,
                          const QPointF& normalized, float depth) {
    const int width = context.viewport.width();
    const int height = context.viewport.height();
    const int x = qRound(normalized.x() * (width - 1));
    const int y = qRound(normalized.y() * (height - 1));
    const float horizontal = float(x - width / 2) / width;
    const float vertical = float(height / 2 - y) / height;
    const float scaleX = std::tan(context.horizontalFov * float(kPi) / 360.0f) * depth * 2.0f;
    const float scaleY = std::tan(context.verticalFov * float(kPi) / 360.0f) * depth * 2.0f;
    const QVector3D right = context.orientation.rotatedVector(QVector3D(1, 0, 0)).normalized();
    const QVector3D up = context.orientation.rotatedVector(QVector3D(0, 1, 0)).normalized();
    const QVector3D forward = context.orientation.rotatedVector(QVector3D(0, 0, -1)).normalized();
    return context.camera + depth * forward +
            scaleX * horizontal * right + scaleY * vertical * up;
}

QVector3D handLocalToWorld(const HandCoordinateContext& context,
                           const QVector3D& anchor, const QVector3D& point) {
    return anchor + context.orientation.rotatedVector(point);
}

// Pure authored-time evaluation. No clocks, cache lookups, input ownership,
// release counters or mutable cursors; execution and preview share this path.
static bool handKeyframeAfter(int atMs, const SyntheticHandInput::Keyframe& keyframe) {
    return atMs < keyframe.atMs;
}

bool evaluateHandTrack(const SyntheticHandInput::Track& track, int atMs,
                       HandPoseSample* sample, QString* error,
                       bool enforceLocalBounds) {
    using Gesture = SyntheticHandInput::Gesture;
    if (track.keyframes.isEmpty()) {
        *error = "cannot sample an empty hand track";
        return false;
    }
    const auto nextIt = std::upper_bound(track.keyframes.cbegin(), track.keyframes.cend(),
                                          atMs, handKeyframeAfter);
    const int nextIndex = std::min(int(track.keyframes.size()) - 1,
            int(std::distance(track.keyframes.cbegin(), nextIt)));
    const auto& next = track.keyframes[nextIndex];
    const auto& previous = track.keyframes[std::max(0, nextIndex - 1)];
    const float progress = next.atMs == previous.atMs ? 0.0f :
            qBound(0.0f, float(atMs - previous.atMs) /
                             float(next.atMs - previous.atMs), 1.0f);
    const auto& discrete = atMs >= next.atMs ? next : previous;
    sample->hand.active = true;
    sample->hand.rightHand = track.rightHand;
    sample->hand.gesture = discrete.gesture;
    sample->hand.customJoints = bool(previous.joints);
    sample->hand.normalizedPosition = previous.normalizedPosition +
            (next.normalizedPosition - previous.normalizedPosition) * progress;
    sample->hand.depthMeters = previous.depthMeters +
            (next.depthMeters - previous.depthMeters) * progress;
    sample->rootTransform.pivotJoint = previous.rootTransform.pivotJoint;
    sample->rootTransform.translation = previous.rootTransform.translation *
            (1.0f - progress) + next.rootTransform.translation * progress;
    sample->rootTransform.rotation = QQuaternion::slerp(
            previous.rootTransform.rotation, next.rootTransform.rotation,
            progress).normalized();
    const auto& offsets = discrete.gesture == Gesture::Pinch ?
            kPinchHandOffsets : kOpenHandOffsets;
    for (int joint = 0; joint < Hand_MaxBones; ++joint) {
        auto& pose = sample->joints[joint];
        if (previous.joints && next.joints) {
            const auto& a = (*previous.joints)[joint];
            const auto& b = (*next.joints)[joint];
            pose.position = a.position * (1.0f - progress) + b.position * progress;
            pose.rotation = QQuaternion::slerp(a.rotation, b.rotation, progress).normalized();
        } else {
            const auto& offset = offsets[joint];
            pose.position = QVector3D(track.rightHand ? offset.x : -offset.x,
                                      offset.y, offset.z);
            pose.rotation = QQuaternion();
        }
    }
    if (track.referenceSkeleton) {
        if (!previous.joints || !next.joints) {
            *error = "skeletonConstraint requires custom joints on every keyframe";
            return false;
        }
        for (int joint = 0; joint < Hand_MaxBones; ++joint) {
            const int parent = kHandJointParents[joint];
            if (parent < 0) {
                continue;
            }
            const QVector3D a = (*previous.joints)[joint].position -
                                (*previous.joints)[parent].position;
            const QVector3D b = (*next.joints)[joint].position -
                                (*next.joints)[parent].position;
            if (a.length() < kMinHandBoneLength || b.length() < kMinHandBoneLength) {
                *error = QString("constraint keyframe has a degenerate bone at joint %1").arg(joint);
                return false;
            }
            const float length = ((*track.referenceSkeleton)[joint].position -
                                  (*track.referenceSkeleton)[parent].position).length();
            const QQuaternion turn = QQuaternion::rotationTo(a.normalized(), b.normalized());
            const QVector3D direction = QQuaternion::slerp(QQuaternion(), turn, progress)
                                                .rotatedVector(a.normalized());
            sample->joints[joint].position = sample->joints[parent].position +
                                             direction * length;
        }
    }
    sample->pivot = sample->joints[sample->rootTransform.pivotJoint].position;
    for (auto& pose : sample->joints) {
        pose.position = transformHandPoint(pose.position, sample->pivot, sample->rootTransform);
        pose.rotation = (sample->rootTransform.rotation * pose.rotation).normalized();
        if (enforceLocalBounds && !boundedHandPosition(pose.position)) {
            *error = "evaluated joint exceeds the +/-2 meter local-space limit";
            return false;
        }
    }
    return true;
}

bool validateHandTrackGeometry(const SyntheticHandInput::Track& track,
                               QString* error) {
    if (track.keyframes.isEmpty()) {
        *error = "hand track is empty";
        return false;
    }
    const auto& first = track.keyframes.first();
    for (int index = 0; index < track.keyframes.size(); ++index) {
        const auto& frame = track.keyframes[index];
        if (bool(frame.joints) != bool(first.joints)) {
            *error = "joints or poseId must be present on every keyframe of a custom track";
            return false;
        }
        if (frame.rootTransform.pivotJoint != first.rootTransform.pivotJoint) {
            *error = "rootTransform.pivotJoint must remain constant within a track";
            return false;
        }
        if (track.referenceSkeleton) {
            if (!frame.joints) {
                *error = "skeletonConstraint requires joints or poseId";
                return false;
            }
            std::array<float, Hand_MaxBones> wristDistances{};
            float longestPath = 0.0f;
            for (int joint = 0; joint < Hand_MaxBones; ++joint) {
                const int parent = kHandJointParents[joint];
                if (parent >= 0) {
                    wristDistances[joint] = wristDistances[parent] +
                            ((*track.referenceSkeleton)[joint].position -
                             (*track.referenceSkeleton)[parent].position).length();
                    longestPath = std::max(longestPath, wristDistances[joint]);
                }
            }
            const float radius = longestPath +
                    2.0f * wristDistances[frame.rootTransform.pivotJoint];
            const QVector3D center = (*frame.joints)[1].position +
                                      frame.rootTransform.translation;
            for (int axis = 0; axis < 3; ++axis) {
                if (std::abs(center[axis]) + radius >
                    kSyntheticHandJointPositionLimitMeters) {
                    *error = "constrained skeleton envelope exceeds the +/-2 meter limit";
                    return false;
                }
            }
        }
        HandPoseSample sample;
        if (!evaluateHandTrack(track, frame.atMs, &sample, error)) {
            return false;
        }
        // A sphere about the interpolated pivot bounds every intermediate
        // rigid rotation, including orientations between authored keyframes.
        if (frame.joints) {
            const QVector3D pivot = (*frame.joints)[frame.rootTransform.pivotJoint].position;
            float radius = 0.0f;
            for (const auto& joint : *frame.joints) {
                radius = std::max(radius, (joint.position - pivot).length());
            }
            if (index > 0) {
                const auto& previous = track.keyframes[index - 1];
                const QVector3D previousPivot =
                        (*previous.joints)[previous.rootTransform.pivotJoint].position;
                for (const auto& joint : *previous.joints) {
                    radius = std::max(radius, (joint.position - previousPivot).length());
                }
                const bool rotating = frame.rootTransform.rotation != QQuaternion() ||
                                      previous.rootTransform.rotation != QQuaternion();
                if (rotating && !track.referenceSkeleton) {
                    for (int axis = 0; axis < 3; ++axis) {
                        const float center = std::max(
                                std::abs((pivot + frame.rootTransform.translation)[axis]),
                                std::abs((previousPivot + previous.rootTransform.translation)[axis]));
                        if (center + radius > kSyntheticHandJointPositionLimitMeters) {
                            *error = "root rotation envelope exceeds the +/-2 meter local-space limit";
                            return false;
                        }
                    }
                }
            }
        }
    }
    return true;
}
static QJsonArray handVectorJson(const QVector3D& value) {
    return QJsonArray{value.x(), value.y(), value.z()};
}

static QJsonArray handQuaternionJson(const QQuaternion& value) {
    return QJsonArray{value.x(), value.y(), value.z(), value.scalar()};
}

QJsonObject handContextJson(const HandCoordinateContext& context) {
    return QJsonObject{
            {"viewport", QJsonObject{{"width", context.viewport.width()},
                                      {"height", context.viewport.height()}}},
            {"hmdOrientation", handQuaternionJson(context.orientation)},
            {"cameraPosition", handVectorJson(context.camera)},
            {"horizontalFov", context.horizontalFov},
            {"verticalFov", context.verticalFov}};
}

bool readHandContext(const QJsonObject& request, PicoHMDSimulator* hmd,
                     const QSize& viewport, HandCoordinateContext* context,
                     QString* error) {
    if (!request.contains("context")) {
        if (!hmd || viewport.width() < 2 || viewport.height() < 2) {
            *error = "projection requires an HMD/viewport or an explicit context";
            return false;
        }
        *context = captureHandContext(hmd, viewport);
    } else {
        const QJsonValue value = request.value("context");
        const QJsonObject object = value.toObject();
        const QJsonObject size = object.value("viewport").toObject();
        int width = 0, height = 0;
        double orientation[4], camera[3], horizontal = 0, vertical = 0;
        if (!value.isObject() || object.size() != 5 || size.size() != 2 ||
            !size.contains("width") || !size.contains("height") ||
            !readBoundedInteger(size, "width", 0, 2, 32768, &width, error) ||
            !readBoundedInteger(size, "height", 0, 2, 32768, &height, error) ||
            !readJointComponents(object.value("hmdOrientation"), 4, 1.0,
                                 orientation, error) ||
            !readJointComponents(object.value("cameraPosition"), 3, 1e6,
                                 camera, error) ||
            !readBoundedNumber(object, "horizontalFov", 0, 1, 179,
                               &horizontal, error) ||
            !readBoundedNumber(object, "verticalFov", 0, 1, 179, &vertical, error)) {
            if (error->isEmpty()) {
                *error = "invalid projection context";
            }
            return false;
        }
        context->viewport = QSize(width, height);
        context->orientation = QQuaternion(
                orientation[3], orientation[0], orientation[1], orientation[2]);
        context->camera = QVector3D(camera[0], camera[1], camera[2]);
        context->horizontalFov = horizontal;
        context->verticalFov = vertical;
    }
    const auto& q = context->orientation;
    if (context->viewport.width() < 2 || context->viewport.height() < 2 ||
        !std::isfinite(q.length()) || q.length() < kSyntheticHandMinQuaternionNorm ||
        !std::isfinite(context->horizontalFov) ||
        !std::isfinite(context->verticalFov) ||
        context->horizontalFov <= 0 || context->horizontalFov >= 180 ||
        context->verticalFov <= 0 || context->verticalFov >= 180 ||
        !std::isfinite(context->camera.length())) {
        *error = "non-finite or degenerate projection context";
        return false;
    }
    context->orientation.normalize();
    return true;
}

struct HandPointProjection {
    double x = 0;
    double y = 0;
    bool inFront = false;
    bool valid = false;
    bool inFrame = false;
};

static HandPointProjection handPointProjection(const HandCoordinateContext& context,
                                         const QVector3D& world) {
    HandPointProjection result;
    const QVector3D relative = context.orientation.conjugated().rotatedVector(
            world - context.camera);
    const double depth = -relative.z();
    result.inFront = std::isfinite(depth) && depth > 1e-4;
    if (!result.inFront) {
        return result;
    }
    result.x = 0.5 + relative.x() /
            (2.0 * depth * std::tan(context.horizontalFov * kPi / 360.0));
    result.y = 0.5 - relative.y() /
            (2.0 * depth * std::tan(context.verticalFov * kPi / 360.0));
    result.valid = std::isfinite(result.x) && std::isfinite(result.y);
    result.inFrame = result.valid && result.x >= 0 && result.x <= 1 &&
                     result.y >= 0 && result.y <= 1;
    return result;
}

static QJsonObject projectHandPoint(const HandCoordinateContext& context,
                             const QVector3D& world) {
    const HandPointProjection point = handPointProjection(context, world);
    QJsonObject result{{"world", handVectorJson(world)},
                       {"inFront", point.inFront}, {"projectionValid", point.valid},
                       {"inFrame", point.inFrame}};
    result.insert("normalized", point.valid ? QJsonValue(QJsonArray{point.x, point.y}) :
                                       QJsonValue(QJsonValue::Null));
    result.insert("widgetPx", point.valid ?
            QJsonValue(QJsonArray{point.x * context.viewport.width(),
                                 point.y * context.viewport.height()}) :
            QJsonValue(QJsonValue::Null));
    return result;
}

bool readHandExtraPoints(const QJsonObject& object, QVector<QVector3D>* points,
                         QString* error) {
    if (!object.contains("extraPoints")) {
        return true;
    }
    const QJsonValue value = object.value("extraPoints");
    if (!value.isArray() || value.toArray().size() > kHandPreviewMaxExtraPoints) {
        *error = "extraPoints must be an array of at most 32 local points";
        return false;
    }
    for (const QJsonValue& point : value.toArray()) {
        double xyz[3];
        if (!readJointComponents(point, 3, 2.0, xyz, error)) {
            return false;
        }
        points->append(QVector3D(xyz[0], xyz[1], xyz[2]));
    }
    return true;
}

QJsonObject projectHandSample(const HandPoseSample& sample,
                              const HandCoordinateContext& context,
                              const QString& poseSpace,
                              const QVector<QVector3D>& extraPoints) {
    const bool relative = poseSpace == "hmd_relative";
    const QVector3D anchor = relative ? handAnchorWorld(
            context, sample.hand.normalizedPosition, sample.hand.depthMeters) : QVector3D();
    QJsonArray joints, extras;
    int inFront = 0, inFrame = 0;
    for (int i = 0; i < Hand_MaxBones + extraPoints.size(); ++i) {
        const bool joint = i < Hand_MaxBones;
        const QVector3D local = joint ? sample.joints[i].position :
                transformHandPoint(extraPoints[i - Hand_MaxBones], sample.pivot,
                                   sample.rootTransform);
        const QVector3D world = relative ? handLocalToWorld(context, anchor, local) : local;
        QJsonObject item = projectHandPoint(context, world);
        item.insert("index", joint ? i : i - Hand_MaxBones);
        item.insert("local", handVectorJson(local));
        if (joint) {
            item.insert("rotation", handQuaternionJson(sample.joints[i].rotation));
            const QQuaternion worldRotation = relative ?
                    context.orientation * sample.joints[i].rotation : sample.joints[i].rotation;
            item.insert("worldRotation", handQuaternionJson(worldRotation.normalized()));
            inFront += item.value("inFront").toBool();
            inFrame += item.value("inFrame").toBool();
            joints.append(item);
        } else {
            extras.append(item);
        }
    }
    QVector3D legacyAnchor = anchor;
    if (poseSpace == "world_absolute") {
        legacyAnchor = sample.joints[1].position;
    }
    return QJsonObject{
            {"hand", sample.hand.rightHand ? "right" : "left"},
            {"gesture", syntheticGestureName(sample.hand.gesture)},
            {"x", sample.hand.normalizedPosition.x()}, {"y", sample.hand.normalizedPosition.y()},
            {"depthMeters", sample.hand.depthMeters},
            {"poseSpace", poseSpace}, {"jointOrder", "openxr"}, {"jointCount", Hand_MaxBones},
            {"inFrontCount", inFront}, {"inFrameCount", inFrame},
            {"normalizedOrigin", "top-left; matches inject x/y"},
            {"anchorWorld", QJsonObject{{"x", legacyAnchor.x()}, {"y", legacyAnchor.y()},
                                         {"z", legacyAnchor.z()}}},
            {"joints", joints}, {"extraPoints", extras}};
}

QJsonObject handSkeletonReferenceJson(const SyntheticHandInput::Track& track) {
    QJsonArray lengths;
    for (int joint = 0; joint < Hand_MaxBones; ++joint) {
        const int parent = kHandJointParents[joint];
        lengths.append(parent < 0 ? 0.0 :
                double(((*track.referenceSkeleton)[joint].position -
                        (*track.referenceSkeleton)[parent].position).length()));
    }
    return QJsonObject{{"hand", track.rightHand ? "right" : "left"},
                       {"poseId", track.referencePoseId}, {"version", track.referenceVersion},
                       {"mode", "fixed_bone_lengths"}, {"boneLengthsMeters", lengths}};
}
static void appendHandCheckIssue(QJsonObject* report, const QString& kind, const QString& hand,
                          int atMs, int joint, double value, double threshold) {
    report->insert("issueCount", report->value("issueCount").toInt() + 1);
    QJsonArray issues = report->value("issues").toArray();
    if (issues.size() < kHandCheckMaxIssues) {
        QJsonObject issue{{"kind", kind}, {"hand", hand}, {"atMs", atMs},
                           {"joint", joint}, {"value", value}, {"threshold", threshold}};
        if (kind == "out_of_frame_range") {
            issue.insert("fromMs", atMs);
            issue.insert("toMs", value);
        }
        issues.append(issue);
        report->insert("issues", issues);
    } else {
        report->insert("truncated", true);
    }
}

// Reports sampled geometry, never modifies a plan or its playback rate.
bool checkHandPlan(const QVector<SyntheticHandInput::Track>& tracks,
                   const QJsonObject& request, double playbackRate,
                   const HandCoordinateContext& context,
                   QJsonObject* report, QString* error) {
    const QJsonValue checksValue = request.value("checks");
    if (!checksValue.isUndefined() && !checksValue.isObject()) {
        *error = "checks must be an object";
        return false;
    }
    const QJsonObject checks = checksValue.toObject();
    const QString policy = checks.value("policy").toString("warn");
    double bone = 0.005, displacement = 0.1, rotation = 45;
    int step = 50, minInterval = 33, maxInterval = 500;
    for (auto it = checks.begin(); it != checks.end(); ++it) {
        if (it.key() != "policy" && it.key() != "boneLengthToleranceMeters" &&
            it.key() != "maxJointStepMeters" && it.key() != "maxRotationStepDegrees" &&
            it.key() != "sampleStepMs" && it.key() != "minKeyframeIntervalMs" &&
            it.key() != "maxKeyframeIntervalMs") {
            *error = "unknown checks field: " + it.key();
            return false;
        }
    }
    if ((checks.contains("policy") && !checks.value("policy").isString()) ||
        (policy != "warn" && policy != "reject") ||
        !readBoundedNumber(checks, "boneLengthToleranceMeters", bone, 0, 4, &bone, error) ||
        !readBoundedNumber(checks, "maxJointStepMeters", displacement, 0, 8, &displacement, error) ||
        !readBoundedNumber(checks, "maxRotationStepDegrees", rotation, 0, 180, &rotation, error) ||
        !readBoundedInteger(checks, "sampleStepMs", step, 20, 1000, &step, error) ||
        !readBoundedInteger(checks, "minKeyframeIntervalMs", minInterval, 0, 30000,
                            &minInterval, error) ||
        !readBoundedInteger(checks, "maxKeyframeIntervalMs", maxInterval, 1, 30000,
                            &maxInterval, error) || minInterval > maxInterval) {
        if (error->isEmpty()) {
            *error = "invalid check policy or interval thresholds";
        }
        return false;
    }
    *report = QJsonObject{{"policy", policy}, {"issueCount", 0}, {"issues", QJsonArray()},
                         {"truncated", false}, {"sampleStepMs", step},
                         {"sampling", "authored keyframes, segment midpoints and uniform timeline samples"},
                         {"outOfFrameRangesAreSampled", true}};
    int sampleCount = 0;
    for (const auto& track : tracks) {
        const QString side = track.rightHand ? "right" : "left";
        QSet<int> times;
        const int duration = track.keyframes.last().atMs;
        for (int at = 0; at <= duration; at += step) {
            times.insert(at);
        }
        for (int i = 0; i < track.keyframes.size(); ++i) {
            times.insert(track.keyframes[i].atMs);
            if (i > 0) {
                const int from = track.keyframes[i - 1].atMs;
                const int to = track.keyframes[i].atMs;
                times.insert(from + (to - from) / 2);
                const double interval = (to - from) / playbackRate;
                if (interval < minInterval || interval > maxInterval) {
                    appendHandCheckIssue(report, "keyframe_interval_ms", side, to, -1,
                                         interval, interval < minInterval ? minInterval : maxInterval);
                }
            }
        }
        QList<int> ordered = times.values();
        std::sort(ordered.begin(), ordered.end());
        if (sampleCount + ordered.size() > kHandCheckMaxSamples) {
            *error = "plan check sample budget exceeded";
            return false;
        }
        HandPoseSample baseline, previous;
        if (!evaluateHandTrack(track, 0, &baseline, error)) {
            return false;
        }
        int outsideStart = -1, previousTime = 0;
        for (int at : ordered) {
            HandPoseSample current;
            if (!evaluateHandTrack(track, at, &current, error)) {
                return false;
            }
            const QVector3D anchor = handAnchorWorld(
                    context, current.hand.normalizedPosition, current.hand.depthMeters);
            const QVector3D previousAnchor = at == 0 ? anchor : handAnchorWorld(
                    context, previous.hand.normalizedPosition, previous.hand.depthMeters);
            bool outside = false;
            for (int joint = 0; joint < Hand_MaxBones; ++joint) {
                const auto& pose = current.joints[joint];
                const QVector3D world = handLocalToWorld(context, anchor, pose.position);
                outside |= !handPointProjection(context, world).inFrame;
                const int parent = kHandJointParents[joint];
                if (parent >= 0) {
                    const auto& reference = track.referenceSkeleton ?
                            *track.referenceSkeleton : baseline.joints;
                    const double referenceLength =
                            (reference[joint].position - reference[parent].position).length();
                    const double difference = std::abs(
                            (pose.position - current.joints[parent].position).length() - referenceLength);
                    if (difference > bone) {
                        appendHandCheckIssue(report, "bone_length_drift_meters", side, at,
                                             joint, difference, bone);
                    }
                }
                if (at > 0) {
                    const double distance = (world - handLocalToWorld(
                            context, previousAnchor, previous.joints[joint].position)).length();
                    const double dot = qBound(0.0, std::abs(double(QQuaternion::dotProduct(
                            pose.rotation, previous.joints[joint].rotation))), 1.0);
                    const double angle = 2 * std::acos(dot) * 180 / kPi;
                    if (distance > displacement) {
                        appendHandCheckIssue(report, "joint_step_meters", side, at, joint,
                                             distance, displacement);
                    }
                    if (angle > rotation) {
                        appendHandCheckIssue(report, "rotation_step_degrees", side, at, joint,
                                             angle, rotation);
                    }
                }
            }
            if (outside && outsideStart < 0) {
                outsideStart = at;
            }
            if (outsideStart >= 0 && (!outside || at == duration)) {
                appendHandCheckIssue(report, "out_of_frame_range", side, outsideStart, -1,
                                     outside ? at : previousTime, 0);
                outsideStart = -1;
            }
            previous = current;
            previousTime = at;
            ++sampleCount;
        }
    }
    report->insert("sampleCount", sampleCount);
    report->insert("rejectedByPolicy", policy == "reject" && report->value("issueCount").toInt() > 0);
    return true;
}

}  // namespace synthetic_hand

#endif  // ENABLE_HANDTRACKING
