#ifndef SYNTHETIC_HAND_ACTIONS_H
#define SYNTHETIC_HAND_ACTIONS_H

#include "android/skin/qt/hand-input/synthetic-hand-input.h"

#if ENABLE_HANDTRACKING

namespace synthetic_hand {

// Compile motion presets and semantic actions into the existing hand tracks.
bool buildHandTrajectory(const QJsonObject& trajectory,
                         QString* trajectoryType,
                         QVector<SyntheticHandInput::Track>* tracks,
                         QString* error);

bool compileHandActionRequest(const QJsonObject& request,
                              QJsonObject* compiled,
                              QString* canonicalOp,
                              QJsonObject* plan,
                              QString* error);

}  // namespace synthetic_hand

#endif  // ENABLE_HANDTRACKING

#endif  // SYNTHETIC_HAND_ACTIONS_H
