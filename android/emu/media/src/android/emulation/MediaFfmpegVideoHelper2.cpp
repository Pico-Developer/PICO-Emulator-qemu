#include "host-common/MediaFfmpegVideoHelper2.h"

#include <algorithm>
#include <map>
#include <memory>
#include <thread>

#ifdef __cplusplus
extern "C" {
#endif
int AmfCopyFrameFromGpu(SwsContext* swsCtx, const AVFrame* src, AVFrame* dst);
#ifdef __cplusplus
}
#endif

#define MEDIA_FFMPEG_DEBUG 0

#if MEDIA_FFMPEG_DEBUG
#define FFLOG(level, fmt, ...)                                              \
    av_log(nullptr, level, "media-ffmpeg-video-helper2: (%s:%d) " fmt "\n", \
           __func__, __LINE__, ##__VA_ARGS__)
#define FFLOG_INFO(fmt, ...) FFLOG(AV_LOG_INFO, fmt, ##__VA_ARGS__)
#define FFLOG_ERROR(fmt, ...) FFLOG(AV_LOG_ERROR, fmt, ##__VA_ARGS__)
#else
#define FFLOG_INFO(fmt, ...)
#define FFLOG_ERROR(fmt, ...)
#endif

#define FFMPEG_RETURN_IF_FALSE(exp, retVal, ...) \
    do {                                         \
        if (!(exp)) {                            \
            FFLOG_ERROR(__VA_ARGS__);            \
            return retVal;                       \
        }                                        \
    } while (0)

namespace android {
namespace emulation {

using FrameInfo = MediaSnapshotState::FrameInfo;
using ColorAspects = MediaSnapshotState::ColorAspects;

class AVHardwareDevice {
public:
    AVHardwareDevice(AVHWDeviceType type) : hwDeviceContext(nullptr) {
        av_hwdevice_ctx_create(&hwDeviceContext, type, nullptr, nullptr, 0);
    }

    ~AVHardwareDevice() { av_buffer_unref(&hwDeviceContext); }

    AVBufferRef* getContext() const { return hwDeviceContext; }

private:
    AVBufferRef* hwDeviceContext;
};

class HardwareDeviceManager {
public:
    static HardwareDeviceManager& getInstance() {
        static HardwareDeviceManager instance;
        return instance;
    }

    void initializeDevice(AVHWDeviceType type) {
        if (devices.find(type) == devices.end()) {
            devices[type] = std::make_unique<AVHardwareDevice>(type);
        }
    }

    bool tryGetDeviceContext(AVHWDeviceType type, AVBufferRef** context) {
        initializeDevice(type);
        AVHardwareDevice& device = *devices[type];
        *context = device.getContext();
        return *context != nullptr;
    }

private:
    HardwareDeviceManager() = default;
    HardwareDeviceManager(const HardwareDeviceManager&) = delete;
    HardwareDeviceManager& operator=(const HardwareDeviceManager&) = delete;
    std::map<AVHWDeviceType, std::unique_ptr<AVHardwareDevice>> devices;
};

MediaFfmpegVideoHelper2::MediaFfmpegVideoHelper2(int type,
                                                 int srcW,
                                                 int srcH,
                                                 int dstW,
                                                 int dstH)
    : mDataType(type),
      mSrcWidth(srcW),
      mSrcHeight(srcH),
      mDstWidth(dstW),
      mDstHeight(dstH) {}

MediaFfmpegVideoHelper2::~MediaFfmpegVideoHelper2() {
    deInit();
}

static AVPixelFormat selectPixelFormat(AVCodecContext* ctx,
                                       const AVPixelFormat* pixFmts) {
    auto videoHelper = static_cast<MediaFfmpegVideoHelper2*>(ctx->opaque);
    av_assert0(videoHelper != nullptr);

    const AVPixelFormat& hwPixFmt = videoHelper->getPixFmt();
    while (*pixFmts != AV_PIX_FMT_NONE) {
        if (*pixFmts == hwPixFmt) {
            return hwPixFmt;
        }
        pixFmts++;
    }

    const char* formatName = av_get_pix_fmt_name(hwPixFmt);
    FFLOG_ERROR("The pixel format (%s) not offered", formatName);
    return AV_PIX_FMT_NONE;
}

bool MediaFfmpegVideoHelper2::aviableHwDevice(AVHWDeviceType& type,
                                              AVBufferRef** hwctx) {
    auto& m = HardwareDeviceManager::getInstance();
    if (m.tryGetDeviceContext(AV_HWDEVICE_TYPE_CUDA, hwctx)) {
        type = AV_HWDEVICE_TYPE_CUDA;
        FFLOG_INFO("Found CUDA acceleration device");
    } else if (m.tryGetDeviceContext(AV_HWDEVICE_TYPE_AMF, hwctx)) {
        type = AV_HWDEVICE_TYPE_AMF;
        FFLOG_INFO("Found AMF hardware acceleration device");
    } else {
        *hwctx = nullptr;
        type = AV_HWDEVICE_TYPE_NONE;
    }
    return type != AV_HWDEVICE_TYPE_NONE;
}

const std::string MediaFfmpegVideoHelper2::kUnsupported = "Unsupported";
MediaFfmpegVideoHelper2::CodecPair MediaFfmpegVideoHelper2::getCodecInfo(
        int dataType,
        const AVHWDeviceType type) {
    static const CodecPair sInvalidCodec{AV_CODEC_ID_NONE, kUnsupported};
    static const CodecMap sCudaCodecHashMap = {
            {8, {AV_CODEC_ID_VP8, "vp8_cuvid"}},
            {9, {AV_CODEC_ID_VP9, "vp9_cuvid"}},
            {264, {AV_CODEC_ID_H264, "h264_cuvid"}},
            {265, {AV_CODEC_ID_HEVC, "hevc_cuvid"}}};

    static const CodecMap sAmfCodecHashMap = {
            {8, {AV_CODEC_ID_VP8, kUnsupported}},
            {9, {AV_CODEC_ID_VP9, kUnsupported}},
            {264, {AV_CODEC_ID_H264, "h264_amf"}},
            {265, {AV_CODEC_ID_HEVC, "hevc_amf"}}};

    const CodecMap* codecMapPtr = nullptr;
    switch (type) {
        case AV_HWDEVICE_TYPE_CUDA:
            codecMapPtr = &sCudaCodecHashMap;
            break;
        case AV_HWDEVICE_TYPE_AMF:
            codecMapPtr = &sAmfCodecHashMap;
            break;
        default:
            return sInvalidCodec;
    }

    auto it = codecMapPtr->find(dataType);
    return (it != codecMapPtr->end()) ? it->second : sInvalidCodec;
}

void MediaFfmpegVideoHelper2::listSupportedDecoders(bool isprint) {
    void* codecIterator = nullptr;
    const AVCodec* currentCodec = nullptr;
    while (isprint && (currentCodec = av_codec_iterate(&codecIterator))) {
        if (av_codec_is_decoder(currentCodec)) {
            FFLOG_INFO("Codec decoder found: %s, long name: %s",
                       currentCodec->name, currentCodec->long_name);
        }
    }
}

bool MediaFfmpegVideoHelper2::initHwDecoder(AVCodecContext* ctx,
                                            AVBufferRef* hwDevCtx,
                                            const AVHWDeviceType type) const {
    if (av_hwdevice_ctx_create(&hwDevCtx, type, nullptr, nullptr, 0) < 0) {
        FFLOG_ERROR("Failed to create specified HW device");
        return false;
    }

    ctx->hw_device_ctx = av_buffer_ref(hwDevCtx);
    return true;
}

bool MediaFfmpegVideoHelper2::checkHwConfig(const AVCodec* codec,
                                            const AVHWDeviceType type,
                                            AVPixelFormat& pixFmt) const {
    for (int i = 0;; i++) {
        const auto config = avcodec_get_hw_config(codec, i);
        if (!config) {
            pixFmt = AV_PIX_FMT_NONE;
            FFLOG_ERROR("Decoder %s does not support device type %s",
                        codec->name, av_hwdevice_get_type_name(type));
            return false;
        }

        if (config->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX &&
            config->device_type == type) {
            pixFmt = config->pix_fmt;
            break;
        }
    }
    return true;
}

bool MediaFfmpegVideoHelper2::initSwxContext(SwsContext** swsCtx,
                                             const ImageMeta& src,
                                             const ImageMeta& dst) const {
    *swsCtx = sws_getContext(src.width, src.height, src.format, dst.width,
                             dst.height, dst.format, SWS_BICUBIC, nullptr,
                             nullptr, nullptr);
    if (*swsCtx == nullptr) {
        FFLOG_ERROR("Could not initialize the conversion context");
        return false;
    }

    return true;
}

int MediaFfmpegVideoHelper2::initVideoFrameExtBuf(AVFrame* dst,
                                                  uint8_t* src,
                                                  const ImageMeta& info) const {
    if (!dst || !src) {
        return AVERROR(EINVAL);
    }

    dst->width = info.width;
    dst->height = info.height;
    dst->format = info.format;
    return av_image_fill_arrays(dst->data, dst->linesize, src, info.format,
                                info.width, info.height, 1);
}

int MediaFfmpegVideoHelper2::initVideoFrame(AVFrame* dst,
                                            const ImageMeta& info) const {
    int ret = 0;
    AVFrame* frameTmp = nullptr;

    if (!dst) {
        return AVERROR(EINVAL);
    }

    frameTmp = av_frame_alloc();
    if (!frameTmp) {
        return AVERROR(ENOMEM);
    }

    frameTmp->width = info.width;
    frameTmp->height = info.height;
    frameTmp->format = info.format;

    ret = av_frame_get_buffer(frameTmp, 0);
    if (ret < 0) {
        goto fail;
    }

    av_frame_move_ref(dst, frameTmp);
fail:
    av_frame_free(&frameTmp);
    return ret;
}

void MediaFfmpegVideoHelper2::decodeDataPacket() {
    int ret = 0;
    ImageMeta dst{mDstWidth, mDstHeight, AV_PIX_FMT_YUV420P};

    while (true) {
        ret = avcodec_receive_frame(mCodecCtx, mHwFrame);
        if (ret == AVERROR(EAGAIN)) {
            return;
        } else if (ret == AVERROR_EOF) {
            avcodec_flush_buffers(mCodecCtx);
            return;
        } else if (ret < 0) {
            FFLOG_ERROR("Error while decoding packet");
            goto fail;
        }

        mYuvFrameData.resize(mYuvFrameSize);
        ret = initVideoFrameExtBuf(mYuvFrame, mYuvFrameData.data(), dst);
        if (ret < 0) {
            FFLOG_ERROR("Init yuv420p frame failed");
            goto fail;
        }

        if (mHwDeviceType == AV_HWDEVICE_TYPE_AMF) {
            ret = AmfCopyFrameFromGpu(mSwsCtx, mHwFrame, mYuvFrame);
            if (ret != 0) {
                goto fail;
            }
        } else if (mHwDeviceType == AV_HWDEVICE_TYPE_CUDA) {
            ret = av_hwframe_transfer_data(mNv12Frame, mHwFrame, 0);
            if (ret < 0) {
                FFLOG_ERROR("Error transferring the data to system memory");
                goto fail;
            }
            sws_scale(mSwsCtx, (const uint8_t* const*)mNv12Frame->data,
                      mNv12Frame->linesize, 0, mNv12Frame->height,
                      (uint8_t* const*)mYuvFrame->data, mYuvFrame->linesize);
        }

        av_frame_copy_props(mYuvFrame, mHwFrame);
        mSavedDecodedFrames.push_back(MediaSnapshotState::FrameInfo{
                std::move(mYuvFrameData), std::vector<uint32_t>{},
                (int)mYuvFrame->width, (int)mYuvFrame->height,
                (uint64_t)mYuvFrame->pts,
                ColorAspects{(unsigned int)mYuvFrame->color_primaries,
                             (unsigned int)mYuvFrame->color_range,
                             (unsigned int)mYuvFrame->color_trc,
                             (unsigned int)mYuvFrame->colorspace}});
    }

fail:
    if (ret < 0) {
        mIsGood = false;
    }
}

bool MediaFfmpegVideoHelper2::init() {
    av_log_set_level(AV_LOG_INFO);
    listSupportedDecoders();

    mIsGood = false;
    bool ret = aviableHwDevice(mHwDeviceType, &mHwDeviceCtx);
    FFMPEG_RETURN_IF_FALSE(ret, false,
                           "No available hardware acceleration devices");

    CodecPair codecInfo = getCodecInfo(mDataType, mHwDeviceType);
    FFMPEG_RETURN_IF_FALSE(codecInfo.second != kUnsupported, false,
                           "Current device not support data format");

    mCodec = avcodec_find_decoder_by_name(codecInfo.second.c_str());
    FFMPEG_RETURN_IF_FALSE(mCodec != nullptr, false, "Not find codec");

    mCodecCtx = avcodec_alloc_context3(mCodec);
    mCodecCtx->opaque = this;
    mCodecCtx->codec_type = AVMEDIA_TYPE_VIDEO;
    mCodecCtx->codec_id = static_cast<AVCodecID>(codecInfo.first);
    mCodecCtx->width = mSrcWidth;
    mCodecCtx->height = mSrcHeight;
    mCodecCtx->hw_device_ctx = av_buffer_ref(mHwDeviceCtx);
    FFMPEG_RETURN_IF_FALSE(mCodecCtx->hw_device_ctx, false,
                           "Hardware device reference create failed");

    int numCores = (int)std::thread::hardware_concurrency();
    mCodecCtx->thread_count = std::min(8, numCores);
    mCodecCtx->thread_type = FF_THREAD_FRAME;
    mCodecCtx->active_thread_type = FF_THREAD_FRAME;

    ret = checkHwConfig(mCodec, mHwDeviceType, mHwPixelFormat);
    FFMPEG_RETURN_IF_FALSE(ret, false, "Check hardware config failed");
    mCodecCtx->get_format = selectPixelFormat;

    int status = avcodec_open2(mCodecCtx, mCodec, 0);
    FFMPEG_RETURN_IF_FALSE(status == 0, false, "Not open codec");

    ImageMeta src{mSrcWidth, mSrcHeight, AV_PIX_FMT_NV12};
    ImageMeta dst{mDstWidth, mDstHeight, AV_PIX_FMT_YUV420P};
    ret = initSwxContext(&mSwsCtx, src, dst);
    FFMPEG_RETURN_IF_FALSE(ret, false, "Not open codec");

    mNv12Frame = av_frame_alloc();
    status = initVideoFrame(mNv12Frame, src);
    FFMPEG_RETURN_IF_FALSE(status == 0, false, "Init nv12 frame failed");

    mYuvFrameSize =
            av_image_get_buffer_size(dst.format, dst.width, dst.height, 1);
    mYuvFrame = av_frame_alloc();
    mHwFrame = av_frame_alloc();
    mDecodingPacket = av_packet_alloc();
    mIsGood = true;

    return true;
}

void MediaFfmpegVideoHelper2::decode(const uint8_t* data,
                                     size_t szBytes,
                                     uint64_t inputPts) {
    FFLOG_INFO("Decode start with size %d", (int)szBytes);
    mDecodingPacket->data = const_cast<uint8_t*>(data);
    mDecodingPacket->size = szBytes;
    mDecodingPacket->pts = inputPts;

    int ret = avcodec_send_packet(mCodecCtx, mDecodingPacket);
    if (ret < 0) {
        mIsGood = false;
        FFLOG_ERROR("Send packect to decode failed");
        return;
    }

    decodeDataPacket();
    FFLOG_INFO("Decode end with size %d", (int)szBytes);
}

void MediaFfmpegVideoHelper2::flush() {
    FFLOG_INFO("Flush start");
    int ret = avcodec_send_packet(mCodecCtx, nullptr);
    if (ret < 0) {
        mIsGood = false;
        FFLOG_ERROR("Flush packect to decode failed");
        return;
    }

    decodeDataPacket();
    FFLOG_INFO("Flush end");
}

void MediaFfmpegVideoHelper2::deInit() {
    FFLOG_INFO("DeInit start %p", this);
    mYuvFrameData.clear();

    avcodec_free_context(&mCodecCtx);
    mCodecCtx = nullptr;
    mCodec = nullptr;

    av_frame_free(&mNv12Frame);
    mNv12Frame = nullptr;
    av_frame_free(&mYuvFrame);
    mYuvFrame = nullptr;
    av_frame_free(&mHwFrame);
    mHwFrame = nullptr;
    av_packet_free(&mDecodingPacket);
    mDecodingPacket = nullptr;

    FFLOG_INFO("DeInit end");
}

}  // namespace emulation
}  // namespace android
