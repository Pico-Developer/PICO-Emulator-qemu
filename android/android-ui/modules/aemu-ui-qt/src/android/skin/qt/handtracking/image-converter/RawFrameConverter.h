#pragma once

#include "android/camera/camera-capture.h"

#include <stdint.h>
#include <vector>

bool ConvertMirroredRawFrameToRgba(const CameraRawFrame& rawFrame,
                                   std::vector<uint8_t>* rgbaBuffer);

void ConvertMirroredArgbToRgba(const uint8_t* src,
                               uint8_t* dst,
                               int width,
                               int height);

void ResetRawFrameConverterState(void);
