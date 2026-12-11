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

#pragma once

#include "android/emulation/MediaMvHevcDecoderPlugin.h"
#include "android/emulation/MvHevcNaluParser.h"
#include "host-common/GoldfishMediaDefs.h"
#include "host-common/MediaHostRenderer.h"
#include "host-common/MediaSnapshotHelper.h"
#include "host-common/MediaSnapshotState.h"
#include "host-common/MediaVideoHelper.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace android {
namespace emulation {

class MediaMvHevcDecoderGeneric : public MediaMvHevcDecoderPlugin {
public:
    virtual void initHevcContext(void* ptr) override;
    virtual void destroyHevcContext() override;
    virtual void decodeFrame(void* ptr) override;
    virtual void flush(void* ptr) override;
    virtual void reset(void* ptr) override;
    virtual void getImage(void* ptr) override;
    virtual void sendMetadata(void* ptr) override;
    virtual bool isReady() const override;

    virtual void save(base::Stream* stream) const override;
    virtual bool load(base::Stream* stream) override;

    explicit MediaMvHevcDecoderGeneric(uint64_t id);
    virtual ~MediaMvHevcDecoderGeneric();

    virtual int type() const override { return PLUGIN_TYPE_GENERIC; }

    friend MediaMvHevcDecoderDefault;

private:
    void decodeFrameInternal(const uint8_t* data,
                             size_t len,
                             uint64_t pts,
                             size_t packetIndex);

    void tryDecode(const uint8_t* data,
                   size_t len,
                   uint64_t pts,
                   size_t packetIndex);

    void initHevcContextInternal(uint32_t width,
                                 uint32_t height,
                                 uint32_t outputWidth,
                                 uint32_t outputHeight,
                                 PixelFormat outputPixelFormat);
    uint64_t mId = 0;
    MediaHostRenderer mRenderer;
    // image props
    unsigned int mWidth = 0;
    unsigned int mHeight = 0;
    unsigned int mOutputHeight = 0;
    unsigned int mOutputWidth = 0;
    PixelFormat mOutPixFmt;

    // Default color aspects; overridden by SendMetadata.
    std::unique_ptr<MetadataParam> mMetadataPtr;

    std::unique_ptr<MediaSnapshotHelper> mSnapshotHelper;

    // At any point in time, only one of {mHwVideoHelper, mVideoHelper} is
    // active; mSwVideoHelper is a staging pointer used during fallback.
    std::unique_ptr<MediaVideoHelper> mHwVideoHelper;
    std::unique_ptr<MediaVideoHelper> mSwVideoHelper;
    std::unique_ptr<MediaVideoHelper> mVideoHelper;

    bool mTrialPeriod = true;

    void fetchAllFrames();

    bool createAndInitSoftVideoHelper();

    bool initMultiviewDecoder();
    bool applyLayerViewMappingToHardwareDecoder(
            const std::array<MvHevcNaluParser::MvHevcLayerView, 2>& mapping);
    MediaVideoHelper* activeVideoHelper() const;
    bool needsVtbWarmupAfterSnapshotRestore() const;
    void discardAllDecodedFrames();
    bool warmUpDecoderAfterSnapshotRestore(size_t packetIndex);
    bool drainDecoder();
    void resetStreamMetadataState();
    void destroyDecoderHelpers();
    void clearQueuedFrames();

    struct StereoFramePair {
        std::optional<MediaSnapshotState::FrameInfo> left;
        std::optional<MediaSnapshotState::FrameInfo> right;
    };

    using StereoFramePairs = std::deque<StereoFramePair>;
    using PendingStereoFrames = std::map<uint64_t, StereoFramePairs>;

    void stageDecodedFrame(MediaSnapshotState::FrameInfo frame);
    bool promoteReadyStereoPairs(bool force);
    size_t readyStereoPairCount() const;
    size_t pendingStereoPairCount() const;
    bool hasOnlyCompletePendingStereoPairs() const;
    void clearPendingStereoFrames();
    void appendBackendPendingFramesForSave(
            PendingStereoFrames* pendingStereoFrames) const;
    void savePendingStereoFrames(base::Stream* stream) const;
    bool loadPendingStereoFrames(base::Stream* stream,
                                 PendingStereoFrames* pendingStereoFrames);

    bool renderFrameToColorBuffer(int colorBufferId,
                                  const MediaSnapshotState::FrameInfo* frame,
                                  MetadataParam* metadata);

    void releaseFrameTexture(MediaSnapshotState::FrameInfo* frame);
    void discardFrontFrame();

    void checkMvHevcMetadata(const uint8_t* data, size_t len);

    std::optional<std::pair<size_t, size_t>> findStereoPair() const;

    bool mDecoderError = false;
    bool mMvFrameError = false;
    enum class State {
        kActive,
        kDraining,
        kFatal,
    };
    State mState = State::kActive;
    bool mNeedsDecoderWarmupAfterRestore = false;
    // Byte-buffer snapshot loading drops incomplete pairs. A backend can emit
    // the missing eye after replay reaches live input.
    std::vector<std::pair<uint64_t, int>> mSnapshotFramesToDiscard;
    // Stream-level metadata parsed from VPS and TDRDI SEI.
    bool mViewMappingReady = false;
    bool mTdrdiReady = false;
    size_t mMetadataPendingBytes = 0;
    size_t mMetadataPendingPackets = 0;
    std::array<MvHevcNaluParser::MvHevcLayerView, 2> mLayerViewMapping{};
    MvHevcNaluParser::MvHevcViewPair mTdrdiViewPair{};
    int mRightViewId = -1;
    int mLeftViewId = -1;

    // Only complete pairs enter the guest-visible ready queue. This map holds
    // out-of-order single-eye output until its matching eye arrives. Each PTS
    // retains FIFO pairs because multiple output frames may share one PTS.
    PendingStereoFrames mPendingStereoFrames;

    static constexpr size_t kMaxReadyStereoPairCount = 30;
    static constexpr size_t kMaxPendingStereoTimestampCount = 4;
    static constexpr size_t kMaxPendingStereoPairCount = 8;
    static constexpr size_t kMaxMetadataPendingBytes = 16 * 1024 * 1024;
    static constexpr size_t kMaxMetadataPendingPackets = 512;
};  // MediaMvHevcDecoderGeneric

}  // namespace emulation
}  // namespace android
