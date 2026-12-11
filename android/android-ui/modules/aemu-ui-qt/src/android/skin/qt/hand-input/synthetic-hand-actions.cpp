#include "android/skin/qt/hand-input/synthetic-hand-actions.h"

#if ENABLE_HANDTRACKING
#include "android/skin/qt/emulator-test-server-utils.h"
#include "android/skin/qt/hand-input/synthetic-hand-constants.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

using namespace emulator_test_server;

namespace synthetic_hand {

struct SyntheticTrajectoryPoint {
    double x = 0.5;
    double y = 0.5;
    double depthMeters = kSyntheticHandDefaultDepthMeters;
};

static bool readRequiredTrajectoryNumber(const QJsonObject& object,
                                  const QString& key,
                                  double minimum,
                                  double maximum,
                                  double* result,
                                  QString* error) {
    if (!object.contains(key)) {
        *error = QString("%1 is required").arg(key);
        return false;
    }
    return readBoundedNumber(object, key, 0.0, minimum, maximum, result, error);
}

static bool readTrajectoryPoint(const QJsonObject& trajectory,
                         const QString& key,
                         SyntheticTrajectoryPoint* point,
                         QString* error) {
    const QJsonValue value = trajectory.value(key);
    if (!value.isObject()) {
        *error = QString("%1 must be an object").arg(key);
        return false;
    }
    const QJsonObject object = value.toObject();
    if (!readRequiredTrajectoryNumber(object, "x", 0.0, 1.0, &point->x,
                                      error) ||
        !readRequiredTrajectoryNumber(object, "y", 0.0, 1.0, &point->y,
                                      error) ||
        !readRequiredTrajectoryNumber(
                object, "depthMeters", kSyntheticHandMinDepthMeters,
                kSyntheticHandMaxDepthMeters, &point->depthMeters, error)) {
        *error = QString("%1.%2").arg(key, *error);
        return false;
    }
    return true;
}

static bool readTrajectoryCenter(const QJsonObject& trajectory,
                          double* x,
                          double* y,
                          QString* error) {
    const QJsonValue value = trajectory.value("center");
    if (!value.isObject()) {
        *error = "center must be an object";
        return false;
    }
    const QJsonObject center = value.toObject();
    if (!readRequiredTrajectoryNumber(center, "x", 0.0, 1.0, x, error) ||
        !readRequiredTrajectoryNumber(center, "y", 0.0, 1.0, y, error)) {
        *error = QString("center.%1").arg(*error);
        return false;
    }
    return true;
}
static bool readTrajectoryHandAndGesture(const QJsonObject& trajectory,
                                  SyntheticHandInput::Track* track,
                                  SyntheticHandInput::Gesture* gesture,
                                  QString* error) {
    const QString hand = trajectory.value("hand").toString();
    if (hand != "left" && hand != "right") {
        *error = "hand must be left or right";
        return false;
    }
    track->rightHand = hand == "right";

    const QJsonValue gestureValue = trajectory.value("gesture");
    if (!gestureValue.isUndefined() && !gestureValue.isString()) {
        *error = "gesture must be open or pinch";
        return false;
    }
    const QString gestureName = gestureValue.toString("pinch");
    if (gestureName == "open") {
        *gesture = SyntheticHandInput::Gesture::Open;
        return true;
    }
    if (gestureName == "pinch") {
        *gesture = SyntheticHandInput::Gesture::Pinch;
        return true;
    }
    *error = "gesture must be open or pinch";
    return false;
}

static bool appendTrajectoryKeyframe(SyntheticHandInput::Track* track,
                              int atMs,
                              const SyntheticTrajectoryPoint& point,
                              SyntheticHandInput::Gesture gesture,
                              QString* error) {
    if (point.x < -kSyntheticHandGeometryEpsilon ||
        point.x > 1.0 + kSyntheticHandGeometryEpsilon ||
        point.y < -kSyntheticHandGeometryEpsilon ||
        point.y > 1.0 + kSyntheticHandGeometryEpsilon) {
        *error = "generated trajectory leaves normalized viewport";
        return false;
    }
    if (point.depthMeters < kSyntheticHandMinDepthMeters ||
        point.depthMeters > kSyntheticHandMaxDepthMeters) {
        *error = "generated trajectory depth is out of range";
        return false;
    }
    SyntheticHandInput::Keyframe keyframe;
    keyframe.atMs = atMs;
    keyframe.normalizedPosition = QPointF(std::clamp(point.x, 0.0, 1.0),
                                          std::clamp(point.y, 0.0, 1.0));
    keyframe.depthMeters = static_cast<float>(point.depthMeters);
    keyframe.gesture = gesture;
    track->keyframes.append(keyframe);
    return true;
}

static int trajectoryCurveSegments(int durationMs, double turns) {
    const int desired = std::max(
            8, static_cast<int>(
                       std::ceil(turns * kSyntheticHandCurveSegmentsPerTurn)));
    const int maximum =
            std::min(kSyntheticHandSequenceMaxKeyframes - 1, durationMs);
    return std::min(desired, maximum);
}

static bool buildLineTrajectory(const QJsonObject& trajectory,
                         int durationMs,
                         QVector<SyntheticHandInput::Track>* tracks,
                         QString* error) {
    SyntheticHandInput::Track track;
    SyntheticHandInput::Gesture gesture;
    SyntheticTrajectoryPoint start;
    SyntheticTrajectoryPoint end;
    if (!readTrajectoryHandAndGesture(trajectory, &track, &gesture, error) ||
        !readTrajectoryPoint(trajectory, "start", &start, error) ||
        !readTrajectoryPoint(trajectory, "end", &end, error) ||
        !appendTrajectoryKeyframe(&track, 0, start, gesture, error) ||
        !appendTrajectoryKeyframe(&track, durationMs, end,
                                  SyntheticHandInput::Gesture::Release,
                                  error)) {
        return false;
    }
    tracks->append(track);
    return true;
}

static bool buildCircleTrajectory(const QJsonObject& trajectory,
                           int durationMs,
                           QVector<SyntheticHandInput::Track>* tracks,
                           QString* error) {
    SyntheticHandInput::Track track;
    SyntheticHandInput::Gesture gesture;
    double centerX = 0.0;
    double centerY = 0.0;
    double radius = 0.0;
    double depthMeters = 0.0;
    double startAngleDegrees = 0.0;
    int turns = 1;
    bool clockwise = true;
    if (!readTrajectoryHandAndGesture(trajectory, &track, &gesture, error) ||
        !readTrajectoryCenter(trajectory, &centerX, &centerY, error) ||
        !readRequiredTrajectoryNumber(trajectory, "radius",
                                      kSyntheticHandMinRadius, 0.5, &radius,
                                      error) ||
        !readRequiredTrajectoryNumber(
                trajectory, "depthMeters", kSyntheticHandMinDepthMeters,
                kSyntheticHandMaxDepthMeters, &depthMeters, error) ||
        !readBoundedNumber(trajectory, "startAngleDegrees", 0.0, 0.0, 360.0,
                           &startAngleDegrees, error) ||
        !readBoundedInteger(trajectory, "turns", 1, 1,
                            kSyntheticHandTrajectoryMaxTurns, &turns, error) ||
        !readTrajectoryBool(trajectory, "clockwise", true, &clockwise, error)) {
        return false;
    }

    const int segments = trajectoryCurveSegments(durationMs, turns);
    const double direction = clockwise ? 1.0 : -1.0;
    for (int index = 0; index <= segments; ++index) {
        const double progress =
                static_cast<double>(index) / static_cast<double>(segments);
        const double angle =
                (startAngleDegrees +
                 direction * 360.0 * static_cast<double>(turns) * progress) *
                kPi / 180.0;
        SyntheticTrajectoryPoint point;
        point.x = centerX + radius * std::cos(angle);
        point.y = centerY + radius * std::sin(angle);
        point.depthMeters = depthMeters;
        const auto frameGesture = index == segments
                                          ? SyntheticHandInput::Gesture::Release
                                          : gesture;
        const int atMs = durationMs * index / segments;
        if (!appendTrajectoryKeyframe(&track, atMs, point, frameGesture,
                                      error)) {
            return false;
        }
    }
    tracks->append(track);
    return true;
}

static bool buildSpiralTrajectory(const QJsonObject& trajectory,
                           int durationMs,
                           QVector<SyntheticHandInput::Track>* tracks,
                           QString* error) {
    SyntheticHandInput::Track track;
    SyntheticHandInput::Gesture gesture;
    double centerX = 0.0;
    double centerY = 0.0;
    double startRadius = 0.0;
    double endRadius = 0.0;
    double startDepth = 0.0;
    double endDepth = 0.0;
    double turns = 1.0;
    double startAngleDegrees = 0.0;
    bool clockwise = true;
    if (!readTrajectoryHandAndGesture(trajectory, &track, &gesture, error) ||
        !readTrajectoryCenter(trajectory, &centerX, &centerY, error) ||
        !readRequiredTrajectoryNumber(trajectory, "startRadius", 0.0, 0.5,
                                      &startRadius, error) ||
        !readRequiredTrajectoryNumber(trajectory, "endRadius", 0.0, 0.5,
                                      &endRadius, error) ||
        !readRequiredTrajectoryNumber(
                trajectory, "startDepthMeters", kSyntheticHandMinDepthMeters,
                kSyntheticHandMaxDepthMeters, &startDepth, error) ||
        !readRequiredTrajectoryNumber(
                trajectory, "endDepthMeters", kSyntheticHandMinDepthMeters,
                kSyntheticHandMaxDepthMeters, &endDepth, error) ||
        !readBoundedNumber(
                trajectory, "turns", 1.0, 0.25,
                static_cast<double>(kSyntheticHandTrajectoryMaxTurns), &turns,
                error) ||
        !readBoundedNumber(trajectory, "startAngleDegrees", 0.0, 0.0, 360.0,
                           &startAngleDegrees, error) ||
        !readTrajectoryBool(trajectory, "clockwise", true, &clockwise, error)) {
        return false;
    }

    const int segments = trajectoryCurveSegments(durationMs, turns);
    const double direction = clockwise ? 1.0 : -1.0;
    for (int index = 0; index <= segments; ++index) {
        const double progress =
                static_cast<double>(index) / static_cast<double>(segments);
        const double radius =
                startRadius + (endRadius - startRadius) * progress;
        const double angle =
                (startAngleDegrees + direction * 360.0 * turns * progress) *
                kPi / 180.0;
        SyntheticTrajectoryPoint point;
        point.x = centerX + radius * std::cos(angle);
        point.y = centerY + radius * std::sin(angle);
        point.depthMeters =
                index == segments
                        ? endDepth
                        : std::clamp(startDepth +
                                             (endDepth - startDepth) * progress,
                                     std::min(startDepth, endDepth),
                                     std::max(startDepth, endDepth));
        const auto frameGesture = index == segments
                                          ? SyntheticHandInput::Gesture::Release
                                          : gesture;
        const int atMs = durationMs * index / segments;
        if (!appendTrajectoryKeyframe(&track, atMs, point, frameGesture,
                                      error)) {
            return false;
        }
    }
    tracks->append(track);
    return true;
}

static bool buildPushPullTrajectory(const QJsonObject& trajectory,
                             int durationMs,
                             QVector<SyntheticHandInput::Track>* tracks,
                             QString* error) {
    SyntheticHandInput::Track track;
    SyntheticHandInput::Gesture gesture;
    double x = 0.0;
    double y = 0.0;
    double nearDepth = 0.0;
    double farDepth = 0.0;
    int cycles = 1;
    if (!readTrajectoryHandAndGesture(trajectory, &track, &gesture, error) ||
        !readRequiredTrajectoryNumber(trajectory, "x", 0.0, 1.0, &x, error) ||
        !readRequiredTrajectoryNumber(trajectory, "y", 0.0, 1.0, &y, error) ||
        !readRequiredTrajectoryNumber(
                trajectory, "nearDepthMeters", kSyntheticHandMinDepthMeters,
                kSyntheticHandMaxDepthMeters, &nearDepth, error) ||
        !readRequiredTrajectoryNumber(
                trajectory, "farDepthMeters", kSyntheticHandMinDepthMeters,
                kSyntheticHandMaxDepthMeters, &farDepth, error) ||
        !readBoundedInteger(trajectory, "cycles", 1, 1,
                            kSyntheticHandPushPullMaxCycles, &cycles, error)) {
        return false;
    }
    if (nearDepth >= farDepth) {
        *error = "nearDepthMeters must be less than farDepthMeters";
        return false;
    }

    const QJsonValue startAtValue = trajectory.value("startAt");
    if (!startAtValue.isUndefined() && !startAtValue.isString()) {
        *error = "startAt must be near or far";
        return false;
    }
    const QString startAt = startAtValue.toString("far");
    if (startAt != "near" && startAt != "far") {
        *error = "startAt must be near or far";
        return false;
    }
    const double startDepth = startAt == "far" ? farDepth : nearDepth;
    const double otherDepth = startAt == "far" ? nearDepth : farDepth;
    const int segments = cycles * 2;
    for (int index = 0; index <= segments; ++index) {
        SyntheticTrajectoryPoint point;
        point.x = x;
        point.y = y;
        point.depthMeters = index % 2 == 0 ? startDepth : otherDepth;
        const auto frameGesture = index == segments
                                          ? SyntheticHandInput::Gesture::Release
                                          : gesture;
        const int atMs = durationMs * index / segments;
        if (!appendTrajectoryKeyframe(&track, atMs, point, frameGesture,
                                      error)) {
            return false;
        }
    }
    tracks->append(track);
    return true;
}

static bool buildTwoHandScaleTrajectory(const QJsonObject& trajectory,
                                 int durationMs,
                                 QVector<SyntheticHandInput::Track>* tracks,
                                 QString* error) {
    double centerX = 0.0;
    double centerY = 0.0;
    double startSpan = 0.0;
    double endSpan = 0.0;
    double angleDegrees = 0.0;
    double startDepth = 0.0;
    double endDepth = 0.0;
    if (!readTrajectoryCenter(trajectory, &centerX, &centerY, error) ||
        !readRequiredTrajectoryNumber(trajectory, "startSpan",
                                      kSyntheticHandMinSpan, 1.0, &startSpan,
                                      error) ||
        !readRequiredTrajectoryNumber(trajectory, "endSpan",
                                      kSyntheticHandMinSpan, 1.0, &endSpan,
                                      error) ||
        !readBoundedNumber(trajectory, "angleDegrees", 0.0, 0.0, 360.0,
                           &angleDegrees, error) ||
        !readBoundedNumber(trajectory, "startDepthMeters",
                           kSyntheticHandDefaultDepthMeters,
                           kSyntheticHandMinDepthMeters,
                           kSyntheticHandMaxDepthMeters, &startDepth, error) ||
        !readBoundedNumber(trajectory, "endDepthMeters",
                           kSyntheticHandDefaultDepthMeters,
                           kSyntheticHandMinDepthMeters,
                           kSyntheticHandMaxDepthMeters, &endDepth, error)) {
        return false;
    }
    if (std::abs(startSpan - endSpan) <
        std::numeric_limits<double>::epsilon()) {
        *error = "startSpan and endSpan must differ";
        return false;
    }

    const double angle = angleDegrees * kPi / 180.0;
    const double unitX = std::cos(angle);
    const double unitY = std::sin(angle);
    for (int handIndex = 0; handIndex < 2; ++handIndex) {
        const double direction = handIndex == 0 ? -1.0 : 1.0;
        SyntheticHandInput::Track track;
        track.rightHand = handIndex == 1;
        SyntheticTrajectoryPoint start;
        start.x = centerX + direction * unitX * startSpan * 0.5;
        start.y = centerY + direction * unitY * startSpan * 0.5;
        start.depthMeters = startDepth;
        SyntheticTrajectoryPoint end;
        end.x = centerX + direction * unitX * endSpan * 0.5;
        end.y = centerY + direction * unitY * endSpan * 0.5;
        end.depthMeters = endDepth;
        if (!appendTrajectoryKeyframe(&track, 0, start,
                                      SyntheticHandInput::Gesture::Pinch,
                                      error) ||
            !appendTrajectoryKeyframe(&track, durationMs, end,
                                      SyntheticHandInput::Gesture::Release,
                                      error)) {
            return false;
        }
        tracks->append(track);
    }
    return true;
}

bool buildHandTrajectory(const QJsonObject& trajectory,
                         QString* trajectoryType,
                         QVector<SyntheticHandInput::Track>* tracks,
                         QString* error) {
    const QString type = trajectory.value("type").toString();
    if (type != "line" && type != "circle" && type != "spiral" &&
        type != "push_pull" && type != "two_hand_scale") {
        *error = "trajectory.type must be line, circle, spiral, push_pull, or "
                 "two_hand_scale";
        return false;
    }

    int durationMs = kSyntheticHandTrajectoryDefaultDurationMs;
    if (!readBoundedInteger(trajectory, "durationMs",
                            kSyntheticHandTrajectoryDefaultDurationMs,
                            kSyntheticHandSequenceMinDurationMs,
                            kSyntheticHandSequenceMaxDurationMs, &durationMs,
                            error)) {
        return false;
    }

    bool built = false;
    if (type == "line") {
        built = buildLineTrajectory(trajectory, durationMs, tracks, error);
    } else if (type == "circle") {
        built = buildCircleTrajectory(trajectory, durationMs, tracks, error);
    } else if (type == "spiral") {
        built = buildSpiralTrajectory(trajectory, durationMs, tracks, error);
    } else if (type == "push_pull") {
        built = buildPushPullTrajectory(trajectory, durationMs, tracks, error);
    } else {
        built = buildTwoHandScaleTrajectory(trajectory, durationMs, tracks,
                                            error);
    }
    if (built) {
        *trajectoryType = type;
    }
    return built;
}
static QJsonObject handFacadeKeyframe(int atMs,
                               double x,
                               double y,
                               double depthMeters,
                               const QString& gesture) {
    QJsonObject keyframe;
    keyframe.insert("atMs", atMs);
    keyframe.insert("x", x);
    keyframe.insert("y", y);
    keyframe.insert("depthMeters", depthMeters);
    keyframe.insert("gesture", gesture);
    return keyframe;
}

static bool handFacadeAppendKeyframe(QJsonArray* keyframes,
                              int* previousAtMs,
                              int atMs,
                              double x,
                              double y,
                              double depthMeters,
                              const QString& gesture,
                              QString* error) {
    if (keyframes->size() >= kSyntheticHandSequenceMaxKeyframes) {
        *error = "compiled hand action exceeds the keyframe limit";
        return false;
    }
    if (*previousAtMs >= 0 && atMs <= *previousAtMs) {
        *error = "compiled hand action timeline is not strictly increasing";
        return false;
    }
    if (atMs < 0 || atMs > kSyntheticHandSequenceMaxDurationMs) {
        *error = "compiled hand action keyframe time is out of range";
        return false;
    }
    if (!std::isfinite(x) || x < 0.0 || x > 1.0 ||
        !std::isfinite(y) || y < 0.0 || y > 1.0) {
        *error = "compiled hand action leaves the normalized viewport";
        return false;
    }
    if (!std::isfinite(depthMeters) ||
        depthMeters < kSyntheticHandMinDepthMeters ||
        depthMeters > kSyntheticHandMaxDepthMeters) {
        *error = "compiled hand action depth is out of range";
        return false;
    }
    keyframes->append(
            handFacadeKeyframe(atMs, x, y, depthMeters, gesture));
    *previousAtMs = atMs;
    return true;
}

static QJsonObject handFacadeTrack(const QString& hand, const QJsonArray& keyframes) {
    QJsonObject track;
    track.insert("hand", hand);
    track.insert("keyframes", keyframes);
    return track;
}

static QJsonObject handFacadeSequenceRequest(const QJsonObject& original,
                                      const QJsonArray& tracks) {
    QJsonObject request;
    request.insert("version", kProtocolVersion);
    if (original.contains("requestId")) {
        request.insert("requestId", original.value("requestId"));
    }
    request.insert("op", "inject_hand_sequence");
    request.insert("coordinateSpace", "normalized");
    request.insert("tracks", tracks);
    return request;
}

static QJsonObject handFacadeTrajectoryRequest(const QJsonObject& original,
                                        const QJsonObject& trajectory) {
    QJsonObject request;
    request.insert("version", kProtocolVersion);
    if (original.contains("requestId")) {
        request.insert("requestId", original.value("requestId"));
    }
    request.insert("op", "inject_hand_trajectory");
    request.insert("coordinateSpace", "normalized");
    request.insert("trajectory", trajectory);
    return request;
}

static bool handFacadeReadPoint(const QJsonObject& action,
                         const QString& field,
                         double defaultDepthMeters,
                         double* x,
                         double* y,
                         double* depthMeters,
                         QString* error) {
    const QJsonValue value = action.value(field);
    if (!value.isObject()) {
        *error = QString("action.%1 must be an object with x and y")
                         .arg(field);
        return false;
    }
    const QJsonObject point = value.toObject();
    if (!point.value("x").isDouble() || !point.value("y").isDouble()) {
        *error = QString("action.%1 requires numeric x and y").arg(field);
        return false;
    }
    *x = point.value("x").toDouble();
    *y = point.value("y").toDouble();
    if (!std::isfinite(*x) || *x < 0.0 || *x > 1.0 ||
        !std::isfinite(*y) || *y < 0.0 || *y > 1.0) {
        *error = QString("action.%1 x and y must be within [0, 1]")
                         .arg(field);
        return false;
    }
    return readBoundedNumber(point, "depthMeters", defaultDepthMeters,
                             kSyntheticHandMinDepthMeters,
                             kSyntheticHandMaxDepthMeters, depthMeters, error);
}

static bool handFacadeReadOptions(const QJsonObject& action,
                           QJsonObject* options,
                           QString* error) {
    const QJsonValue value = action.value("options");
    if (value.isUndefined()) {
        *options = QJsonObject();
        return true;
    }
    if (!value.isObject()) {
        *error = "action.options must be an object";
        return false;
    }
    *options = value.toObject();
    return true;
}

static bool handFacadeProfileAllowed(const QJsonObject& action,
                              const QString& expectedProfile,
                              QString* error) {
    if (!action.contains("profile")) {
        return true;
    }
    const QJsonValue profile = action.value("profile");
    if (!profile.isString() || profile.toString() != expectedProfile) {
        *error = QString("profile for this action must be %1")
                         .arg(expectedProfile);
        return false;
    }
    return true;
}

static bool handFacadeValidHand(const QJsonObject& action, QString* hand,
                         QString* error) {
    *hand = action.value("hand").toString("right");
    if (*hand != "left" && *hand != "right") {
        *error = "action.hand must be left or right";
        return false;
    }
    return true;
}

static bool compileHandFacadePoint(const QJsonObject& action,
                            const QJsonObject& original,
                            QJsonObject* compiled,
                            QJsonObject* plan,
                            QString* error) {
    QString hand;
    double x = 0.5;
    double y = 0.5;
    double depthMeters = kSyntheticHandDefaultDepthMeters;
    if (!handFacadeValidHand(action, &hand, error) ||
        !handFacadeReadPoint(action, "target",
                             kSyntheticHandDefaultDepthMeters, &x, &y,
                             &depthMeters, error)) {
        return false;
    }
    QJsonObject options;
    int dwellMs = 200;
    if (!handFacadeReadOptions(action, &options, error) ||
        !readBoundedInteger(options, "dwellMs", 200, 0, 29000, &dwellMs,
                            error)) {
        return false;
    }

    const int stableAtMs =
            std::max(kSyntheticHandSequenceMinDurationMs, dwellMs);
    const int finalAtMs = stableAtMs + 2 * kSyntheticFrameIntervalMs;
    QJsonArray keyframes;
    int previousAtMs = -1;
    if (!handFacadeAppendKeyframe(&keyframes, &previousAtMs, 0, x, y,
                                  depthMeters, "open", error) ||
        !handFacadeAppendKeyframe(&keyframes, &previousAtMs, stableAtMs, x, y,
                                  depthMeters, "open", error) ||
        !handFacadeAppendKeyframe(&keyframes, &previousAtMs, finalAtMs, x, y,
                                  depthMeters, "release", error)) {
        return false;
    }

    QJsonArray tracks;
    tracks.append(handFacadeTrack(hand, keyframes));
    *compiled = handFacadeSequenceRequest(original, tracks);
    plan->insert("profile", "point-default");
    plan->insert("plannedDurationMs", finalAtMs);
    plan->insert("keyframeCount", keyframes.size());
    return true;
}

static bool compileHandFacadePress(const QJsonObject& action,
                            const QString& type,
                            const QJsonObject& original,
                            QJsonObject* compiled,
                            QJsonObject* plan,
                            QString* error) {
    const bool longPress = type == "long_pinch";
    const QString expectedProfile =
            longPress ? "system_long_press" : "p0-default";
    QString hand;
    double x = 0.5;
    double y = 0.5;
    double depthMeters = kSyntheticHandDefaultDepthMeters;
    if (!handFacadeValidHand(action, &hand, error) ||
        !handFacadeProfileAllowed(action, expectedProfile, error) ||
        !handFacadeReadPoint(action, "target",
                             kSyntheticHandDefaultDepthMeters, &x, &y,
                             &depthMeters, error)) {
        return false;
    }

    QJsonObject options;
    const int defaultPressHoldMs = longPress ? 594 : 132;
    int settleMs = 66;
    int pressHoldMs = defaultPressHoldMs;
    int releaseHoldMs = 66;
    if (!handFacadeReadOptions(action, &options, error) ||
        !readBoundedInteger(options, "settleMs", 66, 0, 2000, &settleMs,
                            error) ||
        !readBoundedInteger(options, "pressHoldMs", defaultPressHoldMs, 33,
                            5000, &pressHoldMs, error) ||
        !readBoundedInteger(options, "releaseHoldMs", 66, 33, 2000,
                            &releaseHoldMs, error)) {
        return false;
    }

    int pinchAtMs = kSyntheticFrameIntervalMs;
    QJsonArray keyframes;
    int previousAtMs = -1;
    if (!handFacadeAppendKeyframe(&keyframes, &previousAtMs, 0, x, y,
                                  depthMeters, "open", error)) {
        return false;
    }
    if (settleMs > 0) {
        if (!handFacadeAppendKeyframe(&keyframes, &previousAtMs, settleMs, x,
                                      y, depthMeters, "open", error)) {
            return false;
        }
        pinchAtMs = settleMs + kSyntheticFrameIntervalMs;
    }
    const int releaseAtMs = pinchAtMs + pressHoldMs;
    const int finalAtMs = releaseAtMs + releaseHoldMs;
    if (finalAtMs > kSyntheticHandSequenceMaxDurationMs ||
        !handFacadeAppendKeyframe(&keyframes, &previousAtMs, pinchAtMs, x, y,
                                  depthMeters, "pinch", error) ||
        !handFacadeAppendKeyframe(&keyframes, &previousAtMs, releaseAtMs, x, y,
                                  depthMeters, "release", error) ||
        !handFacadeAppendKeyframe(&keyframes, &previousAtMs, finalAtMs, x, y,
                                  depthMeters, "release", error)) {
        if (error->isEmpty()) {
            *error = "compiled press action exceeds the sequence duration";
        }
        return false;
    }

    QJsonArray tracks;
    tracks.append(handFacadeTrack(hand, keyframes));
    *compiled = handFacadeSequenceRequest(original, tracks);
    plan->insert("profile", action.value("profile").toString(expectedProfile));
    plan->insert("pinchAtMs", pinchAtMs);
    plan->insert("pressHoldMs", pressHoldMs);
    plan->insert("plannedDurationMs", finalAtMs);
    plan->insert("keyframeCount", keyframes.size());
    return true;
}

static bool compileHandFacadeDrag(const QJsonObject& action,
                           const QJsonObject& original,
                           QJsonObject* compiled,
                           QJsonObject* plan,
                           QString* error) {
    QString hand;
    double startX = 0.5;
    double startY = 0.5;
    double startDepth = kSyntheticHandDefaultDepthMeters;
    double endX = 0.5;
    double endY = 0.5;
    double endDepth = kSyntheticHandDefaultDepthMeters;
    if (!handFacadeValidHand(action, &hand, error) ||
        !handFacadeProfileAllowed(action, "linear_slow_drag", error) ||
        !handFacadeReadPoint(action, "startTarget",
                             kSyntheticHandDefaultDepthMeters, &startX, &startY,
                             &startDepth, error) ||
        !handFacadeReadPoint(action, "endTarget",
                             kSyntheticHandDefaultDepthMeters, &endX, &endY,
                             &endDepth, error)) {
        return false;
    }

    QJsonObject options;
    int settleMs = 66;
    int pressSettleMs = 66;
    int moveDurationMs = 900;
    int releaseHoldMs = 66;
    if (!handFacadeReadOptions(action, &options, error) ||
        !readBoundedInteger(options, "settleMs", 66, 0, 2000, &settleMs,
                            error) ||
        !readBoundedInteger(options, "pressSettleMs", 66, 0, 2000,
                            &pressSettleMs, error) ||
        !readBoundedInteger(options, "durationMs", 900,
                            kSyntheticHandSequenceMinDurationMs, 10000,
                            &moveDurationMs, error) ||
        !readBoundedInteger(options, "releaseHoldMs", 66, 33, 2000,
                            &releaseHoldMs, error)) {
        return false;
    }

    QJsonArray keyframes;
    int previousAtMs = -1;
    if (!handFacadeAppendKeyframe(&keyframes, &previousAtMs, 0, startX, startY,
                                  startDepth, "open", error)) {
        return false;
    }
    int pinchAtMs = kSyntheticFrameIntervalMs;
    if (settleMs > 0) {
        if (!handFacadeAppendKeyframe(&keyframes, &previousAtMs, settleMs,
                                      startX, startY, startDepth, "open",
                                      error)) {
            return false;
        }
        pinchAtMs = settleMs + kSyntheticFrameIntervalMs;
    }
    if (!handFacadeAppendKeyframe(&keyframes, &previousAtMs, pinchAtMs, startX,
                                  startY, startDepth, "pinch", error)) {
        return false;
    }
    int moveStartAtMs = pinchAtMs;
    if (pressSettleMs > 0) {
        moveStartAtMs += pressSettleMs;
        if (!handFacadeAppendKeyframe(&keyframes, &previousAtMs, moveStartAtMs,
                                      startX, startY, startDepth, "pinch",
                                      error)) {
            return false;
        }
    }
    const int moveEndAtMs = moveStartAtMs + moveDurationMs;
    const int releaseAtMs = moveEndAtMs + releaseHoldMs;
    const int finalAtMs = releaseAtMs + releaseHoldMs;
    if (finalAtMs > kSyntheticHandSequenceMaxDurationMs ||
        !handFacadeAppendKeyframe(&keyframes, &previousAtMs, moveEndAtMs, endX,
                                  endY, endDepth, "pinch", error) ||
        !handFacadeAppendKeyframe(&keyframes, &previousAtMs, releaseAtMs, endX,
                                  endY, endDepth, "release", error) ||
        !handFacadeAppendKeyframe(&keyframes, &previousAtMs, finalAtMs, endX,
                                  endY, endDepth, "release", error)) {
        if (error->isEmpty()) {
            *error = "compiled drag action exceeds the sequence duration";
        }
        return false;
    }

    QJsonArray tracks;
    tracks.append(handFacadeTrack(hand, keyframes));
    *compiled = handFacadeSequenceRequest(original, tracks);
    plan->insert("profile", "linear_slow_drag");
    plan->insert("moveStartAtMs", moveStartAtMs);
    plan->insert("moveEndAtMs", moveEndAtMs);
    plan->insert("plannedDurationMs", finalAtMs);
    plan->insert("keyframeCount", keyframes.size());
    return true;
}

static bool compileHandFacadeTwoHandScale(const QJsonObject& action,
                                   const QJsonObject& original,
                                   QJsonObject* compiled,
                                   QJsonObject* plan) {
    QJsonObject trajectory;
    trajectory.insert("type", "two_hand_scale");
    const std::array<const char*, 7> copiedKeys = {{
            "durationMs", "center", "startSpan", "endSpan", "angleDegrees",
            "startDepthMeters", "endDepthMeters",
    }};
    for (const char* key : copiedKeys) {
        const QString name = QString::fromLatin1(key);
        if (action.contains(name)) {
            trajectory.insert(name, action.value(name));
        }
    }
    *compiled = handFacadeTrajectoryRequest(original, trajectory);
    plan->insert("mappedTrajectoryType", "two_hand_scale");
    return true;
}

static bool compileHandFacadeTwoHandTransform(const QJsonObject& action,
                                       const QJsonObject& original,
                                       QJsonObject* compiled,
                                       QJsonObject* plan,
                                       QString* error) {
    double centerX = 0.5;
    double centerY = 0.5;
    double startSpan = 0.0;
    double endSpan = 0.0;
    if (!readTrajectoryCenter(action, &centerX, &centerY, error) ||
        !readRequiredTrajectoryNumber(action, "startSpan",
                                      kSyntheticHandMinSpan, 1.0, &startSpan,
                                      error) ||
        !readRequiredTrajectoryNumber(action, "endSpan",
                                      kSyntheticHandMinSpan, 1.0, &endSpan,
                                      error)) {
        return false;
    }

    double startAngleDegrees = 0.0;
    double endAngleDegrees = 25.0;
    double depthMeters = kSyntheticHandDefaultDepthMeters;
    double entrySpanScale = 1.35;
    double entryOffsetY = 0.08;
    int entryMs = 600;
    int settleMs = 66;
    int graspHoldMs = 66;
    int transformMs = 1600;
    int releaseHoldMs = 66;
    int segments = 12;
    if (!readBoundedNumber(action, "startAngleDegrees", 0.0, -360.0, 360.0,
                           &startAngleDegrees, error) ||
        !readBoundedNumber(action, "endAngleDegrees", 25.0, -360.0, 360.0,
                           &endAngleDegrees, error) ||
        !readBoundedNumber(action, "depthMeters",
                           kSyntheticHandDefaultDepthMeters,
                           kSyntheticHandMinDepthMeters,
                           kSyntheticHandMaxDepthMeters, &depthMeters,
                           error) ||
        !readBoundedNumber(action, "entrySpanScale", 1.35, 1.0, 2.0,
                           &entrySpanScale, error) ||
        !readBoundedNumber(action, "entryOffsetY", 0.08, -0.3, 0.3,
                           &entryOffsetY, error) ||
        !readBoundedInteger(action, "entryMs", 600, 0, 5000, &entryMs,
                            error) ||
        !readBoundedInteger(action, "settleMs", 66, 0, 2000, &settleMs,
                            error) ||
        !readBoundedInteger(action, "graspHoldMs", 66, 0, 2000,
                            &graspHoldMs, error) ||
        !readBoundedInteger(action, "transformMs", 1600,
                            kSyntheticHandSequenceMinDurationMs, 10000,
                            &transformMs, error) ||
        !readBoundedInteger(action, "releaseHoldMs", 66, 33, 2000,
                            &releaseHoldMs, error) ||
        !readBoundedInteger(action, "segments", 12, 2, 24, &segments,
                            error)) {
        return false;
    }

    const double startAngle = startAngleDegrees * kPi / 180.0;
    const double endAngle = endAngleDegrees * kPi / 180.0;
    const double entryRadius = startSpan * entrySpanScale * 0.5;
    const double graspRadius = startSpan * 0.5;
    const double endRadius = endSpan * 0.5;
    QJsonArray tracks;
    int plannedDurationMs = 0;
    int totalKeyframes = 0;

    for (int handIndex = 0; handIndex < 2; ++handIndex) {
        const QString hand = handIndex == 0 ? "left" : "right";
        const double direction = handIndex == 0 ? -1.0 : 1.0;
        QJsonArray keyframes;
        int previousAtMs = -1;

        const double entryX =
                centerX + direction * std::cos(startAngle) * entryRadius;
        const double entryY =
                centerY + direction * std::sin(startAngle) * entryRadius +
                entryOffsetY;
        if (!handFacadeAppendKeyframe(&keyframes, &previousAtMs, 0, entryX,
                                      entryY, depthMeters, "open", error)) {
            return false;
        }

        int graspAtMs = 0;
        const double graspX =
                centerX + direction * std::cos(startAngle) * graspRadius;
        const double graspY =
                centerY + direction * std::sin(startAngle) * graspRadius;
        if (entryMs > 0) {
            graspAtMs = entryMs;
            if (!handFacadeAppendKeyframe(&keyframes, &previousAtMs,
                                          graspAtMs, graspX, graspY,
                                          depthMeters, "open", error)) {
                return false;
            }
        }

        const int pinchAtMs =
                graspAtMs + std::max(kSyntheticFrameIntervalMs, settleMs);
        if (!handFacadeAppendKeyframe(&keyframes, &previousAtMs, pinchAtMs,
                                      graspX, graspY, depthMeters, "pinch",
                                      error)) {
            return false;
        }

        int transformStartAtMs = pinchAtMs;
        if (graspHoldMs > 0) {
            transformStartAtMs += graspHoldMs;
            if (!handFacadeAppendKeyframe(&keyframes, &previousAtMs,
                                          transformStartAtMs, graspX, graspY,
                                          depthMeters, "pinch", error)) {
                return false;
            }
        }

        for (int segment = 1; segment <= segments; ++segment) {
            const double progress =
                    static_cast<double>(segment) / static_cast<double>(segments);
            const double span =
                    startSpan + (endSpan - startSpan) * progress;
            const double angle =
                    startAngle + (endAngle - startAngle) * progress;
            const double radius = span * 0.5;
            const double x =
                    centerX + direction * std::cos(angle) * radius;
            const double y =
                    centerY + direction * std::sin(angle) * radius;
            const int atMs = transformStartAtMs +
                    static_cast<int>(std::lround(transformMs * progress));
            if (!handFacadeAppendKeyframe(&keyframes, &previousAtMs, atMs, x,
                                          y, depthMeters, "pinch", error)) {
                return false;
            }
        }

        const int transformEndAtMs = transformStartAtMs + transformMs;
        const int releaseAtMs = transformEndAtMs + releaseHoldMs;
        const int finalAtMs = releaseAtMs + releaseHoldMs;
        const double endX = centerX + direction * std::cos(endAngle) * endRadius;
        const double endY = centerY + direction * std::sin(endAngle) * endRadius;
        if (finalAtMs > kSyntheticHandSequenceMaxDurationMs ||
            !handFacadeAppendKeyframe(&keyframes, &previousAtMs, releaseAtMs,
                                      endX, endY, depthMeters, "release",
                                      error) ||
            !handFacadeAppendKeyframe(&keyframes, &previousAtMs, finalAtMs,
                                      endX, endY, depthMeters, "release",
                                      error)) {
            if (error->isEmpty()) {
                *error = "compiled bimanual transform exceeds the duration";
            }
            return false;
        }

        plannedDurationMs = std::max(plannedDurationMs, finalAtMs);
        totalKeyframes += keyframes.size();
        tracks.append(handFacadeTrack(hand, keyframes));
    }

    *compiled = handFacadeSequenceRequest(original, tracks);
    plan->insert("profile", "bimanual_smooth");
    plan->insert("segments", segments);
    plan->insert("startSpan", startSpan);
    plan->insert("endSpan", endSpan);
    plan->insert("startAngleDegrees", startAngleDegrees);
    plan->insert("endAngleDegrees", endAngleDegrees);
    plan->insert("plannedDurationMs", plannedDurationMs);
    plan->insert("keyframeCount", totalKeyframes);
    return true;
}

bool compileHandActionRequest(const QJsonObject& request,
                              QJsonObject* compiled,
                              QString* canonicalOp,
                              QJsonObject* plan,
                              QString* error) {
    const QJsonValue actionValue = request.value("action");
    if (!actionValue.isObject()) {
        *error = "run_hand_action requires an action object";
        return false;
    }
    const QJsonObject action = actionValue.toObject();
    const QString type = action.value("type").toString();
    plan->insert("actionType", type);
    plan->insert("compilerVersion", "hand-action-facade/v1-p0");

    if (type == "point") {
        *canonicalOp = "inject_hand_sequence";
        return compileHandFacadePoint(action, request, compiled, plan, error);
    }
    if (type == "pinch_click" || type == "long_pinch") {
        *canonicalOp = "inject_hand_sequence";
        return compileHandFacadePress(action, type, request, compiled, plan,
                                      error);
    }
    if (type == "pinch_drag") {
        *canonicalOp = "inject_hand_sequence";
        return compileHandFacadeDrag(action, request, compiled, plan, error);
    }
    if (type == "two_hand_scale") {
        *canonicalOp = "inject_hand_trajectory";
        return compileHandFacadeTwoHandScale(action, request, compiled, plan);
    }
    if (type == "two_hand_transform") {
        *canonicalOp = "inject_hand_sequence";
        return compileHandFacadeTwoHandTransform(action, request, compiled,
                                                 plan, error);
    }
    *error = "unsupported action.type; get_hand_catalog lists supported actions";
    return false;
}

}  // namespace synthetic_hand

#endif  // ENABLE_HANDTRACKING
