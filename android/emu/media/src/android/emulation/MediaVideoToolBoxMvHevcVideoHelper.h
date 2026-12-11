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

#include "android/emulation/MvHevcNaluParser.h"
#include "host-common/MediaSnapshotState.h"
#include "host-common/MediaVideoHelper.h"

#include <VideoToolbox/VideoToolbox.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <utility>
#include <vector>

namespace android {
namespace emulation {

// VideoToolbox-backed MV-HEVC decoder for macOS. This helper owns only the
// Apple decode session and the frame staging needed by the generic MV-HEVC
// decoder; it does not perform stream-level metadata parsing by itself.
class MediaVideoToolBoxMvHevcVideoHelper : public MediaVideoHelper {
public:
    enum class OutputTreatmentMode {
        IGNORE_RESULT = 1,
        SAVE_RESULT = 2,
    };

    MediaVideoToolBoxMvHevcVideoHelper(int w,
                                       int h,
                                       OutputTreatmentMode outMode);
    ~MediaVideoToolBoxMvHevcVideoHelper() override;
    MediaVideoToolBoxMvHevcVideoHelper(
            const MediaVideoToolBoxMvHevcVideoHelper&) = delete;
    MediaVideoToolBoxMvHevcVideoHelper& operator=(
            const MediaVideoToolBoxMvHevcVideoHelper&) = delete;
    MediaVideoToolBoxMvHevcVideoHelper(MediaVideoToolBoxMvHevcVideoHelper&&) =
            delete;
    MediaVideoToolBoxMvHevcVideoHelper& operator=(
            MediaVideoToolBoxMvHevcVideoHelper&&) = delete;

    bool init() override;
    void decode(const uint8_t* frame,
                size_t szBytes,
                uint64_t inputPts) override;
    bool receiveFrame(MediaSnapshotState::FrameInfo* pFrameInfo) override;
    void flush() override;
    void deInit() override;
    // Exposes the current backend-local reorder window so the generic decoder
    // can decide how to persist guest-visible state across snapshot boundaries.
    std::vector<MediaSnapshotState::FrameInfo> copyReorderWindowFrames() const;

    int error() const override { return mErrorCode; }
    bool good() const override { return mIsGood; }
    bool fatal() const override { return false; }

    // The generic decoder parses VPS/TDRDI and provides a stable layer-to-view
    // mapping before the first random access point is submitted to VT.
    bool setLayerViewMapping(
            const std::array<MvHevcNaluParser::MvHevcLayerView, 2>& mapping);

private:
    struct AccessUnitInspection {
        bool hasRandomAccessPoint = false;
        bool hasVclNalu = false;
    };

    struct LayerTagInfo {
        int64_t layerId = -1;
        bool hasLayer = false;
    };

    struct InputNalu {
        InputNalu(MvHevcNaluParser::HevcNaluType inType,
                  const uint8_t* inData,
                  size_t inSize)
            : type(inType), data(inData), size(inSize) {}

        MvHevcNaluParser::HevcNaluType type;
        const uint8_t* data;
        size_t size;
    };

    static void videoToolboxMultiImageDecompressCallback(
            void* opaque,
            void* sourceFrameRefCon,
            OSStatus status,
            VTDecodeInfoFlags flags,
            CMTaggedBufferGroupRef taggedBufferGroup,
            CMTime pts,
            CMTime duration);
    static void videoToolboxSingleImageDecompressCallback(
            void* opaque,
            void* sourceFrameRefCon,
            OSStatus status,
            VTDecodeInfoFlags flags,
            CVImageBufferRef imageBuffer,
            CMTime pts,
            CMTime duration);
    static LayerTagInfo parseTagCollection(CMTagCollectionRef tagCollection);
    static CFDictionaryRef createOutputBufferAttributes(int width,
                                                        int height,
                                                        OSType pixelFormat);
    static CMSampleBufferRef createSampleBuffer(
            CMFormatDescriptionRef formatDescription,
            void* buffer,
            size_t size);
    static OSType expectedPixelFormat();
    static bool appendLengthPrefixedNalu(const uint8_t* nalu,
                                         size_t size,
                                         std::vector<uint8_t>* sampleData);

    // Splits one Annex-B access unit into individual NALUs so that we can
    // inspect codec config, identify random access points, and then rebuild
    // only the VCL subset into the length-prefixed sample expected by VT.
    bool splitAccessUnitIntoNalus(const uint8_t* frame, size_t size);
    const uint8_t* parseOneNalu(const uint8_t* frame, size_t size);
    AccessUnitInspection inspectCurrentAccessUnit();
    void cacheCodecConfigNalu(const InputNalu& nalu);
    bool prepareSessionForAccessUnit(uint64_t inputPts,
                                     bool hasRandomAccessPoint);
    int decodeAccessUnit(uint64_t pts);
    void drainVideoToolboxSession(bool emitDelayedFrames, const char* reason);
    void createFormatDescription();
    void createDecompressionSession();
    void updateOutputDimensionsFromFormatDescription();
    void resetDecoderSession();
    void resetFormatDescription();
    void clearCachedCodecConfig();
    int viewIdForLayer(int64_t layerId) const;
    void saveDecodedImage(CVPixelBufferRef imageBuffer,
                          uint64_t outputPts,
                          int viewId);
    void saveImageToCpuBuffer(CVPixelBufferRef imageBuffer,
                              uint64_t outputPts,
                              int viewId);
    bool hasConsistentLayerViewMapping(
            const std::array<MvHevcNaluParser::MvHevcLayerView, 2>& mapping)
            const;
    bool validateOutputImage(CVPixelBufferRef imageBuffer) const;
    bool hasCompleteStereoPairForOldestPts() const;
    void promoteOldestStereoPairToSaved();
    size_t pendingStereoTimestampCount() const;
    // VideoToolbox can callback in decode order, so this helper keeps a small
    // per-backend reorder window before exposing frames to Generic.
    void pushDecodedFrame(MediaSnapshotState::FrameInfo frameInfo);
    void recycleQueuedFrames();

    std::vector<InputNalu> mInputNalus;

    // Cache the current VPS/SPS/PPS set until the next random access point.
    // Each entry is keyed by (nuh_layer_id, parameter_set_id), preserving
    // distinct per-layer parameter sets while replacing redefined identities.
    std::vector<std::vector<uint8_t>> mVpsNalUnits;
    std::vector<std::vector<uint8_t>> mSpsNalUnits;
    std::vector<std::vector<uint8_t>> mPpsNalUnits;

    int mErrorCode = 0;
    bool mIsGood = true;
    unsigned int mOutputHeight = 0;
    unsigned int mOutputWidth = 0;
    size_t mOutputBufferSize = 0;
    // Reused CPU staging buffer so byte-buffer output does not reallocate a
    // fresh 4:2:0 frame on every callback.
    std::vector<uint8_t> mStagedDecodedFrame;
    MediaSnapshotState::ColorAspects mColorAspects{0};

    // True once both the format description and VT session can accept VCL
    // access units. New VPS/SPS/PPS invalidate this state.
    bool mSessionReady = false;
    bool mViewMappingReady = false;
    std::array<MvHevcNaluParser::MvHevcLayerView, 2> mLayerViewMapping{};
    using FrameOrderKey = std::pair<uint64_t, uint64_t>;
    // Match Generic's pending stereo timestamp window so the backend can absorb
    // short VTB callback reordering without hiding a permanently missing eye.
    static constexpr size_t kMaxPendingStereoTimestamps = 4;
    uint64_t mOutputSequenceNumber = 0;
    std::map<FrameOrderKey, MediaSnapshotState::FrameInfo> mPendingFrames;

    CMFormatDescriptionRef mFormatDescription = nullptr;
    VTDecompressionSessionRef mDecoderSession = nullptr;
};

}  // namespace emulation
}  // namespace android
