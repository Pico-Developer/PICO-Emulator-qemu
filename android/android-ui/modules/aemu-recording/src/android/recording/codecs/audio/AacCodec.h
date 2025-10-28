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
// AacCodec.h
//
//  Class to configure AAC codec
//

#pragma once

#include "android/recording/codecs/Codec.h"  // for Codec, CodecParams (ptr ...

extern "C" {
#include <libavcodec/avcodec.h>              // for AVCodecContext
#include <libavformat/avformat.h>            // for AVFormatContext, AVStream
#include <libavutil/samplefmt.h>             // for AVSampleFormat, AV_SAMPL...
#include "libswresample/swresample.h"        // for SwrContext
}

namespace android {
namespace recording {

class AacCodec : public Codec<SwrContext> {
public:
    explicit AacCodec(CodecParams&& params, AVSampleFormat inSampleFmt);
    virtual ~AacCodec();

    // Configures the encoder. Returns true if successful, false otherwise.
    bool configAndOpenEncoder(const AVFormatContext* oc,
                              AVCodecContext* c,
                              AVStream* stream) const override;
    // Configures and initializes the resampling context.
    bool initSwxContext(const AVCodecContext* c,
                        SwrContext* swrCxt) const override;

private:
    AVSampleFormat mInSampleFmt = AV_SAMPLE_FMT_NONE;
};

}  // namespace recording
}  // namespace android
