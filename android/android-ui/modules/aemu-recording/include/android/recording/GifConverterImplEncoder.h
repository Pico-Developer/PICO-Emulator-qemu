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

#include <cstdint>
#include <thread>
#include <vector>

namespace android::recording {
class GifConverterImplEncoder {
public:
    GifConverterImplEncoder(
            AVFormatContext* borrowedOutputContext,
            AVCodecContext* borrowedOutVideoCodecContext,
            AVStream* borrowedOutVideoStream,
            ThreadSafeQueue<AVScopedPtr<AVFrame>>& sharedBuffer);
    void flushAll();
    void join();
    bool isSuccess() const { return mEncodeResult; }

private:
    AVFormatContext* mOutputContext;
    AVCodecContext* mOutVideoCodecCxt;
    AVStream* mOutVideoStream;
    ThreadSafeQueue<AVScopedPtr<AVFrame>>& mQueueBuffer;
    bool mEncodeResult = false;
    std::thread mEncodeThread;

    bool encodeFunc();
    bool encodeWriteFrames(std::vector<AVScopedPtr<AVFrame>>&& frames);
    int encodeWriteFrame(AVFrame* frame);
};

}  // namespace android::recording
