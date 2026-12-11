#ifndef SYNTHETIC_HAND_POSE_H
#define SYNTHETIC_HAND_POSE_H

#include "android/skin/qt/hand-input/synthetic-hand-input.h"

#if ENABLE_HANDTRACKING

class PicoHMDSimulator;

namespace synthetic_hand {

// Shared authored-time evaluator and projection; no input ownership or cache mutation.
struct HandPoseSample {
    SyntheticHandInput::TrackedHandState hand;
    SyntheticHandInput::JointPoses joints;
    SyntheticHandInput::RootTransform rootTransform;
    QVector3D pivot;
};

struct HandCoordinateContext {
    QSize viewport;
    QQuaternion orientation;
    QVector3D camera;
    float horizontalFov = 0.0f;
    float verticalFov = 0.0f;
};

bool readJointComponents(const QJsonValue& value,
                         int count,
                         double limit,
                         double* components,
                         QString* error);

bool readHandJoints(
        const QJsonValue& value,
        std::shared_ptr<const SyntheticHandInput::JointPoses>* result,
        QString* error);

bool readRootTransform(const QJsonObject& object,
                       SyntheticHandInput::RootTransform* root,
                       QString* error);

HandCoordinateContext captureHandContext(PicoHMDSimulator* hmd, const QSize& viewport);

QVector3D handAnchorWorld(const HandCoordinateContext& context,
                          const QPointF& normalized, float depth);

QVector3D handLocalToWorld(const HandCoordinateContext& context,
                           const QVector3D& anchor, const QVector3D& point);

bool evaluateHandTrack(const SyntheticHandInput::Track& track, int atMs,
                       HandPoseSample* sample, QString* error,
                       bool enforceLocalBounds = true);

bool validateHandTrackGeometry(const SyntheticHandInput::Track& track,
                               QString* error);

QJsonObject handContextJson(const HandCoordinateContext& context);

bool readHandContext(const QJsonObject& request, PicoHMDSimulator* hmd,
                     const QSize& viewport, HandCoordinateContext* context,
                     QString* error);

bool readHandExtraPoints(const QJsonObject& object, QVector<QVector3D>* points,
                         QString* error);

QJsonObject projectHandSample(const HandPoseSample& sample,
                              const HandCoordinateContext& context,
                              const QString& poseSpace,
                              const QVector<QVector3D>& extraPoints);

QJsonObject handSkeletonReferenceJson(const SyntheticHandInput::Track& track);

bool checkHandPlan(const QVector<SyntheticHandInput::Track>& tracks,
                   const QJsonObject& request, double playbackRate,
                   const HandCoordinateContext& context,
                   QJsonObject* report, QString* error);

}  // namespace synthetic_hand

#endif  // ENABLE_HANDTRACKING

#endif  // SYNTHETIC_HAND_POSE_H
