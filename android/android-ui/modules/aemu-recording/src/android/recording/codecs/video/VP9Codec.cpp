// Copyright 2018 The Android Open Source Project
//
// This software is licensed under the terms of the GNU General Public
// License version 2, as published by the Free Software Foundation, and
// may be copied, distributed, and modified under those terms.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.

#include "android/recording/codecs/video/VP9Codec.h"

#include <algorithm>                     // for min
#include <utility>                       // for move

#include "aemu/base/Log.h"            // for LOG, LogMessage, LogStream
#include "android/base/system/System.h"  // for System
#include "android/recording/codecs/VideoColorProfile.h"

extern "C" {
#include <libavutil/dict.h>              // for av_dict_set, av_dict_free
#include <libavutil/rational.h>          // for AVRational
#include <libswscale/swscale.h>          // for sws_getContext, SWS_BICUBIC
struct SwsContext;
}

#include "android/recording/ffmpegdefs.h"

static const AVPixelFormat kStreamPixFmt = AV_PIX_FMT_YUV420P;
static const int kScaleFlags = SWS_BICUBIC;
static const int kMaxEncodingThreads = 8;

namespace android {
namespace recording {

VP9Codec::VP9Codec(CodecParams&& p,
                   uint32_t fbWidth,
                   uint32_t fbHeight,
                   AVPixelFormat fbFormat)
    : Codec(AV_CODEC_ID_VP9, std::move(p)),
      mFbWidth(fbWidth),
      mFbHeight(fbHeight),
      mFbFormat(fbFormat) {
    mScale = std::min(mScale, getCodecParams()->width / (double)fbWidth);
    mScale = std::min(mScale, getCodecParams()->height / (double)fbHeight);
}

VP9Codec::~VP9Codec() {}

// Configures the encoder. Returns true if successful, false otherwise.
bool VP9Codec::configAndOpenEncoder(const AVFormatContext* oc,
                                    AVCodecContext* c,
                                    AVStream* stream) const {
    if (oc == NULL || c == NULL || stream == NULL) {
        return false;
    }
    const VideoColorProfile color_profile =
            GetPlatformRecordingVideoColorProfile();
    stream->id = oc->nb_streams - 1;

    c->codec_id = mCodecId;
    c->bit_rate = mParams.bitrate;
    c->width = mParams.width;
    c->height = mParams.height;
    c->thread_count =
            std::min(kMaxEncodingThreads,
                     android::base::System::get()->getCpuCoreCount() * 2);

    // WEBM may replace the stream time base with milliseconds, but initialize
    // it explicitly here so the encoder starts from a known value.
    stream->time_base = (AVRational){1, 1000};
    // This time base should match the timestamps from getHighResTimeUs(),
    // which uses microseconds.
    c->time_base = (AVRational){1, 1000000};
    stream->avg_frame_rate = (AVRational){static_cast<int>(mParams.fps), 1};
    c->framerate = stream->avg_frame_rate;

    // Key frame spacing
    c->gop_size = mParams.intra_spacing;
    c->pix_fmt = kStreamPixFmt;
    ApplyVideoColorProfileToCodecContext(color_profile, c);

    if (oc->oformat->flags & AVFMT_GLOBALHEADER) {
        c->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    }

    if (mCodec->capabilities & CODEC_CAP_EXPERIMENTAL) {
        c->strict_std_compliance = FF_COMPLIANCE_EXPERIMENTAL;
    }

    AVDictionary* opts = NULL;
    av_dict_set(&opts, "deadline", "realtime", 0);
    av_dict_set(&opts, "cpu-used", "8", 0);

    // Open the codec
    int ret = avcodec_open2(c, mCodec, &opts);
    av_dict_free(&opts);
    if (ret < 0) {
        LOG(ERROR) << "Could not open video codec (error code " << ret << ")";
        return false;
    }

    return true;
}

void VP9Codec::updateFbWidthHeight(uint32_t fbW, uint32_t fbH) {
    mFbWidth = fbW;
    mFbHeight = fbH;
}

double VP9Codec::getScale() const {
    return mScale;
}

bool VP9Codec::initSwxContext(const AVCodecContext* c,
                              SwsContext** swsCxt) const {
    if (c == NULL || swsCxt == NULL) {
        return false;
    }
    const VideoColorProfile color_profile =
            GetPlatformRecordingVideoColorProfile();
    *swsCxt =
            sws_getContext(mFbWidth, mFbHeight, mFbFormat, c->width, c->height,
                           c->pix_fmt, kScaleFlags, NULL, NULL, NULL);

    if (*swsCxt == NULL) {
        LOG(ERROR) << "Could not initialize the conversion context";
        return false;
    }

    if (!ApplyVideoColorProfileToSwsContext(color_profile, *swsCxt)) {
        LOG(WARNING) << "Could not configure VP9 recording colorspace details";
    }

    return true;
}

}  // namespace recording
}  // namespace android
