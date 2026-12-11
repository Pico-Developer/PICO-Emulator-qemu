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

#include <stddef.h>

namespace android {
namespace emulation {

class MediaMvHevcDecoderDefault;

// Plugin interface for platform-specific MV-HEVC decoder implementations
// (CUVID, FFmpeg software, VideoToolbox, etc.).
class MediaMvHevcDecoderPlugin {
public:
    using PixelFormat = MediaMvHevcDecoder::PixelFormat;
    using Err = MediaMvHevcDecoder::Err;

    virtual void initHevcContext(void* ptr) = 0;
    virtual void destroyHevcContext() = 0;
    virtual void decodeFrame(void* ptr) = 0;
    virtual void flush(void* ptr) = 0;
    virtual void reset(void* ptr) {}
    virtual void getImage(void* ptr) = 0;
    virtual void sendMetadata(void* ptr) = 0;
    virtual bool isReady() const = 0;

    virtual void save(base::Stream* stream) const {};
    virtual bool load(base::Stream* stream) { return true; };

    MediaMvHevcDecoderPlugin() = default;
    virtual ~MediaMvHevcDecoderPlugin() = default;

protected:
    // Plugin type tags used solely for snapshot save/load.
    enum {
        PLUGIN_TYPE_NONE = 0,
        PLUGIN_TYPE_FFMPEG = 1,
        PLUGIN_TYPE_CUVID = 2,
        PLUGIN_TYPE_VIDEO_TOOL_BOX = 3,
        PLUGIN_TYPE_VIDEO_TOOL_BOX_PROXY = 4,
        PLUGIN_TYPE_GENERIC = 5,

    };

    virtual int type() const { return PLUGIN_TYPE_NONE; }

    friend MediaMvHevcDecoderDefault;
};

}  // namespace emulation
}  // namespace android
