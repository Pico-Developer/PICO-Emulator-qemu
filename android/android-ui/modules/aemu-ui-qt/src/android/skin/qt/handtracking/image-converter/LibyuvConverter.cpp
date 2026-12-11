#include "ImageConverterSimd.h"

#include <libyuv.h>

#include <stdlib.h>

static uint8_t* gRgbaScratchBuffer = nullptr;
static size_t gRgbaScratchBufferSize = 0;

static bool EnsureRgbaScratchBufferSize(size_t size) {
    if (gRgbaScratchBufferSize >= size) {
        return true;
    }

    uint8_t* newBuffer =
            static_cast<uint8_t*>(realloc(gRgbaScratchBuffer, size));
    if (!newBuffer) {
        return false;
    }

    gRgbaScratchBuffer = newBuffer;
    gRgbaScratchBufferSize = size;
    return true;
}

static void ForceOpaqueAlpha(uint8_t* dst, int width, int height) {
    if (!dst || width <= 0 || height <= 0) {
        return;
    }

    const size_t pixelCount =
            static_cast<size_t>(width) * static_cast<size_t>(height);
    for (size_t index = 0; index < pixelCount; ++index) {
        dst[index * 4 + 3] = 255;
    }
}

bool ConvertMirroredNv12ToRgbaSimd(const uint8_t* src,
                                   uint8_t* dst,
                                   int width,
                                   int height,
                                   int stride) {
    if (!src || !dst || width <= 0 || height <= 0 || stride <= 0) {
        return false;
    }

    const size_t rgbaSize =
            static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
    if (!EnsureRgbaScratchBufferSize(rgbaSize)) {
        return false;
    }

    const uint8_t* yPlane = src;
    const uint8_t* uvPlane =
            src + static_cast<size_t>(stride) * static_cast<size_t>(height);
    if (libyuv::NV12ToABGR(yPlane, stride, uvPlane, stride, gRgbaScratchBuffer,
                           width * 4, width, height) != 0) {
        return false;
    }

    return libyuv::ARGBMirror(gRgbaScratchBuffer, width * 4, dst, width * 4,
                              width, height) == 0;
}

bool ConvertMirroredI420ToRgbaSimd(const uint8_t* src,
                                   uint8_t* dst,
                                   int width,
                                   int height,
                                   int stride) {
    if (!src || !dst || width <= 0 || height <= 0 || stride <= 0) {
        return false;
    }

    const size_t rgbaSize =
            static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
    if (!EnsureRgbaScratchBufferSize(rgbaSize)) {
        return false;
    }

    const uint8_t* yPlane = src;
    const uint8_t* uPlane =
            src + static_cast<size_t>(stride) * static_cast<size_t>(height);
    const int uvStride = stride / 2;
    const uint8_t* vPlane =
            uPlane + static_cast<size_t>(uvStride) *
                             static_cast<size_t>((height + 1) / 2);

    if (libyuv::I420ToABGR(yPlane, stride, uPlane, uvStride, vPlane, uvStride,
                           gRgbaScratchBuffer, width * 4, width, height) != 0) {
        return false;
    }

    return libyuv::ARGBMirror(gRgbaScratchBuffer, width * 4, dst, width * 4,
                              width, height) == 0;
}

bool ConvertMirroredBgr32ToRgbaSimd(const uint8_t* src,
                                    uint8_t* dst,
                                    int width,
                                    int height,
                                    int stride) {
    if (!src || !dst || width <= 0 || height <= 0 || stride <= 0) {
        return false;
    }

    const size_t rgbaSize =
            static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
    if (!EnsureRgbaScratchBufferSize(rgbaSize)) {
        return false;
    }

    if (libyuv::ARGBMirror(src, stride, gRgbaScratchBuffer, width * 4, width,
                           height) != 0) {
        return false;
    }
    if (libyuv::ARGBToABGR(gRgbaScratchBuffer, width * 4, dst, width * 4, width,
                           height) != 0) {
        return false;
    }

    ForceOpaqueAlpha(dst, width, height);
    return true;
}

bool ConvertMirroredBgr24ToRgbaSimd(const uint8_t* src,
                                    uint8_t* dst,
                                    int width,
                                    int height,
                                    int stride) {
    if (!src || !dst || width <= 0 || height <= 0 || stride <= 0) {
        return false;
    }

    const size_t rgbaSize =
            static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
    if (!EnsureRgbaScratchBufferSize(rgbaSize)) {
        return false;
    }

    if (libyuv::RGB24ToARGB(src, stride, dst, width * 4, width, height) != 0) {
        return false;
    }
    if (libyuv::ARGBMirror(dst, width * 4, gRgbaScratchBuffer, width * 4, width,
                           height) != 0) {
        return false;
    }
    if (libyuv::ARGBToABGR(gRgbaScratchBuffer, width * 4, dst, width * 4, width,
                           height) != 0) {
        return false;
    }

    ForceOpaqueAlpha(dst, width, height);
    return true;
}

void ResetNv12ToRgbaSimdState(void) {
    free(gRgbaScratchBuffer);
    gRgbaScratchBuffer = nullptr;
    gRgbaScratchBufferSize = 0;
}
