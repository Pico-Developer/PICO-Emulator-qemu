// Copyright (C) 2026 ByteDance Ltd.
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

#include "android/emulation/MediaMvHevcDecoderGeneric.h"
#include "android/base/system/System.h"
#include "android/emulation/MvHevcNaluParser.h"
#include "android/emulation/MvHevcPingInfoParser.h"
#include "host-common/MediaFfmpegVideoHelper.h"

#ifndef __APPLE__
// For Linux and Windows, CUVID may be available.
#include "host-common/MediaCudaDriverHelper.h"
#include "host-common/MediaCudaMvHevcVideoHelper.h"
#else
#include "android/emulation/MediaVideoToolBoxMvHevcVideoHelper.h"
#endif

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <limits>

#ifndef MEDIA_MVHEVC_DEBUG
#define MEDIA_MVHEVC_DEBUG 0
#endif

#if MEDIA_MVHEVC_DEBUG
#define MVHEVC_DPRINT(fmt, ...)                                    \
    fprintf(stderr, "mvhevc-dec-generic: %s:%d " fmt "\n", __func__, \
            __LINE__, ##__VA_ARGS__);
#else
#define MVHEVC_DPRINT(fmt, ...)
#endif

namespace android {
namespace emulation {

namespace {

constexpr uint32_t kMvHevcSnapshotMagic = 0x4d564843;  // "MVHC"
constexpr uint32_t kMvHevcSnapshotFormatVersion = 8;
constexpr int kMvHevcFfmpegCodecId = 266;
constexpr int kDefaultFfmpegDecodeThreads = 2;
constexpr size_t kMaxSnapshotFrameBytes = 8192U * 8192U * 3U / 2U;

bool canUseCudaDecoder() {
#ifndef __APPLE__
    const bool cudaEnabled =
            android::base::System::getEnvironmentVariable(
                    "ANDROID_EMU_MEDIA_DECODER_CUDA_HEVC") != "0";
    if (!cudaEnabled) {
        MVHEVC_DPRINT(
                "CUDA decoder disabled via "
                "ANDROID_EMU_MEDIA_DECODER_CUDA_HEVC=0");
        return false;
    }

    if (MediaCudaDriverHelper::initCudaDrivers()) {
        return true;
    }

    MVHEVC_DPRINT("CUDA driver init failed");
    return false;
#else
    return false;
#endif
}

};  // end namespace

MediaMvHevcDecoderGeneric::MediaMvHevcDecoderGeneric(uint64_t id) : mId(id) {
    MVHEVC_DPRINT("allocated MediaMvHevcDecoderGeneric %p", this);
}

MediaMvHevcDecoderGeneric::~MediaMvHevcDecoderGeneric() {
    MVHEVC_DPRINT("destroyed MediaMvHevcDecoderGeneric %p", this);
    destroyHevcContext();
}

bool MediaMvHevcDecoderGeneric::isReady() const {
    return mState == State::kActive && !mDecoderError && !mMvFrameError &&
           (mHwVideoHelper != nullptr || mVideoHelper != nullptr);
}

bool MediaMvHevcDecoderGeneric::applyLayerViewMappingToHardwareDecoder(
        const std::array<MvHevcNaluParser::MvHevcLayerView, 2>& mapping) {
    if (mHwVideoHelper == nullptr) {
        return true;
    }
#ifndef __APPLE__
    auto* cudaHelper =
            static_cast<MediaCudaMvHevcVideoHelper*>(mHwVideoHelper.get());
    return cudaHelper->setLayerViewMapping(mapping);
#else
    auto* vtbHelper = static_cast<MediaVideoToolBoxMvHevcVideoHelper*>(
            mHwVideoHelper.get());
    return vtbHelper->setLayerViewMapping(mapping);
#endif
}

void MediaMvHevcDecoderGeneric::resetStreamMetadataState() {
    mViewMappingReady = false;
    mTdrdiReady = false;
    mMetadataPendingBytes = 0;
    mMetadataPendingPackets = 0;
    mLayerViewMapping = {};
    mTdrdiViewPair = {};
    mLeftViewId = -1;
    mRightViewId = -1;
    mMetadataPtr.reset();
    mNeedsDecoderWarmupAfterRestore = false;
    mSnapshotFramesToDiscard.clear();
}

void MediaMvHevcDecoderGeneric::destroyDecoderHelpers() {
    if (mHwVideoHelper != nullptr) {
        mHwVideoHelper->deInit();
        mHwVideoHelper.reset();
    }
    if (mVideoHelper != nullptr) {
        mVideoHelper->deInit();
        mVideoHelper.reset();
    }
    if (mSwVideoHelper != nullptr) {
        mSwVideoHelper->deInit();
        mSwVideoHelper.reset();
    }
}

void MediaMvHevcDecoderGeneric::initHevcContext(void* ptr) {
    MvHevcPingInfoParser::InitContextParam param{};
    if (!MvHevcPingInfoParser::parseInitContextParams(ptr, &param)) {
        mState = State::kFatal;
        mDecoderError = true;
        return;
    }
    initHevcContextInternal(param.width, param.height, param.outputWidth,
                            param.outputHeight, param.outputPixelFormat);
}

void MediaMvHevcDecoderGeneric::initHevcContextInternal(
        uint32_t width,
        uint32_t height,
        uint32_t outputWidth,
        uint32_t outputHeight,
        PixelFormat outputPixelFormat) {
    MVHEVC_DPRINT("%s(%ux%u -> %ux%u pixfmt=%u)", __func__, width, height,
                  outputWidth, outputHeight,
                  static_cast<uint8_t>(outputPixelFormat));
    mWidth = width;
    mHeight = height;
    mOutputWidth = outputWidth;
    mOutputHeight = outputHeight;
    mOutPixFmt = outputPixelFormat;
    mDecoderError = false;
    mMvFrameError = false;
    resetStreamMetadataState();
    mSnapshotHelper = std::make_unique<MediaSnapshotHelper>(
            MediaSnapshotHelper::CodecType::MVHEVC);

    if (!initMultiviewDecoder()) {
        mDecoderError = true;
        mState = State::kFatal;
    }
}

bool MediaMvHevcDecoderGeneric::createAndInitSoftVideoHelper() {
    auto ffmpegHelper = std::make_unique<MediaFfmpegVideoHelper>(
            kMvHevcFfmpegCodecId, kDefaultFfmpegDecodeThreads);
    if (!ffmpegHelper->init()) {
        return false;
    }
    mSwVideoHelper = std::move(ffmpegHelper);
    return true;
}

bool MediaMvHevcDecoderGeneric::initMultiviewDecoder() {
    mTrialPeriod = false;

#ifndef __APPLE__
    // Honor the explicit CUDA disable knob and avoid constructing the helper
    // when driver probing has already failed.
    if (canUseCudaDecoder()) {
        auto hardwareDecoder = std::make_unique<MediaCudaMvHevcVideoHelper>(
                MediaCudaMvHevcVideoHelper::OutputTreatmentMode::SAVE_RESULT);
        if (hardwareDecoder->init()) {
            mHwVideoHelper = std::move(hardwareDecoder);
            mTrialPeriod = true;
            MVHEVC_DPRINT("Successfully created MV-HEVC CUDA decoder context");
            return true;
        }
        MVHEVC_DPRINT(
                "MV-HEVC CUDA decoder init failed, falling back to "
                "software");
    }
#else
    const bool isVtbAllowed = android::base::System::getEnvironmentVariable(
                                      "ANDROID_EMU_MEDIA_DECODER_VTB") != "0";
    const bool stereoSupported = VTIsStereoMVHEVCDecodeSupported();
    if (isVtbAllowed && stereoSupported) {
        auto hardwareDecoder =
                std::make_unique<MediaVideoToolBoxMvHevcVideoHelper>(
                        mOutputWidth, mOutputHeight,
                        MediaVideoToolBoxMvHevcVideoHelper::
                                OutputTreatmentMode::SAVE_RESULT);
        if (hardwareDecoder->init()) {
            mHwVideoHelper = std::move(hardwareDecoder);
            mTrialPeriod = true;
            MVHEVC_DPRINT(
                    "Successfully created MV-HEVC VideoToolbox decoder "
                    "context storage=byte_buffer");
            return true;
        }
    }
    MVHEVC_DPRINT(
            "MV-HEVC VideoToolbox decoder unavailable, falling back to "
            "software");
#endif

    mHwVideoHelper.reset();
    if (!createAndInitSoftVideoHelper()) {
        return false;
    }
    mVideoHelper = std::move(mSwVideoHelper);
    MVHEVC_DPRINT("Successfully created MV-HEVC software decoder context");
    return true;
}

MediaVideoHelper* MediaMvHevcDecoderGeneric::activeVideoHelper() const {
    if (mHwVideoHelper != nullptr) {
        return mHwVideoHelper.get();
    }
    return mVideoHelper.get();
}

bool MediaMvHevcDecoderGeneric::needsVtbWarmupAfterSnapshotRestore() const {
#ifdef __APPLE__
    return mHwVideoHelper != nullptr;
#else
    return false;
#endif
}

void MediaMvHevcDecoderGeneric::discardAllDecodedFrames() {
    MediaVideoHelper* helper = activeVideoHelper();
    while (helper != nullptr) {
        MediaSnapshotState::FrameInfo discarded;
        if (!helper->receiveFrame(&discarded)) {
            return;
        }
        releaseFrameTexture(&discarded);
        helper = activeVideoHelper();
    }
}

bool MediaMvHevcDecoderGeneric::warmUpDecoderAfterSnapshotRestore(
        size_t packetIndex) {
    if (!mNeedsDecoderWarmupAfterRestore) {
        return true;
    }
    mNeedsDecoderWarmupAfterRestore = false;

    MediaVideoHelper* helper = activeVideoHelper();
    if (helper == nullptr || packetIndex == 0) {
        return !mDecoderError && !mMvFrameError;
    }

    const bool wasIgnoring = helper->ignoringDecodedFrames();
    helper->setIgnoreDecodedFrames();
    mSnapshotHelper->replayMvHevcBefore(
            packetIndex,
            [this](uint8_t* data, size_t len, uint64_t pts,
                   size_t replayPacketIndex) {
                decodeFrameInternal(data, len, pts, replayPacketIndex);
                discardAllDecodedFrames();
            });
    helper = activeVideoHelper();
    if (helper != nullptr) {
        if (wasIgnoring) {
            helper->setIgnoreDecodedFrames();
        } else {
            helper->setSaveDecodedFrames();
        }
    }
    return !mDecoderError && !mMvFrameError;
}

bool MediaMvHevcDecoderGeneric::drainDecoder() {
    if (mHwVideoHelper) {
        mHwVideoHelper->flush();
    } else if (mVideoHelper) {
        mVideoHelper->flush();
    }
    fetchAllFrames();
    if (!promoteReadyStereoPairs(/*force=*/true)) {
        return false;
    }
    const bool helperGood =
            mHwVideoHelper ? mHwVideoHelper->good()
                           : (mVideoHelper ? mVideoHelper->good() : false);
    return !mDecoderError && !mMvFrameError && helperGood;
}

void MediaMvHevcDecoderGeneric::clearQueuedFrames() {
    while (mSnapshotHelper != nullptr &&
           mSnapshotHelper->frontFrame() != nullptr) {
        discardFrontFrame();
    }
    clearPendingStereoFrames();
}

size_t MediaMvHevcDecoderGeneric::readyStereoPairCount() const {
    return mSnapshotHelper == nullptr ? 0 : mSnapshotHelper->frameCount() / 2;
}

void MediaMvHevcDecoderGeneric::clearPendingStereoFrames() {
    for (auto& entry : mPendingStereoFrames) {
        for (StereoFramePair& pair : entry.second) {
            if (pair.left) {
                releaseFrameTexture(&*pair.left);
            }
            if (pair.right) {
                releaseFrameTexture(&*pair.right);
            }
        }
    }
    mPendingStereoFrames.clear();
}

void MediaMvHevcDecoderGeneric::appendBackendPendingFramesForSave(
        PendingStereoFrames* pendingStereoFrames) const {
    if (pendingStereoFrames == nullptr) {
        return;
    }

#ifdef __APPLE__
    if (mHwVideoHelper != nullptr) {
        const auto* vtbHelper =
                static_cast<const MediaVideoToolBoxMvHevcVideoHelper*>(
                        mHwVideoHelper.get());
        for (const auto& frame : vtbHelper->copyReorderWindowFrames()) {
            auto& pairs = (*pendingStereoFrames)[frame.pts];
            bool appended = false;
            for (StereoFramePair& pair : pairs) {
                if (frame.view_id == mLeftViewId && !pair.left) {
                    pair.left = frame;
                    appended = true;
                    break;
                }
                if (frame.view_id == mRightViewId && !pair.right) {
                    pair.right = frame;
                    appended = true;
                    break;
                }
            }
            if (appended) {
                continue;
            }
            StereoFramePair pair;
            if (frame.view_id == mLeftViewId) {
                pair.left = frame;
            } else if (frame.view_id == mRightViewId) {
                pair.right = frame;
            } else {
                continue;
            }
            pairs.push_back(std::move(pair));
        }
    }
#endif
}

size_t MediaMvHevcDecoderGeneric::pendingStereoPairCount() const {
    size_t count = 0;
    for (const auto& entry : mPendingStereoFrames) {
        count += entry.second.size();
    }
    return count;
}

bool MediaMvHevcDecoderGeneric::hasOnlyCompletePendingStereoPairs() const {
    for (const auto& entry : mPendingStereoFrames) {
        for (const StereoFramePair& pair : entry.second) {
            if (!pair.left || !pair.right) {
                return false;
            }
        }
    }
    return true;
}

bool MediaMvHevcDecoderGeneric::promoteReadyStereoPairs(bool force) {
    while (readyStereoPairCount() < kMaxReadyStereoPairCount &&
           !mPendingStereoFrames.empty()) {
        auto iter = mPendingStereoFrames.begin();
        StereoFramePairs& pairs = iter->second;
        StereoFramePair& pair = pairs.front();
        if (!pair.left || !pair.right) {
            if (force) {
                MVHEVC_DPRINT("drain completed with a missing MV-HEVC eye");
                clearPendingStereoFrames();
                mMvFrameError = true;
            }
            return !mMvFrameError;
        }
        if (!force &&
            mPendingStereoFrames.size() <= kMaxPendingStereoTimestampCount &&
            pendingStereoPairCount() <= kMaxPendingStereoPairCount) {
            return true;
        }

        mSnapshotHelper->saveDecodedFrame(std::move(*pair.left));
        mSnapshotHelper->saveDecodedFrame(std::move(*pair.right));
        pairs.pop_front();
        if (pairs.empty()) {
            mPendingStereoFrames.erase(iter);
        }
    }
    return true;
}

void MediaMvHevcDecoderGeneric::stageDecodedFrame(
        MediaSnapshotState::FrameInfo frame) {
    if (mLeftViewId < 0 || mRightViewId < 0 ||
        (frame.view_id != mLeftViewId && frame.view_id != mRightViewId)) {
        MVHEVC_DPRINT("MV-HEVC backend returned invalid view_id=%d",
                      frame.view_id);
        releaseFrameTexture(&frame);
        mMvFrameError = true;
        return;
    }
    StereoFramePairs& pairs = mPendingStereoFrames[frame.pts];
    const bool isLeft = frame.view_id == mLeftViewId;
    for (StereoFramePair& pair : pairs) {
        std::optional<MediaSnapshotState::FrameInfo>& eye =
                isLeft ? pair.left : pair.right;
        if (!eye) {
            eye = std::move(frame);
            promoteReadyStereoPairs(/*force=*/false);
            return;
        }
    }

    StereoFramePair pair;
    std::optional<MediaSnapshotState::FrameInfo>& eye =
            isLeft ? pair.left : pair.right;
    eye = std::move(frame);
    pairs.push_back(std::move(pair));
    promoteReadyStereoPairs(/*force=*/false);

    if (mPendingStereoFrames.size() > kMaxPendingStereoTimestampCount ||
        pendingStereoPairCount() > kMaxPendingStereoPairCount) {
        // Keep a small reorder window because VT callbacks can arrive out of
        // PTS order. Once it is exceeded, the oldest entry must be a complete
        // pair; otherwise a missing eye would become permanent backpressure.
        if (!promoteReadyStereoPairs(/*force=*/false)) {
            mMvFrameError = true;
        }
        if (mPendingStereoFrames.size() > kMaxPendingStereoTimestampCount ||
            pendingStereoPairCount() > kMaxPendingStereoPairCount) {
            MVHEVC_DPRINT(
                    "pending overflow pts=%llu view=%d timestamps=%zu "
                    "pairs=%zu",
                    static_cast<unsigned long long>(frame.pts), frame.view_id,
                    mPendingStereoFrames.size(), pendingStereoPairCount());
            clearPendingStereoFrames();
            mMvFrameError = true;
        }
    }
}

void MediaMvHevcDecoderGeneric::savePendingStereoFrames(
        base::Stream* stream) const {
    // GPU texture handles are process-local. The existing packet replay path
    // recreates them on load, so only CPU frame bytes and frame metadata are
    // serialized here.
    const auto saveFrame =
            [stream](const MediaSnapshotState::FrameInfo& frame) {
                stream->putBe32(static_cast<uint32_t>(frame.data.size()));
                if (!frame.data.empty()) {
                    stream->write(frame.data.data(), frame.data.size());
                }
                stream->putBe32(static_cast<uint32_t>(frame.width));
                stream->putBe32(static_cast<uint32_t>(frame.height));
                stream->putBe64(frame.pts);
                stream->putBe32(frame.color.primaries);
                stream->putBe32(frame.color.range);
                stream->putBe32(frame.color.transfer);
                stream->putBe32(frame.color.space);
                stream->putBe32(static_cast<uint32_t>(frame.view_id));
            };

    PendingStereoFrames serializedStereoFrames = mPendingStereoFrames;
    appendBackendPendingFramesForSave(&serializedStereoFrames);

    while (serializedStereoFrames.size() > kMaxPendingStereoTimestampCount) {
        auto last = std::prev(serializedStereoFrames.end());
        serializedStereoFrames.erase(last);
    }

    stream->putBe32(static_cast<uint32_t>(serializedStereoFrames.size()));
    for (const auto& entry : serializedStereoFrames) {
        stream->putBe64(entry.first);
        stream->putBe32(static_cast<uint32_t>(entry.second.size()));
        for (const StereoFramePair& pair : entry.second) {
            stream->putBe32(pair.left.has_value());
            if (pair.left) {
                saveFrame(*pair.left);
            }
            stream->putBe32(pair.right.has_value());
            if (pair.right) {
                saveFrame(*pair.right);
            }
        }
    }
}

bool MediaMvHevcDecoderGeneric::loadPendingStereoFrames(
        base::Stream* stream,
        PendingStereoFrames* pendingStereoFrames) {
    if (stream == nullptr || pendingStereoFrames == nullptr) {
        return false;
    }

    const auto loadFrame = [stream](MediaSnapshotState::FrameInfo* frame) {
        if (frame == nullptr) {
            return false;
        }
        const uint32_t dataSize = stream->getBe32();
        if (dataSize > kMaxSnapshotFrameBytes) {
            return false;
        }
        frame->data.resize(dataSize);
        if (dataSize != 0 && stream->read(frame->data.data(), dataSize) !=
                                     static_cast<ssize_t>(dataSize)) {
            return false;
        }
        frame->width = static_cast<int32_t>(stream->getBe32());
        frame->height = static_cast<int32_t>(stream->getBe32());
        frame->pts = stream->getBe64();
        frame->color.primaries = stream->getBe32();
        frame->color.range = stream->getBe32();
        frame->color.transfer = stream->getBe32();
        frame->color.space = stream->getBe32();
        frame->view_id = static_cast<int32_t>(stream->getBe32());
        if (frame->width <= 0 || frame->height <= 0 || frame->width > 8192 ||
            frame->height > 8192 || (frame->width & 1) != 0 ||
            (frame->height & 1) != 0) {
            return false;
        }
        const size_t expectedI420Bytes =
                static_cast<size_t>(frame->width) * frame->height * 3 / 2;
        return frame->data.empty() || frame->data.size() == expectedI420Bytes;
    };

    const uint32_t count = stream->getBe32();
    if (count > kMaxPendingStereoTimestampCount) {
        return false;
    }
    PendingStereoFrames loadedStereoFrames;
    size_t totalPairCount = 0;
    for (uint32_t index = 0; index < count; ++index) {
        const uint64_t pts = stream->getBe64();
        const uint32_t pairCount = stream->getBe32();
        if (pairCount == 0 || pairCount > kMaxPendingStereoPairCount ||
            totalPairCount > kMaxPendingStereoPairCount - pairCount) {
            return false;
        }
        totalPairCount += pairCount;
        StereoFramePairs pairs;
        for (uint32_t pairIndex = 0; pairIndex < pairCount; ++pairIndex) {
            const uint32_t hasLeft = stream->getBe32();
            if (hasLeft > 1) {
                return false;
            }

            StereoFramePair pair;
            if (hasLeft != 0) {
                pair.left.emplace();
                if (!loadFrame(&*pair.left) || pair.left->pts != pts) {
                    return false;
                }
            }

            const uint32_t hasRight = stream->getBe32();
            if (hasRight > 1 || (hasLeft == 0 && hasRight == 0)) {
                return false;
            }
            if (hasRight != 0) {
                pair.right.emplace();
                if (!loadFrame(&*pair.right) || pair.right->pts != pts) {
                    return false;
                }
            }
            pairs.push_back(std::move(pair));
        }

        if (!loadedStereoFrames.emplace(pts, std::move(pairs)).second) {
            return false;
        }
    }
    *pendingStereoFrames = std::move(loadedStereoFrames);
    return true;
}

void MediaMvHevcDecoderGeneric::destroyHevcContext() {
    MVHEVC_DPRINT("Destroy context %p", this);
    mMvFrameError = false;
    mDecoderError = false;
    resetStreamMetadataState();
    clearQueuedFrames();
    destroyDecoderHelpers();
    mTrialPeriod = true;
    mState = State::kFatal;
}

void MediaMvHevcDecoderGeneric::decodeFrame(void* ptr) {
    MvHevcPingInfoParser::DecodeFrameParam param{};
    if (!MvHevcPingInfoParser::parseDecodeFrameParams(ptr, &param)) {
        const auto status = MvHevcPingInfoParser::Status::kInvalidParam;
        MvHevcPingInfoParser::writeDecodeResult(ptr, 0, status);
        return;
    }
    if (mState != State::kActive) {
        const auto status = MvHevcPingInfoParser::Status::kInvalidState;
        MvHevcPingInfoParser::writeDecodeResult(ptr, 0, status);
        return;
    }
    if (mDecoderError || mMvFrameError || (!mHwVideoHelper && !mVideoHelper)) {
        mState = State::kFatal;
        MvHevcPingInfoParser::writeDecodeResult(
                ptr, 0, MvHevcPingInfoParser::Status::kDecoderError);
        return;
    }
    if (param.size == 0) {
        // An empty access unit with EOS signals drain.  If metadata has not
        // been received yet, no frames have been produced, so drain is a
        // successful no-op; do not advance to kDraining because Guest may
        // still send the real codec-config sequence.
        if (mLeftViewId < 0 || mRightViewId < 0) {
            MvHevcPingInfoParser::writeDecodeResult(
                    ptr, 0, MvHevcPingInfoParser::Status::kOk);
            return;
        }
        if (!drainDecoder()) {
            mState = State::kFatal;
            MvHevcPingInfoParser::writeDecodeResult(
                    ptr, 0, MvHevcPingInfoParser::Status::kDecoderError);
            return;
        }
        mState = State::kDraining;
        MvHevcPingInfoParser::writeDecodeResult(
                ptr, 0, MvHevcPingInfoParser::Status::kOk);
        return;
    }

    promoteReadyStereoPairs(/*force=*/false);
    if (readyStereoPairCount() >= kMaxReadyStereoPairCount) {
        // A full ready queue contains only complete pairs, so Guest can
        // always make progress by consuming exactly one GetImage result.
        MvHevcPingInfoParser::writeDecodeResult(
                ptr, 0, MvHevcPingInfoParser::Status::kResourceExhausted);
        return;
    }

    const bool metadataReadyBeforeDecode =
            mLeftViewId >= 0 && mRightViewId >= 0;
    checkMvHevcMetadata(param.data, param.size);
    if (mDecoderError || mMvFrameError) {
        mState = State::kFatal;
        MvHevcPingInfoParser::writeDecodeResult(
                ptr, 0, MvHevcPingInfoParser::Status::kUnsupported);
        return;
    }

    const bool metadataReady = mLeftViewId >= 0 && mRightViewId >= 0;
    if (!metadataReady &&
        (mMetadataPendingPackets >= kMaxMetadataPendingPackets ||
         param.size > kMaxMetadataPendingBytes - mMetadataPendingBytes)) {
        mState = State::kFatal;
        MvHevcPingInfoParser::writeDecodeResult(
                ptr, 0, MvHevcPingInfoParser::Status::kUnsupported);
        return;
    }

    const bool startsNewVps =
            MvHevcNaluParser::checkVpsFrame(param.data, param.size);
    if (startsNewVps) {
        // MediaSnapshotHelper starts a new replay bundle at each VPS. Retire
        // all output from the preceding configuration so GPU snapshot restore
        // never requests frames that are absent from the new packet history.
        clearQueuedFrames();
    }
    const std::optional<size_t> savedPacketIndex =
            mSnapshotHelper->saveMvHevcPacketAndGetIndex(param.data, param.size,
                                                         param.ptsUs);
    const size_t packetIndex =
            savedPacketIndex.value_or(mSnapshotHelper->packetCount());
    if (mNeedsDecoderWarmupAfterRestore) {
        if (startsNewVps) {
            mNeedsDecoderWarmupAfterRestore = false;
        } else if (metadataReady && !warmUpDecoderAfterSnapshotRestore(
                                          packetIndex)) {
            mState = State::kFatal;
            MvHevcPingInfoParser::writeDecodeResult(
                    ptr, 0, MvHevcPingInfoParser::Status::kDecoderError);
            return;
        }
    }
    if (!metadataReady) {
        mMetadataPendingBytes += param.size;
        ++mMetadataPendingPackets;
    } else if (!metadataReadyBeforeDecode) {
        // Metadata just became available on this AU. Replay the buffered
        // packet history, including the current AU that was just appended to
        // the snapshot queue, so the decoder starts from a fully primed
        // stream-level state instead of skipping the triggering packet.
        mMetadataPendingBytes = 0;
        mMetadataPendingPackets = 0;
        mSnapshotHelper->replayMvHevc([this](uint8_t* data, size_t len,
                                             uint64_t pts,
                                             size_t replayPacketIndex) {
            decodeFrameInternal(data, len, pts, replayPacketIndex);
            return !mDecoderError && !mMvFrameError;
        });
    } else {
        decodeFrameInternal(param.data, param.size, param.ptsUs, packetIndex);
    }

    fetchAllFrames();
    if (mDecoderError || mMvFrameError) {
        mState = State::kFatal;
        MvHevcPingInfoParser::writeDecodeResult(
                ptr, 0, MvHevcPingInfoParser::Status::kDecoderError);
        return;
    }

    if ((param.flags & MvHevcPingInfoParser::kEndOfStreamFlag) != 0) {
        if (!drainDecoder()) {
            mState = State::kFatal;
            MvHevcPingInfoParser::writeDecodeResult(
                    ptr, 0, MvHevcPingInfoParser::Status::kDecoderError);
            return;
        }
        mState = State::kDraining;
    }
    MvHevcPingInfoParser::writeDecodeResult(ptr, param.size,
                                            MvHevcPingInfoParser::Status::kOk);
}

void MediaMvHevcDecoderGeneric::decodeFrameInternal(const uint8_t* data,
                                                    size_t len,
                                                    uint64_t pts,
                                                    size_t packetIndex) {
    checkMvHevcMetadata(data, len);
    if (mDecoderError || mMvFrameError || mLeftViewId < 0 || mRightViewId < 0) {
        return;
    }

    if (mTrialPeriod) {
        tryDecode(data, len, pts, packetIndex);
    } else {
        mVideoHelper->decode(data, len, pts);
    }
}

void MediaMvHevcDecoderGeneric::tryDecode(const uint8_t* data,
                                          size_t len,
                                          uint64_t pts,
                                          size_t packetIndex) {
    const bool wasIgnoring = mHwVideoHelper != nullptr &&
                             mHwVideoHelper->ignoringDecodedFrames();

    if (mHwVideoHelper != nullptr) {
        mHwVideoHelper->decode(data, len, pts);
        if (mHwVideoHelper->good()) {
            return;
        }

        MVHEVC_DPRINT("HW decode failed (%d), fallback to SW",
                      mHwVideoHelper->error());
        mHwVideoHelper->flush();
        fetchAllFrames();
        mHwVideoHelper.reset();
    }

    mTrialPeriod = false;
    if (!createAndInitSoftVideoHelper()) {
        mDecoderError = true;
        return;
    }
    mVideoHelper = std::move(mSwVideoHelper);

    mVideoHelper->setIgnoreDecodedFrames();
    mSnapshotHelper->replayMvHevcBefore(
            packetIndex,
            [this](uint8_t* replayData, size_t replayLen, uint64_t replayPts,
                   size_t /*replayPacketIndex*/) {
                mVideoHelper->decode(replayData, replayLen, replayPts);
                discardAllDecodedFrames();
                if (!mVideoHelper->good()) {
                    mDecoderError = true;
                }
            });
    if (mDecoderError) {
        return;
    }

    if (wasIgnoring) {
        mVideoHelper->decode(data, len, pts);
        discardAllDecodedFrames();
    } else {
        mVideoHelper->setSaveDecodedFrames();
        mVideoHelper->decode(data, len, pts);
    }
    if (!mVideoHelper->good()) {
        mDecoderError = true;
    }
}

void MediaMvHevcDecoderGeneric::fetchAllFrames() {
    while (true) {
        MediaSnapshotState::FrameInfo frame;
        bool success =
                mHwVideoHelper
                        ? mHwVideoHelper->receiveFrame(&frame)
                        : (mVideoHelper ? mVideoHelper->receiveFrame(&frame)
                                        : false);
        if (!success) {
            break;
        }
        const auto discardIt =
                std::find(mSnapshotFramesToDiscard.begin(),
                          mSnapshotFramesToDiscard.end(),
                          std::make_pair(frame.pts, frame.view_id));
        if (discardIt != mSnapshotFramesToDiscard.end()) {
            mSnapshotFramesToDiscard.erase(discardIt);
            releaseFrameTexture(&frame);
            continue;
        }
        if (mMvFrameError) {
            releaseFrameTexture(&frame);
            continue;
        }
        stageDecodedFrame(std::move(frame));
    }
}

void MediaMvHevcDecoderGeneric::flush(void* ptr) {
    uint64_t hostDecoderId = 0;
    if (!MvHevcPingInfoParser::parseHandleOnlyParams(ptr, &hostDecoderId)) {
        MvHevcPingInfoParser::writeStatus(
                ptr, MvHevcPingInfoParser::Status::kInvalidParam);
        return;
    }
    (void)hostDecoderId;
    if (mState == State::kFatal) {
        MvHevcPingInfoParser::writeStatus(
                ptr, MvHevcPingInfoParser::Status::kInvalidState);
        return;
    }

    // Full reset: discard all queued frames, tear down the decoder and
    // texture state, clear all stream-level metadata (VPS/TDRDI mapping,
    // color aspects, pending counters), and recreate a fresh decoder.
    // Guest is expected to resend codec-config and SendMetadata after
    // Flush returns successfully.
    clearQueuedFrames();
    destroyDecoderHelpers();

    mDecoderError = false;
    mMvFrameError = false;
    resetStreamMetadataState();

    mSnapshotHelper = std::make_unique<MediaSnapshotHelper>(
            MediaSnapshotHelper::CodecType::MVHEVC);
    if (!initMultiviewDecoder()) {
        mDecoderError = true;
        mState = State::kFatal;
        MvHevcPingInfoParser::writeStatus(
                ptr, MvHevcPingInfoParser::Status::kDecoderError);
        return;
    }
    // initMultiviewDecoder() sets mTrialPeriod appropriately: true when a
    // hardware decoder is active (so try_decode can fall back to SW on the
    // next failure), false when already on the software path.
    mState = State::kActive;
    MvHevcPingInfoParser::writeStatus(ptr, MvHevcPingInfoParser::Status::kOk);
}

void MediaMvHevcDecoderGeneric::reset(void* ptr) {
    // Reset is semantically equivalent to Flush for MV-HEVC; Guest always
    // follows it with a fresh codec-config sequence.
    flush(ptr);
}

void MediaMvHevcDecoderGeneric::sendMetadata(void* ptr) {
    MvHevcPingInfoParser::MetadataParam param{};
    if (!MvHevcPingInfoParser::parseMetadataParams(ptr, &param)) {
        MvHevcPingInfoParser::writeStatus(
                ptr, MvHevcPingInfoParser::Status::kInvalidParam);
        return;
    }
    if (mState != State::kActive) {
        MvHevcPingInfoParser::writeStatus(
                ptr, MvHevcPingInfoParser::Status::kInvalidState);
        return;
    }

    auto metadata = std::make_unique<MetadataParam>();
    metadata->type = param.type;
    metadata->primaries = param.primaries;
    metadata->range = param.range;
    metadata->transfer = param.transfer;
    mMetadataPtr = std::move(metadata);
    MvHevcPingInfoParser::writeStatus(ptr, MvHevcPingInfoParser::Status::kOk);
}

bool MediaMvHevcDecoderGeneric::renderFrameToColorBuffer(
        int colorBufferId,
        const MediaSnapshotState::FrameInfo* frame,
        MetadataParam* metadata) {
    if (frame == nullptr) {
        return false;
    }
    return !frame->data.empty() &&
           mRenderer.renderMvHevcToHostColorBuffer(
                   colorBufferId, frame->width, frame->height,
                   const_cast<uint8_t*>(frame->data.data()), metadata);
}

void MediaMvHevcDecoderGeneric::releaseFrameTexture(
        MediaSnapshotState::FrameInfo* frame) {
    if (frame != nullptr) {
        frame->texture.clear();
    }
}

void MediaMvHevcDecoderGeneric::discardFrontFrame() {
    if (mSnapshotHelper == nullptr) {
        return;
    }
    auto* frame = mSnapshotHelper->frontFrame();
    if (frame == nullptr) {
        return;
    }
    releaseFrameTexture(frame);
    mSnapshotHelper->discardFrontFrame();
}

std::optional<std::pair<size_t, size_t>>
MediaMvHevcDecoderGeneric::findStereoPair() const {
    const size_t frameCount =
            mSnapshotHelper ? mSnapshotHelper->frameCount() : 0;
    if (frameCount < 2) {
        return std::nullopt;
    }

    const auto* first = mSnapshotHelper->peekFrame(0);
    if (mLeftViewId < 0 || mRightViewId < 0 || !first ||
        (first->view_id != mLeftViewId && first->view_id != mRightViewId)) {
        return std::nullopt;
    }

    // Both eyes of a stereo pair must share a PTS. Backends can return
    // individual eyes out of order, so keep scanning the bounded ready queue
    // instead of assuming that the two frames are adjacent.
    for (size_t secondIndex = 1; secondIndex < frameCount; ++secondIndex) {
        const auto* second = mSnapshotHelper->peekFrame(secondIndex);
        if (second != nullptr && second->pts == first->pts &&
            second->view_id != first->view_id &&
            (second->view_id == mLeftViewId ||
             second->view_id == mRightViewId)) {
            return std::make_pair(0U, secondIndex);
        }
    }
    return std::nullopt;
}

void MediaMvHevcDecoderGeneric::getImage(void* ptr) {
    MvHevcPingInfoParser::GetImageParam param{};
    if (!MvHevcPingInfoParser::parseGetImageParams(ptr, &param)) {
        MvHevcPingInfoParser::writeStatus(
                ptr, MvHevcPingInfoParser::Status::kInvalidParam);
        return;
    }
    if (mState == State::kFatal) {
        MvHevcPingInfoParser::writeStatus(
                ptr, MvHevcPingInfoParser::Status::kInvalidState);
        return;
    }

    const bool forcePromotion =
            mState == State::kDraining || hasOnlyCompletePendingStereoPairs();
    std::optional<std::pair<size_t, size_t>> pairIndices = findStereoPair();
    if (!pairIndices && forcePromotion) {
        if (!promoteReadyStereoPairs(/*force=*/true)) {
            mState = State::kFatal;
            MvHevcPingInfoParser::writeStatus(
                    ptr, MvHevcPingInfoParser::Status::kDecoderError);
            return;
        }
        pairIndices = findStereoPair();
    }
    if (!pairIndices) {
        MvHevcPingInfoParser::writeStatus(
                ptr, MvHevcPingInfoParser::Status::kNoFrameAvailable);
        return;
    }

    const size_t firstIndex = pairIndices->first;
    const size_t secondIndex = pairIndices->second;
    auto secondFrame = mSnapshotHelper->takeFrame(secondIndex);
    auto firstFrame = mSnapshotHelper->takeFrame(firstIndex);
    if (!promoteReadyStereoPairs(forcePromotion)) {
        if (firstFrame) {
            releaseFrameTexture(&*firstFrame);
        }
        if (secondFrame) {
            releaseFrameTexture(&*secondFrame);
        }
        mState = State::kFatal;
        MvHevcPingInfoParser::writeStatus(
                ptr, MvHevcPingInfoParser::Status::kDecoderError);
        return;
    }
    if (!firstFrame || !secondFrame ||
        firstFrame->width != secondFrame->width ||
        firstFrame->height != secondFrame->height) {
        if (firstFrame) {
            releaseFrameTexture(&*firstFrame);
        }
        if (secondFrame) {
            releaseFrameTexture(&*secondFrame);
        }
        mState = State::kFatal;
        mMvFrameError = true;
        MvHevcPingInfoParser::writeStatus(
                ptr, MvHevcPingInfoParser::Status::kDecoderError);
        return;
    }

    auto* leftFrame =
            firstFrame->view_id == mLeftViewId ? &*firstFrame : &*secondFrame;
    auto* rightFrame =
            firstFrame->view_id == mRightViewId ? &*firstFrame : &*secondFrame;
    const auto makeRenderMetadata =
            [this](uint32_t frameRange) -> std::optional<MetadataParam> {
        if (mMetadataPtr == nullptr) {
            return std::nullopt;
        }

        MetadataParam metadata = *mMetadataPtr;
        if (frameRange != 0) {
            // FFmpeg uses MPEG=1 and JPEG=2, while gfxstream's YUV converter
            // uses full=1 and limited=2.
            metadata.range = 3 - frameRange;
        }
        return metadata;
    };
    auto leftMetadata = makeRenderMetadata(leftFrame->color.range);
    auto rightMetadata = makeRenderMetadata(rightFrame->color.range);
    const bool leftUpdated =
            renderFrameToColorBuffer(param.leftColorBufferId, leftFrame,
                                     leftMetadata ? &*leftMetadata : nullptr);
    const bool rightUpdated =
            leftUpdated &&
            renderFrameToColorBuffer(param.rightColorBufferId, rightFrame,
                                     rightMetadata ? &*rightMetadata : nullptr);
    releaseFrameTexture(leftFrame);
    releaseFrameTexture(rightFrame);
    if (!leftUpdated || !rightUpdated) {
        mState = State::kFatal;
        mMvFrameError = true;
        MvHevcPingInfoParser::writeStatus(
                ptr, MvHevcPingInfoParser::Status::kRenderFailed);
        return;
    }

    MvHevcPingInfoParser::writeReturnSlot(
            ptr, 1, static_cast<uint32_t>(leftFrame->width));
    MvHevcPingInfoParser::writeReturnSlot(
            ptr, 2, static_cast<uint32_t>(leftFrame->height));
    MvHevcPingInfoParser::writeReturnSlot(ptr, 3, leftFrame->pts);
    MvHevcPingInfoParser::writeReturnSlot(ptr, 4, leftFrame->color.primaries);
    MvHevcPingInfoParser::writeReturnSlot(ptr, 5, leftFrame->color.range);
    MvHevcPingInfoParser::writeReturnSlot(ptr, 6, leftFrame->color.transfer);
    MvHevcPingInfoParser::writeReturnSlot(ptr, 7, leftFrame->color.space);
    MvHevcPingInfoParser::writeStatus(ptr, MvHevcPingInfoParser::Status::kOk);
}

void MediaMvHevcDecoderGeneric::save(base::Stream* stream) const {
    stream->putBe32(kMvHevcSnapshotMagic);
    stream->putBe32(kMvHevcSnapshotFormatVersion);
    stream->putBe32(mWidth);
    stream->putBe32(mHeight);
    stream->putBe32(mOutputWidth);
    stream->putBe32(mOutputHeight);
    stream->putBe32(static_cast<uint8_t>(mOutPixFmt));
    stream->putBe32(static_cast<uint32_t>(mState));
    stream->putBe32(mViewMappingReady);
    stream->putBe32(mTdrdiReady);
    for (const auto& layerView : mLayerViewMapping) {
        stream->putBe32(layerView.layerId);
        stream->putBe32(layerView.viewId);
    }
    stream->putBe32(mTdrdiViewPair.leftViewId);
    stream->putBe32(mTdrdiViewPair.rightViewId);
    stream->putBe32(static_cast<uint32_t>(mLeftViewId));
    stream->putBe32(static_cast<uint32_t>(mRightViewId));
    stream->putBe32(mMetadataPtr != nullptr);
    if (mMetadataPtr != nullptr) {
        stream->putBe64(mMetadataPtr->type);
        stream->putBe32(mMetadataPtr->primaries);
        stream->putBe32(mMetadataPtr->range);
        stream->putBe32(mMetadataPtr->transfer);
    }
    stream->putBe64(mMetadataPendingBytes);
    stream->putBe64(mMetadataPendingPackets);

    const int hasContext = (mVideoHelper || mHwVideoHelper) ? 1 : 0;
    stream->putBe32(hasContext);

    savePendingStereoFrames(stream);
    mSnapshotHelper->save(stream);
}

bool MediaMvHevcDecoderGeneric::load(base::Stream* stream) {
    if (stream == nullptr) {
        return false;
    }
    if (stream->getBe32() != kMvHevcSnapshotMagic) {
        return false;
    }
    if (stream->getBe32() != kMvHevcSnapshotFormatVersion) {
        return false;
    }
    mWidth = stream->getBe32();
    mHeight = stream->getBe32();
    mOutputWidth = stream->getBe32();
    mOutputHeight = stream->getBe32();
    mOutPixFmt = static_cast<PixelFormat>(stream->getBe32());
    const auto isValidDimension = [](uint32_t dimension) {
        return dimension >= 2 && dimension <= 8192 && (dimension & 1) == 0;
    };
    if (!isValidDimension(mWidth) || !isValidDimension(mHeight) ||
        !isValidDimension(mOutputWidth) || !isValidDimension(mOutputHeight) ||
        mOutPixFmt != PixelFormat::YUV420P) {
        return false;
    }
    const uint32_t savedState = stream->getBe32();
    const uint32_t viewMappingReady = stream->getBe32();
    const uint32_t tdrdiReady = stream->getBe32();
    std::array<MvHevcNaluParser::MvHevcLayerView, 2> layerViewMapping{};
    for (auto& layerView : layerViewMapping) {
        const uint32_t layerId = stream->getBe32();
        const uint32_t viewId = stream->getBe32();
        if (layerId > std::numeric_limits<uint8_t>::max() ||
            viewId > std::numeric_limits<uint16_t>::max()) {
            return false;
        }
        layerView = {static_cast<uint8_t>(layerId),
                     static_cast<uint16_t>(viewId)};
    }
    const uint32_t leftTdrdiViewId = stream->getBe32();
    const uint32_t rightTdrdiViewId = stream->getBe32();
    const int32_t leftViewId = static_cast<int32_t>(stream->getBe32());
    const int32_t rightViewId = static_cast<int32_t>(stream->getBe32());
    const uint32_t hasMetadata = stream->getBe32();
    if (savedState > static_cast<uint32_t>(State::kFatal) ||
        viewMappingReady > 1 || tdrdiReady > 1 ||
        leftTdrdiViewId > std::numeric_limits<uint16_t>::max() ||
        rightTdrdiViewId > std::numeric_limits<uint16_t>::max() ||
        hasMetadata > 1) {
        return false;
    }
    std::unique_ptr<MetadataParam> metadata;
    if (hasMetadata != 0) {
        metadata = std::make_unique<MetadataParam>();
        metadata->type = stream->getBe64();
        metadata->primaries = stream->getBe32();
        metadata->range = stream->getBe32();
        metadata->transfer = stream->getBe32();
    }
    const uint64_t metadataPendingBytes = stream->getBe64();
    const uint64_t metadataPendingPackets = stream->getBe64();
    if (metadataPendingBytes > kMaxMetadataPendingBytes ||
        metadataPendingPackets > kMaxMetadataPendingPackets) {
        return false;
    }

    const uint32_t hasContext = stream->getBe32();
    if (hasContext > 1) {
        return false;
    }
    PendingStereoFrames pendingStereoFrames;
    if (!loadPendingStereoFrames(stream, &pendingStereoFrames)) {
        return false;
    }
    if (hasContext) {
        initHevcContextInternal(mWidth, mHeight, mOutputWidth, mOutputHeight,
                                mOutPixFmt);
        if (mDecoderError || mMvFrameError ||
            (!mVideoHelper && !mHwVideoHelper)) {
            return false;
        }
    } else {
        mSnapshotHelper = std::make_unique<MediaSnapshotHelper>(
                MediaSnapshotHelper::CodecType::MVHEVC);
    }

    mViewMappingReady = viewMappingReady != 0;
    mTdrdiReady = tdrdiReady != 0;
    mLayerViewMapping = layerViewMapping;
    mTdrdiViewPair = {static_cast<uint16_t>(leftTdrdiViewId),
                      static_cast<uint16_t>(rightTdrdiViewId)};
    mLeftViewId = leftViewId;
    mRightViewId = rightViewId;
    mMetadataPtr = std::move(metadata);
    mMetadataPendingBytes = static_cast<size_t>(metadataPendingBytes);
    mMetadataPendingPackets = static_cast<size_t>(metadataPendingPackets);
    for (const auto& entry : pendingStereoFrames) {
        for (const StereoFramePair& pair : entry.second) {
            if ((pair.left && pair.left->view_id != mLeftViewId) ||
                (pair.right && pair.right->view_id != mRightViewId)) {
                return false;
            }
        }
    }
    clearPendingStereoFrames();
    mPendingStereoFrames = std::move(pendingStereoFrames);
    if (mViewMappingReady &&
        !applyLayerViewMappingToHardwareDecoder(mLayerViewMapping)) {
        return false;
    }

    // Byte-buffer output is serialized in MediaSnapshotState. An incomplete
    // pair was never visible to the guest. Track its missing eye in case the
    // backend emits it after replay reaches live input.
    for (auto timestampIt = mPendingStereoFrames.begin();
         timestampIt != mPendingStereoFrames.end();) {
        StereoFramePairs& pairs = timestampIt->second;
        for (auto pairIt = pairs.begin(); pairIt != pairs.end();) {
            if (pairIt->left && pairIt->right) {
                ++pairIt;
                continue;
            }
            if (pairIt->left) {
                mSnapshotFramesToDiscard.emplace_back(pairIt->left->pts,
                                                      mRightViewId);
                releaseFrameTexture(&*pairIt->left);
            }
            if (pairIt->right) {
                mSnapshotFramesToDiscard.emplace_back(pairIt->right->pts,
                                                      mLeftViewId);
                releaseFrameTexture(&*pairIt->right);
            }
            pairIt = pairs.erase(pairIt);
        }
        if (pairs.empty()) {
            timestampIt = mPendingStereoFrames.erase(timestampIt);
        } else {
            ++timestampIt;
        }
    }

#ifdef __APPLE__
    // VideoToolbox byte-buffer restore uses its reorder-window warmup path.
    const bool replayPackets = false;
#else
    // FFmpeg and CUDA byte-buffer decoders need packet replay to rebuild
    // reference state before accepting post-restore inter frames.
    const bool replayPackets = true;
#endif
    if (replayPackets) {
        if (mHwVideoHelper) {
            mHwVideoHelper->setIgnoreDecodedFrames();
        }
        if (mVideoHelper) {
            mVideoHelper->setIgnoreDecodedFrames();
        }
    }
    if (!mSnapshotHelper->loadMvHevc(
                stream,
                [this](uint8_t* data, size_t len, uint64_t pts,
                       size_t packetIndex) {
                    decodeFrameInternal(data, len, pts, packetIndex);
                    fetchAllFrames();
                    return !mDecoderError && !mMvFrameError;
                },
                replayPackets)) {
        return false;
    }
    // The remaining pending entries are complete pairs that were already
    // decoded before the snapshot. They must be guest-visible immediately;
    // otherwise GetImage searches an empty ready queue and playback waits
    // indefinitely for the next VTB reorder promotion.
    if (!promoteReadyStereoPairs(/*force=*/true)) {
        return false;
    }
    mNeedsDecoderWarmupAfterRestore =
            needsVtbWarmupAfterSnapshotRestore() && hasContext != 0 &&
            activeVideoHelper() != nullptr && mLeftViewId >= 0 &&
            mRightViewId >= 0 && mSnapshotHelper->packetCount() > 0;

    if (mHwVideoHelper) {
        mHwVideoHelper->setSaveDecodedFrames();
    }
    if (mVideoHelper) {
        mVideoHelper->setSaveDecodedFrames();
    }

    if (mDecoderError || mMvFrameError) {
        return false;
    }
    mState = static_cast<State>(savedState);
    return true;
}

void MediaMvHevcDecoderGeneric::checkMvHevcMetadata(const uint8_t* data,
                                                    size_t len) {
    // Both VPS and TDRDI are stream-level metadata. Once both have been
    // validated, do not rescan subsequent access units for the lifetime
    // of this context.
    if (mViewMappingReady && mTdrdiReady && mRightViewId >= 0 &&
        mLeftViewId >= 0) {
        return;
    }
    if (len < 5) {
        return;
    }

    if (!mViewMappingReady) {
        std::array<MvHevcNaluParser::MvHevcLayerView, 2> mapping{};
        // The VPS may be preceded by SEI/SPS/PPS in the same access unit.
        // parseVpsLayerViewMapping scans the complete Annex-B AU.
        if (MvHevcNaluParser::parseVpsLayerViewMapping(data, len, &mapping)) {
            if (mapping[0].viewId == mapping[1].viewId ||
                mapping[0].layerId == mapping[1].layerId) {
                MVHEVC_DPRINT("failed to parse MV-HEVC VPS");
                mMvFrameError = true;
                return;
            }
            mLayerViewMapping = mapping;
            mViewMappingReady = true;
            if (!applyLayerViewMappingToHardwareDecoder(mapping)) {
                mMvFrameError = true;
                return;
            }
        }
    }

    if (!mTdrdiReady) {
        MvHevcNaluParser::MvHevcViewPair viewPair{};
        if (MvHevcNaluParser::parseTdrdiViewPair(data, len, &viewPair)) {
            mTdrdiViewPair = viewPair;
            mTdrdiReady = true;
        }
    }

    if (!mViewMappingReady || !mTdrdiReady) {
        return;
    }

    if (mTdrdiViewPair.leftViewId == mTdrdiViewPair.rightViewId) {
        MVHEVC_DPRINT("MV-HEVC TDRDI contains duplicate view IDs: %u",
                      mTdrdiViewPair.leftViewId);
        mMvFrameError = true;
        return;
    }

    const auto containsViewId = [this](uint16_t viewId) {
        return mLayerViewMapping[0].viewId == viewId ||
               mLayerViewMapping[1].viewId == viewId;
    };
    if (!containsViewId(mTdrdiViewPair.leftViewId) ||
        !containsViewId(mTdrdiViewPair.rightViewId)) {
        MVHEVC_DPRINT(
                "MV-HEVC TDRDI view IDs do not match VPS: left=%u right=%u",
                mTdrdiViewPair.leftViewId, mTdrdiViewPair.rightViewId);
        mMvFrameError = true;
        return;
    }

    mLeftViewId = static_cast<int>(mTdrdiViewPair.leftViewId);
    mRightViewId = static_cast<int>(mTdrdiViewPair.rightViewId);
}

}  // namespace emulation
}  // namespace android
