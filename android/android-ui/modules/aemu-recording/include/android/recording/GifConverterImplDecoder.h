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
#include <functional>
#include <thread>
#include <vector>

namespace android::recording {

class GifConverterImplDecoder {
public:
    using ProgressNotifier = std::function<void(int, bool)>;
    GifConverterImplDecoder(
            AVFormatContext* borrowedInputContext,
            AVCodecContext* borrowedInVideoCodecContext,
            AVStream* borrowedInVideoStream,
            AVFilterContext* borrowedBufferSrcCtx,
            AVFilterContext* borrowedBufferSinkCtx,
            ProgressNotifier progressCallback,
            std::int64_t totalVideoPackets,
            ThreadSafeQueue<AVScopedPtr<AVFrame>>& sharedBuffer);
    void stop();
    void flushAll();
    void join();
    bool isSuccess() const { return mDecodeResult; }

private:
    std::atomic_bool mIsCancelled;
    AVFormatContext* mInputContext;
    AVCodecContext* mInVideoCodecCxt;
    AVStream* mInVideoStream;
    AVFilterContext* mBufferSrcCtx;
    AVFilterContext* mBufferSinkCtx;
    ProgressNotifier mProgressCallback;
    std::int64_t mHasReadVideoPackets = 0;
    std::int64_t mTotalVideoPackets;
    ThreadSafeQueue<AVScopedPtr<AVFrame>>& mQueueBuffer;
    bool mDecodeResult = false;
    std::thread mDecodeThread;

    bool decodeFunc();
    void updateProgress(std::int64_t value, std::int64_t total, bool result);
    int decodePacket(AVPacket* packet);
    int executeFilter(AVFrame* frame);
};

}  // namespace android::recording
