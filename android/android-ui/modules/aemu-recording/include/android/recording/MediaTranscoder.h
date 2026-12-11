/*
 * MediaTranscoder for mp4/webm mutex container only
 *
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

#pragma once

#ifdef __cplusplus
extern "C" {
#endif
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
#ifdef __cplusplus
}
#endif

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string_view>

namespace android::recording {
class FileWriter;
}  // namespace android::recording

namespace android {
namespace recording {

template <typename T>
struct CustomDeleter {
    void operator()(T* ptr) const {
        if constexpr (std::is_same_v<T, AVFrame>) {
            av_frame_free(&ptr);
        } else if constexpr (std::is_same_v<T, AVPacket>) {
            av_packet_free(&ptr);
        } else if constexpr (std::is_same_v<T, SwsContext>) {
            sws_freeContext(ptr);
        } else if constexpr (std::is_same_v<T, SwrContext>) {
            swr_free(&ptr);
        } else if constexpr (std::is_same_v<T, AVAudioFifo>) {
            av_audio_fifo_free(ptr);
        } else if constexpr (std::is_same_v<T, AVFormatContext>) {
            if (ptr->iformat) {
                avformat_close_input(&ptr);
            } else {
                if (ptr->pb) {
                    avio_closep(&ptr->pb);
                }
            }
            avformat_free_context(ptr);
        } else if constexpr (std::is_same_v<T, AVCodecContext>) {
            avcodec_free_context(&ptr);
        } else if constexpr (std::is_same_v<T, AVFilterGraph>) {
            avfilter_graph_free(&ptr);
        } else {
            delete ptr;
        }
    }
};

template <typename T>
using InnerUniquePtr = std::unique_ptr<T, CustomDeleter<T>>;

class MediaTranscoder {
public:
    using ProgressNotifier = std::function<void(int, bool)>;
    explicit MediaTranscoder(std::string_view inFilename,
                             std::string_view outFilename,
                             std::string_view videosize = "1440x1440",
                             uint32_t fps = 24);
    ~MediaTranscoder();

    void setProgressNotifier(ProgressNotifier cb);

    bool run();

    void stop();

    bool isCancelled() const;

    /** The duration for file format conversion */
    double elapsedTime() const;

private:
    bool initialize(std::string_view inFilename, std::string_view outFilename);

    bool initInputContext(const char* inFilename);

    bool openDecoder(enum AVMediaType type,
                     AVFormatContext* ifmtCtx,
                     AVCodecContext** codecCtx,
                     int* streamIndex);

    bool initOutputContext(const char* outFilename);

    bool openVideoEncoder(AVFormatContext* ofmtCtx,
                          AVCodecContext** encCtx,
                          int* streamIndex);

    bool openAudioEncoder(AVFormatContext* ofmtCtx,
                          AVCodecContext** encCtx,
                          int* streamIndex);

    bool initFilters(const char* filtersDesc);

    // Video->decode->filter->encode
    AVFrame* allocVideoOutFrame(AVCodecContext* codecCtx);

    SwsContext* getSwsContext(const AVCodecContext* src,
                              const AVCodecContext* dst);

    int encodeVideoFrame(AVFrame* frame);

    int filterVideoFrame(AVFrame* frame);

    int decodeVideoPacket(AVPacket* pkt);

    void flushPacketFrame();

    // Audio->decode->fifo->swr->encode
    AVFrame* allocAudioOutFrame(AVCodecContext* codecCtx, int samples);

    SwrContext* initSwrContext(const AVCodecContext* src,
                               const AVCodecContext* dst);

    int AddSamples2Fifo(uint8_t** data, const int size);

    int decodeAudioPacket(AVPacket* pkt);

    int encodeAudioFifoData(bool finished);

    int encodeAudioFrame(AVFrame* frame);

    void finalizeCleanup();

private:
    static const int kCodecThreadNum = 16;
    static const int kVideoBitRate = 4 * 1000 * 1000;
    static const int kVideoStreamTimeBase = 90 * 1000;
    static const int kAudioBitRate = 128 * 1000;
    static const AVPixelFormat kVideoPixfmt = AV_PIX_FMT_YUV420P;
    static const AVCodecID kMp4VideoCodecId = AV_CODEC_ID_H264;
    static const AVCodecID kMp4AudioCodecId = AV_CODEC_ID_AAC;
    static const AVCodecID kWebmVideoCodecId = AV_CODEC_ID_VP9;
    static const AVCodecID kWebmAudioCodecId = AV_CODEC_ID_VORBIS;

    ProgressNotifier mProgressCallback = nullptr;
    std::atomic<bool> mIsCancelled{false};

    // Target image width, height, and pixel format
    int mTargetWidth = 0;
    int mTargetHeigth = 0;
    int mTargetFrameRate = 0;

    /** Determine A/V encoding formats based on output file */
    AVCodecID mTargetVideoCodecId = AV_CODEC_ID_NONE;
    AVCodecID mTargetAudioCodecId = AV_CODEC_ID_NONE;

    bool mIsValid = false;
    int mDecVideoIndex = -1;
    int mDecAudioIndex = -1;
    int mEncVideoIndex = -1;
    int mEncAudioIndex = -1;

    AVFormatContext* mInFmtCtx = nullptr;
    AVFormatContext* mOutFmtCtx = nullptr;
    AVCodecContext* mVideoDecCtx = nullptr;
    AVCodecContext* mAudioDecCtx = nullptr;
    AVCodecContext* mVideoEncCtx = nullptr;
    AVCodecContext* mAudioEncCtx = nullptr;

    AVFilterContext* mBufferSinkCtx = nullptr;
    AVFilterContext* mBufferSrcCtx = nullptr;
    InnerUniquePtr<AVFilterGraph> mFilterGraph;

    InnerUniquePtr<AVFrame> mVideoFrame;
    InnerUniquePtr<SwsContext> mVideoSwsCtx;
    InnerUniquePtr<AVFrame> mAudioFrame;
    InnerUniquePtr<SwrContext> mAudioSwrctx;
    InnerUniquePtr<AVAudioFifo> mAudioFifo;

    int mAudioSamples = 0;
    int mMaxAudioSamples = 0;
    int mAudioFrameCount = 0;

    double mTotalDuration = 0;
    bool mSaveYuv2File = false;
    bool mSavePcm2File = false;

};  // MediaTranscoder

}  // namespace recording
}  // namespace android
