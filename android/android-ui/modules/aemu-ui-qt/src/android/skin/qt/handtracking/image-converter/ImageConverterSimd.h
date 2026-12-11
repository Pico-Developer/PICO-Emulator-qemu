#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

bool ConvertMirroredNv12ToRgbaSimd(const uint8_t* src,
                                   uint8_t* dst,
                                   int width,
                                   int height,
                                   int stride);

bool ConvertMirroredI420ToRgbaSimd(const uint8_t* src,
                                   uint8_t* dst,
                                   int width,
                                   int height,
                                   int stride);

bool ConvertMirroredBgr32ToRgbaSimd(const uint8_t* src,
                                    uint8_t* dst,
                                    int width,
                                    int height,
                                    int stride);

bool ConvertMirroredBgr24ToRgbaSimd(const uint8_t* src,
                                    uint8_t* dst,
                                    int width,
                                    int height,
                                    int stride);

void ResetNv12ToRgbaSimdState(void);

#ifdef __cplusplus
}
#endif
