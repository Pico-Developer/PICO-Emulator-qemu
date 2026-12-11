// Copyright (C) 2026 The Android Open Source Project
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

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace android {
namespace recording {

struct DecodedVideoFrame {
    int width = 0;
    int height = 0;
    int64_t ptsUs = 0;
    std::vector<uint8_t> rgba;
};

class VideoFrameReader {
public:
    enum class ReadResult {
        FrameReady,
        EndOfStream,
        Error,
    };

    static std::unique_ptr<VideoFrameReader> create(
            const std::string& pathUtf8,
            std::string* error);

    virtual ~VideoFrameReader() = default;

    virtual ReadResult readNext(DecodedVideoFrame* frame,
                                std::string* error) = 0;
    virtual bool rewind(std::string* error) = 0;
    virtual double nominalFps() const = 0;

protected:
    VideoFrameReader() = default;
};

}  // namespace recording
}  // namespace android
