// Copyright 2020 The Android Open Source Project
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

#include "host-common/MediaSnapshotState.h"

#include <algorithm>
#include <cstdio>
#include <utility>

#define MEDIA_SNAPSTATE_DEBUG 0

#if MEDIA_SNAPSTATE_DEBUG
#define SNAPSTATE_DPRINT(fmt, ...)                                     \
    fprintf(stderr, "media-snapshot-state: %s:%d " fmt "\n", __func__, \
            __LINE__, ##__VA_ARGS__);
#else
#define SNAPSTATE_DPRINT(fmt, ...)
#endif

namespace android {
namespace emulation {

namespace {

constexpr size_t kMaxSerializedVectorBytes = 64 * 1024 * 1024;
constexpr uint32_t kMaxSavedPacketCount = 2048;
constexpr uint32_t kMaxSavedFrameCount = 256;

bool ShouldSkipDuplicatePts(
        const std::vector<MediaSnapshotState::PacketInfo>& savedPackets,
        uint64_t pts,
        bool dedupePts) {
    return dedupePts && pts > 0 && !savedPackets.empty() &&
           pts == savedPackets.back().pts;
}

bool SavePacketInternal(
        std::vector<MediaSnapshotState::PacketInfo>* savedPackets,
        std::vector<uint8_t> data,
        uint64_t pts,
        bool dedupePts) {
    if (savedPackets == nullptr ||
        ShouldSkipDuplicatePts(*savedPackets, pts, dedupePts)) {
        return false;
    }
    savedPackets->push_back(
            MediaSnapshotState::PacketInfo{std::move(data), pts});
    return true;
}

}  // namespace

bool MediaSnapshotState::savePacket(std::vector<uint8_t> data, uint64_t pts) {
    return SavePacketInternal(&savedPackets, std::move(data), pts,
                              /*dedupePts=*/true);
}

bool MediaSnapshotState::savePacketAllowDuplicatePts(std::vector<uint8_t> data,
                                                     uint64_t pts) {
    return SavePacketInternal(&savedPackets, std::move(data), pts,
                              /*dedupePts=*/false);
}

bool MediaSnapshotState::savePacket(const uint8_t* frame,
                                    size_t size,
                                    uint64_t pts) {
    if (frame == nullptr && size != 0) {
        return false;
    }
    std::vector<uint8_t> data;
    if (size > 0) {
        data.assign(frame, frame + size);
    }
    return SavePacketInternal(&savedPackets, std::move(data), pts,
                              /*dedupePts=*/true);
}

bool MediaSnapshotState::savePacketAllowDuplicatePts(const uint8_t* frame,
                                                     size_t size,
                                                     uint64_t pts) {
    if (frame == nullptr && size != 0) {
        return false;
    }
    std::vector<uint8_t> data;
    if (size > 0) {
        data.assign(frame, frame + size);
    }
    return SavePacketInternal(&savedPackets, std::move(data), pts,
                              /*dedupePts=*/false);
}

void MediaSnapshotState::saveDecodedFrame(std::vector<uint8_t> data,
                                          int width,
                                          int height,
                                          uint64_t pts,
                                          ColorAspects xcolor,
                                          int view_id) {
    SNAPSTATE_DPRINT("save decoded byte data");
    FrameInfo frame{std::move(data),
                    std::vector<uint64_t>{},
                    width,
                    height,
                    pts,
                    xcolor,
                    view_id};
    savedFrames.push_back(std::move(frame));
}

void MediaSnapshotState::saveDecodedFrame(std::vector<uint64_t> texture,
                                          int width,
                                          int height,
                                          uint64_t pts,
                                          ColorAspects xcolor,
                                          int view_id) {
    SNAPSTATE_DPRINT("save decoded texture");
    FrameInfo frame{std::vector<uint8_t>{},
                    std::move(texture),
                    width,
                    height,
                    pts,
                    xcolor,
                    view_id};
    savedFrames.push_back(std::move(frame));
}

namespace {
template <class T>
void saveVec(base::Stream* stream, const std::vector<T>& vec) {
    stream->putBe32(static_cast<uint32_t>(vec.size()));
    if (!vec.empty()) {
        stream->write(vec.data(), vec.size() * sizeof(T));
    }
}

template <class T>
bool loadVec(base::Stream* stream, std::vector<T>& vec) {
    if (stream == nullptr) {
        return false;
    }
    const uint32_t count = stream->getBe32();
    if (count > kMaxSerializedVectorBytes / sizeof(T)) {
        return false;
    }
    std::vector<T> loaded(count);
    if (count > 0) {
        const size_t byteCount = static_cast<size_t>(count) * sizeof(T);
        const auto bytesRead = stream->read(loaded.data(), byteCount);
        if (bytesRead != static_cast<decltype(bytesRead)>(byteCount)) {
            return false;
        }
    }
    vec = std::move(loaded);
    return true;
}
}  // namespace

void MediaSnapshotState::saveFrameInfo(base::Stream* stream,
                                       const FrameInfo& frame,
                                       bool saveViewId) const {
    SNAPSTATE_DPRINT("save bytedata");
    saveVec(stream, frame.data);
    SNAPSTATE_DPRINT("save texture");
    saveVec(stream, frame.texture);
    stream->putBe32(frame.width);
    stream->putBe32(frame.height);
    saveColor(stream, frame.color);
    stream->putBe64(frame.pts);
    if (saveViewId) {
        stream->putBe32(frame.view_id);
    }
}

bool MediaSnapshotState::loadFrameInfo(base::Stream* stream,
                                       FrameInfo& frame,
                                       bool loadViewId) {
    SNAPSTATE_DPRINT("load bytedata");
    FrameInfo loaded;
    if (!loadVec(stream, loaded.data)) {
        return false;
    }
    SNAPSTATE_DPRINT("load texture");
    if (!loadVec(stream, loaded.texture)) {
        return false;
    }
    // GL texture names are process-local. Snapshot restore rebuilds them
    // lazily, so the serialized handles must not be reused as-is.
    std::fill(loaded.texture.begin(), loaded.texture.end(), 0);
    loaded.width = stream->getBe32();
    loaded.height = stream->getBe32();
    if (!loadColor(stream, loaded.color)) {
        return false;
    }
    loaded.pts = stream->getBe64();
    loaded.view_id = loadViewId ? stream->getBe32() : -1;
    frame = std::move(loaded);
    return true;
}

void MediaSnapshotState::savePacketInfo(base::Stream* stream,
                                        const PacketInfo& pkt) const {
    saveVec(stream, pkt.data);
    stream->putBe64(pkt.pts);
}

bool MediaSnapshotState::loadPacketInfo(base::Stream* stream, PacketInfo& pkt) {
    PacketInfo loaded;
    if (!loadVec(stream, loaded.data)) {
        return false;
    }
    loaded.pts = stream->getBe64();
    pkt = std::move(loaded);
    return true;
}

void MediaSnapshotState::saveColor(base::Stream* stream,
                                   const ColorAspects& color) const {
    stream->putBe32(color.primaries);
    stream->putBe32(color.range);
    stream->putBe32(color.transfer);
    stream->putBe32(color.space);
}

bool MediaSnapshotState::loadColor(base::Stream* stream,
                                   ColorAspects& color) const {
    if (stream == nullptr) {
        return false;
    }
    color.primaries = stream->getBe32();
    color.range = stream->getBe32();
    color.transfer = stream->getBe32();
    color.space = stream->getBe32();
    return true;
}

void MediaSnapshotState::save(base::Stream* stream, bool saveViewId) const {
    saveVec(stream, sps);
    saveVec(stream, pps);
    stream->putBe32(static_cast<uint32_t>(savedPackets.size()));
    for (const auto& packet : savedPackets) {
        savePacketInfo(stream, packet);
    }
    stream->putBe32(static_cast<uint32_t>(savedFrames.size()));
    for (const auto& frame : savedFrames) {
        saveFrameInfo(stream, frame, saveViewId);
    }
}

void MediaSnapshotState::load(base::Stream* stream, bool loadViewId) {
    const auto resetLoadedState = [this]() {
        sps.clear();
        pps.clear();
        savedPackets.clear();
        savedFrames.clear();
        savedDecodedFrame = {};
    };

    mLoadFailed = false;
    if (stream == nullptr || !loadVec(stream, sps) || !loadVec(stream, pps)) {
        resetLoadedState();
        mLoadFailed = true;
        return;
    }
    const uint32_t packetCount = stream->getBe32();
    if (packetCount > kMaxSavedPacketCount) {
        resetLoadedState();
        mLoadFailed = true;
        return;
    }
    std::vector<PacketInfo> loadedPackets(packetCount);
    for (uint32_t i = 0; i < packetCount; ++i) {
        if (!loadPacketInfo(stream, loadedPackets[i])) {
            resetLoadedState();
            mLoadFailed = true;
            return;
        }
    }
    savedPackets = std::move(loadedPackets);

    // Snapshot restore replaces the visible frame queue rather than appending
    // to any pre-existing frames left in memory.
    savedFrames.clear();
    savedDecodedFrame = {};
    const uint32_t frameCount = stream->getBe32();
    if (frameCount > kMaxSavedFrameCount) {
        resetLoadedState();
        mLoadFailed = true;
        return;
    }
    for (uint32_t i = 0; i < frameCount; ++i) {
        FrameInfo frame;
        if (!loadFrameInfo(stream, frame, loadViewId)) {
            resetLoadedState();
            mLoadFailed = true;
            return;
        }
        savedFrames.push_back(std::move(frame));
    }
    if (!savedFrames.empty()) {
        // Keep the legacy single-frame slot populated for older decoder paths
        // that still restore one frame directly from |savedDecodedFrame|.
        savedDecodedFrame = savedFrames.front();
    }
}

}  // namespace emulation
}  // namespace android
