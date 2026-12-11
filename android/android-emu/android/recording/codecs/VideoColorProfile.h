#pragma once

extern "C" {
#include "libavcodec/avcodec.h"
#include "libswscale/swscale.h"
}

namespace android {
namespace recording {

// Recording and screenshot do not share the same file format pipeline.
// Keep the recorded-video color policy in one place so all video codecs export
// the same BT.709 stream semantics.
struct VideoColorProfile {
    AVColorPrimaries primaries;
    AVColorTransferCharacteristic transfer;
    AVColorSpace colorspace;
    AVColorRange range;
    int swsColorspace;
};

static constexpr int kSwsFixedPointOne = 1 << 16;
static constexpr int kSrcRgbFullRange = 1;

inline VideoColorProfile GetPlatformRecordingVideoColorProfile() {
    return {
            AVCOL_PRI_BT709,
            AVCOL_TRC_BT709,
            AVCOL_SPC_BT709,
            AVCOL_RANGE_MPEG,
            SWS_CS_ITU709,
    };
}

inline void ApplyVideoColorProfileToCodecContext(
        const VideoColorProfile& profile,
        AVCodecContext* codec_context) {
    if (!codec_context) {
        return;
    }

    codec_context->color_primaries = profile.primaries;
    codec_context->color_trc = profile.transfer;
    codec_context->colorspace = profile.colorspace;
    codec_context->color_range = profile.range;
}

inline bool ApplyVideoColorProfileToSwsContext(
        const VideoColorProfile& profile,
        SwsContext* sws_context) {
    if (!sws_context) {
        return false;
    }

    const int* coefficients = sws_getCoefficients(profile.swsColorspace);
    if (!coefficients) {
        coefficients = sws_getCoefficients(SWS_CS_DEFAULT);
    }
    if (!coefficients) {
        return false;
    }

    // Recording frames enter swscale as full-range RGB(A) readback data.
    // Keep the input side full-range and convert into the BT.709 YUV
    // matrix/range used by the encoded video stream.
    // Any macOS-specific Display-P3-to-BT.709 RGB normalization happens
    // earlier in FfmpegRecorder.cpp before swscale sees the frame.
    const int dst_full_range = profile.range == AVCOL_RANGE_JPEG ? 1 : 0;
    return sws_setColorspaceDetails(
                   sws_context,
                   coefficients,
                   kSrcRgbFullRange,
                   coefficients,
                   dst_full_range,
                   0,
                   kSwsFixedPointOne,
                   kSwsFixedPointOne) >= 0;
}

}  // namespace recording
}  // namespace android
