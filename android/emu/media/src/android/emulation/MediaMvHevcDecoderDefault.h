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
#include "host-common/GoldfishMediaDefs.h"
#include "host-common/MediaMvHevcDecoder.h"

#include <stddef.h>
#include <mutex>
#include <unordered_map>

namespace android {
namespace emulation {

class MediaMvHevcDecoderDefault : public MediaMvHevcDecoder {
public:
    MediaMvHevcDecoderDefault() = default;
    ~MediaMvHevcDecoderDefault() override;

    // Entry point for all Guest->Host wire operations.
    void handlePing(MediaCodecType type,
                    MediaOperation op,
                    void* ptr) override;

    // Snapshot save/load.
    void save(base::Stream* stream) const override;
    bool load(base::Stream* stream) override;

private:
    std::mutex mIdLock{};
    std::mutex mMapLock{};
    uint64_t mId = 0;
    std::unordered_map<uint64_t, MediaMvHevcDecoderPlugin*> mDecoders;
    uint64_t readId(void* ptr);
    MediaMvHevcDecoderPlugin* removeDecoder(uint64_t id);
    uint64_t createId();
    void addDecoder(uint64_t key, MediaMvHevcDecoderPlugin* val);
    MediaMvHevcDecoderPlugin* getDecoder(uint64_t key);
};

}  // namespace emulation
}  // namespace android
