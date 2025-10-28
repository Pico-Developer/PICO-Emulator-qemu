/*
 * Copyright (c) 2024 ByteDance Ltd.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

///
// H264Codec.h
//
//  Class to configure H264 encoder
//

#pragma once

#include <cstdint>  // for uint32_t

#include "android/recording/codecs/Codec.h"  // for Codec, CodecParams (ptr ...

extern "C" {
#include <libavcodec/avcodec.h>              // for AVCodecContext
#include <libavformat/avformat.h>            // for AVFormatContext, AVStream
#include <libavutil/pixfmt.h>                // for AVPixelFormat, AV_PIX_FM...
struct SwsContext;
}

namespace android {
namespace recording {

class H264Codec : public Codec<SwsContext*> {
public:
    explicit H264Codec(CodecParams&& params,
                       uint32_t mFbWidth,
                       uint32_t mFbHeight,
                       AVPixelFormat fbFormat);
    virtual ~H264Codec();

    // Configures the encoder. Returns true if successful, false otherwise.
    bool configAndOpenEncoder(const AVFormatContext* oc,
                              AVCodecContext* c,
                              AVStream* stream) const override;
    // Configures and initializes the rescaling context.
    bool initSwxContext(const AVCodecContext* c,
                        SwsContext** swsCxt) const override;

    // when resize, this will change and we need to update
    virtual void updateFbWidthHeight(uint32_t fbW, uint32_t fbH) override;

    virtual double getScale() const override;

private:
    double mScale = 1.0;
    uint32_t mFbWidth = 0;
    uint32_t mFbHeight = 0;
    AVPixelFormat mFbFormat = AV_PIX_FMT_NONE;
};

}  // namespace recording
}  // namespace android
