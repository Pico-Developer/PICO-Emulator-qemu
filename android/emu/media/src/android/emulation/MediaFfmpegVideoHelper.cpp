// Copyright (C) 2019 The Android Open Source Project
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
// http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#include "host-common/MediaFfmpegVideoHelper.h"

#include <algorithm>
#include <cinttypes>
#include <cerrno>
#include <cstring>
#include <limits>
#include <stdio.h>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/dict.h>
#include <libavutil/frame.h>
#include <libavutil/imgutils.h>
#include <libswscale/swscale.h>
}

#ifndef MEDIA_FFMPEG_DEBUG
#define MEDIA_FFMPEG_DEBUG 0
#endif
#if MEDIA_FFMPEG_DEBUG
#define MEDIA_DPRINT(fmt, ...)                                              \
    fprintf(stderr, "media-ffmpeg-video-helper: %s:%d " fmt "\n", __func__, \
            __LINE__, ##__VA_ARGS__)
#else
#define MEDIA_DPRINT(fmt, ...)
#endif

namespace android {
namespace emulation {

using FrameInfo = MediaSnapshotState::FrameInfo;
using ColorAspects = MediaSnapshotState::ColorAspects;

namespace {

constexpr int kCodecTypeVp8 = 8;
constexpr int kCodecTypeVp9 = 9;
constexpr int kCodecTypeH264 = 264;
constexpr int kCodecTypeHevc = 265;
constexpr int kCodecTypeMvHevc = 266;
constexpr int kMaxThreadCount = 4;

}  // namespace

MediaFfmpegVideoHelper::MediaFfmpegVideoHelper(int codecType, int threadCount)
    : mCodecType(codecType), mThreadCount(threadCount) {}

bool MediaFfmpegVideoHelper::init() {
    MEDIA_DPRINT("init type=%d threads=%d view_ids=%s", mCodecType,
                 mThreadCount,
                 mViewIds.empty() ? "<none>" : mViewIds.c_str());
    deInit();
    AVDictionary* opts = nullptr;
    const auto fail = [this, &opts]() {
        av_dict_free(&opts);
        deInit();
        return false;
    };

    AVCodecID codecId = AV_CODEC_ID_NONE;
    switch (mCodecType) {
        case kCodecTypeVp8:
            codecId = AV_CODEC_ID_VP8;
            break;
        case kCodecTypeVp9:
            codecId = AV_CODEC_ID_VP9;
            break;
        case kCodecTypeH264:
            codecId = AV_CODEC_ID_H264;
            break;
        case kCodecTypeHevc:
        case kCodecTypeMvHevc:
            codecId = AV_CODEC_ID_HEVC;
            break;
        default:
            MEDIA_DPRINT("init failed: unsupported codec type=%d", mCodecType);
            return fail();
    }

    const AVCodec* decoder = avcodec_find_decoder(codecId);
    if (decoder == nullptr) {
        MEDIA_DPRINT("init failed: decoder not found type=%d", mCodecType);
        return fail();
    }

    mCodecCtx = avcodec_alloc_context3(decoder);
    if (!mCodecCtx) {
        MEDIA_DPRINT("init failed: context allocation type=%d", mCodecType);
        return fail();
    }

    // Keep the existing single-threaded behavior until each codec path has
    // been validated with frame threading enabled.
    if (mThreadCount > 1 && false) {
        mCodecCtx->thread_count = std::min(mThreadCount, kMaxThreadCount);
        mCodecCtx->thread_type = FF_THREAD_FRAME;
    }
    const char* viewIds =
            mCodecType == kCodecTypeMvHevc ? "-1" : mViewIds.c_str();
    if (viewIds[0] != '\0') {
        if (av_dict_set(&opts, "view_ids", viewIds, 0) < 0) {
            MEDIA_DPRINT("init failed: cannot set view_ids=%s",
                         viewIds);
            return fail();
        }
    }
    const int openResult = avcodec_open2(mCodecCtx, decoder, &opts);
    av_dict_free(&opts);
    if (openResult < 0) {
        MEDIA_DPRINT("init failed: avcodec_open2=%d", openResult);
        return fail();
    }
    mFrame = av_frame_alloc();
    if (!mFrame) {
        MEDIA_DPRINT("init failed: frame allocation");
        return fail();
    }

    mInitialized = true;
    MEDIA_DPRINT("init succeeded type=%d threads=%d", mCodecType,
                 mCodecCtx->thread_count);
    return true;
}

MediaFfmpegVideoHelper::~MediaFfmpegVideoHelper() {
    deInit();
}

void MediaFfmpegVideoHelper::deInit() {
    mInitialized = false;
    mSavedDecodedFrames.clear();
    av_frame_free(&mFrame);
    avcodec_free_context(&mCodecCtx);
    sws_freeContext(mSwsContext);
    mSwsContext = nullptr;
    mSwsWidth = 0;
    mSwsHeight = 0;
    mSwsSourceFormat = -1;
    mOutputSize = 0;
}

bool MediaFfmpegVideoHelper::convertFrameToI420(
        std::vector<uint8_t>* output) {
    if (mFrame == nullptr || output == nullptr || mFrame->width <= 0 ||
        mFrame->height <= 0) {
        MEDIA_DPRINT("convert frame failed: invalid frame");
        return false;
    }

    const int width = mFrame->width;
    const int height = mFrame->height;
    const int sourceFormat = mFrame->format;
    if ((width & 1) != 0 || (height & 1) != 0) {
        MEDIA_DPRINT("convert frame failed: odd size=%dx%d", width, height);
        return false;
    }

    const bool formatChanged =
            mSwsContext == nullptr || mSwsWidth != width ||
            mSwsHeight != height || mSwsSourceFormat != sourceFormat;
    if (formatChanged) {
        const int outputSize = av_image_get_buffer_size(
                AV_PIX_FMT_YUV420P, width, height, 1);
        if (outputSize <= 0) {
            MEDIA_DPRINT("convert frame failed: invalid output size=%d",
                         outputSize);
            return false;
        }

        mSwsContext = sws_getCachedContext(
                mSwsContext,
                width,
                height,
                static_cast<AVPixelFormat>(sourceFormat),
                width,
                height,
                AV_PIX_FMT_YUV420P,
                SWS_BILINEAR,
                nullptr,
                nullptr,
                nullptr);
        if (mSwsContext == nullptr) {
            MEDIA_DPRINT("convert frame failed: create swscale context "
                         "format=%d size=%dx%d",
                         sourceFormat, width, height);
            return false;
        }

        mSwsWidth = width;
        mSwsHeight = height;
        mSwsSourceFormat = sourceFormat;
        mOutputSize = outputSize;
    }

    output->resize(static_cast<size_t>(mOutputSize));
    uint8_t* destinationData[4] = {};
    int destinationLinesize[4] = {};
    const int fillSize = av_image_fill_arrays(
            destinationData,
            destinationLinesize,
            output->data(),
            AV_PIX_FMT_YUV420P,
            width,
            height,
            1);
    if (fillSize < 0 || fillSize > mOutputSize) {
        output->clear();
        MEDIA_DPRINT("convert frame failed: fill output arrays=%d", fillSize);
        return false;
    }

    const int convertedHeight = sws_scale(
            mSwsContext,
            mFrame->data,
            mFrame->linesize,
            0,
            height,
            destinationData,
            destinationLinesize);
    if (convertedHeight != height) {
        output->clear();
        MEDIA_DPRINT("convert frame failed: converted height=%d expected=%d",
                     convertedHeight, height);
        return false;
    }
    return true;
}

bool MediaFfmpegVideoHelper::copyFrame(FrameInfo* frameInfo) {
    if (frameInfo == nullptr) {
        return false;
    }

    std::vector<uint8_t> decodedFrame;
    if (!convertFrameToI420(&decodedFrame)) {
        return false;
    }

    const int width = mFrame->width;
    const int height = mFrame->height;
    int viewId = -1;
    if (mCodecType == kCodecTypeMvHevc) {
        const AVFrameSideData* viewData =
                av_frame_get_side_data(mFrame, AV_FRAME_DATA_VIEW_ID);
        if (viewData != nullptr && viewData->size >= sizeof(viewId)) {
            memcpy(&viewId, viewData->data, sizeof(viewId));
        }
    }

    *frameInfo = FrameInfo{
            std::move(decodedFrame),
            {},
            width,
            height,
            mFrame->pts <= 0 ? 0 : static_cast<uint64_t>(mFrame->pts),
            ColorAspects{mFrame->color_primaries,
                         mFrame->color_range,
                         mFrame->color_trc,
                         mFrame->colorspace},
            viewId};
    return true;
}

bool MediaFfmpegVideoHelper::fetchAllFrames() {
    if (!mInitialized || mCodecCtx == nullptr || mFrame == nullptr) {
        return false;
    }

    while (true) {
        const int result = avcodec_receive_frame(mCodecCtx, mFrame);
        if (result == AVERROR(EAGAIN) || result == AVERROR_EOF) {
            return true;
        }
        if (result < 0) {
            MEDIA_DPRINT("receive frame failed: error=%d", result);
            return false;
        }
        if (mIgnoreDecoderOutput) {
            continue;
        }

        FrameInfo frame;
        if (!copyFrame(&frame)) {
            return false;
        }
        mSavedDecodedFrames.push_back(std::move(frame));
    }
}

int MediaFfmpegVideoHelper::frameReorderBufferSize() const {
    return mInitialized && mCodecCtx != nullptr ? mCodecCtx->has_b_frames : 0;
}

void MediaFfmpegVideoHelper::flush() {
    if (!mInitialized) {
        MEDIA_DPRINT("flush skipped: decoder is not initialized");
        return;
    }

    MEDIA_DPRINT("flush begin");
    const int result = avcodec_send_packet(mCodecCtx, nullptr);
    if (result < 0 && result != AVERROR_EOF && result != AVERROR(EAGAIN)) {
        MEDIA_DPRINT("flush send failed: error=%d", result);
        return;
    }
    fetchAllFrames();
    avcodec_flush_buffers(mCodecCtx);
    MEDIA_DPRINT("flush end queued_frames=%zu", mSavedDecodedFrames.size());
}

void MediaFfmpegVideoHelper::decode(const uint8_t* data,
                                    size_t len,
                                    uint64_t pts) {
    if (!mInitialized) {
        MEDIA_DPRINT("decode skipped: decoder is not initialized");
        return;
    }
    if (data == nullptr || len == 0) {
        MEDIA_DPRINT("decode skipped: invalid input size=%zu", len);
        return;
    }
    if (len > static_cast<size_t>(std::numeric_limits<int>::max())) {
        MEDIA_DPRINT("decode skipped: input too large size=%zu", len);
        return;
    }
    if (pts > static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) {
        MEDIA_DPRINT("decode skipped: pts out of range=%" PRIu64, pts);
        return;
    }

    AVPacket packet = {};
    packet.data = const_cast<uint8_t*>(data);
    packet.size = static_cast<int>(len);
    packet.pts = static_cast<int64_t>(pts);
    packet.dts = AV_NOPTS_VALUE;

    const int result = avcodec_send_packet(mCodecCtx, &packet);
    if (result < 0) {
        MEDIA_DPRINT("send packet failed: error=%d size=%zu", result, len);
        return;
    }
    fetchAllFrames();
}

void MediaFfmpegVideoHelper::setViewIds(const std::string& viewIds) {
    mViewIds = viewIds;
    MEDIA_DPRINT("set view_ids=%s",
                 mViewIds.empty() ? "<none>" : mViewIds.c_str());
}

}  // namespace emulation
}  // namespace android
