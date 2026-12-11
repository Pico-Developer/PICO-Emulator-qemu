// Copyright (C) 2026 ByteDance Ltd.
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//      http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.
#include "host-common/MediaCudaMvHevcVideoHelper.h"

#include <atomic>
#include <list>
#include <utility>
#include <vector>

#include "host-common/MediaCudaDriverHelper.h"
#include "host-common/YuvConverter.h"
#include "host-common/logging.h"

#define MEDIA_CUDA_MVHEVC_DEBUG 0

#if MEDIA_CUDA_MVHEVC_DEBUG
#define MVHEVC_CUDA_DPRINT(fmt, ...) \
    INFO("[mvhevc-cuda-helper] " fmt, ##__VA_ARGS__)
#else
#define MVHEVC_CUDA_DPRINT(...)
#endif

namespace android {
namespace emulation {

namespace {

constexpr int kErrorDriver = 1;
constexpr int kErrorDevice = 2;
constexpr int kErrorContext = 3;
constexpr int kErrorParser = 4;
constexpr int kErrorCaps = 5;
constexpr int kErrorFormat = 6;
constexpr int kErrorDecoder = 7;
constexpr int kErrorDecode = 8;
constexpr int kErrorDisplay = 9;
constexpr int kErrorMapping = 10;
constexpr int kErrorCopy = 11;

using ColorAspects = MediaSnapshotState::ColorAspects;

bool isSupportedVideoFormat(const CUVIDEOFORMAT* format) {
    return format != nullptr && format->codec == cudaVideoCodec_HEVC &&
           format->chroma_format == cudaVideoChromaFormat_420 &&
           format->bit_depth_luma_minus8 == 0 &&
           format->bit_depth_chroma_minus8 == 0;
}

std::atomic<int> sActiveCudaContexts{0};
std::atomic<int> sActiveContextLocks{0};
std::atomic<int> sActiveNvdecParsers{0};
std::atomic<int> sActiveNvdecDecoders{0};

static_assert(sizeof(CUVIDHEVCPICPARAMS) == 1484,
              "Unexpected CUVIDHEVCPICPARAMS layout");
static_assert(sizeof(CUVIDPICPARAMS) == 4280,
              "Unexpected CUVIDPICPARAMS layout");

}  // namespace

MediaCudaMvHevcVideoHelper::MediaCudaMvHevcVideoHelper(
        OutputTreatmentMode outputMode) {
    mIgnoreDecoderOutput = outputMode == OutputTreatmentMode::IGNORE_RESULT;
}

MediaCudaMvHevcVideoHelper::~MediaCudaMvHevcVideoHelper() {
    deInit();
}

bool MediaCudaMvHevcVideoHelper::init() {
    MVHEVC_CUDA_DPRINT("init begin this=%p", this);
    if (!releaseResources()) {
        mIsGood = false;
        mErrorCode = kErrorContext;
        return false;
    }
    mIsGood = true;
    mErrorCode = 0;
    mEndOfStream = false;

    if (!MediaCudaDriverHelper::initCudaDrivers()) {
        setError(kErrorDriver);
        return false;
    }
    if (!initializeCudaResources() || !createVideoParser()) {
        deInit();
        return false;
    }

    mInitialized = true;
    MVHEVC_CUDA_DPRINT(
            "init end this=%p success=1 contexts=%d locks=%d "
            "parsers=%d decoders=%d",
            this, sActiveCudaContexts.load(), sActiveContextLocks.load(),
            sActiveNvdecParsers.load(), sActiveNvdecDecoders.load());
    return true;
}

void MediaCudaMvHevcVideoHelper::decode(const uint8_t* frame,
                                        size_t size,
                                        uint64_t inputPts) {
    if (!mInitialized || mEndOfStream || !mIsGood || mParser == nullptr) {
        return;
    }
    CUVIDSOURCEDATAPACKET packet = {};
    packet.payload = frame;
    packet.payload_size = size;
    packet.flags = CUVID_PKT_TIMESTAMP;
    packet.timestamp = static_cast<CUvideotimestamp>(inputPts);
    if (frame == nullptr || size == 0) {
        packet.flags |= CUVID_PKT_ENDOFSTREAM;
    }

    if (cuCtxPushCurrent(mCudaContext) != CUDA_SUCCESS) {
        setError(kErrorContext);
        return;
    }
    const CUresult parseResult = cuvidParseVideoData(mParser, &packet);
    CUcontext previousContext = nullptr;
    const CUresult popResult = cuCtxPopCurrent(&previousContext);
    if (parseResult != CUDA_SUCCESS || popResult != CUDA_SUCCESS) {
        setError(popResult != CUDA_SUCCESS ? kErrorContext : kErrorDecode);
    }
}

void MediaCudaMvHevcVideoHelper::flush() {
    if (!mInitialized || mEndOfStream || !mIsGood || mParser == nullptr) {
        return;
    }

    CUVIDSOURCEDATAPACKET packet = {};
    packet.flags = CUVID_PKT_ENDOFSTREAM;
    if (cuCtxPushCurrent(mCudaContext) != CUDA_SUCCESS) {
        setError(kErrorContext);
        return;
    }
    const CUresult parseResult = cuvidParseVideoData(mParser, &packet);
    CUcontext previousContext = nullptr;
    const CUresult popResult = cuCtxPopCurrent(&previousContext);
    if (parseResult != CUDA_SUCCESS || popResult != CUDA_SUCCESS) {
        setError(popResult != CUDA_SUCCESS ? kErrorContext : kErrorDecode);
        return;
    }
    mEndOfStream = true;
}

void MediaCudaMvHevcVideoHelper::deInit() {
    releaseResources();
}

bool MediaCudaMvHevcVideoHelper::releaseResources() {
    bool resourcesReleased = true;
    MVHEVC_CUDA_DPRINT(
            "deInit begin this=%p context=%p lock=%p parser=%p "
            "decoder=%p contexts=%d locks=%d parsers=%d decoders=%d",
            this, mCudaContext, mContextLock, mParser, mDecoder,
            sActiveCudaContexts.load(), sActiveContextLocks.load(),
            sActiveNvdecParsers.load(), sActiveNvdecDecoders.load());
    clearDecodedState();

    // Parser and decoder must be destroyed while their CUDA context is current.
    const bool contextPushed = mCudaContext != nullptr &&
                               cuCtxPushCurrent(mCudaContext) == CUDA_SUCCESS;
    if (mCudaContext != nullptr && !contextPushed) {
        mErrorCode = kErrorContext;
        resourcesReleased = false;
    }
    if (contextPushed) {
        if (mParser != nullptr) {
            MVHEVC_CUDA_DPRINT(
                    "cuvidDestroyVideoParser begin this=%p parser=%p", this,
                    mParser);
            const CUresult result = cuvidDestroyVideoParser(mParser);
            MVHEVC_CUDA_DPRINT(
                    "cuvidDestroyVideoParser end this=%p parser=%p "
                    "result=%d",
                    this, mParser, result);
            if (result != CUDA_SUCCESS) {
                mErrorCode = kErrorParser;
                resourcesReleased = false;
            } else {
                mParser = nullptr;
                sActiveNvdecParsers.fetch_sub(1);
            }
        }
        if (mDecoder != nullptr) {
            MVHEVC_CUDA_DPRINT("cuvidDestroyDecoder begin this=%p decoder=%p",
                               this, mDecoder);
            const CUresult result = cuvidDestroyDecoder(mDecoder);
            MVHEVC_CUDA_DPRINT(
                    "cuvidDestroyDecoder end this=%p decoder=%p "
                    "result=%d",
                    this, mDecoder, result);
            if (result != CUDA_SUCCESS) {
                mErrorCode = kErrorDecoder;
                resourcesReleased = false;
            } else {
                mDecoder = nullptr;
                sActiveNvdecDecoders.fetch_sub(1);
            }
        }
        CUcontext previousContext = nullptr;
        if (cuCtxPopCurrent(&previousContext) != CUDA_SUCCESS) {
            mErrorCode = kErrorContext;
            resourcesReleased = false;
        }
    }

    const bool childResourcesReleased =
            mParser == nullptr && mDecoder == nullptr;
    if (!childResourcesReleased) {
        resourcesReleased = false;
    }

    if (childResourcesReleased && mContextLock != nullptr) {
        MVHEVC_CUDA_DPRINT("cuvidCtxLockDestroy begin this=%p lock=%p", this,
                           mContextLock);
        const CUresult result = cuvidCtxLockDestroy(mContextLock);
        MVHEVC_CUDA_DPRINT("cuvidCtxLockDestroy end this=%p lock=%p result=%d",
                           this, mContextLock, result);
        if (result != CUDA_SUCCESS) {
            mErrorCode = kErrorContext;
            resourcesReleased = false;
        } else {
            mContextLock = nullptr;
            sActiveContextLocks.fetch_sub(1);
        }
    }

    bool contextDestroyed = false;
    if (childResourcesReleased && mContextLock == nullptr &&
        mCudaContext != nullptr) {
        MVHEVC_CUDA_DPRINT("cuCtxDestroy begin this=%p context=%p", this,
                           mCudaContext);
        const CUresult result = cuCtxDestroy(mCudaContext);
        MVHEVC_CUDA_DPRINT("cuCtxDestroy end this=%p context=%p result=%d",
                           this, mCudaContext, result);
        if (result != CUDA_SUCCESS) {
            mErrorCode = kErrorContext;
            resourcesReleased = false;
        } else {
            mCudaContext = nullptr;
            sActiveCudaContexts.fetch_sub(1);
            contextDestroyed = true;
        }
    }

    // A successful CUDA context teardown also releases any child objects that
    // could not be destroyed explicitly.
    if (contextDestroyed && mParser != nullptr) {
        MVHEVC_CUDA_DPRINT(
                "parser released by context teardown this=%p parser=%p", this,
                mParser);
        mParser = nullptr;
        sActiveNvdecParsers.fetch_sub(1);
    }
    if (contextDestroyed && mDecoder != nullptr) {
        MVHEVC_CUDA_DPRINT(
                "decoder released by context teardown this=%p "
                "decoder=%p",
                this, mDecoder);
        mDecoder = nullptr;
        sActiveNvdecDecoders.fetch_sub(1);
    }
    mInitialized = false;
    mEndOfStream = false;
    mOutputWidth = 0;
    mOutputHeight = 0;
    mCodedWidth = 0;
    mCodedHeight = 0;
    mDisplayLeft = 0;
    mDisplayTop = 0;
    mDisplayRight = 0;
    mDisplayBottom = 0;
    mProgressiveSequence = true;
    mMappedSurfaceHeight = 0;
    mNumDecodeSurfaces = 0;
    mYuvConverter.reset();
    mLayerViewMapping = {};
    mViewMappingReady = false;
    MVHEVC_CUDA_DPRINT(
            "deInit end this=%p contexts=%d locks=%d parsers=%d "
            "decoders=%d",
            this, sActiveCudaContexts.load(), sActiveContextLocks.load(),
            sActiveNvdecParsers.load(), sActiveNvdecDecoders.load());
    return resourcesReleased && mCudaContext == nullptr &&
           mContextLock == nullptr && mParser == nullptr && mDecoder == nullptr;
}

CUresult MediaCudaMvHevcVideoHelper::copyMappedNv12ToHost(
        CUdeviceptr devicePointer,
        unsigned int pitch,
        unsigned int surfaceHeight,
        unsigned int width,
        unsigned int height,
        std::vector<uint8_t>& frame) {
    const size_t lumaSize = static_cast<size_t>(width) * height;
    frame.resize(lumaSize + lumaSize / 2);

    CUDA_MEMCPY2D copy = {};
    copy.srcMemoryType = CU_MEMORYTYPE_DEVICE;
    copy.dstMemoryType = CU_MEMORYTYPE_HOST;
    copy.srcDevice = devicePointer;
    copy.srcPitch = pitch;
    copy.dstHost = frame.data();
    copy.dstPitch = width;
    copy.WidthInBytes = width;
    copy.Height = height;
    CUresult result = cuMemcpy2D(&copy);
    if (result != CUDA_SUCCESS) {
        return result;
    }

    copy.srcDevice =
            devicePointer + static_cast<CUdeviceptr>(pitch) * surfaceHeight;
    copy.dstHost = frame.data() + lumaSize;
    copy.Height = height / 2;
    return cuMemcpy2D(&copy);
}

int MediaCudaMvHevcVideoHelper::viewIdForLayer(uint8_t layerId) const {
    for (const auto& layerView : mLayerViewMapping) {
        if (layerView.layerId == layerId) {
            return static_cast<int>(layerView.viewId);
        }
    }
    return -1;
}

void MediaCudaMvHevcVideoHelper::updateColorAspects(
        const CUVIDEOFORMAT* format) {
    mColorPrimaries = format->video_signal_description.color_primaries;
    mColorRange =
            format->video_signal_description.video_full_range_flag ? 2 : 1;
    mColorTransfer = format->video_signal_description.transfer_characteristics;
    mColorSpace = format->video_signal_description.matrix_coefficients;
}

int CUDAAPI
MediaCudaMvHevcVideoHelper::handleVideoSequenceProc(void* userData,
                                                    CUVIDEOFORMAT* format) {
    return static_cast<MediaCudaMvHevcVideoHelper*>(userData)
            ->handleVideoSequence(format);
}

int CUDAAPI
MediaCudaMvHevcVideoHelper::handlePictureDecodeProc(void* userData,
                                                    CUVIDPICPARAMS* params) {
    return static_cast<MediaCudaMvHevcVideoHelper*>(userData)
            ->handlePictureDecode(params);
}

int CUDAAPI MediaCudaMvHevcVideoHelper::handlePictureDisplayProc(
        void* userData,
        CUVIDPARSERDISPINFO* info) {
    return static_cast<MediaCudaMvHevcVideoHelper*>(userData)
            ->handlePictureDisplay(info);
}

int MediaCudaMvHevcVideoHelper::handleVideoSequence(CUVIDEOFORMAT* format) {
    // This callback validates the sequence and creates the decoder surface
    // configuration used by subsequent picture callbacks.
    if (!isSupportedVideoFormat(format)) {
        setError(kErrorFormat);
        return 0;
    }

    CUVIDDECODECAPS caps = {};
    caps.eCodecType = format->codec;
    caps.eChromaFormat = format->chroma_format;
    caps.nBitDepthMinus8 = format->bit_depth_luma_minus8;

    if (cuCtxPushCurrent(mCudaContext) != CUDA_SUCCESS) {
        setError(kErrorCaps);
        return 0;
    }
    const CUresult capsResult = cuvidGetDecoderCaps(&caps);
    CUcontext previousContext = nullptr;
    const CUresult capsPopResult = cuCtxPopCurrent(&previousContext);
    if (capsResult != CUDA_SUCCESS || capsPopResult != CUDA_SUCCESS ||
        !caps.bIsSupported || format->coded_width > caps.nMaxWidth ||
        format->coded_height > caps.nMaxHeight ||
        (static_cast<uint64_t>(format->coded_width) * format->coded_height) /
                        256 >
                caps.nMaxMBCount) {
        setError(kErrorCaps);
        return 0;
    }

    const int displayWidth =
            format->display_area.right - format->display_area.left;
    const int displayHeight =
            format->display_area.bottom - format->display_area.top;
    if (displayWidth <= 0 || displayHeight <= 0 || (displayWidth & 1) != 0 ||
        (displayHeight & 1) != 0) {
        setError(kErrorFormat);
        return 0;
    }
    const unsigned int outputWidth = static_cast<unsigned int>(displayWidth);
    const unsigned int outputHeight = static_cast<unsigned int>(displayHeight);

    const unsigned int requestedSurfaces = kDefaultDecodeSurfaces;
    const bool sameSequence =
            mDecoder != nullptr && mCodedWidth == format->coded_width &&
            mCodedHeight == format->coded_height &&
            mDisplayLeft == format->display_area.left &&
            mDisplayTop == format->display_area.top &&
            mDisplayRight == format->display_area.right &&
            mDisplayBottom == format->display_area.bottom &&
            mProgressiveSequence == (format->progressive_sequence != 0) &&
            mOutputWidth == outputWidth && mOutputHeight == outputHeight &&
            mNumDecodeSurfaces >= requestedSurfaces;
    if (sameSequence) {
        // VUI color signaling can change without changing the decoder
        // dimensions, so refresh it even when the decoder is reused.
        updateColorAspects(format);
        return static_cast<int>(mNumDecodeSurfaces);
    }

    CUVIDDECODECREATEINFO createInfo = {};
    createInfo.CodecType = format->codec;
    createInfo.ChromaFormat = format->chroma_format;
    createInfo.OutputFormat = cudaVideoSurfaceFormat_NV12;
    createInfo.bitDepthMinus8 = format->bit_depth_luma_minus8;
    createInfo.DeinterlaceMode = format->progressive_sequence
                                         ? cudaVideoDeinterlaceMode_Weave
                                         : cudaVideoDeinterlaceMode_Adaptive;
    createInfo.ulNumDecodeSurfaces = requestedSurfaces;
    createInfo.ulNumOutputSurfaces = 1;
    createInfo.ulCreationFlags = cudaVideoCreate_PreferCUVID;
    createInfo.vidLock = mContextLock;
    createInfo.ulWidth = format->coded_width;
    createInfo.ulHeight = format->coded_height;
    createInfo.display_area.left = format->display_area.left;
    createInfo.display_area.top = format->display_area.top;
    createInfo.display_area.right = format->display_area.right;
    createInfo.display_area.bottom = format->display_area.bottom;
    createInfo.ulTargetWidth = outputWidth;
    createInfo.ulTargetHeight = outputHeight;
    createInfo.target_rect.right = outputWidth;
    createInfo.target_rect.bottom = outputHeight;

    if (cuCtxPushCurrent(mCudaContext) != CUDA_SUCCESS) {
        setError(kErrorDecoder);
        return 0;
    }
    if (mDecoder != nullptr) {
        MVHEVC_CUDA_DPRINT("sequence replaces decoder begin this=%p decoder=%p",
                           this, mDecoder);
        const CUresult result = cuvidDestroyDecoder(mDecoder);
        MVHEVC_CUDA_DPRINT(
                "sequence replaces decoder end this=%p decoder=%p "
                "result=%d",
                this, mDecoder, result);
        if (result != CUDA_SUCCESS) {
            setError(kErrorDecoder);
            CUcontext previousContext = nullptr;
            if (cuCtxPopCurrent(&previousContext) != CUDA_SUCCESS) {
                setError(kErrorContext);
            }
            return 0;
        }
        mDecoder = nullptr;
        sActiveNvdecDecoders.fetch_sub(1);
    }
    MVHEVC_CUDA_DPRINT(
            "cuvidCreateDecoder begin this=%p surfaces=%u "
            "coded=%ux%u output=%ux%u",
            this, requestedSurfaces, format->coded_width, format->coded_height,
            outputWidth, outputHeight);
    const CUresult decoderResult = cuvidCreateDecoder(&mDecoder, &createInfo);
    MVHEVC_CUDA_DPRINT("cuvidCreateDecoder end this=%p decoder=%p result=%d",
                       this, mDecoder, decoderResult);
    if (decoderResult == CUDA_SUCCESS && mDecoder != nullptr) {
        sActiveNvdecDecoders.fetch_add(1);
    }
    CUcontext previousDecoderContext = nullptr;
    const CUresult decoderPopResult = cuCtxPopCurrent(&previousDecoderContext);
    if (decoderResult != CUDA_SUCCESS || mDecoder == nullptr ||
        decoderPopResult != CUDA_SUCCESS) {
        setError(decoderPopResult != CUDA_SUCCESS ? kErrorContext
                                                  : kErrorDecoder);
        return 0;
    }

    // Frames from the previous sequence must not be paired with frames from
    // the new decoder configuration.
    clearDecodedState();
    mOutputWidth = outputWidth;
    mOutputHeight = outputHeight;
    mCodedWidth = format->coded_width;
    mCodedHeight = format->coded_height;
    mDisplayLeft = format->display_area.left;
    mDisplayTop = format->display_area.top;
    mDisplayRight = format->display_area.right;
    mDisplayBottom = format->display_area.bottom;
    mProgressiveSequence = format->progressive_sequence != 0;
    mMappedSurfaceHeight = outputHeight;
    mNumDecodeSurfaces = requestedSurfaces;
    mYuvConverter = std::make_unique<YuvConverter<uint8_t>>(outputWidth,
                                                            outputHeight);
    updateColorAspects(format);
    return static_cast<int>(mNumDecodeSurfaces);
}

int MediaCudaMvHevcVideoHelper::handlePictureDecode(CUVIDPICPARAMS* params) {
    if (params == nullptr || mDecoder == nullptr || !mIsGood) {
        return 0;
    }

    const CUVIDHEVCPICPARAMS& hevc = params->CodecSpecific.hevc;
    // The CUDA decoder exposes nuh_layer_id here. The VPS parser maps it to
    // the standard view_id parsed from the VPS.
    if (hevc.mv_hevc_enable == 0 || !mViewMappingReady) {
        setError(kErrorFormat);
        return 0;
    }

    const uint8_t layerId = hevc.nuh_layer_id;
    const int viewId = viewIdForLayer(layerId);
    if (viewId < 0) {
        setError(kErrorFormat);
        return 0;
    }
    if (params->CurrPicIdx < 0 ||
        static_cast<unsigned int>(params->CurrPicIdx) >= mNumDecodeSurfaces) {
        setError(kErrorFormat);
        return 0;
    }

    // Queue metadata before decoding because the display callback reports
    // only the recycled surface index, not the original picture parameters.
    auto& metadataQueue = mMetadataBySurfaceIndex[params->CurrPicIdx];
    metadataQueue.push_back(PictureMetadata{viewId});

    if (cuvidDecodePicture(mDecoder, params) != CUDA_SUCCESS) {
        if (!metadataQueue.empty()) {
            metadataQueue.pop_back();
        }
        setError(kErrorDecode);
        return 0;
    }
    return 1;
}

int MediaCudaMvHevcVideoHelper::handlePictureDisplay(
        CUVIDPARSERDISPINFO* info) {
    if (info == nullptr || mDecoder == nullptr || !mIsGood) {
        return 0;
    }

    // Match the display callback to the oldest picture submitted to this
    // surface. Surface indices are reused by NVDEC.
    PictureMetadata metadata;
    if (info->picture_index < 0 ||
        static_cast<unsigned int>(info->picture_index) >= mNumDecodeSurfaces) {
        setError(kErrorDisplay);
        return 0;
    }
    auto& metadataQueue = mMetadataBySurfaceIndex[info->picture_index];
    if (metadataQueue.empty()) {
        setError(kErrorDisplay);
        return 0;
    }
    metadata = metadataQueue.front();
    metadataQueue.pop_front();
    if (metadata.viewId < 0) {
        setError(kErrorDisplay);
        return 0;
    }
    if (mIgnoreDecoderOutput) {
        return 1;
    }

    CUVIDPROCPARAMS processParams = {};
    processParams.progressive_frame = info->progressive_frame;
    processParams.top_field_first = info->top_field_first;
    processParams.second_field = info->repeat_first_field + 1;
    processParams.unpaired_field = info->repeat_first_field < 0;

    if (cuCtxPushCurrent(mCudaContext) != CUDA_SUCCESS) {
        setError(kErrorMapping);
        return 0;
    }

    CUdeviceptr devicePointer = 0;
    unsigned int pitch = 0;
    // The mapped frame must be unmapped before the CUDA context is popped.
    CUresult result =
            cuvidMapVideoFrame(mDecoder, info->picture_index, &devicePointer,
                               &pitch, &processParams);
    if (result != CUDA_SUCCESS) {
        CUcontext previousContext = nullptr;
        const CUresult popResult = cuCtxPopCurrent(&previousContext);
        if (popResult != CUDA_SUCCESS) {
            setError(kErrorContext);
            return 0;
        }
        setError(kErrorMapping);
        return 0;
    }

    std::vector<uint8_t> frame;
    // NVDEC returns NV12: copy Y and UV to host, then convert to I420.
    result = copyMappedNv12ToHost(devicePointer, pitch, mMappedSurfaceHeight,
                                  mOutputWidth, mOutputHeight, frame);

    const CUresult unmapResult = cuvidUnmapVideoFrame(mDecoder, devicePointer);
    CUcontext previousContext = nullptr;
    const CUresult popResult = cuCtxPopCurrent(&previousContext);
    if (result != CUDA_SUCCESS || unmapResult != CUDA_SUCCESS ||
        popResult != CUDA_SUCCESS) {
        setError(kErrorCopy);
        return 0;
    }

    if (mYuvConverter == nullptr) {
        mYuvConverter = std::make_unique<YuvConverter<uint8_t>>(
                mOutputWidth, mOutputHeight);
    }
    mYuvConverter->UVInterleavedToPlanar(frame.data());
    mSavedDecodedFrames.push_back(MediaSnapshotState::FrameInfo{
            std::move(frame), std::vector<uint64_t>{},
            static_cast<int>(mOutputWidth), static_cast<int>(mOutputHeight),
            static_cast<uint64_t>(info->timestamp),
            ColorAspects{mColorPrimaries, mColorRange, mColorTransfer,
                         mColorSpace},
            metadata.viewId});
    return 1;
}

bool MediaCudaMvHevcVideoHelper::initializeCudaResources() {
    CUdevice device = 0;
    if (cuDeviceGet(&device, 0) != CUDA_SUCCESS) {
        setError(kErrorDevice);
        return false;
    }
    MVHEVC_CUDA_DPRINT("cuCtxCreate begin this=%p device=%d", this, device);
    const CUresult contextResult = cuCtxCreate(&mCudaContext, 0, device);
    MVHEVC_CUDA_DPRINT("cuCtxCreate end this=%p context=%p result=%d", this,
                       mCudaContext, contextResult);
    if (contextResult != CUDA_SUCCESS) {
        setError(kErrorContext);
        return false;
    }
    sActiveCudaContexts.fetch_add(1);
    MVHEVC_CUDA_DPRINT("cuvidCtxLockCreate begin this=%p context=%p", this,
                       mCudaContext);
    const CUresult lockResult = cuvidCtxLockCreate(&mContextLock, mCudaContext);
    MVHEVC_CUDA_DPRINT("cuvidCtxLockCreate end this=%p lock=%p result=%d", this,
                       mContextLock, lockResult);
    if (lockResult == CUDA_SUCCESS && mContextLock != nullptr) {
        sActiveContextLocks.fetch_add(1);
    }
    CUcontext previousContext = nullptr;
    const CUresult popResult = cuCtxPopCurrent(&previousContext);
    if (lockResult != CUDA_SUCCESS || mContextLock == nullptr ||
        popResult != CUDA_SUCCESS) {
        if (mContextLock != nullptr) {
            cuvidCtxLockDestroy(mContextLock);
            mContextLock = nullptr;
            sActiveContextLocks.fetch_sub(1);
        }
        cuCtxDestroy(mCudaContext);
        mCudaContext = nullptr;
        sActiveCudaContexts.fetch_sub(1);
        setError(kErrorContext);
        return false;
    }
    return true;
}

bool MediaCudaMvHevcVideoHelper::createVideoParser() {
    CUVIDPARSERPARAMS params = {};
    params.CodecType = cudaVideoCodec_HEVC;
    params.ulMaxNumDecodeSurfaces = 1;
    // Zero display delay favors low latency over parser/display throughput.
    params.ulMaxDisplayDelay = 0;
    params.pUserData = this;
    params.pfnSequenceCallback = handleVideoSequenceProc;
    params.pfnDecodePicture = handlePictureDecodeProc;
    params.pfnDisplayPicture = handlePictureDisplayProc;
    MVHEVC_CUDA_DPRINT("cuvidCreateVideoParser begin this=%p", this);
    if (cuCtxPushCurrent(mCudaContext) != CUDA_SUCCESS) {
        setError(kErrorContext);
        return false;
    }
    const CUresult parserResult = cuvidCreateVideoParser(&mParser, &params);
    MVHEVC_CUDA_DPRINT("cuvidCreateVideoParser end this=%p parser=%p result=%d",
                       this, mParser, parserResult);
    if (parserResult == CUDA_SUCCESS && mParser != nullptr) {
        sActiveNvdecParsers.fetch_add(1);
    }
    CUcontext previousContext = nullptr;
    const CUresult popResult = cuCtxPopCurrent(&previousContext);
    if (parserResult != CUDA_SUCCESS || mParser == nullptr ||
        popResult != CUDA_SUCCESS) {
        setError(popResult != CUDA_SUCCESS ? kErrorContext : kErrorParser);
        return false;
    }
    return true;
}

void MediaCudaMvHevcVideoHelper::setError(int errorCode) {
    if (!mIsGood) {
        return;
    }
    mErrorCode = errorCode;
    mIsGood = false;
}

void MediaCudaMvHevcVideoHelper::clearDecodedState() {
    mSavedDecodedFrames.clear();
    for (auto& metadataQueue : mMetadataBySurfaceIndex) {
        metadataQueue.clear();
    }
}

}  // namespace emulation
}  // namespace android
