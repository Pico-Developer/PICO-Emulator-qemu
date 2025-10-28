#include "android/recording/GifConverterImplEncoder.h"

#include "aemu/base/ScopeGuard.h"

#include <cmath>

namespace android::recording {

#define LOG_INFO(fmt, ...) av_log(NULL, AV_LOG_INFO, fmt, ##__VA_ARGS__)
#define LOG_WARN(fmt, ...) av_log(NULL, AV_LOG_WARNING, fmt, ##__VA_ARGS__)
#define LOG_ERROR(fmt, ...) av_log(NULL, AV_LOG_ERROR, fmt, ##__VA_ARGS__)

GifConverterImplEncoder::GifConverterImplEncoder(
        AVFormatContext* borrowedOutputContext,
        AVCodecContext* borrowedOutVideoCodecContext,
        AVStream* borrowedOutVideoStream,
        ThreadSafeQueue<AVScopedPtr<AVFrame>>& sharedBuffer)
    : mOutputContext(borrowedOutputContext),
      mOutVideoCodecCxt(borrowedOutVideoCodecContext),
      mOutVideoStream(borrowedOutVideoStream),
      mQueueBuffer(sharedBuffer) {
    mEncodeThread = std::thread([this]() { mEncodeResult = encodeFunc(); });
}

void GifConverterImplEncoder::join() {
    if (mEncodeThread.joinable()) {
        mEncodeThread.join();
    }
}

bool GifConverterImplEncoder::encodeFunc() {
    bool isCompleted = false;
    do {
        using ResultType = ThreadSafeQueue<AVScopedPtr<AVFrame>>::Result;
        ResultType result = mQueueBuffer.popAll();
        if (!encodeWriteFrames(std::move(result.mItems))) {
            return false;
        }
        isCompleted = result.mStopped;
    } while (!isCompleted);
    return true;
}

bool GifConverterImplEncoder::encodeWriteFrames(
        std::vector<AVScopedPtr<AVFrame>>&& frames) {
    for (auto& frame : frames) {
        if (encodeWriteFrame(frame.get()) < 0) {
            return false;
        }
        frame.reset();
    }
    return true;
}

int GifConverterImplEncoder::encodeWriteFrame(AVFrame* frame) {
    if (avcodec_send_frame(mOutVideoCodecCxt, frame) < 0) {
        LOG_ERROR("Could not send video frame for encoding\n");
        return -1;
    }

    int ret = 0;
    AVScopedPtr<AVPacket> packet = makeAVScopedPtr(av_packet_alloc());
    while (ret >= 0) {
        ret = avcodec_receive_packet(mOutVideoCodecCxt, packet.get());
        android::base::ScopeGuard loopAction(
                [&packet]() { av_packet_unref(packet.get()); });

        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
            ret = 0;
            break;
        } else if (ret < 0) {
            LOG_ERROR("Could not receive packet for encoding\n");
            break;
        }

        packet->stream_index = mOutVideoStream->index;
        av_packet_rescale_ts(packet.get(), mOutVideoCodecCxt->time_base,
                             mOutVideoStream->time_base);

        ret = av_interleaved_write_frame(mOutputContext, packet.get());
        if (ret < 0) {
            LOG_ERROR("Write data to output file occur error\n");
            break;
        }
    }

    return 0;
}

void GifConverterImplEncoder::flushAll() {
    std::vector<AVScopedPtr<AVFrame>> remainingFrames =
            mQueueBuffer.flushQueue(/* concurrently= */ false);
    encodeWriteFrames(std::move(remainingFrames));
}

}  // namespace android::recording
