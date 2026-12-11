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

// A parser for H.265 / MV-HEVC bitstreams. It identifies Network
// Abstraction Layer Unit (NALU) types and extracts multiview metadata
// (VPS layer/view mapping, TDRDI SEI left/right view pair) from
// Annex-B access units received from the Guest.

#include "android/emulation/MvHevcNaluParser.h"

#include <algorithm>
#include <vector>

#define HEVC_DEBUG 0

#if HEVC_DEBUG
#define RED "\x1B[31m"
#define GRN "\x1B[32m"
#define YEL "\x1B[33m"
#define BLU "\x1B[34m"
#define MAG "\x1B[35m"
#define CYN "\x1B[36m"
#define WHT "\x1B[37m"
#define RESET "\x1B[0m"
#define HEVC_PRINT(color, fmt, ...)                                            \
    fprintf(stderr, color "MvHevcNaluParser: %s:%d " fmt "\n" RESET, __func__, \
            __LINE__, ##__VA_ARGS__);
#else
#define HEVC_PRINT(fmt, ...)
#endif

#define HEVC_INFO(fmt, ...) HEVC_PRINT(RESET, fmt, ##__VA_ARGS__);
#define HEVC_WARN(fmt, ...) HEVC_PRINT(YEL, fmt, ##__VA_ARGS__);
#define HEVC_ERROR(fmt, ...) HEVC_PRINT(RED, fmt, ##__VA_ARGS__);

namespace android {
namespace emulation {

bool MvHevcNaluParser::checkVpsFrame(const uint8_t* frame, size_t szBytes) {
    const uint8_t* current = getNextStartCodeHeader(frame, szBytes);
    while (current != nullptr) {
        const size_t offset = static_cast<size_t>(current - frame);
        const size_t remaining = szBytes - offset;
        if (getFrameNaluType(current, remaining, nullptr) ==
            HevcNaluType::VPS) {
            HEVC_INFO("found vps");
            return true;
        }
        current = remaining > 3
                          ? getNextStartCodeHeader(current + 3, remaining - 3)
                          : nullptr;
    }
    return false;
}

MvHevcNaluParser::HevcNaluType MvHevcNaluParser::getFrameNaluType(
        const uint8_t* frame,
        size_t szBytes,
        const uint8_t** data) {
    if (frame == nullptr || szBytes < 4) {
        HEVC_INFO("Not enough bytes for start code header and NALU type");
        return HevcNaluType::Undefined;
    }

    if (frame[0] != 0 || frame[1] != 0) {
        HEVC_INFO("First two bytes of start code header are not zero");
        return HevcNaluType::Undefined;
    }

    // check for 4-byte start code header
    if (frame[2] == 0 && frame[3] == 1) {
        if (szBytes == 4) {
            HEVC_INFO("Got start code header but no NALU type");
            return HevcNaluType::Undefined;
        }
        const bool forbiddenBitIsInvalid = 0x80 & frame[4];
        if (forbiddenBitIsInvalid) {
            HEVC_INFO("Got start code header but no NALU type");
            return HevcNaluType::Undefined;
        }
        // nalu type is the lower 6 bits after shiftting to right 1 bit
        uint8_t naluType = 0x3f & (frame[4] >> 1);
        //        HEVC_INFO("frame[4]=0x%2x nalutype=0x%2x", frame[4],
        //        naluType);
        if (data) {
            *data = &frame[4];
        }
        return (naluType < static_cast<uint8_t>(HevcNaluType::Undefined))
                       ? static_cast<HevcNaluType>(naluType)
                       : HevcNaluType::Undefined;
    }

    // check for three-byte start code header
    if (frame[2] == 1) {
        if (frame[3] & 0x80) {
            HEVC_INFO("Got start code header but no NALU type");
            return HevcNaluType::Undefined;
        }
        // nalu type is the lower 5 bits
        uint8_t naluType = 0x3f & (frame[3] >> 1);
        if (data) {
            *data = &frame[3];
        }
        return (naluType < static_cast<uint8_t>(HevcNaluType::Undefined))
                       ? static_cast<HevcNaluType>(naluType)
                       : HevcNaluType::Undefined;
    }

    HEVC_WARN("Frame did not have a start code header");
    return HevcNaluType::Undefined;
}

size_t MvHevcNaluParser::getStartCodeSize(const uint8_t* frame,
                                          size_t szBytes) {
    if (frame == nullptr || szBytes < 3 || frame[0] != 0 || frame[1] != 0) {
        return 0;
    }
    if (frame[2] == 1) {
        return 3;
    }
    return szBytes >= 4 && frame[2] == 0 && frame[3] == 1 ? 4 : 0;
}

bool MvHevcNaluParser::isParameterSetNalu(HevcNaluType type) {
    return type == HevcNaluType::VPS || type == HevcNaluType::SPS ||
           type == HevcNaluType::PPS;
}

bool MvHevcNaluParser::isIrapNalu(HevcNaluType type) {
    const uint8_t value = static_cast<uint8_t>(type);
    return value >= static_cast<uint8_t>(HevcNaluType::BLA_W_LP) &&
           value <= static_cast<uint8_t>(HevcNaluType::RSV_IRAP_VCL31);
}

int MvHevcNaluParser::getNaluLayerId(const uint8_t* nalu, size_t naluSize) {
    if (nalu == nullptr || naluSize < 2) {
        return -1;
    }
    return static_cast<int>(((nalu[0] & 0x01) << 5) | ((nalu[1] & 0xf8) >> 3));
}

const uint8_t* MvHevcNaluParser::getNextStartCodeHeader(const uint8_t* frame,
                                                        size_t szBytes) {
    if (frame == nullptr || szBytes < 3) {
        HEVC_INFO("Not enough bytes for a start code header");
        return nullptr;
    }

    for (size_t i = 0; i + 2 < szBytes; ++i) {
        if (frame[i] != 0 || frame[i + 1] != 0) {
            continue;
        }
        if (frame[i + 2] == 1 ||
            (frame[i + 2] == 0 && i + 3 < szBytes && frame[i + 3] == 1)) {
            return &frame[i];
        }
    }
    return nullptr;
}

namespace {

class BitReader {
public:
    explicit BitReader(const std::vector<uint8_t>& data) : mData(data) {}

    bool readBits(size_t count, uint32_t* value) {
        if (count > 32 || mBitPosition + count > mData.size() * 8) {
            return false;
        }
        uint32_t result = 0;
        for (size_t i = 0; i < count; ++i) {
            result = (result << 1) | ((mData[(mBitPosition + i) / 8] >>
                                       (7 - ((mBitPosition + i) % 8))) &
                                      1);
        }
        mBitPosition += count;
        *value = result;
        return true;
    }

    bool readBit(bool* value) {
        uint32_t bit = 0;
        if (!readBits(1, &bit)) {
            return false;
        }
        *value = bit != 0;
        return true;
    }

    bool readUe(uint32_t* value) {
        size_t leadingZeroBits = 0;
        bool bit = false;
        do {
            if (!readBit(&bit)) {
                return false;
            }
            if (bit) {
                break;
            }
            if (++leadingZeroBits > 31) {
                return false;
            }
        } while (true);

        uint32_t suffix = 0;
        if (leadingZeroBits != 0 && !readBits(leadingZeroBits, &suffix)) {
            return false;
        }
        *value = ((uint32_t{1} << leadingZeroBits) - 1) + suffix;
        return true;
    }

    bool skip(size_t count) {
        if (mBitPosition + count > mData.size() * 8) {
            return false;
        }
        mBitPosition += count;
        return true;
    }

    bool align() {
        const size_t remainder = mBitPosition % 8;
        return remainder == 0 || skip(8 - remainder);
    }

private:
    const std::vector<uint8_t>& mData;
    size_t mBitPosition = 0;
};

bool removeEmulationPreventionBytes(const uint8_t* data,
                                    size_t size,
                                    std::vector<uint8_t>* rbsp) {
    if (data == nullptr || rbsp == nullptr) {
        return false;
    }

    rbsp->clear();
    rbsp->reserve(size);
    int zeroCount = 0;
    for (size_t i = 0; i < size; ++i) {
        const uint8_t byte = data[i];
        if (zeroCount >= 2 && byte == 0x03) {
            zeroCount = 0;
            continue;
        }
        rbsp->push_back(byte);
        zeroCount = byte == 0 ? zeroCount + 1 : 0;
    }
    return true;
}

bool readSeiField(const std::vector<uint8_t>& rbsp,
                  size_t* offset,
                  uint32_t* value) {
    if (offset == nullptr || value == nullptr || *offset >= rbsp.size()) {
        return false;
    }

    uint32_t result = 0;
    while (*offset < rbsp.size() && rbsp[*offset] == 0xff) {
        if (result > UINT32_MAX - 255) {
            return false;
        }
        result += 255;
        ++*offset;
    }
    if (*offset >= rbsp.size() || result > UINT32_MAX - rbsp[*offset]) {
        return false;
    }
    *value = result + rbsp[*offset];
    ++*offset;
    return true;
}

bool parseTdrdiPayload(const uint8_t* payload,
                       size_t payloadSize,
                       MvHevcNaluParser::MvHevcViewPair* viewPair) {
    if (payload == nullptr || viewPair == nullptr || payloadSize == 0) {
        return false;
    }

    // The enclosing SEI parser has already removed emulation-prevention bytes.
    std::vector<uint8_t> rbsp(payload, payload + payloadSize);

    BitReader reader(rbsp);
    uint32_t value = 0;
    bool flag = false;
    if (!reader.readUe(&value) || value > 31 || !reader.readBit(&flag)) {
        return false;
    }
    const uint32_t precisionReferenceDisplayWidth = value;
    const bool referenceViewingDistancePresent = flag;
    uint32_t precisionReferenceViewingDistance = 0;
    if (referenceViewingDistancePresent &&
        (!reader.readUe(&value) || value > 31)) {
        return false;
    }
    if (referenceViewingDistancePresent) {
        precisionReferenceViewingDistance = value;
    }
    if (!reader.readUe(&value) || value > 31) {
        return false;
    }
    const uint32_t numReferenceDisplays = value + 1;
    const auto mantissaBitCount = [](uint32_t exponent, uint32_t precision) {
        return exponent == 0
                       ? std::max(0, static_cast<int>(precision) - 30)
                       : std::max(0, static_cast<int>(exponent) +
                                             static_cast<int>(precision) - 31);
    };

    for (uint32_t i = 0; i < numReferenceDisplays; ++i) {
        uint32_t leftViewId = 0;
        uint32_t rightViewId = 0;
        if (!reader.readUe(&leftViewId) || leftViewId > 65535 ||
            !reader.readUe(&rightViewId) || rightViewId > 65535) {
            return false;
        }
        if (i == 0) {
            viewPair->leftViewId = static_cast<uint16_t>(leftViewId);
            viewPair->rightViewId = static_cast<uint16_t>(rightViewId);
        }

        if (!reader.readBits(6, &value) || value > 62) {
            return false;
        }
        if (!reader.skip(static_cast<size_t>(
                    mantissaBitCount(value, precisionReferenceDisplayWidth)))) {
            return false;
        }

        if (referenceViewingDistancePresent) {
            if (!reader.readBits(6, &value) || value > 62) {
                return false;
            }
            if (!reader.skip(static_cast<size_t>(mantissaBitCount(
                        value, precisionReferenceViewingDistance)))) {
                return false;
            }
        }

        if (!reader.readBit(&flag)) {
            return false;
        }
        if (flag && !reader.skip(10)) {
            return false;
        }
    }

    return reader.readBit(&flag);
}

bool parseTdrdiSeiNal(const uint8_t* nalu,
                      size_t naluSize,
                      MvHevcNaluParser::MvHevcViewPair* viewPair) {
    const uint8_t* header = nullptr;
    if (MvHevcNaluParser::getFrameNaluType(nalu, naluSize, &header) !=
                MvHevcNaluParser::HevcNaluType::SEI_PREFIX ||
        header == nullptr) {
        return false;
    }

    const size_t headerOffset = static_cast<size_t>(header - nalu);
    if (naluSize < headerOffset + 2) {
        return false;
    }

    std::vector<uint8_t> rbsp;
    if (!removeEmulationPreventionBytes(nalu + headerOffset + 2,
                                        naluSize - headerOffset - 2, &rbsp)) {
        return false;
    }

    size_t offset = 0;
    while (offset < rbsp.size()) {
        // At a byte boundary rbsp_trailing_bits is 0x80 followed by zeroes.
        // Do not treat an arbitrary payload-type byte 0x80 as trailing bits.
        if (rbsp[offset] == 0x80 &&
            std::all_of(rbsp.begin() + offset + 1, rbsp.end(),
                        [](uint8_t byte) { return byte == 0x00; })) {
            break;
        }

        uint32_t payloadType = 0;
        uint32_t payloadSize = 0;
        if (!readSeiField(rbsp, &offset, &payloadType) ||
            !readSeiField(rbsp, &offset, &payloadSize) ||
            payloadSize > rbsp.size() - offset) {
            return false;
        }
        if (payloadType == 176 &&
            parseTdrdiPayload(rbsp.data() + offset, payloadSize, viewPair)) {
            return true;
        }
        offset += payloadSize;
    }
    return false;
}

bool skipProfileTierLevelCommon(BitReader* reader, bool profilePresent) {
    uint32_t value = 0;
    int profileIdc = 0;
    uint32_t compatibility[32] = {};
    if (profilePresent) {
        if (!reader->readBits(2 + 1 + 5, &value)) {
            return false;
        }
        profileIdc = value & 0x1f;
        for (uint32_t& flag : compatibility) {
            if (!reader->readBits(1, &flag)) {
                return false;
            }
        }
        if (!reader->skip(4)) {
            return false;
        }

        auto compatible = [&](int idc) {
            return profileIdc == idc || compatibility[idc] != 0;
        };
        if (compatible(4) || compatible(5) || compatible(6) || compatible(7) ||
            compatible(8) || compatible(9) || compatible(10)) {
            if (!reader->skip(9)) {
                return false;
            }
            if (compatible(5) || compatible(9) || compatible(10)) {
                if (!reader->skip(1 + 33)) {
                    return false;
                }
            } else if (!reader->skip(34)) {
                return false;
            }
        } else if (compatible(2)) {
            if (!reader->skip(7 + 1 + 35)) {
                return false;
            }
        } else if (!reader->skip(43)) {
            return false;
        }
        if (!reader->skip(1)) {
            return false;
        }
    }
    return true;
}

bool skipProfileTierLevel(BitReader* reader,
                          bool profilePresent,
                          int maxSubLayers) {
    std::array<bool, 7> subLayerProfilePresent{};
    std::array<bool, 7> subLayerLevelPresent{};
    if (maxSubLayers < 1 || maxSubLayers > 8 ||
        !skipProfileTierLevelCommon(reader, profilePresent)) {
        return false;
    }
    if (!reader->skip(8)) {
        return false;
    }
    for (int i = 0; i < maxSubLayers - 1; ++i) {
        if (!reader->readBit(&subLayerProfilePresent[i]) ||
            !reader->readBit(&subLayerLevelPresent[i])) {
            return false;
        }
    }
    if (maxSubLayers > 1 &&
        !reader->skip(static_cast<size_t>(8 - maxSubLayers) * 2)) {
        return false;
    }
    for (int i = 0; i < maxSubLayers - 1; ++i) {
        if (subLayerProfilePresent[i] &&
            !skipProfileTierLevelCommon(reader, true)) {
            return false;
        }
        if (subLayerLevelPresent[i] && !reader->skip(8)) {
            return false;
        }
    }
    return true;
}

bool skipSubLayerHrd(BitReader* reader,
                     uint32_t cpbCountMinus1,
                     bool subPicHrdPresent) {
    if (cpbCountMinus1 > 31) {
        return false;
    }
    for (uint32_t i = 0; i <= cpbCountMinus1; ++i) {
        uint32_t value = 0;
        if (!reader->readUe(&value) || !reader->readUe(&value)) {
            return false;
        }
        if (subPicHrdPresent &&
            (!reader->readUe(&value) || !reader->readUe(&value))) {
            return false;
        }
        if (!reader->skip(1)) {
            return false;
        }
    }
    return true;
}

bool skipHrd(BitReader* reader, bool commonPresent, int maxSubLayers) {
    bool nalPresent = false;
    bool vclPresent = false;
    bool subPicPresent = false;
    if (commonPresent) {
        if (!reader->readBit(&nalPresent) || !reader->readBit(&vclPresent)) {
            return false;
        }
        if (nalPresent || vclPresent) {
            if (!reader->readBit(&subPicPresent)) {
                return false;
            }
            if (subPicPresent && !reader->skip(19)) {
                return false;
            }
            if (!reader->skip(8) || (subPicPresent && !reader->skip(4)) ||
                !reader->skip(15)) {
                return false;
            }
        }
    }

    for (int i = 0; i < maxSubLayers; ++i) {
        bool fixedGeneral = false;
        bool fixedWithin = false;
        bool lowDelay = false;
        uint32_t cpbCountMinus1 = 0;
        if (!reader->readBit(&fixedGeneral)) {
            return false;
        }
        if (fixedGeneral) {
            uint32_t value = 0;
            if (!reader->readUe(&value)) {
                return false;
            }
        } else {
            if (!reader->readBit(&fixedWithin)) {
                return false;
            }
            if (fixedWithin) {
                uint32_t value = 0;
                if (!reader->readUe(&value)) {
                    return false;
                }
            } else {
                if (!reader->readBit(&lowDelay)) {
                    return false;
                }
                if (!lowDelay && !reader->readUe(&cpbCountMinus1)) {
                    return false;
                }
            }
        }
        if (nalPresent &&
            !skipSubLayerHrd(reader, cpbCountMinus1, subPicPresent)) {
            return false;
        }
        if (vclPresent &&
            !skipSubLayerHrd(reader, cpbCountMinus1, subPicPresent)) {
            return false;
        }
    }
    return true;
}

bool parseVpsNal(const uint8_t* nalu,
                 size_t naluSize,
                 std::array<MvHevcNaluParser::MvHevcLayerView, 2>* mapping) {
    const uint8_t* header = nullptr;
    if (MvHevcNaluParser::getFrameNaluType(nalu, naluSize, &header) !=
        MvHevcNaluParser::HevcNaluType::VPS) {
        return false;
    }
    const ptrdiff_t headerOffset = header - nalu;
    if (headerOffset < 0 || naluSize < static_cast<size_t>(headerOffset + 2)) {
        return false;
    }

    std::vector<uint8_t> rbsp;
    rbsp.reserve(naluSize - headerOffset - 2);
    int zeroCount = 0;
    for (size_t i = static_cast<size_t>(headerOffset + 2); i < naluSize; ++i) {
        const uint8_t byte = nalu[i];
        if (zeroCount >= 2 && byte == 0x03) {
            zeroCount = 0;
            continue;
        }
        rbsp.push_back(byte);
        zeroCount = byte == 0 ? zeroCount + 1 : 0;
    }

    BitReader reader(rbsp);
    uint32_t value = 0;
    bool flag = false;
    bool baseLayerInternal = false;
    bool baseLayerAvailable = false;
    if (!reader.skip(4) || !reader.readBit(&baseLayerInternal) ||
        !reader.readBit(&baseLayerAvailable) || !reader.readBits(6, &value) ||
        !baseLayerInternal || !baseLayerAvailable) {
        return false;
    }
    const int maxLayers = static_cast<int>(value) + 1;
    if (maxLayers != 2 || !reader.readBits(3, &value)) {
        return false;
    }
    const int maxSubLayers = static_cast<int>(value) + 1;
    if (!reader.skip(1) || !reader.readBits(16, &value) || value != 0xffff ||
        !skipProfileTierLevel(&reader, true, maxSubLayers) ||
        !reader.readBit(&flag)) {
        return false;
    }
    const int orderingStart = flag ? 0 : maxSubLayers - 1;
    for (int i = orderingStart; i < maxSubLayers; ++i) {
        if (!reader.readUe(&value) || !reader.readUe(&value) ||
            !reader.readUe(&value)) {
            return false;
        }
    }
    if (!reader.readBits(6, &value)) {
        return false;
    }
    const int maxLayerId = static_cast<int>(value);
    if (!reader.readUe(&value)) {
        return false;
    }
    const int layerSetCount = static_cast<int>(value) + 1;
    if (layerSetCount != 2) {
        return false;
    }

    for (int set = 1; set < layerSetCount; ++set) {
        for (int layer = 0; layer <= maxLayerId; ++layer) {
            if (!reader.readBit(&flag)) {
                return false;
            }
        }
    }
    if (!reader.readBit(&flag)) {
        return false;
    }
    if (flag) {
        if (!reader.skip(64) || !reader.readBit(&flag)) {
            return false;
        }
        if (flag) {
            if (!reader.readUe(&value)) {
                return false;
            }
        }
        if (!reader.readUe(&value)) {
            return false;
        }
        const uint32_t hrdCount = value;
        if (hrdCount > 64) {
            return false;
        }
        for (uint32_t i = 0; i < hrdCount; ++i) {
            bool commonPresent = true;
            if (!reader.readUe(&value) ||
                (i != 0 && !reader.readBit(&commonPresent)) ||
                !skipHrd(&reader, commonPresent, maxSubLayers)) {
                return false;
            }
        }
    }
    if (!reader.readBit(&flag) || !flag || !reader.align() ||
        !skipProfileTierLevel(&reader, false, maxSubLayers)) {
        return false;
    }
    if (!reader.readBit(&flag)) {
        return false;
    }
    const bool splittingFlag = flag;
    if (!reader.readBits(16, &value)) {
        return false;
    }
    const uint32_t scalabilityMask = value;
    int scalabilityTypes = 0;
    for (uint32_t mask = scalabilityMask; mask != 0; mask >>= 1) {
        scalabilityTypes += static_cast<int>(mask & 1);
    }
    constexpr uint32_t kMultiviewScalabilityMask = 1u << 14;
    if ((scalabilityMask & kMultiviewScalabilityMask) == 0 ||
        scalabilityTypes == 0) {
        return false;
    }

    int dimensionBits = 0;
    for (int i = 0; i < scalabilityTypes - (splittingFlag ? 1 : 0); ++i) {
        if (!reader.readBits(3, &value)) {
            return false;
        }
        dimensionBits += static_cast<int>(value) + 1;
    }
    if (splittingFlag && dimensionBits > 5) {
        return false;
    }

    std::array<int, 2> layerIds{};
    layerIds[0] = 0;
    if (!reader.readBit(&flag)) {
        return false;
    }
    for (int layer = 1; layer < maxLayers; ++layer) {
        if (flag) {
            if (!reader.readBits(6, &value)) {
                return false;
            }
            layerIds[layer] = static_cast<int>(value);
        } else {
            layerIds[layer] = layer;
        }
        if (!splittingFlag &&
            !reader.skip(static_cast<size_t>(dimensionBits))) {
            return false;
        }
    }

    if (!reader.readBits(4, &value)) {
        return false;
    }
    const int viewIdBits = static_cast<int>(value);
    if (viewIdBits > 16) {
        return false;
    }

    for (int layer = 0; layer < maxLayers; ++layer) {
        if (!reader.readBits(viewIdBits, &value)) {
            return false;
        }
        (*mapping)[layer] = MvHevcNaluParser::MvHevcLayerView{
                static_cast<uint8_t>(layerIds[layer]),
                static_cast<uint16_t>(value)};
    }
    return true;
}

}  // namespace

bool MvHevcNaluParser::parseParameterSetId(HevcNaluType type,
                                           const uint8_t* nalu,
                                           size_t naluSize,
                                           uint32_t* parameterSetId) {
    if (nalu == nullptr || parameterSetId == nullptr || naluSize <= 2 ||
        !isParameterSetNalu(type)) {
        return false;
    }

    std::vector<uint8_t> rbsp;
    if (!removeEmulationPreventionBytes(nalu + 2, naluSize - 2, &rbsp)) {
        return false;
    }
    BitReader reader(rbsp);
    uint32_t value = 0;
    switch (type) {
        case HevcNaluType::VPS:
            if (!reader.readBits(4, &value)) {
                return false;
            }
            *parameterSetId = value;
            return true;
        case HevcNaluType::SPS:
            if (!reader.skip(4) || !reader.readBits(3, &value) ||
                !reader.skip(1) ||
                !skipProfileTierLevel(&reader, true,
                                      static_cast<int>(value) + 1) ||
                !reader.readUe(parameterSetId)) {
                return false;
            }
            return true;
        case HevcNaluType::PPS:
            return reader.readUe(parameterSetId);
        default:
            return false;
    }
}

bool MvHevcNaluParser::parseVpsLayerViewMapping(
        const uint8_t* frame,
        size_t szBytes,
        std::array<MvHevcLayerView, 2>* mapping) {
    if (frame == nullptr || mapping == nullptr || szBytes < 5) {
        return false;
    }

    const uint8_t* current = getNextStartCodeHeader(frame, szBytes);
    while (current != nullptr) {
        const size_t offset = static_cast<size_t>(current - frame);
        const size_t remaining = szBytes - offset;
        const uint8_t* next =
                getNextStartCodeHeader(current + 3, remaining - 3);
        const size_t naluSize = next == nullptr
                                        ? remaining
                                        : static_cast<size_t>(next - current);
        if (parseVpsNal(current, naluSize, mapping)) {
            return true;
        }
        if (next == nullptr) {
            break;
        }
        current = next;
    }
    return false;
}

bool MvHevcNaluParser::parseTdrdiViewPair(const uint8_t* frame,
                                          size_t szBytes,
                                          MvHevcViewPair* viewPair) {
    if (frame == nullptr || viewPair == nullptr || szBytes < 5) {
        return false;
    }

    const uint8_t* current = getNextStartCodeHeader(frame, szBytes);
    while (current != nullptr) {
        const size_t offset = static_cast<size_t>(current - frame);
        const size_t remaining = szBytes - offset;
        const uint8_t* next =
                getNextStartCodeHeader(current + 3, remaining - 3);
        const size_t naluSize = next == nullptr
                                        ? remaining
                                        : static_cast<size_t>(next - current);
        if (parseTdrdiSeiNal(current, naluSize, viewPair)) {
            return true;
        }
        if (next == nullptr) {
            break;
        }
        current = next;
    }
    return false;
}

}  // namespace emulation
}  // namespace android
