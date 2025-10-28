/*
 * Copyright (c) 2024 ByteDance Ltd.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#include "android/recording/codecs/audio/AacCodec.h"

#include <cstdint>                     // for uint64_t
#include <utility>                     // for move

extern "C" {
#include <libavutil/channel_layout.h>  // for AV_CH_LAYOUT_STEREO, av_get_ch...
#include <libavutil/dict.h>            // for av_dict_free, AVDictionary
#include "libavutil/opt.h"             // for av_opt_set_int, av_opt_set_sam...
#include <libavutil/rational.h>        // for AVRational
#include <libswresample/swresample.h>  // for swr_init, SwrContext
}

#include "android/recording/ffmpegdefs.h"

#include "aemu/base/Log.h"          // for LOG, LogMessage, LogStream

namespace android {
namespace recording {

AacCodec::AacCodec(CodecParams&& p, AVSampleFormat inSampleFmt)
    : Codec(AV_CODEC_ID_AAC, std::move(p)), mInSampleFmt(inSampleFmt) {}

AacCodec::~AacCodec() {}

/* select layout with the highest channel count */
static int select_channel_layout(const AVCodec* codec, AVChannelLayout* dst) {
    const AVChannelLayout *p, *best_ch_layout;
    int best_nb_channels = 0;

    AVChannelLayout tt = AV_CHANNEL_LAYOUT_STEREO;
    if (!codec->ch_layouts)
        return av_channel_layout_copy(dst, &tt);

    p = codec->ch_layouts;
    while (p->nb_channels) {
        int nb_channels = p->nb_channels;
        if (nb_channels > best_nb_channels) {
            best_ch_layout = p;
            best_nb_channels = nb_channels;
        }
        p++;
    }
    return av_channel_layout_copy(dst, best_ch_layout);
}

bool AacCodec::configAndOpenEncoder(const AVFormatContext* oc,
                                       AVCodecContext* c,
                                       AVStream* stream) const {
    stream->id = oc->nb_streams - 1;

    c->sample_fmt =
            mCodec->sample_fmts ? mCodec->sample_fmts[0] : AV_SAMPLE_FMT_FLTP;
    c->bit_rate = mParams.bitrate;
    c->sample_rate = mParams.sample_rate;

    if (mCodec->supported_samplerates) {
        c->sample_rate = mCodec->supported_samplerates[0];
        for (int i = 0; mCodec->supported_samplerates[i]; i++) {
            if (mCodec->supported_samplerates[i] == mParams.sample_rate) {
                c->sample_rate = mParams.sample_rate;
                break;
            }
        }
    }

    if (select_channel_layout(mCodec, &c->ch_layout) < 0) {
        return false;
    }

    stream->time_base = (AVRational){1, c->sample_rate};
    // This time base should match up with the timebase we use when we get the timestamp
    // for the frames (getHighResTimeUs()). In this case, it's the microsecond time base.
    c->time_base = (AVRational){1, 1000000};

    if (oc->oformat->flags & AVFMT_GLOBALHEADER) {
        c->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    }

    if (mCodec->capabilities & CODEC_CAP_EXPERIMENTAL) {
        c->strict_std_compliance = FF_COMPLIANCE_EXPERIMENTAL;
    }

    // Open the codec
    AVDictionary* opts = nullptr;
    int ret = avcodec_open2(c, mCodec, &opts);
    av_dict_free(&opts);
    if (ret < 0) {
        LOG(ERROR) << "Could not open audio codec (error code " << ret << ")";
        return false;
    }

    return true;
}

bool AacCodec::initSwxContext(const AVCodecContext* c,
                                       SwrContext* swxCxt) const {
    // set options for resampler context
    av_opt_set_chlayout(swxCxt, "in_chlayout", &c->ch_layout, 0);
    av_opt_set_int(swxCxt, "in_sample_rate", c->sample_rate, 0);
    av_opt_set_sample_fmt(swxCxt, "in_sample_fmt", mInSampleFmt, 0);
    av_opt_set_chlayout(swxCxt, "out_chlayout", &c->ch_layout, 0);
    av_opt_set_int(swxCxt, "out_sample_rate", c->sample_rate, 0);
    av_opt_set_sample_fmt(swxCxt, "out_sample_fmt", c->sample_fmt, 0);

    // initialize the resampling context
    int ret = swr_init(swxCxt);
    if (swr_init(swxCxt) < 0) {
        LOG(ERROR) << "Failed to initialize the resampling context";
        return false;
    }

    return true;
}

}  // namespace recording
}  // namespace android
