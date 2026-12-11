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

#include "android/emulation/MvHevcPingInfoParser.h"

#include <cstring>
#include <limits>

namespace android {
namespace emulation {

namespace {

constexpr size_t kRequestSlotCount = 32;
constexpr size_t kReturnOffset = kRequestSlotCount * sizeof(uint64_t);

uint64_t readSlot(const void* ptr, size_t index) {
    uint64_t value = 0;
    std::memcpy(&value,
                static_cast<const uint8_t*>(ptr) + index * sizeof(value),
                sizeof(value));
    return value;
}

void writeSlot(void* ptr, size_t index, uint64_t value) {
    std::memcpy(static_cast<uint8_t*>(ptr) + index * sizeof(value), &value,
                sizeof(value));
}

}  // namespace

bool MvHevcPingInfoParser::parseInitContextParams(const void* ptr,
                                                  InitContextParam* param) {
    if (ptr == nullptr || param == nullptr || !areRequestSlotsZero(ptr, 6, 7)) {
        return false;
    }

    const uint64_t version = readRequestSlot(ptr, 0);
    const uint64_t width = readRequestSlot(ptr, 1);
    const uint64_t height = readRequestSlot(ptr, 2);
    const uint64_t outputWidth = readRequestSlot(ptr, 3);
    const uint64_t outputHeight = readRequestSlot(ptr, 4);
    const uint64_t outputPixelFormat = readRequestSlot(ptr, 5);
    if (version > std::numeric_limits<uint32_t>::max() ||
        width > std::numeric_limits<uint32_t>::max() ||
        height > std::numeric_limits<uint32_t>::max() ||
        outputWidth > std::numeric_limits<uint32_t>::max() ||
        outputHeight > std::numeric_limits<uint32_t>::max() ||
        outputPixelFormat > std::numeric_limits<uint8_t>::max()) {
        return false;
    }

    param->version = static_cast<uint32_t>(version);
    param->width = static_cast<uint32_t>(width);
    param->height = static_cast<uint32_t>(height);
    param->outputWidth = static_cast<uint32_t>(outputWidth);
    param->outputHeight = static_cast<uint32_t>(outputHeight);
    param->outputPixelFormat = static_cast<PixelFormat>(outputPixelFormat);
    return true;
}

bool MvHevcPingInfoParser::parseDecodeFrameParams(const void* ptr,
                                                  DecodeFrameParam* param) {
    if (ptr == nullptr || param == nullptr || !areRequestSlotsZero(ptr, 5, 7)) {
        return false;
    }

    param->hostDecoderId = readRequestSlot(ptr, 0);
    param->dataOffset = readRequestSlot(ptr, 1);
    param->size = readRequestSlot(ptr, 2);
    param->ptsUs = readRequestSlot(ptr, 3);
    param->flags = readRequestSlot(ptr, 4);

    if ((param->flags & ~kEndOfStreamFlag) != 0) {
        return false;
    }

    if (param->size == 0) {
        return param->flags == kEndOfStreamFlag && param->dataOffset == 0 &&
               param->ptsUs == 0;
    }

    if (param->dataOffset < kInputOffset ||
        (param->dataOffset & (sizeof(uint64_t) - 1)) != 0) {
        return false;
    }
    param->data = static_cast<const uint8_t*>(ptr) + param->dataOffset;
    return true;
}

bool MvHevcPingInfoParser::parseGetImageParams(const void* ptr,
                                               GetImageParam* param) {
    if (ptr == nullptr || param == nullptr || !areRequestSlotsZero(ptr, 3, 7)) {
        return false;
    }

    const uint64_t left = readRequestSlot(ptr, 1);
    const uint64_t right = readRequestSlot(ptr, 2);
    if (left == 0 || right == 0 || left == right ||
        left > static_cast<uint64_t>(std::numeric_limits<int32_t>::max()) ||
        right > static_cast<uint64_t>(std::numeric_limits<int32_t>::max())) {
        return false;
    }

    param->hostDecoderId = readRequestSlot(ptr, 0);
    param->leftColorBufferId = static_cast<int32_t>(left);
    param->rightColorBufferId = static_cast<int32_t>(right);
    return true;
}

bool MvHevcPingInfoParser::parseHandleOnlyParams(const void* ptr,
                                                 uint64_t* hostDecoderId) {
    if (ptr == nullptr || hostDecoderId == nullptr ||
        !areRequestSlotsZero(ptr, 1, 7)) {
        return false;
    }

    *hostDecoderId = readRequestSlot(ptr, 0);
    return true;
}

bool MvHevcPingInfoParser::parseMetadataParams(const void* ptr,
                                               MetadataParam* param) {
    if (ptr == nullptr || param == nullptr || !areRequestSlotsZero(ptr, 5, 7)) {
        return false;
    }

    const uint64_t primaries = readRequestSlot(ptr, 2);
    const uint64_t range = readRequestSlot(ptr, 3);
    const uint64_t transfer = readRequestSlot(ptr, 4);
    if (primaries > std::numeric_limits<uint32_t>::max() ||
        range > std::numeric_limits<uint32_t>::max() ||
        transfer > std::numeric_limits<uint32_t>::max()) {
        return false;
    }

    param->hostDecoderId = readRequestSlot(ptr, 0);
    param->type = readRequestSlot(ptr, 1);
    param->primaries = static_cast<uint32_t>(primaries);
    param->range = static_cast<uint32_t>(range);
    param->transfer = static_cast<uint32_t>(transfer);
    return param->type == 1 && param->range <= 2;
}

uint64_t MvHevcPingInfoParser::parseHostDecoderId(const void* ptr) {
    return ptr == nullptr ? 0 : readRequestSlot(ptr, 0);
}

void MvHevcPingInfoParser::clearReturns(void* ptr) {
    if (ptr != nullptr) {
        std::memset(static_cast<uint8_t*>(ptr) + kReturnOffset, 0,
                    kRequestSlotCount * sizeof(uint64_t));
    }
}

void MvHevcPingInfoParser::writeStatus(void* ptr, Status status) {
    writeReturnSlot(ptr, 0,
                    static_cast<uint32_t>(static_cast<int32_t>(status)));
}

void MvHevcPingInfoParser::writeDecodeResult(void* ptr,
                                             uint64_t consumedBytes,
                                             Status status) {
    writeReturnSlot(ptr, 0, consumedBytes);
    writeReturnSlot(ptr, 1,
                    static_cast<uint32_t>(static_cast<int32_t>(status)));
}

void MvHevcPingInfoParser::writeReturnSlot(void* ptr,
                                           size_t index,
                                           uint64_t value) {
    if (ptr != nullptr && index < kRequestSlotCount) {
        writeSlot(static_cast<uint8_t*>(ptr) + kReturnOffset, index, value);
    }
}

uint64_t MvHevcPingInfoParser::readRequestSlot(const void* ptr, size_t index) {
    return ptr != nullptr && index < kRequestSlotCount ? readSlot(ptr, index)
                                                       : 0;
}

bool MvHevcPingInfoParser::areRequestSlotsZero(const void* ptr,
                                               size_t firstSlot,
                                               size_t lastSlot) {
    if (ptr == nullptr || firstSlot > lastSlot ||
        lastSlot >= kRequestSlotCount) {
        return false;
    }
    for (size_t slot = firstSlot; slot <= lastSlot; ++slot) {
        if (readRequestSlot(ptr, slot) != 0) {
            return false;
        }
    }
    return true;
}

}  // namespace emulation
}  // namespace android
