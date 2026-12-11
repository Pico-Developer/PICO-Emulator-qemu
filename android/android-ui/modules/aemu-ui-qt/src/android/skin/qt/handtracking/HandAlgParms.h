#pragma once

#ifndef ENABLE_GUEST_HANDTRACKING
#define ENABLE_GUEST_HANDTRACKING 1
#endif

// Macro toggle: position smoothing and velocity time interval clamping
// Position smoothing has been completed at the normalized coordinate level by blendNormLandmarks EMA; disabled here to avoid duplicate filtering.
#ifndef HT_SMOOTH_ALPHA
#define HT_SMOOTH_ALPHA 0.6f
#endif
#ifndef HT_ENABLE_DT_CLAMP
#define HT_ENABLE_DT_CLAMP 1
#endif
#ifndef HT_DT_MIN
#define HT_DT_MIN 1e-3f
#endif
#ifndef HT_DT_MAX
#define HT_DT_MAX 0.2f
#endif
#ifndef HT_PINCH_POSE_USE_POINTER
#define HT_PINCH_POSE_USE_POINTER 1
#endif

#ifndef HT_USE_HMD_BASIS
#define HT_USE_HMD_BASIS 1
#endif

// Macro toggle: handedness stabilizer (avoids short-term misjudgment of left/right hand switching)
#ifndef HT_STABILIZER_FRAMES
#define HT_STABILIZER_FRAMES 3
#endif


#define DEFAULT_DEPTH_METERS 0.5f
#define MIN_REAL_DISTANCE_METERS_TO_CAMERA 0.1f
#define MAX_DEPTH_METERS 0.6f
#define MIN_DEPTH_METERS 0.01f
#define DEPTH_RATIO 2.2f

#include <cmath>
const float HT_MEDIAPIPE_CALIBRATION_CONSTANT = 0.123f;