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

#include "android/recording/codecs/audio/VorbisCodec.h"

#include <stdint.h>                    // for uint64_t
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

VorbisCodec::VorbisCodec(CodecParams&& p,
                         AVSampleFormat inSampleFmt)
    : Codec(AV_CODEC_ID_VORBIS, std::move(p)),
      mInSampleFmt(inSampleFmt) {}

VorbisCodec::~VorbisCodec() {}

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

// Configures the encoder. Returns true if successful, false otherwise.
bool VorbisCodec::configAndOpenEncoder(const AVFormatContext* oc,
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
    // If you use a .WEBM container, the stream time base will automatically get changed
    // to a millisecond time base. Even so, let's explicitly set it anyways just in case
    // webm changes the format down the road.
    stream->time_base = (AVRational){1, 1000};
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

bool VorbisCodec::initSwxContext(const AVCodecContext* c,
                                       SwrContext* swxCxt) const {
    // set options for resampler context
    av_opt_set_chlayout(swxCxt, "in_chlayout", &c->ch_layout, 0);
    av_opt_set_int(swxCxt, "in_sample_rate", c->sample_rate, 0);
    av_opt_set_sample_fmt(swxCxt, "in_sample_fmt", mInSampleFmt, 0);
    av_opt_set_chlayout(swxCxt, "out_chlayout", &c->ch_layout, 0);
    av_opt_set_int(swxCxt, "out_sample_rate", c->sample_rate, 0);
    av_opt_set_sample_fmt(swxCxt, "out_sample_fmt", c->sample_fmt, 0);

    // initialize the resampling context
    if (swr_init(swxCxt) < 0) {
        LOG(ERROR) << "Failed to initialize the resampling context";
        return false;
    }

    return true;
}

}  // namespace recording
}  // namespace android
