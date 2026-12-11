#pragma once

#include "android/skin/qt/handtracking/HandDataProcessor.h"

#include <QVector>
#include <QVector3D>

namespace handtracking {

bool IsHandTooHorizontal(const QVector<QVector3D>& normalizedLandmarks,
                         int frameWidth,
                         int frameHeight,
                         double aspectRatioThreshold);

bool IsThumbIndexOverlapped(const QVector<QVector3D>& normalizedLandmarks,
                            int frameWidth,
                            int frameHeight,
                            double aspectRatioThreshold);

}  // namespace handtracking
