// Copyright (C) 2020 The Android Open Source Project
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

#include "host-common/MediaSnapshotHelper.h"
#include "android/emulation/HevcNaluParser.h"
#include "android/emulation/MvHevcNaluParser.h"
#include "host-common/H264NaluParser.h"
#include "host-common/VpxFrameParser.h"

#include <algorithm>
#include <cstdio>

#ifndef MEDIA_SNAPSHOT_DEBUG
#define MEDIA_SNAPSHOT_DEBUG 0
#endif

#if MEDIA_SNAPSHOT_DEBUG
#define SNAPSHOT_DPRINT(fmt, ...)                                       \
    fprintf(stderr, "media-snapshot-helper: %s:%d " fmt "\n", __func__, \
            __LINE__, ##__VA_ARGS__);
#else
#define SNAPSHOT_DPRINT(fmt, ...)
#endif

namespace android {
namespace emulation {

namespace {

using CodecType = MediaSnapshotHelper::CodecType;

constexpr int kSnapshotCodecTagVp8 = 8;
constexpr int kSnapshotCodecTagVp9 = 9;
constexpr int kSnapshotCodecTagH264 = 264;
constexpr int kSnapshotCodecTagHevc = 265;
constexpr int kSnapshotCodecTagMvHevc = 266;

bool HasPacketPayload(const uint8_t* data, size_t size) {
    return data != nullptr && size > 0;
}

std::vector<uint8_t> CopyPacket(const uint8_t* data, size_t size) {
    return std::vector<uint8_t>(data, data + size);
}

std::optional<CodecType> CodecTypeFromSnapshotTag(int tag) {
    switch (tag) {
        case kSnapshotCodecTagH264:
            return CodecType::H264;
        case kSnapshotCodecTagHevc:
            return CodecType::HEVC;
        case kSnapshotCodecTagMvHevc:
            return CodecType::MVHEVC;
        case kSnapshotCodecTagVp8:
            return CodecType::VP8;
        case kSnapshotCodecTagVp9:
            return CodecType::VP9;
        default:
            return std::nullopt;
    }
}

int SnapshotTagFromCodecType(CodecType type) {
    switch (type) {
        case CodecType::H264:
            return kSnapshotCodecTagH264;
        case CodecType::HEVC:
            return kSnapshotCodecTagHevc;
        case CodecType::MVHEVC:
            return kSnapshotCodecTagMvHevc;
        case CodecType::VP8:
            return kSnapshotCodecTagVp8;
        case CodecType::VP9:
            return kSnapshotCodecTagVp9;
    }
    // Unreachable: all CodecType enum values are handled above.
    return kSnapshotCodecTagH264;
}

}  // namespace

void MediaSnapshotHelper::savePacket(const uint8_t* frame,
                                     size_t szBytes,
                                     uint64_t inputPts) {
    switch (mType) {
        case CodecType::MVHEVC:
            saveMvHevcPacketAndGetIndex(frame, szBytes, inputPts);
            return;
        case CodecType::HEVC:
            saveHEVCPacket(frame, szBytes, inputPts);
            return;
        case CodecType::H264:
            saveH264Packet(frame, szBytes, inputPts);
            return;
        case CodecType::VP8:
        case CodecType::VP9:
            saveVPXPacket(frame, szBytes, inputPts);
            return;
    }
}

std::optional<size_t> MediaSnapshotHelper::saveMvHevcPacketAndGetIndex(
        const uint8_t* frame,
        size_t szBytes,
        uint64_t inputPts) {
    if (mType != CodecType::MVHEVC || !HasPacketPayload(frame, szBytes)) {
        return std::nullopt;
    }

    std::vector<uint8_t> packet = CopyPacket(frame, szBytes);
    if (MvHevcNaluParser::checkVpsFrame(frame, szBytes)) {
        // A new VPS starts a fresh multiview configuration (CVS boundary).
        // Keep decoded frames that are still visible to the guest, but
        // restart the packet history used for fallback replay so the SW
        // decoder does not see stale parameter sets from the previous CVS.
        MediaSnapshotState newSnapshotState{};
        std::swap(newSnapshotState.savedFrames, mSnapshotState.savedFrames);
        std::swap(newSnapshotState, mSnapshotState);
    }
    if (!mSnapshotState.savePacketAllowDuplicatePts(std::move(packet),
                                                    inputPts)) {
        return std::nullopt;
    }
    return mSnapshotState.savedPackets.size() - 1;
}

void MediaSnapshotHelper::saveVPXPacket(const uint8_t* data,
                                        size_t len,
                                        uint64_t user_priv) {
    if (!HasPacketPayload(data, len)) {
        return;
    }
    VpxFrameParser fparser(mType == CodecType::VP8 ? 8 : 9, data,
                           static_cast<size_t>(len));
    SNAPSHOT_DPRINT("found frame type: %s frame",
                    fparser.isKeyFrame() ? "KEY" : "NON-KEY");
    std::vector<uint8_t> packet = CopyPacket(data, len);
    if (fparser.isKeyFrame()) {
        mSnapshotState.savedPackets.clear();
    }
    const bool saveOk = mSnapshotState.savePacket(std::move(packet), user_priv);
    if (saveOk) {
        SNAPSHOT_DPRINT("saving packet of size %d; total is %d",
                        static_cast<int>(len),
                        static_cast<int>(mSnapshotState.savedPackets.size()));
    } else {
        SNAPSHOT_DPRINT("saving packet; has duplicate, skip; total is %d",
                        static_cast<int>(mSnapshotState.savedPackets.size()));
    }
}

void MediaSnapshotHelper::saveH264Packet(const uint8_t* frame,
                                         size_t szBytes,
                                         uint64_t inputPts) {
    if (!HasPacketPayload(frame, szBytes)) {
        return;
    }
    std::vector<uint8_t> packet = CopyPacket(frame, szBytes);
    if (H264NaluParser::checkSpsFrame(frame, szBytes)) {
        SNAPSHOT_DPRINT("create new snapshot state");
        MediaSnapshotState newSnapshotState{};
        // Keep queued decoded frames visible to the guest while resetting the
        // packet history for the new stream configuration.
        std::swap(newSnapshotState.savedFrames, mSnapshotState.savedFrames);
        std::swap(newSnapshotState, mSnapshotState);
        mSnapshotState.saveSps(std::move(packet));
        return;
    }
    if (H264NaluParser::checkPpsFrame(frame, szBytes)) {
        mSnapshotState.savePps(std::move(packet));
        mSnapshotState.savedPackets.clear();
        return;
    }
    if (H264NaluParser::checkIFrame(frame, szBytes)) {
        mSnapshotState.savedPackets.clear();
    }
    mSnapshotState.savePacket(std::move(packet), inputPts);
    SNAPSHOT_DPRINT("saving packet; total is %d",
                    static_cast<int>(mSnapshotState.savedPackets.size()));
}

void MediaSnapshotHelper::saveHEVCPacket(const uint8_t* frame,
                                         size_t szBytes,
                                         uint64_t inputPts) {
    if (!HasPacketPayload(frame, szBytes)) {
        return;
    }
    std::vector<uint8_t> packet = CopyPacket(frame, szBytes);
    if (HevcNaluParser::checkVpsFrame(frame, szBytes)) {
        SNAPSHOT_DPRINT("create new snapshot state");
        MediaSnapshotState newSnapshotState{};
        // Keep queued decoded frames visible to the guest while resetting the
        // packet history for the new stream configuration.
        std::swap(newSnapshotState.savedFrames, mSnapshotState.savedFrames);
        std::swap(newSnapshotState, mSnapshotState);
    }

    mSnapshotState.savePacket(std::move(packet), inputPts);
    SNAPSHOT_DPRINT("saving packet; total is %d",
                    static_cast<int>(mSnapshotState.savedPackets.size()));
}

void MediaSnapshotHelper::save(base::Stream* stream) const {
    SNAPSHOT_DPRINT("saving packets now %d",
                    (int)(mSnapshotState.savedPackets.size()));
    stream->putBe32(SnapshotTagFromCodecType(mType));
    mSnapshotState.save(stream, mType == CodecType::MVHEVC);
}

void MediaSnapshotHelper::replay(
        std::function<void(uint8_t* data, size_t len, uint64_t pts)>
                oneShotDecode) {
    // HEVC and VPx keep their decoder configuration in-band, so replay the
    // saved packets exactly as they were captured. H264 still restores SPS/PPS
    // out-of-band before replaying packet history.
    if (mType == CodecType::HEVC || mType == CodecType::VP8 ||
        mType == CodecType::VP9) {
        for (auto& packet : mSnapshotState.savedPackets) {
            oneShotDecode(packet.data.data(), packet.data.size(), packet.pts);
        }
        return;
    }
    if (mType != CodecType::H264) {
        return;
    }

    if (mSnapshotState.sps.size() > 0) {
        oneShotDecode(mSnapshotState.sps.data(), mSnapshotState.sps.size(), 0);
        if (mSnapshotState.pps.size() > 0) {
            oneShotDecode(mSnapshotState.pps.data(), mSnapshotState.pps.size(),
                          0);
            for (auto& packet : mSnapshotState.savedPackets) {
                oneShotDecode(packet.data.data(), packet.data.size(),
                              packet.pts);
            }
        }
    }
}

void MediaSnapshotHelper::replayMvHevc(
        std::function<bool(uint8_t* data,
                           size_t len,
                           uint64_t pts,
                           size_t packetIndex)> oneShotDecode) {
    for (size_t i = 0; i < mSnapshotState.savedPackets.size(); ++i) {
        MediaSnapshotState::PacketInfo& packet = mSnapshotState.savedPackets[i];
        if (!oneShotDecode(packet.data.data(), packet.data.size(), packet.pts,
                           i)) {
            return;
        }
    }
}

void MediaSnapshotHelper::replayMvHevcBefore(
        size_t packetIndex,
        std::function<void(uint8_t* data,
                           size_t len,
                           uint64_t pts,
                           size_t packetIndex)> oneShotDecode) {
    const size_t end =
            std::min(packetIndex, mSnapshotState.savedPackets.size());
    for (size_t i = 0; i < end; ++i) {
        auto& packet = mSnapshotState.savedPackets[i];
        oneShotDecode(packet.data.data(), packet.data.size(), packet.pts, i);
    }
}

void MediaSnapshotHelper::load(
        base::Stream* stream,
        std::function<void(uint8_t* data, size_t len, uint64_t pts)>
                oneShotDecode) {
    mSnapshotState = {};
    const int snapshotTag = stream->getBe32();
    const std::optional<CodecType> type = CodecTypeFromSnapshotTag(snapshotTag);
    if (!type.has_value() || *type == CodecType::MVHEVC) {
        SNAPSHOT_DPRINT(
                "unexpected snapshot codec tag=%d in MediaSnapshotHelper::load",
                snapshotTag);
        return;
    }
    mType = *type;
    mSnapshotState.load(stream);
    replay(oneShotDecode);
}

bool MediaSnapshotHelper::loadMvHevc(
        base::Stream* stream,
        std::function<bool(uint8_t*, size_t, uint64_t, size_t)> oneShotDecode,
        bool replayPackets) {
    mSnapshotState = {};
    if (stream->getBe32() != kSnapshotCodecTagMvHevc) {
        return false;
    }
    mType = CodecType::MVHEVC;
    mSnapshotState.load(stream, true);
    if (!mSnapshotState.loadSucceeded()) {
        SNAPSHOT_DPRINT("loadMvHevc failed replay_packets=%d", replayPackets);
        return false;
    }
    if (replayPackets) {
        replayMvHevc(oneShotDecode);
    }
    return true;
}

}  // namespace emulation
}  // namespace android
