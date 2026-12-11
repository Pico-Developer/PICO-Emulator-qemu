#include "ImageConverterSimd.h"

#include <stdbool.h>
#include <stdlib.h>

#import <Accelerate/Accelerate.h>

static bool gNv12ToRgbaConversionValid = false;
static vImage_YpCbCrToARGB gNv12ToRgbaConversionInfo = {};
static bool gI420ToRgbaConversionValid = false;
static vImage_YpCbCrToARGB gI420ToRgbaConversionInfo = {};
static uint8_t* gArgbBuffer = NULL;
static size_t gArgbBufferSize = 0;

static bool EnsureArgbBufferSize(size_t size) {
    if (gArgbBufferSize >= size) {
        return true;
    }

    uint8_t* newBuffer = (uint8_t*)realloc(gArgbBuffer, size);
    if (!newBuffer) {
        return false;
    }

    gArgbBuffer = newBuffer;
    gArgbBufferSize = size;
    return true;
}

static bool InitializeNv12ToRgbaConversion(void) {
    if (gNv12ToRgbaConversionValid) {
        return true;
    }

    const vImage_YpCbCrPixelRange pixelRange = {
        16,
        128,
        235,
        240,
        255,
        0,
        255,
        0,
    };

    const vImage_Error err = vImageConvert_YpCbCrToARGB_GenerateConversion(
            kvImage_YpCbCrToARGBMatrix_ITU_R_601_4,
            &pixelRange,
            &gNv12ToRgbaConversionInfo,
            kvImage420Yp8_CbCr8,
            kvImageARGB8888,
            kvImageNoFlags);
    if (err != kvImageNoError) {
        return false;
    }

    gNv12ToRgbaConversionValid = true;
    return true;
}

static bool InitializeI420ToRgbaConversion(void) {
    if (gI420ToRgbaConversionValid) {
        return true;
    }

    const vImage_YpCbCrPixelRange pixelRange = {
        16,
        128,
        235,
        240,
        255,
        0,
        255,
        0,
    };

    const vImage_Error err = vImageConvert_YpCbCrToARGB_GenerateConversion(
            kvImage_YpCbCrToARGBMatrix_ITU_R_601_4,
            &pixelRange,
            &gI420ToRgbaConversionInfo,
            kvImage420Yp8_Cb8_Cr8,
            kvImageARGB8888,
            kvImageNoFlags);
    if (err != kvImageNoError) {
        return false;
    }

    gI420ToRgbaConversionValid = true;
    return true;
}

static bool MirrorArgbToRgba(const vImage_Buffer* srcArgbBuffer,
                             vImage_Buffer* dstRgbaBuffer) {
    const vImage_Error reflectErr =
            vImageHorizontalReflect_ARGB8888(srcArgbBuffer, dstRgbaBuffer,
                                             kvImageNoFlags);
    if (reflectErr != kvImageNoError) {
        return false;
    }

    const uint8_t rgbaPermuteMap[4] = {1, 2, 3, 0};
    const vImage_Error permuteErr = vImagePermuteChannels_ARGB8888(
            dstRgbaBuffer, dstRgbaBuffer, rgbaPermuteMap, kvImageNoFlags);
    if (permuteErr != kvImageNoError) {
        return false;
    }

    return true;
}

bool ConvertMirroredNv12ToRgbaSimd(const uint8_t* src,
                                   uint8_t* dst,
                                   int width,
                                   int height,
                                   int stride) {
    if (!src || !dst || width <= 0 || height <= 0 || stride <= 0) {
        return false;
    }
    if (!InitializeNv12ToRgbaConversion()) {
        return false;
    }

    const size_t rgbaSize = (size_t)width * (size_t)height * 4u;
    if (!EnsureArgbBufferSize(rgbaSize)) {
        return false;
    }

    vImage_Buffer yBuffer = {
        .data = (void*)src,
        .height = (vImagePixelCount)height,
        .width = (vImagePixelCount)width,
        .rowBytes = (size_t)stride,
    };
    vImage_Buffer uvBuffer = {
        .data = (void*)(src + (size_t)stride * (size_t)height),
        .height = (vImagePixelCount)((height + 1) / 2),
        .width = (vImagePixelCount)((width + 1) / 2),
        .rowBytes = (size_t)stride,
    };
    vImage_Buffer argbBuffer = {
        .data = gArgbBuffer,
        .height = (vImagePixelCount)height,
        .width = (vImagePixelCount)width,
        .rowBytes = (size_t)width * 4u,
    };
    vImage_Buffer rgbaBuffer = {
        .data = dst,
        .height = (vImagePixelCount)height,
        .width = (vImagePixelCount)width,
        .rowBytes = (size_t)width * 4u,
    };

    const uint8_t argbPermuteMap[4] = {0, 1, 2, 3};
    const vImage_Error convertErr = vImageConvert_420Yp8_CbCr8ToARGB8888(
            &yBuffer,
            &uvBuffer,
            &argbBuffer,
            &gNv12ToRgbaConversionInfo,
            argbPermuteMap,
            255,
            kvImageNoFlags);
    if (convertErr != kvImageNoError) {
        return false;
    }

    if (!MirrorArgbToRgba(&argbBuffer, &rgbaBuffer)) {
        return false;
    }

    return true;
}

bool ConvertMirroredI420ToRgbaSimd(const uint8_t* src,
                                   uint8_t* dst,
                                   int width,
                                   int height,
                                   int stride) {
    if (!src || !dst || width <= 0 || height <= 0 || stride <= 0) {
        return false;
    }
    if (!InitializeI420ToRgbaConversion()) {
        return false;
    }

    const size_t rgbaSize = (size_t)width * (size_t)height * 4u;
    if (!EnsureArgbBufferSize(rgbaSize)) {
        return false;
    }

    const int uvStride = stride / 2;
    vImage_Buffer yBuffer = {
        .data = (void*)src,
        .height = (vImagePixelCount)height,
        .width = (vImagePixelCount)width,
        .rowBytes = (size_t)stride,
    };
    vImage_Buffer uBuffer = {
        .data = (void*)(src + (size_t)stride * (size_t)height),
        .height = (vImagePixelCount)((height + 1) / 2),
        .width = (vImagePixelCount)((width + 1) / 2),
        .rowBytes = (size_t)uvStride,
    };
    vImage_Buffer vBuffer = {
        .data =
                (void*)(src + (size_t)stride * (size_t)height +
                        (size_t)uvStride * (size_t)((height + 1) / 2)),
        .height = (vImagePixelCount)((height + 1) / 2),
        .width = (vImagePixelCount)((width + 1) / 2),
        .rowBytes = (size_t)uvStride,
    };
    vImage_Buffer argbBuffer = {
        .data = gArgbBuffer,
        .height = (vImagePixelCount)height,
        .width = (vImagePixelCount)width,
        .rowBytes = (size_t)width * 4u,
    };
    vImage_Buffer rgbaBuffer = {
        .data = dst,
        .height = (vImagePixelCount)height,
        .width = (vImagePixelCount)width,
        .rowBytes = (size_t)width * 4u,
    };

    const uint8_t argbPermuteMap[4] = {0, 1, 2, 3};
    const vImage_Error convertErr = vImageConvert_420Yp8_Cb8_Cr8ToARGB8888(
            &yBuffer,
            &uBuffer,
            &vBuffer,
            &argbBuffer,
            &gI420ToRgbaConversionInfo,
            argbPermuteMap,
            255,
            kvImageNoFlags);
    if (convertErr != kvImageNoError) {
        return false;
    }

    return MirrorArgbToRgba(&argbBuffer, &rgbaBuffer);
}

bool ConvertMirroredBgr32ToRgbaSimd(const uint8_t* src,
                                    uint8_t* dst,
                                    int width,
                                    int height,
                                    int stride) {
    if (!src || !dst || width <= 0 || height <= 0 || stride <= 0) {
        return false;
    }

    const size_t rgbaSize = (size_t)width * (size_t)height * 4u;
    if (!EnsureArgbBufferSize(rgbaSize)) {
        return false;
    }

    vImage_Buffer bgrxBuffer = {
        .data = (void*)src,
        .height = (vImagePixelCount)height,
        .width = (vImagePixelCount)width,
        .rowBytes = (size_t)stride,
    };
    vImage_Buffer mirroredBuffer = {
        .data = gArgbBuffer,
        .height = (vImagePixelCount)height,
        .width = (vImagePixelCount)width,
        .rowBytes = (size_t)width * 4u,
    };
    vImage_Buffer rgbaBuffer = {
        .data = dst,
        .height = (vImagePixelCount)height,
        .width = (vImagePixelCount)width,
        .rowBytes = (size_t)width * 4u,
    };

    const vImage_Error reflectErr =
            vImageHorizontalReflect_ARGB8888(&bgrxBuffer, &mirroredBuffer,
                                             kvImageNoFlags);
    if (reflectErr != kvImageNoError) {
        return false;
    }

    const uint8_t permuteMap[4] = {2, 1, 0, 3};
    const Pixel_8888 backgroundColor = {0, 0, 0, 255};
    const vImage_Error permuteErr =
            vImagePermuteChannelsWithMaskedInsert_ARGB8888(
                    &mirroredBuffer, &rgbaBuffer, permuteMap, 0x1,
                    backgroundColor, kvImageNoFlags);
    return permuteErr == kvImageNoError;
}

bool ConvertMirroredBgr24ToRgbaSimd(const uint8_t* src,
                                    uint8_t* dst,
                                    int width,
                                    int height,
                                    int stride) {
    if (!src || !dst || width <= 0 || height <= 0 || stride <= 0) {
        return false;
    }

    const size_t rgbaSize = (size_t)width * (size_t)height * 4u;
    if (!EnsureArgbBufferSize(rgbaSize)) {
        return false;
    }

    vImage_Buffer bgrBuffer = {
        .data = (void*)src,
        .height = (vImagePixelCount)height,
        .width = (vImagePixelCount)width,
        .rowBytes = (size_t)stride,
    };
    vImage_Buffer rgbaTempBuffer = {
        .data = gArgbBuffer,
        .height = (vImagePixelCount)height,
        .width = (vImagePixelCount)width,
        .rowBytes = (size_t)width * 4u,
    };
    vImage_Buffer rgbaBuffer = {
        .data = dst,
        .height = (vImagePixelCount)height,
        .width = (vImagePixelCount)width,
        .rowBytes = (size_t)width * 4u,
    };

    const vImage_Error convertErr = vImageConvert_BGR888toRGBA8888(
            &bgrBuffer, NULL, 255, &rgbaTempBuffer, false, kvImageNoFlags);
    if (convertErr != kvImageNoError) {
        return false;
    }

    const vImage_Error reflectErr =
            vImageHorizontalReflect_ARGB8888(&rgbaTempBuffer, &rgbaBuffer,
                                             kvImageNoFlags);
    return reflectErr == kvImageNoError;
}

void ResetNv12ToRgbaSimdState(void) {
    free(gArgbBuffer);
    gArgbBuffer = NULL;
    gArgbBufferSize = 0;
    gNv12ToRgbaConversionValid = false;
    gI420ToRgbaConversionValid = false;
}
