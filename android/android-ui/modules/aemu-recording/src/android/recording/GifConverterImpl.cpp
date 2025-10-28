#include "android/recording/GifConverterImpl.h"

#include "aemu/base/ScopeGuard.h"

#include <cmath>

namespace android::recording {

#define LOG_INFO(fmt, ...) av_log(NULL, AV_LOG_INFO, fmt, ##__VA_ARGS__)
#define LOG_WARN(fmt, ...) av_log(NULL, AV_LOG_WARNING, fmt, ##__VA_ARGS__)
#define LOG_ERROR(fmt, ...) av_log(NULL, AV_LOG_ERROR, fmt, ##__VA_ARGS__)

GifConverterImpl::GifConverterImpl(const ConvertImplInput& input)
    : mProducer(input.borrowedInputContext,
                input.borrowedInVideoCodecContext,
                input.borrowedInVideoStream,
                input.borrowedBufferSrcCtx,
                input.borrowedBufferSinkCtx,
                std::move(input.progressCallback),
                input.totalVideoPackets,
                mQueueBuffer),
      mConsumer(input.borrowedOutputContext,
                input.borrowedOutVideoCodecContext,
                input.borrowedOutVideoStream,
                mQueueBuffer) {}

bool GifConverterImpl::executeTasks() {
    mProducer.join();
    mConsumer.join();
    bool decodeResult = mProducer.isSuccess();
    bool encodeResult = mConsumer.isSuccess();
    flushAll();
    return encodeResult && decodeResult;
}

void GifConverterImpl::flushAll() {
    mProducer.flushAll();
    mConsumer.flushAll();
}

void GifConverterImpl::stop() {
    mProducer.stop();
}

}  // namespace android::recording
