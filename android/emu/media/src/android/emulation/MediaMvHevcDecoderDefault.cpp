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

#include "android/emulation/MediaMvHevcDecoderDefault.h"

#include "android/emulation/MediaMvHevcDecoderGeneric.h"
#include "android/emulation/MvHevcPingInfoParser.h"

#include <cstdint>
#include <memory>
#include <unordered_map>

namespace android {
namespace emulation {

namespace {

constexpr uint32_t kMaxDimension = 8192;
constexpr uint32_t kMaxSnapshotDecoderCount = 32;

bool isValidInit(const MvHevcPingInfoParser::InitContextParam& param) {
    const auto validDimension = [](uint32_t value) {
        return value >= 2 && value <= kMaxDimension && (value & 1) == 0;
    };
    return param.version == MvHevcPingInfoParser::kVersion &&
           validDimension(param.width) && validDimension(param.height) &&
           validDimension(param.outputWidth) &&
           validDimension(param.outputHeight) &&
           param.outputPixelFormat == MediaMvHevcDecoder::PixelFormat::YUV420P;
}

MediaMvHevcDecoderPlugin* makeDecoderPlugin(uint64_t pluginId) {
    return new MediaMvHevcDecoderGeneric(pluginId);
}

}  // namespace

uint64_t MediaMvHevcDecoderDefault::readId(void* ptr) {
    return MvHevcPingInfoParser::parseHostDecoderId(ptr);
}

MediaMvHevcDecoderPlugin* MediaMvHevcDecoderDefault::getDecoder(uint64_t key) {
    std::lock_guard<std::mutex> lock(mMapLock);
    const auto iter = mDecoders.find(key);
    return iter == mDecoders.end() ? nullptr : iter->second;
}

MediaMvHevcDecoderDefault::~MediaMvHevcDecoderDefault() {
    std::lock_guard<std::mutex> lock(mMapLock);
    for (const auto& item : mDecoders) {
        delete item.second;
    }
    mDecoders.clear();
}

uint64_t MediaMvHevcDecoderDefault::createId() {
    std::lock_guard<std::mutex> lock(mIdLock);
    return ++mId;
}

void MediaMvHevcDecoderDefault::addDecoder(uint64_t key,
                                           MediaMvHevcDecoderPlugin* val) {
    std::lock_guard<std::mutex> lock(mMapLock);
    mDecoders.emplace(key, val);
}

MediaMvHevcDecoderPlugin* MediaMvHevcDecoderDefault::removeDecoder(
        uint64_t key) {
    std::lock_guard<std::mutex> lock(mMapLock);
    const auto iter = mDecoders.find(key);
    if (iter == mDecoders.end()) {
        return nullptr;
    }
    MediaMvHevcDecoderPlugin* decoder = iter->second;
    mDecoders.erase(iter);
    return decoder;
}

void MediaMvHevcDecoderDefault::handlePing(MediaCodecType type,
                                           MediaOperation op,
                                           void* ptr) {
    MvHevcPingInfoParser::clearReturns(ptr);
    if (type != MediaCodecType::MvHevcCodec) {
        MvHevcPingInfoParser::writeStatus(
                ptr, MvHevcPingInfoParser::Status::kUnsupported);
        return;
    }

    switch (op) {
        case MediaOperation::InitContext: {
            MvHevcPingInfoParser::InitContextParam param{};
            if (!MvHevcPingInfoParser::parseInitContextParams(ptr, &param)) {
                MvHevcPingInfoParser::writeStatus(
                        ptr, MvHevcPingInfoParser::Status::kInvalidParam);
                return;
            }
            if (!isValidInit(param)) {
                MvHevcPingInfoParser::writeStatus(
                        ptr, MvHevcPingInfoParser::Status::kInvalidParam);
                return;
            }

            const uint64_t id = createId();
            MediaMvHevcDecoderPlugin* decoder = makeDecoderPlugin(id);
            decoder->initHevcContext(ptr);
            if (!decoder->isReady()) {
                delete decoder;
                MvHevcPingInfoParser::writeStatus(
                        ptr, MvHevcPingInfoParser::Status::kDecoderError);
                return;
            }

            addDecoder(id, decoder);
            MvHevcPingInfoParser::writeReturnSlot(ptr, 1, id);
            MvHevcPingInfoParser::writeStatus(
                    ptr, MvHevcPingInfoParser::Status::kOk);
            return;
        }
        case MediaOperation::DestroyContext: {
            uint64_t id = 0;
            if (!MvHevcPingInfoParser::parseHandleOnlyParams(ptr, &id)) {
                MvHevcPingInfoParser::writeStatus(
                        ptr, MvHevcPingInfoParser::Status::kInvalidParam);
                return;
            }
            MediaMvHevcDecoderPlugin* decoder = removeDecoder(id);
            if (decoder == nullptr) {
                MvHevcPingInfoParser::writeStatus(
                        ptr, MvHevcPingInfoParser::Status::kInvalidHandle);
                return;
            }
            delete decoder;
            MvHevcPingInfoParser::writeStatus(
                    ptr, MvHevcPingInfoParser::Status::kOk);
            return;
        }
        case MediaOperation::DecodeImage:
        case MediaOperation::Flush:
        case MediaOperation::Reset:
        case MediaOperation::GetImage:
        case MediaOperation::SendMetadata: {
            MediaMvHevcDecoderPlugin* decoder = getDecoder(readId(ptr));
            if (decoder == nullptr) {
                if (op == MediaOperation::DecodeImage) {
                    MvHevcPingInfoParser::writeDecodeResult(
                            ptr, 0,
                            MvHevcPingInfoParser::Status::kInvalidHandle);
                } else {
                    MvHevcPingInfoParser::writeStatus(
                            ptr, MvHevcPingInfoParser::Status::kInvalidHandle);
                }
                return;
            }
            if (op == MediaOperation::DecodeImage) {
                decoder->decodeFrame(ptr);
            } else if (op == MediaOperation::Flush) {
                decoder->flush(ptr);
            } else if (op == MediaOperation::Reset) {
                decoder->reset(ptr);
            } else if (op == MediaOperation::GetImage) {
                decoder->getImage(ptr);
            } else {
                decoder->sendMetadata(ptr);
            }
            return;
        }
        default:
            MvHevcPingInfoParser::writeStatus(
                    ptr, MvHevcPingInfoParser::Status::kUnsupported);
            return;
    }
}

void MediaMvHevcDecoderDefault::save(base::Stream* stream) const {
    stream->putBe64(mId);
    stream->putBe32(mDecoders.size());
    for (const auto& item : mDecoders) {
        stream->putBe64(item.first);
        stream->putBe32(item.second->type());
        item.second->save(stream);
    }
}

bool MediaMvHevcDecoderDefault::load(base::Stream* stream) {
    if (stream == nullptr) {
        return false;
    }

    const uint64_t restoredId = stream->getBe64();
    const uint32_t decoderCount = stream->getBe32();
    if (decoderCount > kMaxSnapshotDecoderCount) {
        return false;
    }

    std::unordered_map<uint64_t, std::unique_ptr<MediaMvHevcDecoderPlugin>>
            restoredDecoders;
    for (uint32_t i = 0; i < decoderCount; ++i) {
        const uint64_t id = stream->getBe64();
        const int type = stream->getBe32();
        if (id == 0 || id > restoredId ||
            type != MediaMvHevcDecoderPlugin::PLUGIN_TYPE_GENERIC) {
            return false;
        }

        auto decoder = std::make_unique<MediaMvHevcDecoderGeneric>(id);
        if (!decoder->load(stream)) {
            return false;
        }
        if (!restoredDecoders.emplace(id, std::move(decoder)).second) {
            return false;
        }
    }

    std::lock_guard<std::mutex> idLock(mIdLock);
    std::lock_guard<std::mutex> mapLock(mMapLock);
    if (!mDecoders.empty()) {
        return false;
    }
    for (auto& item : restoredDecoders) {
        mDecoders.emplace(item.first, item.second.release());
    }
    mId = restoredId;
    return true;
}

}  // namespace emulation
}  // namespace android
