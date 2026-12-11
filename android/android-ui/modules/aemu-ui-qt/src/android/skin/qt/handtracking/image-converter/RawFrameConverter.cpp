#include "android/skin/qt/handtracking/image-converter/RawFrameConverter.h"

#include "android/skin/qt/handtracking/image-converter/ImageConverterSimd.h"

#include <cstddef>

static uint8_t clampToByte(int value) {
    if (value < 0) {
        return 0;
    }
    if (value > 255) {
        return 255;
    }
    return static_cast<uint8_t>(value);
}

static void convertMirroredNv12ToRgba(const uint8_t* src,
                                      uint8_t* dst,
                                      int width,
                                      int height,
                                      int stride) {
    if (!src || !dst || width <= 0 || height <= 0 || stride <= 0) {
        return;
    }

    const uint8_t* yPlane = src;
    const uint8_t* uvPlane =
            src + static_cast<size_t>(stride) * static_cast<size_t>(height);

    for (int y = 0; y < height; ++y) {
        uint8_t* dstRow = dst + (static_cast<size_t>(y) * width * 4);
        const uint8_t* yRow =
                yPlane + (static_cast<size_t>(y) * static_cast<size_t>(stride));
        const uint8_t* uvRow =
                uvPlane +
                (static_cast<size_t>(y / 2) * static_cast<size_t>(stride));

        for (int x = 0; x < width; ++x) {
            const int srcX = width - 1 - x;
            const int uvX = srcX & ~1;

            const int yValue = static_cast<int>(yRow[srcX]);
            const int uValue = static_cast<int>(uvRow[uvX]) - 128;
            const int vValue = static_cast<int>(uvRow[uvX + 1]) - 128;

            const int c = yValue - 16;
            const int d = uValue;
            const int e = vValue;

            const int r = (298 * c + 409 * e + 128) >> 8;
            const int g = (298 * c - 100 * d - 208 * e + 128) >> 8;
            const int b = (298 * c + 516 * d + 128) >> 8;

            uint8_t* dstPixel = dstRow + (static_cast<size_t>(x) * 4);
            dstPixel[0] = clampToByte(r);
            dstPixel[1] = clampToByte(g);
            dstPixel[2] = clampToByte(b);
            dstPixel[3] = 255;
        }
    }
}

void ConvertMirroredArgbToRgba(const uint8_t* src,
                               uint8_t* dst,
                               int width,
                               int height) {
    for (int y = 0; y < height; ++y) {
        const uint8_t* srcRow = src + (y * width * 4);
        uint8_t* dstRow = dst + (y * width * 4);
        for (int x = 0; x < width; ++x) {
            const uint8_t* srcPixel = srcRow + ((width - 1 - x) * 4);
            uint8_t* dstPixel = dstRow + (x * 4);
            const uint8_t a = srcPixel[0];
            const uint8_t r = srcPixel[1];
            const uint8_t g = srcPixel[2];
            const uint8_t b = srcPixel[3];
            dstPixel[0] = r;
            dstPixel[1] = g;
            dstPixel[2] = b;
            dstPixel[3] = a;
        }
    }
}

static void convertMirroredBgrToRgba(const uint8_t* src,
                                     uint8_t* dst,
                                     int width,
                                     int height,
                                     int stride,
                                     int bytesPerPixel) {
    if (!src || !dst || width <= 0 || height <= 0 || stride <= 0 ||
        bytesPerPixel < 3) {
        return;
    }

    for (int y = 0; y < height; ++y) {
        const uint8_t* srcRow =
                src + (static_cast<size_t>(y) * static_cast<size_t>(stride));
        uint8_t* dstRow = dst + (static_cast<size_t>(y) * width * 4);
        for (int x = 0; x < width; ++x) {
            const uint8_t* srcPixel =
                    srcRow + (static_cast<size_t>(width - 1 - x) *
                              static_cast<size_t>(bytesPerPixel));
            uint8_t* dstPixel = dstRow + (static_cast<size_t>(x) * 4);
            dstPixel[0] = srcPixel[2];
            dstPixel[1] = srcPixel[1];
            dstPixel[2] = srcPixel[0];
            dstPixel[3] = 255;
        }
    }
}

static void convertMirroredBgr32ToRgba(const uint8_t* src,
                                       uint8_t* dst,
                                       int width,
                                       int height,
                                       int stride) {
    convertMirroredBgrToRgba(src, dst, width, height, stride, 4);
}

static void convertMirroredBgr24ToRgba(const uint8_t* src,
                                       uint8_t* dst,
                                       int width,
                                       int height,
                                       int stride) {
    convertMirroredBgrToRgba(src, dst, width, height, stride, 3);
}

static void convertMirroredI420ToRgba(const uint8_t* src,
                                      uint8_t* dst,
                                      int width,
                                      int height,
                                      int stride) {
    if (!src || !dst || width <= 0 || height <= 0 || stride <= 0) {
        return;
    }

    const uint8_t* yPlane = src;
    const uint8_t* uPlane =
            src + static_cast<size_t>(stride) * static_cast<size_t>(height);
    const int uvStride = stride / 2;
    const uint8_t* vPlane =
            uPlane + static_cast<size_t>(uvStride) *
                             static_cast<size_t>((height + 1) / 2);

    for (int y = 0; y < height; ++y) {
        uint8_t* dstRow = dst + (static_cast<size_t>(y) * width * 4);
        const uint8_t* yRow =
                yPlane + (static_cast<size_t>(y) * static_cast<size_t>(stride));
        const uint8_t* uRow =
                uPlane +
                (static_cast<size_t>(y / 2) * static_cast<size_t>(uvStride));
        const uint8_t* vRow =
                vPlane +
                (static_cast<size_t>(y / 2) * static_cast<size_t>(uvStride));

        for (int x = 0; x < width; ++x) {
            const int srcX = width - 1 - x;
            const int uvX = srcX / 2;

            const int yValue = static_cast<int>(yRow[srcX]);
            const int uValue = static_cast<int>(uRow[uvX]) - 128;
            const int vValue = static_cast<int>(vRow[uvX]) - 128;

            const int c = yValue - 16;
            const int d = uValue;
            const int e = vValue;

            const int r = (298 * c + 409 * e + 128) >> 8;
            const int g = (298 * c - 100 * d - 208 * e + 128) >> 8;
            const int b = (298 * c + 516 * d + 128) >> 8;

            uint8_t* dstPixel = dstRow + (static_cast<size_t>(x) * 4);
            dstPixel[0] = clampToByte(r);
            dstPixel[1] = clampToByte(g);
            dstPixel[2] = clampToByte(b);
            dstPixel[3] = 255;
        }
    }
}

bool ConvertMirroredRawFrameToRgba(const CameraRawFrame& rawFrame,
                                   std::vector<uint8_t>* rgbaBuffer) {
    if (!rgbaBuffer || !rawFrame.framebuffer || rawFrame.width <= 0 ||
        rawFrame.height <= 0 || rawFrame.stride <= 0) {
        return false;
    }

    rgbaBuffer->resize(static_cast<size_t>(rawFrame.width) *
                       static_cast<size_t>(rawFrame.height) * 4);

    bool convertedRawFrame = false;
    switch (rawFrame.pixel_format) {
        case V4L2_PIX_FMT_NV12:
#if defined(_WIN32) || defined(__APPLE__)
            convertedRawFrame = ConvertMirroredNv12ToRgbaSimd(
                    rawFrame.framebuffer, rgbaBuffer->data(), rawFrame.width,
                    rawFrame.height, rawFrame.stride);
#endif
            if (!convertedRawFrame) {
                convertMirroredNv12ToRgba(rawFrame.framebuffer,
                                          rgbaBuffer->data(), rawFrame.width,
                                          rawFrame.height, rawFrame.stride);
            }
            return true;

        case V4L2_PIX_FMT_BGR32:
#if defined(_WIN32) || defined(__APPLE__)
            convertedRawFrame = ConvertMirroredBgr32ToRgbaSimd(
                    rawFrame.framebuffer, rgbaBuffer->data(), rawFrame.width,
                    rawFrame.height, rawFrame.stride);
#endif
            if (!convertedRawFrame) {
                convertMirroredBgr32ToRgba(rawFrame.framebuffer,
                                           rgbaBuffer->data(), rawFrame.width,
                                           rawFrame.height, rawFrame.stride);
            }
            return true;

        case V4L2_PIX_FMT_BGR24:
#if defined(_WIN32) || defined(__APPLE__)
            convertedRawFrame = ConvertMirroredBgr24ToRgbaSimd(
                    rawFrame.framebuffer, rgbaBuffer->data(), rawFrame.width,
                    rawFrame.height, rawFrame.stride);
#endif
            if (!convertedRawFrame) {
                convertMirroredBgr24ToRgba(rawFrame.framebuffer,
                                           rgbaBuffer->data(), rawFrame.width,
                                           rawFrame.height, rawFrame.stride);
            }
            return true;

        case V4L2_PIX_FMT_YUV420:
            if (rawFrame.size <
                static_cast<size_t>(rawFrame.stride) *
                        static_cast<size_t>(rawFrame.height) * 3u / 2u) {
                return false;
            }
#if defined(_WIN32) || defined(__APPLE__)
            convertedRawFrame = ConvertMirroredI420ToRgbaSimd(
                    rawFrame.framebuffer, rgbaBuffer->data(), rawFrame.width,
                    rawFrame.height, rawFrame.stride);
#endif
            if (!convertedRawFrame) {
                convertMirroredI420ToRgba(rawFrame.framebuffer,
                                          rgbaBuffer->data(), rawFrame.width,
                                          rawFrame.height, rawFrame.stride);
            }
            return true;

        default:
            return false;
    }
}

void ResetRawFrameConverterState(void) {
#if defined(_WIN32) || defined(__APPLE__)
    ResetNv12ToRgbaSimdState();
#endif
}
