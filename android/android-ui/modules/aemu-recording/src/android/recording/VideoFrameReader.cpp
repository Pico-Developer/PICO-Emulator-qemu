// Copyright (C) 2026 The Android Open Source Project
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

#include "android/recording/VideoFrameReader.h"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <memory>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/error.h>
#include <libavutil/mathematics.h>
#include <libswscale/swscale.h>
}

namespace android {
namespace recording {
namespace {

std::string ffmpeg_error(int errorCode) {
    char buffer[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(errorCode, buffer, sizeof(buffer));
    return buffer;
}

class VideoFrameReaderImpl final : public VideoFrameReader {
public:
    ~VideoFrameReaderImpl() override {
        if (mSwsContext) {
            sws_freeContext(mSwsContext);
        }
        if (mFrame) {
            av_frame_free(&mFrame);
        }
        if (mPacket) {
            av_packet_free(&mPacket);
        }
        if (mCodecContext) {
            avcodec_free_context(&mCodecContext);
        }
        if (mFormatContext) {
            avformat_close_input(&mFormatContext);
        }
    }

    bool open(const std::string& pathUtf8, std::string* error) {
        int status = avformat_open_input(&mFormatContext, pathUtf8.c_str(),
                                         nullptr, nullptr);
        if (status < 0) {
            setError(error, "open input failed: " + ffmpeg_error(status));
            return false;
        }
        status = avformat_find_stream_info(mFormatContext, nullptr);
        if (status < 0) {
            setError(error, "stream info failed: " + ffmpeg_error(status));
            return false;
        }
        mVideoStreamIndex = av_find_best_stream(
                mFormatContext, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
        if (mVideoStreamIndex < 0) {
            setError(error, "video stream not found");
            return false;
        }

        AVStream* stream = mFormatContext->streams[mVideoStreamIndex];
        const AVCodec* codec =
                avcodec_find_decoder(stream->codecpar->codec_id);
        if (!codec) {
            setError(error, "video decoder not found");
            return false;
        }
        mCodecContext = avcodec_alloc_context3(codec);
        if (!mCodecContext) {
            setError(error, "video codec allocation failed");
            return false;
        }
        status = avcodec_parameters_to_context(mCodecContext,
                                               stream->codecpar);
        if (status < 0) {
            setError(error, "copy codec parameters failed: " +
                                    ffmpeg_error(status));
            return false;
        }
        status = avcodec_open2(mCodecContext, codec, nullptr);
        if (status < 0) {
            setError(error, "open video decoder failed: " +
                                    ffmpeg_error(status));
            return false;
        }
        mPacket = av_packet_alloc();
        mFrame = av_frame_alloc();
        if (!mPacket || !mFrame) {
            setError(error, "video frame allocation failed");
            return false;
        }

        const AVRational frameRate = stream->avg_frame_rate.num > 0
                ? stream->avg_frame_rate
                : stream->r_frame_rate;
        if (frameRate.num > 0 && frameRate.den > 0) {
            mNominalFps = av_q2d(frameRate);
        }
        if (!std::isfinite(mNominalFps) || mNominalFps <= 0.0) {
            mNominalFps = 30.0;
        }
        mFallbackFrameDurationUs =
                std::max<int64_t>(1, static_cast<int64_t>(
                        std::llround(1000000.0 / mNominalFps)));
        return true;
    }

    ReadResult readNext(DecodedVideoFrame* frame,
                        std::string* error) override {
        if (!frame) {
            setError(error, "output frame is null");
            return ReadResult::Error;
        }
        while (true) {
            const int receiveStatus =
                    avcodec_receive_frame(mCodecContext, mFrame);
            if (receiveStatus == 0) {
                return convertFrame(frame, error);
            }
            if (receiveStatus == AVERROR_EOF) {
                return ReadResult::EndOfStream;
            }
            if (receiveStatus != AVERROR(EAGAIN)) {
                setError(error, "decode frame failed: " +
                                        ffmpeg_error(receiveStatus));
                return ReadResult::Error;
            }

            if (mPacketPending) {
                const int sendStatus =
                        avcodec_send_packet(mCodecContext, mPacket);
                if (sendStatus == 0) {
                    av_packet_unref(mPacket);
                    mPacketPending = false;
                    continue;
                }
                if (sendStatus == AVERROR(EAGAIN)) {
                    continue;
                }
                av_packet_unref(mPacket);
                mPacketPending = false;
                setError(error, "submit video packet failed: " +
                                        ffmpeg_error(sendStatus));
                return ReadResult::Error;
            }

            if (mInputEof) {
                if (!mDrainPacketSent) {
                    const int status =
                            avcodec_send_packet(mCodecContext, nullptr);
                    if (status == AVERROR(EAGAIN)) {
                        continue;
                    }
                    if (status < 0 && status != AVERROR_EOF) {
                        setError(error, "flush decoder failed: " +
                                                ffmpeg_error(status));
                        return ReadResult::Error;
                    }
                    mDrainPacketSent = true;
                    continue;
                }
                return ReadResult::EndOfStream;
            }

            int readStatus = 0;
            do {
                readStatus = av_read_frame(mFormatContext, mPacket);
                if (readStatus < 0) {
                    av_packet_unref(mPacket);
                    if (readStatus != AVERROR_EOF) {
                        setError(error, "read video packet failed: " +
                                                ffmpeg_error(readStatus));
                        return ReadResult::Error;
                    }
                    mInputEof = true;
                    break;
                }
                if (mPacket->stream_index != mVideoStreamIndex) {
                    av_packet_unref(mPacket);
                    continue;
                }
                mPacketPending = true;
                break;
            } while (true);
        }
    }

    bool rewind(std::string* error) override {
        const AVStream* stream =
                mFormatContext->streams[mVideoStreamIndex];
        const int64_t startTimestamp =
                stream->start_time == AV_NOPTS_VALUE
                        ? 0
                        : stream->start_time;
        const int status = av_seek_frame(mFormatContext, mVideoStreamIndex,
                                         startTimestamp,
                                         AVSEEK_FLAG_BACKWARD);
        if (status < 0) {
            setError(error, "rewind failed: " + ffmpeg_error(status));
            return false;
        }
        avcodec_flush_buffers(mCodecContext);
        av_packet_unref(mPacket);
        av_frame_unref(mFrame);
        mPacketPending = false;
        mInputEof = false;
        mDrainPacketSent = false;
        mFirstPtsUs = AV_NOPTS_VALUE;
        mLastPtsUs = -1;
        return true;
    }

    double nominalFps() const override {
        return mNominalFps;
    }

private:
    ReadResult convertFrame(DecodedVideoFrame* output,
                            std::string* error) {
        const int width = mFrame->width;
        const int height = mFrame->height;
        if (width <= 0 || height <= 0) {
            setError(error, "decoded video frame has invalid dimensions");
            return ReadResult::Error;
        }
        mSwsContext = sws_getCachedContext(
                mSwsContext, width, height,
                static_cast<AVPixelFormat>(mFrame->format),
                width, height, AV_PIX_FMT_RGBA,
                SWS_FAST_BILINEAR, nullptr, nullptr, nullptr);
        if (!mSwsContext) {
            setError(error, "RGBA conversion context failed");
            return ReadResult::Error;
        }

        output->width = width;
        output->height = height;
        output->rgba.resize(static_cast<size_t>(width) * height * 4);
        uint8_t* destination[4] = {output->rgba.data(), nullptr,
                                   nullptr, nullptr};
        int destinationStride[4] = {width * 4, 0, 0, 0};
        const int converted = sws_scale(
                mSwsContext, mFrame->data, mFrame->linesize, 0, height,
                destination, destinationStride);
        if (converted != height) {
            setError(error, "RGBA conversion failed");
            return ReadResult::Error;
        }

        const AVStream* stream =
                mFormatContext->streams[mVideoStreamIndex];
        const int64_t sourcePts = mFrame->best_effort_timestamp;
        int64_t ptsUs = 0;
        if (sourcePts != AV_NOPTS_VALUE) {
            const int64_t sourcePtsUs =
                    av_rescale_q(sourcePts, stream->time_base,
                                 AVRational{1, 1000000});
            if (mFirstPtsUs == AV_NOPTS_VALUE) {
                mFirstPtsUs = sourcePtsUs;
            }
            ptsUs = sourcePtsUs - mFirstPtsUs;
        } else {
            ptsUs = mLastPtsUs < 0 ? 0
                                   : mLastPtsUs + mFallbackFrameDurationUs;
        }
        if (mLastPtsUs >= 0 && ptsUs <= mLastPtsUs) {
            ptsUs = mLastPtsUs + mFallbackFrameDurationUs;
        }
        mLastPtsUs = ptsUs;
        output->ptsUs = ptsUs;
        av_frame_unref(mFrame);
        return ReadResult::FrameReady;
    }

    static void setError(std::string* error,
                         const std::string& message) {
        if (error) {
            *error = message;
        }
    }

    AVFormatContext* mFormatContext = nullptr;
    AVCodecContext* mCodecContext = nullptr;
    AVPacket* mPacket = nullptr;
    AVFrame* mFrame = nullptr;
    SwsContext* mSwsContext = nullptr;
    int mVideoStreamIndex = -1;
    bool mPacketPending = false;
    bool mInputEof = false;
    bool mDrainPacketSent = false;
    double mNominalFps = 30.0;
    int64_t mFallbackFrameDurationUs = 33333;
    int64_t mFirstPtsUs = AV_NOPTS_VALUE;
    int64_t mLastPtsUs = -1;
};

}  // namespace

std::unique_ptr<VideoFrameReader> VideoFrameReader::create(
        const std::string& pathUtf8,
        std::string* error) {
    auto reader = std::make_unique<VideoFrameReaderImpl>();
    if (!reader->open(pathUtf8, error)) {
        return nullptr;
    }
    return reader;
}

}  // namespace recording
}  // namespace android
