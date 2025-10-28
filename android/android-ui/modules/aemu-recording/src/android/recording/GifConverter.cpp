// Copyright 2018 The Android Open Source Project
//
// This software is licensed under the terms of the GNU General Public
// License version 2, as published by the Free Software Foundation, and
// may be copied, distributed, and modified under those terms.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.

//
// Copyright (c) 2003 Fabrice Bellard
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
// THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
// THE SOFTWARE.
//

#include "android/recording/GifConverter.h"

#include "aemu/base/ScopeGuard.h"
#include "android/recording/GifConverterImpl.h"

#include <chrono>
#include <sstream>

namespace android {
namespace recording {

#define LOG_INFO(fmt, ...) av_log(NULL, AV_LOG_INFO, fmt, ##__VA_ARGS__)
#define LOG_WARN(fmt, ...) av_log(NULL, AV_LOG_WARNING, fmt, ##__VA_ARGS__)
#define LOG_ERROR(fmt, ...) av_log(NULL, AV_LOG_ERROR, fmt, ##__VA_ARGS__)

std::unique_ptr<GifConverter> GifConverter::create(ProgressNotifier cb,
                                                   std::string_view inFile,
                                                   std::string_view outFile,
                                                   std::string_view videoSize,
                                                   int frameRate) {
    int outVideoWidth = 0;
    int outVideoHeight = 0;
    if (av_parse_video_size(&outVideoWidth, &outVideoHeight, videoSize.data()) <
        0) {
        outVideoWidth = DEFAULT_VIDEO_WIDTH;
        outVideoHeight = DEFAULT_VIDEO_HEIGHT;
        LOG_WARN("Invalid format for videoSize parameter:%s\n.",
                 videoSize.data());
    }

    GifConverter* temp =
            new GifConverter{std::move(cb), outVideoWidth, outVideoHeight,
                             (frameRate > 0 ? frameRate : DEFAULT_VIDEO_FPS)};
    std::unique_ptr<GifConverter> result{temp};
    if (!result->initialize(inFile, outFile)) {
        return nullptr;
    }
    return result;
}

GifConverter::GifConverter(ProgressNotifier cb,
                           int outVideoWidth,
                           int outVideoHeight,
                           int frameRate)
    : mProgressCallback(std::move(cb)),
      mOutVideoWidth(outVideoWidth),
      mOutVideoHeight(outVideoHeight),
      mOutVideoFrameRate(frameRate),
      mIsCancelled(false) {}

bool GifConverter::start() {
    mIsCancelled.store(false);
    auto start = std::chrono::high_resolution_clock::now();

    android::base::ScopeGuard exitAction([start, this]() {
        auto end = std::chrono::high_resolution_clock::now();
        auto totalSecs = std::chrono::duration<double>(end - start).count();
        mConversionTimeSecs = totalSecs;
        LOG_INFO("Transcode finished, cost %.2f seconds\n", totalSecs);
    });

    // Init muxer and write output file header
    if (avformat_write_header(mOutputContext.get(), nullptr) < 0) {
        LOG_ERROR("Could not write output file header\n");
        return false;
    }

    // User-Defined Filters: fps,scale,format
    std::stringstream filterDesc;
    filterDesc << "fps=" << mOutVideoFrameRate << ",scale=" << mOutVideoWidth
               << ":" << mOutVideoHeight
               << ",format=" << mOutVideoCodecCxt->pix_fmt;
    if (!initFilters(filterDesc.str().c_str())) {
        LOG_ERROR("Could not run init filters\n");
        return false;
    }

    // Blocking wait until encoding & decoding is completed or interrupted
    bool gotRet = runThreadTaskAwait();

    // Write file trailer and prepare to release resources
    av_write_trailer(mOutputContext.get());

    // Close the output file and free the output context
    mOutputContext.reset();
    mInputContext.reset();

    // Workaround for premature window closure at the end of the file
    if (gotRet && !mIsCancelled.load()) {
        mProgressCallback(100, true);
    }
    return gotRet;
}

bool GifConverter::stop() {
    mIsCancelled.store(true, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(mImplMutex);
        if (mImplThisRound) {
            mImplThisRound->stop();
        }
    }
    return mIsCancelled.load();
}

bool GifConverter::isCancelled() const {
    return mIsCancelled.load();
}

int64_t GifConverter::elapsedTimeSecs() const {
    return mConversionTimeSecs;
}

bool GifConverter::initialize(std::string_view inFile,
                              std::string_view outFile) {
    // Since version 4.x, av_register_all() is deprecated. FFmpeg automatically
    // generates muxer list during the configure command and links them via
    // av_muxer_iterate()
#if LIBAVUTIL_VERSION_MAJOR < 56
    av_register_all();
#endif

    return initInputContext(inFile) && initOutputContext(outFile);
}

bool GifConverter::initInputContext(std::string_view filename) {
    const char* inFilename = filename.data();
    AVFormatContext* inFmtCtx = nullptr;

    // open input file and allocate format context
    if (avformat_open_input(&inFmtCtx, inFilename, nullptr, nullptr) < 0) {
        LOG_ERROR("Could not open input file: %s\n", inFilename);
        return false;
    }
    mInputContext = makeAVScopedPtr(inFmtCtx);

    // Retrive stream information
    if (avformat_find_stream_info(inFmtCtx, nullptr) < 0) {
        LOG_ERROR("Could not find avformat stream info\n");
        return false;
    }

    // Print file detailed information
    av_dump_format(inFmtCtx, 0, inFilename, 0);

    // Find video stream index
    AVMediaType type = AVMEDIA_TYPE_VIDEO;
    int ret = av_find_best_stream(inFmtCtx, type, -1, -1, nullptr, 0);
    if (ret < 0) {
        auto typeName = av_get_media_type_string(type);
        LOG_ERROR("Could not find %s stream in input file\n", typeName);
        return false;
    }

    // Tracks video packet count for decoding progress
    mTotalVideoPackets = inFmtCtx->streams[ret]->nb_frames;
    mInVideoStream = inFmtCtx->streams[ret];

    // Initializes and activates the video stream decoder
    mInVideoCodecCxt = openVideoDecoder(ret, inFmtCtx);
    return (mInVideoCodecCxt != nullptr);
}

// static
AVScopedPtr<AVCodecContext> GifConverter::openVideoDecoder(
        int streamIndex,
        AVFormatContext* fmtCtx) {
    assert(fmtCtx != nullptr);
    AVStream* inStream = fmtCtx->streams[streamIndex];
    AVCodecParameters* codecParams = inStream->codecpar;
    const char* codecName = avcodec_get_name(codecParams->codec_id);

    // Check if the specified decoder exists
    const AVCodec* codec = avcodec_find_decoder(codecParams->codec_id);
    if (!codec) {
        LOG_ERROR("Could not find decoder: %s\n", codecName);
        return nullptr;
    }

    // Allocate new decoding context
    AVScopedPtr<AVCodecContext> codecContext =
            makeAVScopedPtr(avcodec_alloc_context3(codec));
    if (!codecContext) {
        LOG_ERROR("Could not alloc codec context\n");
        return nullptr;
    }

    // Use multi-thread to increase performance
    int cpuCores = std::thread::hardware_concurrency();
    codecContext->thread_count = std::min(16, cpuCores);
    codecContext->strict_std_compliance = FF_COMPLIANCE_EXPERIMENTAL;
    codecContext->framerate = av_guess_frame_rate(fmtCtx, inStream, nullptr);

    // Initialize input stream parameters
    if (avcodec_parameters_to_context(codecContext.get(), codecParams) < 0) {
        LOG_ERROR("Could not copy parameters to context\n");
        return nullptr;
    }

    // Open codec for this context
    if (avcodec_open2(codecContext.get(), codec, nullptr) < 0) {
        LOG_ERROR("Could not open decoder: %s\n", codecName);
        return nullptr;
    }
    LOG_INFO("Decoder name(%s) open success\n", codecName);
    return codecContext;
}

bool GifConverter::initOutputContext(std::string_view filename) {
    AVFormatContext* oFmtCtx = nullptr;
    const char* outFilename = filename.data();

    // Initialize AVFormatContext based on file format
    if (avformat_alloc_output_context2(&oFmtCtx, nullptr, nullptr,
                                       outFilename) < 0) {
        LOG_ERROR("Could not alloc output context for [%s]\n", outFilename);
        return false;
    }
    mOutputContext = makeAVScopedPtr(oFmtCtx);

    // Create video ouput stream
    if (!(mOutVideoStream = avformat_new_stream(oFmtCtx, nullptr))) {
        LOG_ERROR("Could not create new stream\n");
        return false;
    }

    // Initializes and configures the specified video encoder
    if (!openVideoEncoder(oFmtCtx, mOutVideoStream, mOutVideoCodecCxt)) {
        return false;
    }

    // Prints multimedia file format information
    av_dump_format(mOutputContext.get(), 0, outFilename, 1);

    // Open file for subsequent encoding data output
    if (!(mOutputContext->oformat->flags & AVFMT_NOFILE)) {
        if (avio_open(&mOutputContext->pb, outFilename, AVIO_FLAG_WRITE) < 0) {
            LOG_ERROR("Could not open output file [%s]\n", outFilename);
            return false;
        }
    }
    return true;
}

bool GifConverter::openVideoEncoder(AVFormatContext* ofmtCtx,
                                    AVStream* outStream,
                                    AVScopedPtr<AVCodecContext>& codecCtx) {
    const AVCodec* encoder = nullptr;
    AVCodecContext* enCodecCtx = nullptr;

    // Find video encoder: AV_CODEC_ID_GIF
    AVCodecID codecId = ofmtCtx->oformat->video_codec;
    const char* codecName = avcodec_get_name(codecId);
    if (!(encoder = avcodec_find_encoder(codecId))) {
        LOG_ERROR("Could not find encoder: %s\n", codecName);
        return false;
    }

    if (!(enCodecCtx = avcodec_alloc_context3(encoder))) {
        LOG_ERROR("Could not allocate encoder context\n");
        return false;
    }

    enCodecCtx->width = mOutVideoWidth;
    enCodecCtx->height = mOutVideoHeight;
    enCodecCtx->pix_fmt = encoder->pix_fmts[0];
    enCodecCtx->bit_rate = mInVideoCodecCxt->bit_rate;
    enCodecCtx->time_base = {1, mOutVideoFrameRate};
    enCodecCtx->framerate = {mOutVideoFrameRate, 1};
    enCodecCtx->sample_aspect_ratio = mInVideoCodecCxt->sample_aspect_ratio;
    enCodecCtx->strict_std_compliance = FF_COMPLIANCE_EXPERIMENTAL;

    if (mOutputContext->oformat->flags & AVFMT_GLOBALHEADER) {
        enCodecCtx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    }

    // Initialize and open the specified codec
    if (avcodec_open2(enCodecCtx, encoder, nullptr) < 0) {
        LOG_ERROR("Could not open video encoder for GIF\n");
        return false;
    }

    // Fill out stream parameters struct
    if (avcodec_parameters_from_context(outStream->codecpar, enCodecCtx) < 0) {
        LOG_ERROR("Failed to copy encoder parameters to output stream\n");
        return false;
    }

    codecCtx = makeAVScopedPtr(enCodecCtx);
    outStream->codecpar->codec_tag = 0;
    outStream->time_base = mInVideoStream->time_base;
    outStream->avg_frame_rate = enCodecCtx->framerate;

    LOG_INFO("Encoder name(%s) open success\n", codecName);
    return true;
}

bool GifConverter::initFilters(const char* filtDesc) {
    AVFilterGraph* filterGraph = avfilter_graph_alloc();
    AVFilterInOut* outputs = avfilter_inout_alloc();
    AVFilterInOut* inputs = avfilter_inout_alloc();

    if (!outputs || !inputs || !filterGraph) {
        LOG_ERROR("Could not create filter graph\n");
        return false;
    }

    // Make sure resource will be released
    android::base::ScopeGuard exitAction([&inputs, &outputs]() {
        avfilter_inout_free(&inputs);
        avfilter_inout_free(&outputs);
    });

    AVFilterContext* buffersinkCtx = nullptr;
    AVFilterContext* buffersrcCtx = nullptr;
    const AVFilter* buffersrc = avfilter_get_by_name("buffer");
    const AVFilter* buffersink = avfilter_get_by_name("buffersink");
    const AVRational& aspectRatio = mInVideoCodecCxt->sample_aspect_ratio;
    const AVRational& framerate = mInVideoCodecCxt->framerate;
    const AVRational& inTimeBase = mInVideoStream->time_base;

    std::stringstream ss;
    ss << "video_size=" << mInVideoCodecCxt->width << "x"
       << mInVideoCodecCxt->height << ":pix_fmt=" << mInVideoCodecCxt->pix_fmt
       << ":time_base=" << inTimeBase.num << "/" << inTimeBase.den
       << ":pixel_aspect=" << aspectRatio.num << "/" << aspectRatio.den
       << ":frame_rate=" << framerate.num << "/" << framerate.den;

    // buffer video source: decoded frames will be inserted here
    if (avfilter_graph_create_filter(&buffersrcCtx, buffersrc, "in",
                                     ss.str().c_str(), nullptr,
                                     filterGraph) < 0) {
        LOG_ERROR("Could not create buffer source\n");
        return false;
    }

    // buffer video sink: to terminate the filter chain
    if (avfilter_graph_create_filter(&buffersinkCtx, buffersink, "out", nullptr,
                                     nullptr, filterGraph) < 0) {
        LOG_ERROR("Could not create buffer sink\n");
        return false;
    }

    // Set the endpoints for the filter graph
    outputs->name = av_strdup("in");
    outputs->filter_ctx = buffersrcCtx;
    outputs->pad_idx = 0;
    outputs->next = nullptr;

    inputs->name = av_strdup("out");
    inputs->filter_ctx = buffersinkCtx;
    inputs->pad_idx = 0;
    inputs->next = nullptr;

    // Create filter based on string and then insert and link
    if (avfilter_graph_parse_ptr(filterGraph, filtDesc, &inputs, &outputs,
                                 nullptr) < 0) {
        LOG_ERROR("Could not set output pixel format\n");
        return false;
    }

    // Check validity and configure all the links and formats
    if (avfilter_graph_config(filterGraph, nullptr) < 0) {
        LOG_ERROR("Could not set output pixel format\n");
        return false;
    }

    mBufferSrcCtx = buffersrcCtx;
    mBufferSinkCtx = buffersinkCtx;
    mFilterGraph = makeAVScopedPtr(filterGraph);
    return true;
}

bool GifConverter::runThreadTaskAwait() {
    GifConverterImpl::ConvertImplInput input{
            .borrowedInputContext = mInputContext.get(),
            .borrowedOutputContext = mOutputContext.get(),
            .borrowedInVideoCodecContext = mInVideoCodecCxt.get(),
            .borrowedOutVideoCodecContext = mOutVideoCodecCxt.get(),
            .borrowedInVideoStream = mInVideoStream,
            .borrowedOutVideoStream = mOutVideoStream,
            .borrowedBufferSrcCtx = mBufferSrcCtx,
            .borrowedBufferSinkCtx = mBufferSinkCtx,
            .progressCallback = mProgressCallback,
            .totalVideoPackets = mTotalVideoPackets,
    };
    GifConverterImpl impl{input};
    {
        std::lock_guard<std::mutex> lock(mImplMutex);
        mImplThisRound = &impl;
    }
    android::base::ScopeGuard releaseImplOnExit([this]() {
        std::lock_guard<std::mutex> lock(mImplMutex);
        mImplThisRound = nullptr;
    });
    return impl.executeTasks();
}

}  // namespace recording
}  // namespace android
