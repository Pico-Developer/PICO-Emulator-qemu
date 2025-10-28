// Copyright 2025 ByteDance Ltd.
//
// This software is licensed under the terms of the GNU General Public
// License version 2, as published by the Free Software Foundation, and
// may be copied, distributed, and modified under those terms.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.

#pragma once

// Do not directly include asides from "GifConverter.cpp or .h"

#include "android/recording/AVScopedPtr.h"
#include "android/recording/GifConverterImplDecoder.h"
#include "android/recording/GifConverterImplEncoder.h"
#include "android/recording/ThreadSafeQueue.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>
#include <libavformat/avformat.h>
#include <libavutil/audio_fifo.h>
#include <libavutil/avutil.h>
#include <libavutil/opt.h>
#include <libavutil/parseutils.h>
#include <libavutil/pixdesc.h>
#include <libavutil/timestamp.h>
#include <libavutil/version.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

#include <atomic>
#include <cstdint>
#include <thread>
#include <vector>

namespace android::recording {

class GifConverterImpl {
public:
    using ProgressNotifier = GifConverterImplDecoder::ProgressNotifier;
    struct ConvertImplInput {
        AVFormatContext* borrowedInputContext;
        AVFormatContext* borrowedOutputContext;
        AVCodecContext* borrowedInVideoCodecContext;
        AVCodecContext* borrowedOutVideoCodecContext;
        AVStream* borrowedInVideoStream;
        AVStream* borrowedOutVideoStream;
        AVFilterContext* borrowedBufferSrcCtx;
        AVFilterContext* borrowedBufferSinkCtx;
        ProgressNotifier progressCallback;
        std::int64_t totalVideoPackets;
    };
    GifConverterImpl(const ConvertImplInput& input);
    bool executeTasks();
    void stop();

private:
    ThreadSafeQueue<AVScopedPtr<AVFrame>> mQueueBuffer;
    GifConverterImplDecoder mProducer;
    GifConverterImplEncoder mConsumer;
    void flushAll();
};

}  // namespace android::recording
