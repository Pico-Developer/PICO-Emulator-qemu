#include "android/recording/GifConverterImplDecoder.h"

#include "aemu/base/ScopeGuard.h"

#include <cmath>

namespace android::recording {

#define LOG_INFO(fmt, ...) av_log(NULL, AV_LOG_INFO, fmt, ##__VA_ARGS__)
#define LOG_WARN(fmt, ...) av_log(NULL, AV_LOG_WARNING, fmt, ##__VA_ARGS__)
#define LOG_ERROR(fmt, ...) av_log(NULL, AV_LOG_ERROR, fmt, ##__VA_ARGS__)

GifConverterImplDecoder::GifConverterImplDecoder(
        AVFormatContext* borrowedInputContext,
        AVCodecContext* borrowedInVideoCodecContext,
        AVStream* borrowedInVideoStream,
        AVFilterContext* borrowedBufferSrcCtx,
        AVFilterContext* borrowedBufferSinkCtx,
        ProgressNotifier progressCallback,
        std::int64_t totalVideoPackets,
        ThreadSafeQueue<AVScopedPtr<AVFrame>>& sharedBuffer)
    : mIsCancelled(false),
      mInputContext(borrowedInputContext),
      mInVideoCodecCxt(borrowedInVideoCodecContext),
      mInVideoStream(borrowedInVideoStream),
      mBufferSrcCtx(borrowedBufferSrcCtx),
      mBufferSinkCtx(borrowedBufferSinkCtx),
      mProgressCallback(std::move(progressCallback)),
      mTotalVideoPackets(totalVideoPackets),
      mQueueBuffer(sharedBuffer) {
    mDecodeThread = std::thread([this]() { mDecodeResult = decodeFunc(); });
}

void GifConverterImplDecoder::join() {
    if (mDecodeThread.joinable()) {
        mDecodeThread.join();
    }
}

bool GifConverterImplDecoder::decodeFunc() {
    bool result = true;
    AVScopedPtr<AVPacket> packet = makeAVScopedPtr(av_packet_alloc());
    android::base::ScopeGuard notifyEncoderOnReturn(
            [this]() { mQueueBuffer.senderCompleted(); });
    while (!mIsCancelled.load() &&
           av_read_frame(mInputContext, packet.get()) >= 0) {
        android::base::ScopeGuard loopAction(
                [&packet]() { av_packet_unref(packet.get()); });

        // Only watch video packets
        if (packet->stream_index != mInVideoStream->index) {
            continue;
        }

        updateProgress(mHasReadVideoPackets++, mTotalVideoPackets, false);

        // Return false if decoding failed
        if (decodePacket(packet.get()) < 0) {
            result = false;
            break;
        }
    }

    return result;
}

void GifConverterImplDecoder::updateProgress(std::int64_t value,
                                             std::int64_t total,
                                             bool result) {
    if (mProgressCallback) {
        double percent = value * 100.0f / total;
        mProgressCallback(std::floor(percent), result);
    }
}

int GifConverterImplDecoder::decodePacket(AVPacket* packet) {
    if (avcodec_send_packet(mInVideoCodecCxt, packet) != 0) {
        LOG_ERROR("Could not send video packet to decoder\n");
        return -1;
    }

    int gotFrame = 0;
    AVScopedPtr<AVFrame> frame = makeAVScopedPtr(av_frame_alloc());

    while (1) {
        gotFrame = avcodec_receive_frame(mInVideoCodecCxt, frame.get());
        android::base::ScopeGuard loopAction(
                [&frame]() { av_frame_unref(frame.get()); });

        if (gotFrame == AVERROR(EAGAIN) || gotFrame == AVERROR_EOF) {
            return 0;
        } else if (gotFrame < 0) {
            LOG_ERROR("Could not receive video frame\n");
            return -1;
        }

        frame->pict_type = AV_PICTURE_TYPE_NONE;
        frame->pts = frame->best_effort_timestamp;
        if (executeFilter(frame.get()) < 0) {
            LOG_ERROR("could not execute filter video frame\n");
            return -1;
        }
    }

    return 0;
}

int GifConverterImplDecoder::executeFilter(AVFrame* frame) {
    // Push decoded frame into filtergraph
    if (av_buffersrc_add_frame_flags(mBufferSrcCtx, frame,
                                     AV_BUFFERSRC_FLAG_KEEP_REF) < 0) {
        LOG_ERROR("Error while feeding the filtergraph\n");
        return -1;
    }

    // Pull filtered frames from filtergraph
    AVScopedPtr<AVFrame> filtFrame = makeAVScopedPtr(av_frame_alloc());
    while (true) {
        int ret = av_buffersink_get_frame(mBufferSinkCtx, filtFrame.get());
        android::base::ScopeGuard loopAction(
                [&filtFrame]() { av_frame_unref(filtFrame.get()); });

        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
            break;
        } else if (ret < 0) {
            LOG_ERROR("Could not get frame from buffersink\n");
            return -1;
        }

        AVScopedPtr<AVFrame> cloned =
                makeAVScopedPtr(av_frame_clone(filtFrame.get()));
        mQueueBuffer.pushBack(std::move(cloned));
    }
    return 0;
}

void GifConverterImplDecoder::flushAll() {
    (void)decodePacket(nullptr);
}

void GifConverterImplDecoder::stop() {
    mIsCancelled.store(true);
}

}  // namespace android::recording
