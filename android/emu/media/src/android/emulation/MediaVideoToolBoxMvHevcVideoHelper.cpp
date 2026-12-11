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

#include "android/emulation/MediaVideoToolBoxMvHevcVideoHelper.h"

#include <arpa/inet.h>
#include <cstdio>
#include <cstring>
#include <iterator>

#include "host-common/MediaVideoToolBoxUtils.h"

#ifndef MEDIA_VTB_MVHEVC_DEBUG
#define MEDIA_VTB_MVHEVC_DEBUG 0
#endif

#if MEDIA_VTB_MVHEVC_DEBUG
#define VTB_MVHEVC_DPRINT(fmt, ...)                                   \
    fprintf(stderr, "media-vtb-mvhevc-video-helper: %s:%d " fmt "\n", \
            __func__, __LINE__, ##__VA_ARGS__)
#else
#define VTB_MVHEVC_DPRINT(fmt, ...)
#endif

namespace android {
namespace emulation {

using ColorAspects = MediaSnapshotState::ColorAspects;
using FrameInfo = MediaSnapshotState::FrameInfo;
using HevcNaluType = MvHevcNaluParser::HevcNaluType;

namespace {

using CachedNaluList = std::vector<std::vector<uint8_t>>;
constexpr uint8_t kHvccConfigurationVersion = 1;
constexpr uint8_t kHevcNaluArrayCompletenessMask = 0x80;
constexpr uint8_t kHevcNaluTypeMask = 0x3f;
struct HvccRecordSummary {
    uint16_t minSpatialSegmentationIdc = 0;
    uint8_t parallelismType = 0;
    uint8_t numTemporalLayers = 0;
    uint8_t temporalIdNested = 0;
    uint8_t lengthSizeMinusOne = 3;
    bool valid = false;
};

struct SampleDescriptionAtoms {
    CFDataRef hvcc = nullptr;
    CFDataRef lhvc = nullptr;
    CFDataRef vexu = nullptr;
};

bool IsVclNaluType(HevcNaluType type) {
    return static_cast<uint8_t>(type) <=
           static_cast<uint8_t>(HevcNaluType::RSV_IRAP_VCL31);
}

bool UpdateOrAppendCachedParameterSet(CachedNaluList* cachedNalus,
                                      HevcNaluType type,
                                      const uint8_t* data,
                                      size_t size) {
    if (cachedNalus == nullptr || data == nullptr || size == 0) {
        return false;
    }

    const auto hasSameBytes = [data, size](const std::vector<uint8_t>& nalu) {
        return nalu.size() == size && memcmp(nalu.data(), data, size) == 0;
    };

    uint32_t parameterSetId = 0;
    const int layerId = MvHevcNaluParser::getNaluLayerId(data, size);
    const bool canResolveByParameterSetId =
            layerId >= 0 && MvHevcNaluParser::parseParameterSetId(
                                    type, data, size, &parameterSetId);

    if (canResolveByParameterSetId) {
        for (auto& cachedNalu : *cachedNalus) {
            uint32_t cachedParameterSetId = 0;
            if (MvHevcNaluParser::getNaluLayerId(cachedNalu.data(),
                                                 cachedNalu.size()) != layerId ||
                !MvHevcNaluParser::parseParameterSetId(
                        type, cachedNalu.data(), cachedNalu.size(),
                        &cachedParameterSetId) ||
                cachedParameterSetId != parameterSetId) {
                continue;
            }
            if (hasSameBytes(cachedNalu)) {
                return false;
            }
            cachedNalu.assign(data, data + size);
            return true;
        }
    } else {
        // Some auxiliary-layer SPS/PPS NALUs cannot be resolved to a stable
        // parameter-set ID. Fall back to byte-wise dedup so they still enter
        // the cache and remain available when VT builds the format description.
        for (const auto& cachedNalu : *cachedNalus) {
            if (hasSameBytes(cachedNalu)) {
                return false;
            }
        }
    }

    cachedNalus->emplace_back(data, data + size);
    return true;
}

void AppendByte(std::vector<uint8_t>* dst, uint8_t value) {
    if (dst == nullptr) {
        return;
    }
    dst->push_back(value);
}

void AppendBigEndian16(std::vector<uint8_t>* dst, uint16_t value) {
    if (dst == nullptr) {
        return;
    }
    dst->push_back(static_cast<uint8_t>((value >> 8) & 0xff));
    dst->push_back(static_cast<uint8_t>(value & 0xff));
}

void AppendBigEndian32(std::vector<uint8_t>* dst, uint32_t value) {
    if (dst == nullptr) {
        return;
    }
    dst->push_back(static_cast<uint8_t>((value >> 24) & 0xff));
    dst->push_back(static_cast<uint8_t>((value >> 16) & 0xff));
    dst->push_back(static_cast<uint8_t>((value >> 8) & 0xff));
    dst->push_back(static_cast<uint8_t>(value & 0xff));
}

void AppendFourCc(std::vector<uint8_t>* dst, const char (&tag)[5]) {
    if (dst == nullptr) {
        return;
    }
    dst->push_back(static_cast<uint8_t>(tag[0]));
    dst->push_back(static_cast<uint8_t>(tag[1]));
    dst->push_back(static_cast<uint8_t>(tag[2]));
    dst->push_back(static_cast<uint8_t>(tag[3]));
}

void AppendBytes(std::vector<uint8_t>* dst, const uint8_t* data, size_t size) {
    if (dst == nullptr || data == nullptr || size == 0) {
        return;
    }
    dst->insert(dst->end(), data, data + size);
}

void AppendChildAtom(std::vector<uint8_t>* parentPayload,
                     const char (&type)[5],
                     const std::vector<uint8_t>& childPayload) {
    if (parentPayload == nullptr) {
        return;
    }
    AppendBigEndian32(parentPayload,
                      static_cast<uint32_t>(8 + childPayload.size()));
    AppendFourCc(parentPayload, type);
    AppendBytes(parentPayload, childPayload.data(), childPayload.size());
}

CFDataRef CreateAtomPayload(const std::vector<uint8_t>& payload) {
    if (payload.empty()) {
        return nullptr;
    }
    return CFDataCreate(kCFAllocatorDefault, payload.data(), payload.size());
}

CFDataRef CopySampleDescriptionAtom(CMFormatDescriptionRef formatDescription,
                                    CFStringRef atomKey) {
    if (formatDescription == nullptr || atomKey == nullptr) {
        return nullptr;
    }
    CFDictionaryRef extensions =
            CMFormatDescriptionGetExtensions(formatDescription);
    if (extensions == nullptr) {
        return nullptr;
    }
    CFDictionaryRef sampleDescriptionAtoms = reinterpret_cast<
            CFDictionaryRef>(CFDictionaryGetValue(
            extensions,
            kCMFormatDescriptionExtension_SampleDescriptionExtensionAtoms));
    if (sampleDescriptionAtoms == nullptr) {
        return nullptr;
    }
    CFDataRef atom = reinterpret_cast<CFDataRef>(
            CFDictionaryGetValue(sampleDescriptionAtoms, atomKey));
    if (atom == nullptr || CFGetTypeID(atom) != CFDataGetTypeID()) {
        return nullptr;
    }
    return CFDataCreateCopy(kCFAllocatorDefault, atom);
}

bool ParseHvccRecordSummary(CFDataRef hvccAtom, HvccRecordSummary* summary) {
    if (hvccAtom == nullptr || summary == nullptr) {
        return false;
    }
    const CFIndex size = CFDataGetLength(hvccAtom);
    const uint8_t* data = CFDataGetBytePtr(hvccAtom);
    if (data == nullptr || size < 23 || data[0] != kHvccConfigurationVersion) {
        return false;
    }

    summary->minSpatialSegmentationIdc =
            static_cast<uint16_t>(((data[13] & 0x0f) << 8) | data[14]);
    summary->parallelismType = static_cast<uint8_t>(data[15] & 0x03);
    summary->numTemporalLayers = static_cast<uint8_t>((data[21] >> 3) & 0x07);
    summary->temporalIdNested = static_cast<uint8_t>((data[21] >> 2) & 0x01);
    summary->lengthSizeMinusOne = static_cast<uint8_t>(data[21] & 0x03);
    summary->valid = true;
    return true;
}

bool IsAuxiliaryLayerNalu(const std::vector<uint8_t>& nalu) {
    return MvHevcNaluParser::getNaluLayerId(nalu.data(), nalu.size()) > 0;
}

size_t CountAuxiliaryLayerNalus(const CachedNaluList& nalus) {
    return static_cast<size_t>(std::count_if(
            nalus.begin(), nalus.end(),
            [](const std::vector<uint8_t>& nalu) {
                return !nalu.empty() && IsAuxiliaryLayerNalu(nalu);
            }));
}

uint8_t NaluTypeToByte(HevcNaluType type) {
    return static_cast<uint8_t>(type) & kHevcNaluTypeMask;
}

void AppendLhvcArray(std::vector<uint8_t>* lhvcPayload,
                     HevcNaluType type,
                     const CachedNaluList& nalus,
                     bool arrayCompleteness,
                     size_t* numArrays) {
    if (lhvcPayload == nullptr || numArrays == nullptr) {
        return;
    }

    std::vector<const std::vector<uint8_t>*> filteredNalus;
    filteredNalus.reserve(nalus.size());
    for (const auto& nalu : nalus) {
        if (!IsAuxiliaryLayerNalu(nalu)) {
            continue;
        }
        filteredNalus.push_back(&nalu);
    }
    if (filteredNalus.empty()) {
        return;
    }

    AppendByte(
            lhvcPayload,
            static_cast<uint8_t>(
                    (arrayCompleteness ? kHevcNaluArrayCompletenessMask : 0) |
                    NaluTypeToByte(type)));
    AppendBigEndian16(lhvcPayload, static_cast<uint16_t>(filteredNalus.size()));
    for (const auto* nalu : filteredNalus) {
        AppendBigEndian16(lhvcPayload, static_cast<uint16_t>(nalu->size()));
        AppendBytes(lhvcPayload, nalu->data(), nalu->size());
    }
    ++(*numArrays);
}

CFDataRef CreateLhvcAtomPayload(CFDataRef hvccAtom,
                                const CachedNaluList& vpsNalUnits,
                                const CachedNaluList& spsNalUnits,
                                const CachedNaluList& ppsNalUnits) {
    HvccRecordSummary hvccSummary;
    if (!ParseHvccRecordSummary(hvccAtom, &hvccSummary) || !hvccSummary.valid) {
        return nullptr;
    }

    std::vector<uint8_t> lhvcPayload;
    lhvcPayload.reserve(128);
    AppendByte(&lhvcPayload, kHvccConfigurationVersion);
    AppendBigEndian16(&lhvcPayload,
                      static_cast<uint16_t>(
                              0xf000 | hvccSummary.minSpatialSegmentationIdc));
    AppendByte(&lhvcPayload,
               static_cast<uint8_t>(0xfc | hvccSummary.parallelismType));
    // lhvC omits most of the hvcC header. Reuse hvcC timing and NAL-length
    // fields so VT sees the same base config plus the auxiliary-layer arrays.
    AppendByte(
            &lhvcPayload,
            static_cast<uint8_t>((0x3u << 6) |
                                 ((hvccSummary.numTemporalLayers & 0x07) << 3) |
                                 ((hvccSummary.temporalIdNested & 0x01) << 2) |
                                 (hvccSummary.lengthSizeMinusOne & 0x03)));

    const size_t numArraysOffset = lhvcPayload.size();
    AppendByte(&lhvcPayload, 0);

    size_t numArrays = 0;
    AppendLhvcArray(&lhvcPayload, HevcNaluType::VPS, vpsNalUnits, true,
                    &numArrays);
    AppendLhvcArray(&lhvcPayload, HevcNaluType::SPS, spsNalUnits, true,
                    &numArrays);
    AppendLhvcArray(&lhvcPayload, HevcNaluType::PPS, ppsNalUnits, true,
                    &numArrays);
    if (numArrays == 0) {
        return nullptr;
    }

    lhvcPayload[numArraysOffset] = static_cast<uint8_t>(numArrays);
    return CreateAtomPayload(lhvcPayload);
}

CFDataRef CreateStereoVexuAtomPayload() {
    std::vector<uint8_t> striPayload;
    striPayload.reserve(5);
    AppendBigEndian32(&striPayload, 0);
    // We only know the stream is stereo. Keep hero-eye/baseline metadata unset;
    // eye routing still comes from the parsed layer/view mapping and VT tags.
    AppendByte(&striPayload, 0x03);

    std::vector<uint8_t> eyesPayload;
    eyesPayload.reserve(21);
    AppendChildAtom(&eyesPayload, "stri", striPayload);

    std::vector<uint8_t> vexuPayload;
    vexuPayload.reserve(eyesPayload.size() + 8);
    AppendChildAtom(&vexuPayload, "eyes", eyesPayload);
    return CreateAtomPayload(vexuPayload);
}

size_t AppendNonEmptyParameterSets(
        const CachedNaluList& nalus,
        std::vector<const uint8_t*>& parameterSetPointers,
        std::vector<size_t>& parameterSetSizes) {
    size_t addedCount = 0;
    for (const auto& nalu : nalus) {
        if (nalu.empty()) {
            continue;
        }
        parameterSetPointers.push_back(nalu.data());
        parameterSetSizes.push_back(nalu.size());
        ++addedCount;
    }
    return addedCount;
}

CFDictionaryRef CreateMvHevcExtensions(
        CMFormatDescriptionRef baseFormatDescription,
        const CachedNaluList& vpsNalUnits,
        const CachedNaluList& spsNalUnits,
        const CachedNaluList& ppsNalUnits,
        SampleDescriptionAtoms* atomsSummary) {
    if (baseFormatDescription == nullptr) {
        return nullptr;
    }

    // The emulator currently receives Annex-B access units only, so build the
    // MV sample-description atoms locally. If upstream later provides hvcC/lhvC
    // blobs, pass them through instead of rebuilding them from VPS/SPS/PPS.
    CFDataRef hvccAtom =
            CopySampleDescriptionAtom(baseFormatDescription, CFSTR("hvcC"));
    if (hvccAtom == nullptr) {
        return nullptr;
    }

    CFDataRef lhvcAtom = CreateLhvcAtomPayload(hvccAtom, vpsNalUnits,
                                               spsNalUnits, ppsNalUnits);
    CFDataRef vexuAtom = CreateStereoVexuAtomPayload();

    CFDictionaryRef baseExtensions =
            CMFormatDescriptionGetExtensions(baseFormatDescription);
    CFMutableDictionaryRef extensions =
            baseExtensions != nullptr
                    ? CFDictionaryCreateMutableCopy(kCFAllocatorDefault, 0,
                                                    baseExtensions)
                    : CFDictionaryCreateMutable(
                              kCFAllocatorDefault, 1,
                              &kCFTypeDictionaryKeyCallBacks,
                              &kCFTypeDictionaryValueCallBacks);
    if (extensions == nullptr) {
        CFRelease(hvccAtom);
        if (lhvcAtom != nullptr) {
            CFRelease(lhvcAtom);
        }
        if (vexuAtom != nullptr) {
            CFRelease(vexuAtom);
        }
        return nullptr;
    }

    CFMutableDictionaryRef sampleDescriptionAtoms = CFDictionaryCreateMutable(
            kCFAllocatorDefault, 3, &kCFTypeDictionaryKeyCallBacks,
            &kCFTypeDictionaryValueCallBacks);
    if (baseExtensions != nullptr) {
        CFDictionaryRef baseAtoms = reinterpret_cast<
                CFDictionaryRef>(CFDictionaryGetValue(
                baseExtensions,
                kCMFormatDescriptionExtension_SampleDescriptionExtensionAtoms));
        if (baseAtoms != nullptr &&
            CFGetTypeID(baseAtoms) == CFDictionaryGetTypeID()) {
            CFRelease(sampleDescriptionAtoms);
            sampleDescriptionAtoms = CFDictionaryCreateMutableCopy(
                    kCFAllocatorDefault, 0, baseAtoms);
        }
    }
    if (sampleDescriptionAtoms == nullptr) {
        CFRelease(extensions);
        CFRelease(hvccAtom);
        if (lhvcAtom != nullptr) {
            CFRelease(lhvcAtom);
        }
        if (vexuAtom != nullptr) {
            CFRelease(vexuAtom);
        }
        return nullptr;
    }

    CFDictionarySetValue(sampleDescriptionAtoms, CFSTR("hvcC"), hvccAtom);
    if (lhvcAtom != nullptr) {
        CFDictionarySetValue(sampleDescriptionAtoms, CFSTR("lhvC"), lhvcAtom);
    }
    if (vexuAtom != nullptr) {
        CFDictionarySetValue(sampleDescriptionAtoms, CFSTR("vexu"), vexuAtom);
    }
    CFDictionarySetValue(
            extensions,
            kCMFormatDescriptionExtension_SampleDescriptionExtensionAtoms,
            sampleDescriptionAtoms);

    if (atomsSummary != nullptr) {
        atomsSummary->hvcc = hvccAtom;
        atomsSummary->lhvc = lhvcAtom;
        atomsSummary->vexu = vexuAtom;
    } else {
        CFRelease(hvccAtom);
        if (lhvcAtom != nullptr) {
            CFRelease(lhvcAtom);
        }
        if (vexuAtom != nullptr) {
            CFRelease(vexuAtom);
        }
    }
    CFRelease(sampleDescriptionAtoms);
    return extensions;
}

}  // namespace

MediaVideoToolBoxMvHevcVideoHelper::MediaVideoToolBoxMvHevcVideoHelper(
        int w,
        int h,
        OutputTreatmentMode outputMode)
    : mOutputHeight(h),
      mOutputWidth(w) {
    mIgnoreDecoderOutput = (outputMode == OutputTreatmentMode::IGNORE_RESULT);
    VTB_MVHEVC_DPRINT("ctor width=%d height=%d output=%s", w, h,
                      mIgnoreDecoderOutput ? "ignore" : "save");
}

MediaVideoToolBoxMvHevcVideoHelper::~MediaVideoToolBoxMvHevcVideoHelper() {
    deInit();
}

bool MediaVideoToolBoxMvHevcVideoHelper::init() {
    deInit();
    mErrorCode = noErr;
    mIsGood = true;
    mColorAspects = {};
    VTB_MVHEVC_DPRINT("init completed");
    return true;
}

void MediaVideoToolBoxMvHevcVideoHelper::deInit() {
    VTB_MVHEVC_DPRINT("deInit session=%p format=%p saved_frames=%zu "
                      "pending_frames=%zu",
                      mDecoderSession, mFormatDescription,
                      mSavedDecodedFrames.size(), mPendingFrames.size());
    drainVideoToolboxSession(/*emitDelayedFrames=*/true, "deInit");
    resetDecoderSession();
    resetFormatDescription();
    recycleQueuedFrames();

    mInputNalus.clear();
    clearCachedCodecConfig();
    mStagedDecodedFrame.clear();
    mStagedDecodedFrame.shrink_to_fit();

    mOutputBufferSize = 0;
    mErrorCode = noErr;
    mIsGood = true;
    mSessionReady = false;
    mViewMappingReady = false;
    mLayerViewMapping = {};
    mOutputSequenceNumber = 0;
    mColorAspects = {};
}

void MediaVideoToolBoxMvHevcVideoHelper::clearCachedCodecConfig() {
    mVpsNalUnits.clear();
    mSpsNalUnits.clear();
    mPpsNalUnits.clear();
}

bool MediaVideoToolBoxMvHevcVideoHelper::setLayerViewMapping(
        const std::array<MvHevcNaluParser::MvHevcLayerView, 2>& mapping) {
    if (mapping[0].layerId == mapping[1].layerId ||
        mapping[0].viewId == mapping[1].viewId) {
        VTB_MVHEVC_DPRINT(
                "reject invalid layer/view mapping: "
                "(layer=%u view=%u) (layer=%u view=%u)",
                mapping[0].layerId, mapping[0].viewId, mapping[1].layerId,
                mapping[1].viewId);
        return false;
    }
    if (mViewMappingReady && !hasConsistentLayerViewMapping(mapping)) {
        VTB_MVHEVC_DPRINT(
                "reject remapped layer/view pair after initialization");
        return false;
    }
    mLayerViewMapping = mapping;
    mViewMappingReady = true;
    VTB_MVHEVC_DPRINT(
            "accepted layer/view mapping: "
            "(layer=%u view=%u) (layer=%u view=%u)",
            mapping[0].layerId, mapping[0].viewId, mapping[1].layerId,
            mapping[1].viewId);
    return true;
}

bool MediaVideoToolBoxMvHevcVideoHelper::hasConsistentLayerViewMapping(
        const std::array<MvHevcNaluParser::MvHevcLayerView, 2>& mapping) const {
    return mLayerViewMapping[0].layerId == mapping[0].layerId &&
           mLayerViewMapping[0].viewId == mapping[0].viewId &&
           mLayerViewMapping[1].layerId == mapping[1].layerId &&
           mLayerViewMapping[1].viewId == mapping[1].viewId;
}

void MediaVideoToolBoxMvHevcVideoHelper::decode(const uint8_t* frame,
                                                size_t size,
                                                uint64_t inputPts) {
    if (!splitAccessUnitIntoNalus(frame, size)) {
        VTB_MVHEVC_DPRINT("failed to split access unit pts=%llu size=%zu",
                          static_cast<unsigned long long>(inputPts), size);
        mIsGood = false;
        mErrorCode = paramErr;
        return;
    }

    const AccessUnitInspection inspection = inspectCurrentAccessUnit();
    if (!inspection.hasVclNalu) {
        mInputNalus.clear();
        return;
    }

    // Keep decode() shallow: inspect/cache the AU, ensure VT is ready, then
    // submit the VCL payload.
    if (!prepareSessionForAccessUnit(inputPts,
                                     inspection.hasRandomAccessPoint)) {
        mInputNalus.clear();
        return;
    }

    const OSStatus status = decodeAccessUnit(inputPts);
    if (status != noErr) {
        VTB_MVHEVC_DPRINT("decodeAccessUnit failed pts=%llu status=%d",
                          static_cast<unsigned long long>(inputPts), status);
        mIsGood = false;
    }
    mInputNalus.clear();
}

MediaVideoToolBoxMvHevcVideoHelper::AccessUnitInspection
MediaVideoToolBoxMvHevcVideoHelper::inspectCurrentAccessUnit() {
    AccessUnitInspection inspection;
    for (const auto& nalu : mInputNalus) {
        if (MvHevcNaluParser::isParameterSetNalu(nalu.type)) {
            cacheCodecConfigNalu(nalu);
            continue;
        }
        if (!IsVclNaluType(nalu.type)) {
            // Non-VCL NALUs such as AUD/EOS are parsed only for stream
            // bookkeeping. They are never submitted to VT as decode payload.
            continue;
        }
        inspection.hasVclNalu = true;
        inspection.hasRandomAccessPoint =
                inspection.hasRandomAccessPoint ||
                MvHevcNaluParser::isIrapNalu(nalu.type);
    }
    return inspection;
}

void MediaVideoToolBoxMvHevcVideoHelper::cacheCodecConfigNalu(
        const InputNalu& nalu) {
    switch (nalu.type) {
        case HevcNaluType::VPS:
            if (UpdateOrAppendCachedParameterSet(&mVpsNalUnits, nalu.type,
                                                 nalu.data, nalu.size)) {
                // SPS and PPS are scoped by the VPS, so rebuild them from
                // subsequent access units. The Generic decoder owns the
                // validated layer/view mapping for this context.
                mSpsNalUnits.clear();
                mPpsNalUnits.clear();
                mSessionReady = false;
            }
            break;
        case HevcNaluType::SPS:
            if (UpdateOrAppendCachedParameterSet(&mSpsNalUnits, nalu.type,
                                                 nalu.data, nalu.size)) {
                mSessionReady = false;
            }
            break;
        case HevcNaluType::PPS:
            if (UpdateOrAppendCachedParameterSet(&mPpsNalUnits, nalu.type,
                                                 nalu.data, nalu.size)) {
                mSessionReady = false;
            }
            break;
        default:
            break;
    }
}

bool MediaVideoToolBoxMvHevcVideoHelper::prepareSessionForAccessUnit(
        uint64_t inputPts,
        bool hasRandomAccessPoint) {
    if (hasRandomAccessPoint && !mSessionReady) {
        createFormatDescription();
        if (mFormatDescription == nullptr || !mIsGood) {
            return false;
        }

        const bool needsNewSession =
                !mDecoderSession ||
                !VTDecompressionSessionCanAcceptFormatDescription(
                        mDecoderSession, mFormatDescription);
        if (needsNewSession) {
            // Flush before reconfiguration so already decoded frames stay
            // visible to the guest in order.
            flush();
            resetDecoderSession();
            createDecompressionSession();
        }
        if (mIsGood) {
            mSessionReady = true;
        }
        return mIsGood;
    }

    if (mSessionReady) {
        return true;
    }

    // Wait for the first random access point so VT never decodes delta
    // pictures against an uninitialized reference state.
    VTB_MVHEVC_DPRINT("skip delta access unit before session is ready pts=%llu",
                      static_cast<unsigned long long>(inputPts));
    return false;
}

void MediaVideoToolBoxMvHevcVideoHelper::flush() {
    drainVideoToolboxSession(/*emitDelayedFrames=*/true, "flush");
    for (auto& entry : mPendingFrames) {
        mSavedDecodedFrames.push_back(std::move(entry.second));
    }
    mPendingFrames.clear();
}

bool MediaVideoToolBoxMvHevcVideoHelper::receiveFrame(FrameInfo* pFrameInfo) {
    if (mSavedDecodedFrames.empty() &&
        pendingStereoTimestampCount() > kMaxPendingStereoTimestamps &&
        hasCompleteStereoPairForOldestPts()) {
        promoteOldestStereoPairToSaved();
    }
    return MediaVideoHelper::receiveFrame(pFrameInfo);
}

std::vector<MediaSnapshotState::FrameInfo>
MediaVideoToolBoxMvHevcVideoHelper::copyReorderWindowFrames() const {
    std::vector<MediaSnapshotState::FrameInfo> frames;
    frames.reserve(mPendingFrames.size());
    for (const auto& entry : mPendingFrames) {
        frames.push_back(entry.second);
    }
    return frames;
}

bool MediaVideoToolBoxMvHevcVideoHelper::splitAccessUnitIntoNalus(
        const uint8_t* frame,
        size_t size) {
    mInputNalus.clear();
    while (size > 0) {
        const uint8_t* remainingFrame = parseOneNalu(frame, size);
        if (remainingFrame == nullptr) {
            return false;
        }
        const size_t consumed = static_cast<size_t>(remainingFrame - frame);
        if (consumed == 0 || consumed > size) {
            VTB_MVHEVC_DPRINT(
                    "invalid AU parsing progress consumed=%zu size=%zu",
                    consumed, size);
            return false;
        }
        frame = remainingFrame;
        size -= consumed;
    }
    return !mInputNalus.empty();
}

const uint8_t* MediaVideoToolBoxMvHevcVideoHelper::parseOneNalu(
        const uint8_t* frame,
        size_t size) {
    if (frame == nullptr || size == 0) {
        return nullptr;
    }

    const uint8_t* currentNalu =
            MvHevcNaluParser::getNextStartCodeHeader(frame, size);
    if (currentNalu == nullptr) {
        VTB_MVHEVC_DPRINT("no HEVC start code found in remaining AU bytes=%zu",
                          size);
        return nullptr;
    }

    const size_t remainingSize =
            size - static_cast<size_t>(currentNalu - frame);
    size_t currentNaluSize = remainingSize;

    const HevcNaluType currentType = MvHevcNaluParser::getFrameNaluType(
            currentNalu, currentNaluSize, nullptr);
    if (currentType == HevcNaluType::Undefined) {
        VTB_MVHEVC_DPRINT("failed to identify HEVC NALU type size=%zu",
                          currentNaluSize);
        return nullptr;
    }

    const size_t startCodeSize =
            MvHevcNaluParser::getStartCodeSize(currentNalu, currentNaluSize);
    if (startCodeSize == 0 || startCodeSize >= remainingSize) {
        VTB_MVHEVC_DPRINT("invalid HEVC start code size=%zu remaining=%zu",
                          startCodeSize, remainingSize);
        return nullptr;
    }
    const uint8_t* nextNalu = MvHevcNaluParser::getNextStartCodeHeader(
            currentNalu + startCodeSize, remainingSize - startCodeSize);
    if (nextNalu != nullptr) {
        currentNaluSize = static_cast<size_t>(nextNalu - currentNalu);
    }

    const uint8_t* remainingFrame = currentNalu + currentNaluSize;
    const uint8_t* payload = nullptr;
    const HevcNaluType naluType = MvHevcNaluParser::getFrameNaluType(
            currentNalu, currentNaluSize, &payload);
    if (naluType == HevcNaluType::Undefined || payload == nullptr ||
        payload < currentNalu || payload > currentNalu + currentNaluSize) {
        VTB_MVHEVC_DPRINT(
                "failed to extract HEVC payload type=%u size=%zu "
                "payload=%p current=%p",
                static_cast<unsigned>(naluType), currentNaluSize, payload,
                currentNalu);
        return nullptr;
    }

    const size_t payloadSize =
            currentNaluSize - static_cast<size_t>(payload - currentNalu);
    if (MvHevcNaluParser::isParameterSetNalu(naluType)) {
        mInputNalus.emplace_back(naluType, payload, payloadSize);
    } else {
        // Keep the start code so only this access unit needs conversion to
        // length-prefixed form.
        mInputNalus.emplace_back(naluType, currentNalu, currentNaluSize);
    }
    return remainingFrame;
}

int MediaVideoToolBoxMvHevcVideoHelper::decodeAccessUnit(uint64_t pts) {
    if (mDecoderSession == nullptr || mFormatDescription == nullptr) {
        VTB_MVHEVC_DPRINT("decodeAccessUnit without valid VT state");
        mErrorCode = paramErr;
        return paramErr;
    }

    size_t totalSampleSize = 0;
    for (const auto& nalu : mInputNalus) {
        if (!IsVclNaluType(nalu.type)) {
            continue;
        }
        const size_t startCodeSize =
                MvHevcNaluParser::getStartCodeSize(nalu.data, nalu.size);
        if (startCodeSize == 0 || nalu.size <= startCodeSize) {
            VTB_MVHEVC_DPRINT("invalid VCL start code while building sample");
            mErrorCode = paramErr;
            return paramErr;
        }
        totalSampleSize += sizeof(uint32_t) + (nalu.size - startCodeSize);
    }

    std::vector<uint8_t> sampleData;
    sampleData.reserve(totalSampleSize);
    for (const auto& nalu : mInputNalus) {
        if (!IsVclNaluType(nalu.type)) {
            continue;
        }
        if (!appendLengthPrefixedNalu(nalu.data, nalu.size, &sampleData)) {
            mErrorCode = paramErr;
            return paramErr;
        }
    }
    if (sampleData.empty()) {
        VTB_MVHEVC_DPRINT("no VCL payload found while building sample");
        mErrorCode = paramErr;
        return paramErr;
    }

    CMSampleBufferRef sampleBuffer = createSampleBuffer(
            mFormatDescription, sampleData.data(), sampleData.size());
    if (sampleBuffer == nullptr) {
        VTB_MVHEVC_DPRINT("failed to create CMSampleBuffer size=%zu",
                          sampleData.size());
        mErrorCode = paramErr;
        return paramErr;
    }

    // Wait here so each decode call drains the corresponding callback batch
    // into the helper-local reorder window before control returns to Generic.
    OSStatus status = CMSampleBufferSetOutputPresentationTimeStamp(
            sampleBuffer, CMTimeMake(pts, 1));
    VTDecodeInfoFlags decodeInfoFlags = 0;
    if (status == noErr) {
        status = VTDecompressionSessionDecodeFrame(
                mDecoderSession, sampleBuffer, 0, nullptr, &decodeInfoFlags);
    }
    if (status == noErr) {
        status = VTDecompressionSessionWaitForAsynchronousFrames(
                mDecoderSession);
    }

    mErrorCode = status;
    if (status != noErr) {
        VTB_MVHEVC_DPRINT("VT decode failed pts=%llu status=%d sample_size=%zu",
                          static_cast<unsigned long long>(pts), status,
                          sampleData.size());
        mIsGood = false;
    }
    CFRelease(sampleBuffer);
    return status;
}

bool MediaVideoToolBoxMvHevcVideoHelper::appendLengthPrefixedNalu(
        const uint8_t* nalu,
        size_t size,
        std::vector<uint8_t>* sampleData) {
    if (nalu == nullptr || sampleData == nullptr) {
        return false;
    }

    const size_t startCodeSize = MvHevcNaluParser::getStartCodeSize(nalu, size);
    if (startCodeSize == 0 || size <= startCodeSize) {
        return false;
    }

    const size_t payloadSize = size - startCodeSize;
    if (payloadSize > UINT32_MAX) {
        return false;
    }
    const uint32_t networkOrderPayloadSize = htonl(payloadSize);
    const size_t oldSize = sampleData->size();
    sampleData->resize(oldSize + sizeof(networkOrderPayloadSize) + payloadSize);
    memcpy(sampleData->data() + oldSize, &networkOrderPayloadSize,
           sizeof(networkOrderPayloadSize));
    memcpy(sampleData->data() + oldSize + sizeof(networkOrderPayloadSize),
           nalu + startCodeSize, payloadSize);
    return true;
}

void MediaVideoToolBoxMvHevcVideoHelper::
        videoToolboxMultiImageDecompressCallback(
                void* opaque,
                void* sourceFrameRefCon,
                OSStatus status,
                VTDecodeInfoFlags flags,
                CMTaggedBufferGroupRef taggedBufferGroup,
                CMTime pts,
                CMTime duration) {
    (void)flags;
    (void)duration;

    (void)sourceFrameRefCon;
    auto* helper = static_cast<MediaVideoToolBoxMvHevcVideoHelper*>(opaque);
    if (status != noErr) {
        VTB_MVHEVC_DPRINT("callback returned error pts=%lld status=%d",
                          static_cast<long long>(pts.value), status);
        helper->mIsGood = false;
        helper->mErrorCode = status;
        return;
    }
    if (taggedBufferGroup == nullptr) {
        VTB_MVHEVC_DPRINT("callback returned null tagged buffer group");
        helper->mIsGood = false;
        helper->mErrorCode = paramErr;
        return;
    }
    const CMItemCount imageCount =
            CMTaggedBufferGroupGetCount(taggedBufferGroup);
    bool savedAnyImage = false;
    for (CMItemCount i = 0; i < imageCount; ++i) {
        CMTagCollectionRef tagCollection =
                CMTaggedBufferGroupGetTagCollectionAtIndex(taggedBufferGroup,
                                                           i);
        CVPixelBufferRef pixelBuffer =
                CMTaggedBufferGroupGetCVPixelBufferAtIndex(taggedBufferGroup,
                                                           i);
        const LayerTagInfo tagInfo = parseTagCollection(tagCollection);
        const int viewId =
                tagInfo.hasLayer ? helper->viewIdForLayer(tagInfo.layerId) : -1;
        if (pixelBuffer == nullptr || viewId < 0) {
            VTB_MVHEVC_DPRINT(
                    "invalid callback output pixelBuffer=%p "
                    "hasLayer=%d layerId=%lld viewId=%d",
                    pixelBuffer, tagInfo.hasLayer,
                    static_cast<long long>(tagInfo.layerId), viewId);
            helper->mIsGood = false;
            helper->mErrorCode = paramErr;
            continue;
        }
        // The layer id is the only stable eye-routing signal in the tagged
        // output.
        helper->saveDecodedImage(pixelBuffer, pts.value, viewId);
        savedAnyImage = savedAnyImage || helper->mIsGood;
    }

    if (!savedAnyImage) {
        helper->mIsGood = false;
        helper->mErrorCode = paramErr;
    }
}

void MediaVideoToolBoxMvHevcVideoHelper::
        videoToolboxSingleImageDecompressCallback(void* opaque,
                                                  void* sourceFrameRefCon,
                                                  OSStatus status,
                                                  VTDecodeInfoFlags flags,
                                                  CVImageBufferRef imageBuffer,
                                                  CMTime pts,
                                                  CMTime duration) {
    (void)flags;
    (void)duration;

    (void)sourceFrameRefCon;
    auto* helper = static_cast<MediaVideoToolBoxMvHevcVideoHelper*>(opaque);
    VTB_MVHEVC_DPRINT(
            "unexpected single-image callback status=%d imageBuffer=%p "
            "pts=%lld",
            status, imageBuffer, static_cast<long long>(pts.value));
    if (status != noErr) {
        helper->mIsGood = false;
        helper->mErrorCode = status;
        return;
    }

    // MV-HEVC should return a tagged buffer group after
    // RequestedMVHEVCVideoLayerIDs is applied. A single-image callback means
    // VT did not enter the multiview output path.
    helper->mIsGood = false;
    helper->mErrorCode = paramErr;
}

MediaVideoToolBoxMvHevcVideoHelper::LayerTagInfo
MediaVideoToolBoxMvHevcVideoHelper::parseTagCollection(
        CMTagCollectionRef tagCollection) {
    LayerTagInfo tagInfo;
    if (tagCollection == nullptr) {
        return tagInfo;
    }

    const CMItemCount tagCount = CMTagCollectionGetCount(tagCollection);
    if (tagCount <= 0) {
        return tagInfo;
    }

    std::vector<CMTag> tags(static_cast<size_t>(tagCount));
    CMItemCount copiedTags = 0;
    if (CMTagCollectionGetTags(tagCollection, tags.data(), tagCount,
                               &copiedTags) != noErr) {
        return tagInfo;
    }

    for (CMItemCount i = 0; i < copiedTags; ++i) {
        const CMTag tag = tags[static_cast<size_t>(i)];
        if (!CMTagIsValid(tag)) {
            continue;
        }
        if (tag.category == kCMTagCategory_VideoLayerID &&
            CMTagHasSInt64Value(tag)) {
            tagInfo.layerId = CMTagGetSInt64Value(tag);
            tagInfo.hasLayer = true;
            break;
        }
    }
    return tagInfo;
}

OSType MediaVideoToolBoxMvHevcVideoHelper::expectedPixelFormat() {
    return kCVPixelFormatType_420YpCbCr8Planar;
}

CFDictionaryRef
MediaVideoToolBoxMvHevcVideoHelper::createOutputBufferAttributes(
        int width,
        int height,
        OSType pixelFormat) {
    const bool requiresIoSurface =
            pixelFormat == kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
    CFNumberRef widthRef =
            CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &width);
    CFNumberRef heightRef =
            CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &height);
    CFNumberRef pixelFormatRef = CFNumberCreate(
            kCFAllocatorDefault, kCFNumberSInt32Type, &pixelFormat);
    CFMutableDictionaryRef bufferAttributes = CFDictionaryCreateMutable(
            kCFAllocatorDefault, 4, &kCFTypeDictionaryKeyCallBacks,
            &kCFTypeDictionaryValueCallBacks);
    CFMutableDictionaryRef ioSurfaceProperties = nullptr;
    if (requiresIoSurface) {
        ioSurfaceProperties = CFDictionaryCreateMutable(
                kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks,
                &kCFTypeDictionaryValueCallBacks);
    }

    if (widthRef == nullptr || heightRef == nullptr ||
        pixelFormatRef == nullptr || bufferAttributes == nullptr ||
        (requiresIoSurface && ioSurfaceProperties == nullptr)) {
        if (ioSurfaceProperties != nullptr) {
            CFRelease(ioSurfaceProperties);
        }
        if (bufferAttributes != nullptr) {
            CFRelease(bufferAttributes);
        }
        if (pixelFormatRef != nullptr) {
            CFRelease(pixelFormatRef);
        }
        if (heightRef != nullptr) {
            CFRelease(heightRef);
        }
        if (widthRef != nullptr) {
            CFRelease(widthRef);
        }
        return nullptr;
    }

    CFDictionarySetValue(bufferAttributes, kCVPixelBufferPixelFormatTypeKey,
                         pixelFormatRef);
    CFDictionarySetValue(bufferAttributes, kCVPixelBufferWidthKey, widthRef);
    CFDictionarySetValue(bufferAttributes, kCVPixelBufferHeightKey, heightRef);
    if (requiresIoSurface) {
        CFDictionarySetValue(bufferAttributes,
                             kCVPixelBufferIOSurfacePropertiesKey,
                             ioSurfaceProperties);
        CFDictionarySetValue(
                bufferAttributes,
                kCVPixelBufferIOSurfaceOpenGLTextureCompatibilityKey,
                kCFBooleanTrue);
    }

    if (ioSurfaceProperties != nullptr) {
        CFRelease(ioSurfaceProperties);
    }
    CFRelease(pixelFormatRef);
    CFRelease(heightRef);
    CFRelease(widthRef);
    return bufferAttributes;
}

CMSampleBufferRef MediaVideoToolBoxMvHevcVideoHelper::createSampleBuffer(
        CMFormatDescriptionRef formatDescription,
        void* buffer,
        size_t size) {
    if (formatDescription == nullptr || buffer == nullptr || size == 0) {
        return nullptr;
    }

    CMBlockBufferRef blockBuffer = nullptr;
    CMSampleBufferRef sampleBuffer = nullptr;
    OSStatus status = CMBlockBufferCreateWithMemoryBlock(
            kCFAllocatorDefault, buffer, size, kCFAllocatorNull, nullptr, 0,
            size, 0, &blockBuffer);
    if (status == noErr) {
        status = CMSampleBufferCreate(kCFAllocatorDefault, blockBuffer, true, 0,
                                      0, formatDescription, 1, 0, nullptr, 0,
                                      nullptr, &sampleBuffer);
    }
    if (blockBuffer != nullptr) {
        CFRelease(blockBuffer);
    }
    return status == noErr ? sampleBuffer : nullptr;
}

void MediaVideoToolBoxMvHevcVideoHelper::resetDecoderSession() {
    if (mDecoderSession != nullptr) {
        VTDecompressionSessionInvalidate(mDecoderSession);
        CFRelease(mDecoderSession);
        mDecoderSession = nullptr;
    }
}

void MediaVideoToolBoxMvHevcVideoHelper::resetFormatDescription() {
    if (mFormatDescription != nullptr) {
        CFRelease(mFormatDescription);
        mFormatDescription = nullptr;
    }
}

void MediaVideoToolBoxMvHevcVideoHelper::drainVideoToolboxSession(
        bool emitDelayedFrames,
        const char* reason) {
    if (mDecoderSession == nullptr) {
        return;
    }

    if (emitDelayedFrames) {
        const OSStatus finishStatus =
                VTDecompressionSessionFinishDelayedFrames(mDecoderSession);
        if (finishStatus != noErr) {
            VTB_MVHEVC_DPRINT("%s: FinishDelayedFrames failed status=%d",
                              reason, finishStatus);
            mIsGood = false;
            mErrorCode = finishStatus;
            return;
        }
    }

    const OSStatus waitStatus =
            VTDecompressionSessionWaitForAsynchronousFrames(mDecoderSession);
    if (waitStatus != noErr) {
        VTB_MVHEVC_DPRINT("%s: WaitForAsynchronousFrames failed status=%d",
                          reason, waitStatus);
        mIsGood = false;
        mErrorCode = waitStatus;
    }
}

void MediaVideoToolBoxMvHevcVideoHelper::
        updateOutputDimensionsFromFormatDescription() {
    if (mFormatDescription == nullptr) {
        return;
    }

    const CMVideoDimensions dimensions =
            CMVideoFormatDescriptionGetDimensions(mFormatDescription);
    if (dimensions.width <= 0 || dimensions.height <= 0) {
        VTB_MVHEVC_DPRINT("invalid format dimensions width=%d height=%d",
                          dimensions.width, dimensions.height);
        mIsGood = false;
        mErrorCode = paramErr;
        return;
    }
    mOutputWidth = static_cast<unsigned int>(dimensions.width);
    mOutputHeight = static_cast<unsigned int>(dimensions.height);
}

void MediaVideoToolBoxMvHevcVideoHelper::createFormatDescription() {
    resetFormatDescription();

    // Flatten cached parameter-set NALUs into the pointer/size arrays expected
    // by CoreMedia.
    std::vector<const uint8_t*> parameterSetPointers;
    std::vector<size_t> parameterSetSizes;
    const size_t parameterSetCapacity =
            mVpsNalUnits.size() + mSpsNalUnits.size() + mPpsNalUnits.size();
    parameterSetPointers.reserve(parameterSetCapacity);
    parameterSetSizes.reserve(parameterSetCapacity);

    const size_t vpsCount = AppendNonEmptyParameterSets(
            mVpsNalUnits, parameterSetPointers, parameterSetSizes);
    const size_t spsCount = AppendNonEmptyParameterSets(
            mSpsNalUnits, parameterSetPointers, parameterSetSizes);
    const size_t ppsCount = AppendNonEmptyParameterSets(
            mPpsNalUnits, parameterSetPointers, parameterSetSizes);
    const size_t auxSpsCount = CountAuxiliaryLayerNalus(mSpsNalUnits);
    const size_t auxPpsCount = CountAuxiliaryLayerNalus(mPpsNalUnits);
    if (vpsCount == 0 || spsCount == 0 || ppsCount == 0) {
        VTB_MVHEVC_DPRINT(
                "missing parameter sets for format description "
                "vps=%zu sps=%zu pps=%zu",
                vpsCount, spsCount, ppsCount);
        mIsGood = false;
        mErrorCode = paramErr;
        return;
    }
    if (auxSpsCount == 0 || auxPpsCount == 0) {
        VTB_MVHEVC_DPRINT(
                "incomplete auxiliary parameter sets for MV format "
                "description vps=%zu sps=%zu pps=%zu aux_sps=%zu aux_pps=%zu",
                vpsCount, spsCount, ppsCount, auxSpsCount, auxPpsCount);
        // VideoToolbox stereo decode requires a complete auxiliary-layer
        // configuration. Fall back to software instead of creating a partial
        // hvcC/lhvC pair that later fails in the multi-image callback.
        mIsGood = false;
        mErrorCode = paramErr;
        return;
    }

    CMFormatDescriptionRef baseFormatDescription = nullptr;
    OSStatus status = CMVideoFormatDescriptionCreateFromHEVCParameterSets(
            kCFAllocatorDefault, parameterSetPointers.size(),
            parameterSetPointers.data(), parameterSetSizes.data(), 4, nullptr,
            &baseFormatDescription);
    if (status != noErr) {
        VTB_MVHEVC_DPRINT("base format description failed status=%d", status);
        mIsGood = false;
        mErrorCode = status;
        return;
    }

    SampleDescriptionAtoms atomsSummary;
    CFDictionaryRef mvhevcExtensions =
            CreateMvHevcExtensions(baseFormatDescription, mVpsNalUnits,
                                   mSpsNalUnits, mPpsNalUnits, &atomsSummary);
    if (mvhevcExtensions != nullptr) {
        CMFormatDescriptionRef enrichedFormatDescription = nullptr;
        status = CMVideoFormatDescriptionCreateFromHEVCParameterSets(
                kCFAllocatorDefault, parameterSetPointers.size(),
                parameterSetPointers.data(), parameterSetSizes.data(), 4,
                mvhevcExtensions, &enrichedFormatDescription);
        CFRelease(mvhevcExtensions);
        if (status == noErr && enrichedFormatDescription != nullptr) {
            mFormatDescription = enrichedFormatDescription;
            CFRelease(baseFormatDescription);
            VTB_MVHEVC_DPRINT(
                    "injected sample description atoms hvcC=%d "
                    "lhvC=%d vexu=%d",
                    atomsSummary.hvcc != nullptr, atomsSummary.lhvc != nullptr,
                    atomsSummary.vexu != nullptr);
        } else {
            mFormatDescription = baseFormatDescription;
            VTB_MVHEVC_DPRINT(
                    "MV format enrichment failed status=%d; using base hvcC",
                    status);
        }
    } else {
        mFormatDescription = baseFormatDescription;
        VTB_MVHEVC_DPRINT(
                "MV sample-description atoms unavailable; using base hvcC");
    }
    if (atomsSummary.hvcc != nullptr) {
        CFRelease(atomsSummary.hvcc);
    }
    if (atomsSummary.lhvc != nullptr) {
        CFRelease(atomsSummary.lhvc);
    }
    if (atomsSummary.vexu != nullptr) {
        CFRelease(atomsSummary.vexu);
    }

    updateOutputDimensionsFromFormatDescription();
    if (!mIsGood) {
        return;
    }
    VTB_MVHEVC_DPRINT(
            "format description ready output=%ux%u vps=%zu sps=%zu "
            "pps=%zu aux_sps=%zu aux_pps=%zu",
            mOutputWidth, mOutputHeight, vpsCount, spsCount, ppsCount,
            auxSpsCount, auxPpsCount);
}

void MediaVideoToolBoxMvHevcVideoHelper::createDecompressionSession() {
    if (mFormatDescription == nullptr) {
        VTB_MVHEVC_DPRINT(
                "createDecompressionSession without format description");
        mIsGood = false;
        mErrorCode = paramErr;
        return;
    }

    CFMutableDictionaryRef decoderSpecification = CFDictionaryCreateMutable(
            kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks,
            &kCFTypeDictionaryValueCallBacks);
    if (decoderSpecification == nullptr) {
        mIsGood = false;
        mErrorCode = memFullErr;
        return;
    }
    CFDictionarySetValue(
            decoderSpecification,
            kVTVideoDecoderSpecification_EnableHardwareAcceleratedVideoDecoder,
            kCFBooleanTrue);

    CFDictionaryRef outputBufferAttributes = createOutputBufferAttributes(
            mOutputWidth, mOutputHeight, expectedPixelFormat());
    if (outputBufferAttributes == nullptr) {
        VTB_MVHEVC_DPRINT("failed to create output buffer attributes");
        CFRelease(decoderSpecification);
        mIsGood = false;
        mErrorCode = memFullErr;
        return;
    }
    const OSType pixelFormat = expectedPixelFormat();
    const auto* sampleDescriptionAtoms = reinterpret_cast<
            CFDictionaryRef>(CMFormatDescriptionGetExtension(
            mFormatDescription,
            kCMFormatDescriptionExtension_SampleDescriptionExtensionAtoms));
    const bool hasLhvcAtom =
            sampleDescriptionAtoms != nullptr &&
            CFDictionaryContainsKey(sampleDescriptionAtoms, CFSTR("lhvC"));
    VTB_MVHEVC_DPRINT(
            "creating VT session output=%ux%u pixel_format=0x%x lhvC=%d",
            mOutputWidth, mOutputHeight, pixelFormat, hasLhvcAtom);

    VTDecompressionOutputCallbackRecord callbackRecord = {};
    callbackRecord.decompressionOutputCallback =
            videoToolboxSingleImageDecompressCallback;
    callbackRecord.decompressionOutputRefCon = this;

    OSStatus status = VTDecompressionSessionCreate(
            nullptr, mFormatDescription, decoderSpecification,
            outputBufferAttributes, &callbackRecord, &mDecoderSession);
    VTB_MVHEVC_DPRINT(
            "VTDecompressionSessionCreate returned status=%d session=%p",
            status, mDecoderSession);

    CFRelease(outputBufferAttributes);
    CFRelease(decoderSpecification);

    if (status == noErr) {
        status = VTDecompressionSessionSetMultiImageCallback(
                mDecoderSession, videoToolboxMultiImageDecompressCallback,
                this);
        VTB_MVHEVC_DPRINT(
                "VTDecompressionSessionSetMultiImageCallback "
                "returned status=%d",
                status);
    }
    if (status == noErr && !mViewMappingReady) {
        VTB_MVHEVC_DPRINT(
                "missing layer/view mapping before VT session creation");
        status = paramErr;
    }
    if (status == noErr) {
        const int64_t layerIds[2] = {
                static_cast<int64_t>(mLayerViewMapping[0].layerId),
                static_cast<int64_t>(mLayerViewMapping[1].layerId),
        };
        CFNumberRef leftLayerRef = CFNumberCreate(
                kCFAllocatorDefault, kCFNumberSInt64Type, &layerIds[0]);
        CFNumberRef rightLayerRef = CFNumberCreate(
                kCFAllocatorDefault, kCFNumberSInt64Type, &layerIds[1]);
        if (leftLayerRef == nullptr || rightLayerRef == nullptr) {
            if (rightLayerRef != nullptr) {
                CFRelease(rightLayerRef);
            }
            if (leftLayerRef != nullptr) {
                CFRelease(leftLayerRef);
            }
            status = memFullErr;
        } else {
            const void* layerValues[] = {leftLayerRef, rightLayerRef};
            CFArrayRef requestedLayers =
                    CFArrayCreate(kCFAllocatorDefault, layerValues, 2,
                                  &kCFTypeArrayCallBacks);
            CFRelease(rightLayerRef);
            CFRelease(leftLayerRef);
            if (requestedLayers == nullptr) {
                status = memFullErr;
            } else {
                // Request the exact stereo layer ids parsed from the VPS.
                // Without this, VT may decode only the primary layer.
                status = VTSessionSetProperty(
                        mDecoderSession,
                        kVTDecompressionPropertyKey_RequestedMVHEVCVideoLayerIDs,
                        requestedLayers);
                VTB_MVHEVC_DPRINT(
                        "VTSessionSetProperty("
                        "RequestedMVHEVCVideoLayerIDs=[%lld,%lld]) "
                        "returned status=%d",
                        static_cast<long long>(layerIds[0]),
                        static_cast<long long>(layerIds[1]), status);
                CFRelease(requestedLayers);
            }
        }
    }

    mErrorCode = status;
    if (status != noErr) {
        mIsGood = false;
        mSessionReady = false;
        // Drop partially configured sessions. The next random access point
        // must start from a clean VT state.
        VTB_MVHEVC_DPRINT("createDecompressionSession failed status=%d",
                          status);
        resetDecoderSession();
        return;
    }

    mIsGood = true;
    VTB_MVHEVC_DPRINT("VT session created pixel_format=0x%x output=%ux%u",
                      pixelFormat, mOutputWidth, mOutputHeight);
}

int MediaVideoToolBoxMvHevcVideoHelper::viewIdForLayer(int64_t layerId) const {
    if (!mViewMappingReady) {
        return -1;
    }
    for (const auto& entry : mLayerViewMapping) {
        if (entry.layerId == static_cast<uint8_t>(layerId)) {
            return static_cast<int>(entry.viewId);
        }
    }
    return -1;
}

bool MediaVideoToolBoxMvHevcVideoHelper::validateOutputImage(
        CVPixelBufferRef imageBuffer) const {
    if (imageBuffer == nullptr) {
        return false;
    }

    const OSType pixelFormat = CVPixelBufferGetPixelFormatType(imageBuffer);
    if (pixelFormat != expectedPixelFormat()) {
        VTB_MVHEVC_DPRINT("unexpected pixel format output=0x%x expected=0x%x",
                          pixelFormat, expectedPixelFormat());
        return false;
    }
    if (!CVPixelBufferIsPlanar(imageBuffer)) {
        VTB_MVHEVC_DPRINT("CPU output path requires planar buffer");
        return false;
    }
    return true;
}

void MediaVideoToolBoxMvHevcVideoHelper::recycleQueuedFrames() {
    mSavedDecodedFrames.clear();
    mPendingFrames.clear();
}

bool MediaVideoToolBoxMvHevcVideoHelper::hasCompleteStereoPairForOldestPts()
        const {
    if (mPendingFrames.size() < 2) {
        return false;
    }

    auto iter = mPendingFrames.begin();
    const uint64_t oldestPts = iter->second.pts;
    const int firstViewId = iter->second.view_id;
    for (; iter != mPendingFrames.end() && iter->second.pts == oldestPts;
         ++iter) {
        if (iter->second.view_id != firstViewId) {
            return true;
        }
    }
    return false;
}

void MediaVideoToolBoxMvHevcVideoHelper::promoteOldestStereoPairToSaved() {
    if (!hasCompleteStereoPairForOldestPts()) {
        return;
    }

    auto first = mPendingFrames.begin();
    const uint64_t oldestPts = first->second.pts;
    const int firstViewId = first->second.view_id;
    auto second = mPendingFrames.end();
    for (auto iter = std::next(first);
         iter != mPendingFrames.end() && iter->second.pts == oldestPts;
         ++iter) {
        if (iter->second.view_id != firstViewId) {
            second = iter;
            break;
        }
    }
    if (second == mPendingFrames.end()) {
        return;
    }

    mSavedDecodedFrames.push_back(std::move(first->second));
    mSavedDecodedFrames.push_back(std::move(second->second));
    mPendingFrames.erase(second);
    mPendingFrames.erase(first);
}

size_t MediaVideoToolBoxMvHevcVideoHelper::pendingStereoTimestampCount() const {
    size_t count = 0;
    uint64_t lastPts = 0;
    bool hasLastPts = false;
    for (const auto& entry : mPendingFrames) {
        if (!hasLastPts || entry.second.pts != lastPts) {
            lastPts = entry.second.pts;
            hasLastPts = true;
            ++count;
        }
    }
    return count;
}

void MediaVideoToolBoxMvHevcVideoHelper::pushDecodedFrame(FrameInfo frameInfo) {
    const uint64_t pts = frameInfo.pts;
    const FrameOrderKey frameKey = std::make_pair(pts, ++mOutputSequenceNumber);
    mPendingFrames.emplace(frameKey, std::move(frameInfo));
    while (pendingStereoTimestampCount() > kMaxPendingStereoTimestamps) {
        if (!hasCompleteStereoPairForOldestPts()) {
            break;
        }
        promoteOldestStereoPairToSaved();
    }
}

void MediaVideoToolBoxMvHevcVideoHelper::saveImageToCpuBuffer(
        CVPixelBufferRef imageBuffer,
        uint64_t outputPts,
        int viewId) {
    const CVReturn lockStatus = CVPixelBufferLockBaseAddress(
            imageBuffer, kCVPixelBufferLock_ReadOnly);
    if (lockStatus != kCVReturnSuccess) {
        VTB_MVHEVC_DPRINT("failed to lock CPU pixel buffer status=%d",
                          lockStatus);
        mIsGood = false;
        mErrorCode = paramErr;
        return;
    }

    mOutputBufferSize =
            static_cast<size_t>(mOutputWidth) * mOutputHeight * 3 / 2;
    mStagedDecodedFrame.resize(mOutputBufferSize);
    uint8_t* dst = mStagedDecodedFrame.data();
    size_t bytesWritten = 0;

    if (!CVPixelBufferIsPlanar(imageBuffer)) {
        CVPixelBufferUnlockBaseAddress(imageBuffer,
                                       kCVPixelBufferLock_ReadOnly);
        VTB_MVHEVC_DPRINT("CPU output image is unexpectedly non-planar");
        mIsGood = false;
        mErrorCode = paramErr;
        return;
    }

    const size_t planeCount = CVPixelBufferGetPlaneCount(imageBuffer);
    for (size_t plane = 0; plane < planeCount; ++plane) {
        const void* planeBase =
                CVPixelBufferGetBaseAddressOfPlane(imageBuffer, plane);
        const size_t bytesPerRow =
                CVPixelBufferGetBytesPerRowOfPlane(imageBuffer, plane);
        const size_t planeWidth =
                CVPixelBufferGetWidthOfPlane(imageBuffer, plane);
        const size_t planeHeight =
                CVPixelBufferGetHeightOfPlane(imageBuffer, plane);
        if (planeBase == nullptr || planeHeight == 0 || planeWidth == 0) {
            continue;
        }
        if (bytesPerRow < planeWidth) {
            CVPixelBufferUnlockBaseAddress(imageBuffer,
                                           kCVPixelBufferLock_ReadOnly);
            VTB_MVHEVC_DPRINT(
                    "invalid CPU plane stride plane=%zu bytes_per_row=%zu "
                    "width=%zu",
                    plane, bytesPerRow, planeWidth);
            mIsGood = false;
            mErrorCode = paramErr;
            return;
        }

        // VT may pad each row, so copy planes row by row.
        for (size_t row = 0; row < planeHeight; ++row) {
            const auto* src =
                    static_cast<const uint8_t*>(planeBase) + bytesPerRow * row;
            const size_t rowSize = planeWidth;
            if (bytesWritten + rowSize > mOutputBufferSize) {
                CVPixelBufferUnlockBaseAddress(imageBuffer,
                                               kCVPixelBufferLock_ReadOnly);
                VTB_MVHEVC_DPRINT(
                        "CPU copy overflow plane=%zu row=%zu "
                        "bytes_written=%zu buffer_size=%zu",
                        plane, row, bytesWritten, mOutputBufferSize);
                mIsGood = false;
                mErrorCode = paramErr;
                return;
            }
            memcpy(dst, src, rowSize);
            dst += rowSize;
            bytesWritten += rowSize;
        }
    }
    CVPixelBufferUnlockBaseAddress(imageBuffer, kCVPixelBufferLock_ReadOnly);

    if (bytesWritten != mOutputBufferSize) {
        VTB_MVHEVC_DPRINT("CPU copy incomplete bytes_written=%zu expected=%zu",
                          bytesWritten, mOutputBufferSize);
        mIsGood = false;
        mErrorCode = paramErr;
        return;
    }

    FrameInfo frameInfo;
    frameInfo.width = static_cast<int>(mOutputWidth);
    frameInfo.height = static_cast<int>(mOutputHeight);
    frameInfo.pts = outputPts;
    frameInfo.color = ColorAspects{mColorAspects};
    frameInfo.view_id = viewId;
    frameInfo.data.swap(mStagedDecodedFrame);
    pushDecodedFrame(std::move(frameInfo));
}

void MediaVideoToolBoxMvHevcVideoHelper::saveDecodedImage(
        CVPixelBufferRef imageBuffer,
        uint64_t outputPts,
        int viewId) {
    if (mIgnoreDecoderOutput) {
        return;
    }
    if (!validateOutputImage(imageBuffer)) {
        mIsGood = false;
        mErrorCode = paramErr;
        return;
    }

    mOutputWidth = CVPixelBufferGetWidth(imageBuffer);
    mOutputHeight = CVPixelBufferGetHeight(imageBuffer);
    saveImageToCpuBuffer(imageBuffer, outputPts, viewId);
}

}  // namespace emulation
}  // namespace android
