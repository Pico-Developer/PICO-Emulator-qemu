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

#include "host-common/GoldfishMediaDefs.h"
#include "host-common/MediaMvHevcDecoder.h"

#include <cstddef>
#include <cstdint>

namespace android {
namespace emulation {

// V1 parser for the MV-HEVC-only AddressSpace wire protocol. All accesses are
// explicit 64-bit slot loads/stores; this avoids relying on C++ struct layout.
class MvHevcPingInfoParser {
public:
    using PixelFormat = MediaMvHevcDecoder::PixelFormat;

    static constexpr uint32_t kVersion = 1;
    static constexpr uint64_t kInputOffset = 4096;
    static constexpr uint64_t kEndOfStreamFlag = 1;

    enum class Status : int32_t {
        kOk = 0,
        kNoFrameAvailable = -1,
        kInvalidHandle = -2,
        kInvalidParam = -3,
        kDecoderError = -4,
        kResolutionChanged = -5,
        kRenderFailed = -6,
        kUnsupported = -7,
        kInvalidState = -8,
        kResourceExhausted = -9,
    };

    struct InitContextParam {
        uint32_t version = 0;
        uint32_t width = 0;
        uint32_t height = 0;
        uint32_t outputWidth = 0;
        uint32_t outputHeight = 0;
        PixelFormat outputPixelFormat = PixelFormat::YUV420P;
    };

    struct DecodeFrameParam {
        uint64_t hostDecoderId = 0;
        uint64_t dataOffset = 0;
        uint64_t size = 0;
        uint64_t ptsUs = 0;
        uint64_t flags = 0;
        const uint8_t* data = nullptr;
    };

    struct GetImageParam {
        uint64_t hostDecoderId = 0;
        int32_t leftColorBufferId = 0;
        int32_t rightColorBufferId = 0;
    };

    struct MetadataParam {
        uint64_t hostDecoderId = 0;
        uint64_t type = 0;
        uint32_t primaries = 0;
        uint32_t transfer = 0;
        uint32_t range = 0;
    };

    static bool parseInitContextParams(const void* ptr,
                                       InitContextParam* param);
    static bool parseDecodeFrameParams(const void* ptr,
                                       DecodeFrameParam* param);
    static bool parseGetImageParams(const void* ptr, GetImageParam* param);
    static bool parseHandleOnlyParams(const void* ptr, uint64_t* hostDecoderId);
    static bool parseMetadataParams(const void* ptr, MetadataParam* param);

    static uint64_t parseHostDecoderId(const void* ptr);
    static void clearReturns(void* ptr);
    static void writeStatus(void* ptr, Status status);
    static void writeDecodeResult(void* ptr,
                                  uint64_t consumedBytes,
                                  Status status);
    static void writeReturnSlot(void* ptr, size_t index, uint64_t value);
    static uint64_t readRequestSlot(const void* ptr, size_t index);

private:
    static bool areRequestSlotsZero(const void* ptr,
                                    size_t firstSlot,
                                    size_t lastSlot);
};

}  // namespace emulation
}  // namespace android
