/*
 * MediaTranscoder for mp4/webm mutex container only
 *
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

#include "android/recording/MediaTranscoder.h"

#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

#include "android/recording/codecs/VideoColorProfile.h"

using std::chrono::duration;
using std::chrono::high_resolution_clock;
using std::filesystem::path;

#ifdef DEBUG_TRANSCODE
#define TRANSCODE_USE_SWS
#endif

namespace android {
namespace recording {

static std::string ts2Str(int64_t ts) {
    std::string buffer(AV_TS_MAX_STRING_SIZE + 1, 0);
    (void)av_ts_make_string(buffer.data(), ts);
    buffer.resize(strnlen(buffer.data(), AV_TS_MAX_STRING_SIZE));
    return buffer;
}

static std::string ts2TimeStr(int64_t ts, AVRational* tb) {
    std::string buffer(AV_TS_MAX_STRING_SIZE + 1, 0);
    (void)av_ts_make_time_string(buffer.data(), ts, tb);
    buffer.resize(strnlen(buffer.data(), AV_TS_MAX_STRING_SIZE));
    return buffer;
}

static std::string err2Str(int64_t errnum) {
    std::string buffer(AV_ERROR_MAX_STRING_SIZE + 1, 0);
    (void)av_make_error_string(buffer.data(), AV_ERROR_MAX_STRING_SIZE, errnum);
    buffer.resize(strnlen(buffer.data(), AV_ERROR_MAX_STRING_SIZE));
    return buffer;
}

static void showPacket(const AVFormatContext* fmtCtx, const AVPacket* pkt) {
    if (!fmtCtx || !pkt) {
        return;
    }

    AVRational* timeBase = &fmtCtx->streams[pkt->stream_index]->time_base;
    av_log(nullptr, AV_LOG_DEBUG,
           "pts:%-8s\t pts_time:%-8s\t dts:%-8s\t dts_time:%-8s\t \
           duration:%-8s\t duration_time:%-8s\t stream_index:%d\n",
           ts2Str(pkt->pts).c_str(), ts2TimeStr(pkt->pts, timeBase).c_str(),
           ts2Str(pkt->dts).c_str(), ts2TimeStr(pkt->dts, timeBase).c_str(),
           ts2Str(pkt->duration).c_str(),
           ts2TimeStr(pkt->duration, timeBase).c_str(), pkt->stream_index);
}

static int percentTrans(int inum, int iden) {
    assert(iden != 0);
    return std::floor(100.f * inum / iden);
}

static bool transcodeUseSwsScale() {
    static const bool useSwsScale =
#ifdef TRANSCODE_USE_SWS
            true;
#else
            false;
#endif
    return useSwsScale;
}

class FileWriter {
private:
    std::ofstream file;

public:
    explicit FileWriter(const std::string& filename) { openFile(filename); }

    FileWriter(const FileWriter&) = delete;
    FileWriter& operator=(const FileWriter&) = delete;
    FileWriter(FileWriter&& other) noexcept = default;
    FileWriter& operator=(FileWriter&& other) noexcept = default;

    ~FileWriter() { closeFile(); }

    void writeFile(const std::string& content) {
        checkFileOpen();
        file << content << std::endl;
        if (file.fail()) {
            fprintf(stderr, "Failed to write content to file\n");
        }
    }

    void writeBinary(const void* data, size_t size) {
        checkFileOpen();
        file.write(static_cast<const char*>(data), size);
        if (file.fail()) {
            fprintf(stderr, "Failed to write binary data to file\n");
        }
    }
    bool isOpen() const { return file.is_open(); }

private:
    void openFile(const std::string& filename) {
        file.open(filename, std::ios::binary);
        if (!file.is_open()) {
            fprintf(stderr, "Failed to open file: %s\n", filename.c_str());
        }
    }

    void closeFile() {
        if (file.is_open()) {
            file.close();
        }
    }

    void checkFileOpen() const {
        if (!isOpen()) {
            fprintf(stderr, "File is not open, unable to write\n");
        }
    }
};

static FileWriter& yuvFWriter() {
    static FileWriter fwriter("./1440x1440.yuv");
    return fwriter;
}

static void writeYuvData(AVFrame* videoFrame, FileWriter* yuvFW) {
    assert(videoFrame != nullptr);
    assert(yuvFW != nullptr);

    int videoSize = videoFrame->height * videoFrame->width;
    yuvFW->writeBinary(videoFrame->data[0], videoSize);
    yuvFW->writeBinary(videoFrame->data[1], videoSize / 4);
    yuvFW->writeBinary(videoFrame->data[2], videoSize / 4);
}

static FileWriter& pcmFWriter() {
    static FileWriter fwriter("./44100_2.pcm");
    return fwriter;
}

int writePcmData(AVCodecContext* codecCtx,
                 AVFrame* audioFrame,
                 int samplesCnt,
                 FileWriter* pcmFW) {
    assert(pcmFW != nullptr);
    assert(codecCtx != nullptr);
    assert(audioFrame != nullptr);

    int bytesOfSample = av_get_bytes_per_sample(codecCtx->sample_fmt);
    if (bytesOfSample < 0) {
        av_log(nullptr, AV_LOG_ERROR, "Could not get sample format size\n");
        return -1;
    }

    for (int i = 0; i < samplesCnt; i++) {
        for (int j = 0; j < codecCtx->ch_layout.nb_channels; j++) {
            pcmFW->writeBinary(audioFrame->data[j] + bytesOfSample * i,
                               bytesOfSample);
        }
    }
    return 0;
}

MediaTranscoder::MediaTranscoder(std::string_view inFilename,
                                 std::string_view outFilename,
                                 std::string_view videoSize,
                                 uint32_t frameRate) {
    int width = 0, height = 0;
    if (av_parse_video_size(&width, &height, videoSize.data()) >= 0) {
        mTargetWidth = width;
        mTargetHeigth = height;
    }

    mTargetFrameRate = frameRate;
    auto extension = path(outFilename).extension().string();
    if (extension == ".mp4") {
        mTargetVideoCodecId = kMp4VideoCodecId;
        mTargetAudioCodecId = kMp4AudioCodecId;
    } else if (extension == ".webm") {
        mTargetVideoCodecId = kWebmVideoCodecId;
        mTargetAudioCodecId = kWebmAudioCodecId;
    }

    mIsValid = initialize(inFilename, outFilename);
}

MediaTranscoder::~MediaTranscoder() {
    finalizeCleanup();
}

void MediaTranscoder::setProgressNotifier(ProgressNotifier cb) {
    mProgressCallback = std::move(cb);
}

bool MediaTranscoder::initialize(std::string_view inFilename,
                                 std::string_view outFilename) {
#if LIBAVFORMAT_VERSION_MAJOR < 57
    av_register_all();
#endif

    av_log_set_level(AV_LOG_INFO);

    const char* configureInfo = avutil_configuration();
    av_log(nullptr, AV_LOG_DEBUG, "FFmpeg version: %s\n", av_version_info());
    av_log(nullptr, AV_LOG_DEBUG, "FFmpeg configure: %s\n", configureInfo);

    return initInputContext(inFilename.data()) &&
           initOutputContext(outFilename.data());
}

bool MediaTranscoder::initInputContext(const char* inFilename) {
    /** Open input media files and initialize AVFormatContext */
    if (avformat_open_input(&mInFmtCtx, inFilename, nullptr, nullptr) < 0) {
        av_log(nullptr, AV_LOG_ERROR, "Could not open input file: %s\n",
               inFilename);
        return false;
    }

    /** Read packets to get stream information */
    if (avformat_find_stream_info(mInFmtCtx, nullptr) < 0) {
        av_log(nullptr, AV_LOG_ERROR, "avformat_find_stream_info failed\n");
        return false;
    }

    /** Print detailed information about the input file */
    av_dump_format(mInFmtCtx, 0, inFilename, 0);

    /** Initialize the video decoder for subsequent decoding */
    if (!openDecoder(AVMEDIA_TYPE_VIDEO, mInFmtCtx, &mVideoDecCtx,
                     &mDecVideoIndex)) {
        av_log(nullptr, AV_LOG_ERROR, "Could not open video decoder\n");
        return false;
    }

    /** Initialize the audio decoder for subsequent decoding */
    if (!openDecoder(AVMEDIA_TYPE_AUDIO, mInFmtCtx, &mAudioDecCtx,
                     &mDecAudioIndex)) {
        av_log(nullptr, AV_LOG_ERROR, "Could not open audio decoder\n");
        return false;
    }

    /** Additional User-Defined Filters */
    std::stringstream filterDesc;

    // Build color-space parameters for the scale filter.
    // Use the decoded stream's color properties as input so that swscale does
    // not introduce an unwanted gamut / range conversion. The output is
    // standardized to BT.709 for consistency with the recording pipeline.
    const char* in_color_matrix = "bt709";
    const char* in_range = "limited";
    if (mVideoDecCtx->colorspace == AVCOL_SPC_BT470BG ||
        mVideoDecCtx->colorspace == AVCOL_SPC_SMPTE170M) {
        in_color_matrix = "bt601";
    }
    if (mVideoDecCtx->color_range == AVCOL_RANGE_JPEG) {
        in_range = "full";
    }

    filterDesc << "fps=" << mTargetFrameRate
               << ",scale=" << mTargetWidth << ":" << mTargetHeigth
               << ":in_color_matrix=" << in_color_matrix
               << ":out_color_matrix=bt709"
               << ":in_range=" << in_range
               << ":out_range=limited"
               << ",format=" << kVideoPixfmt;
    if (!initFilters(filterDesc.str().c_str())) {
        av_log(nullptr, AV_LOG_ERROR, "Init filters failed\n");
        return false;
    }
    return true;
}

bool MediaTranscoder::openDecoder(enum AVMediaType type,
                                  AVFormatContext* ifmtCtx,
                                  AVCodecContext** codecCtx,
                                  int* streamIndex) {
    int ret = av_find_best_stream(ifmtCtx, type, -1, -1, nullptr, 0);
    if (ret < 0) {
        av_log(nullptr, AV_LOG_ERROR,
               "Could not find %s stream in input file\n",
               av_get_media_type_string(type));
        return false;
    }

    AVStream* instream = ifmtCtx->streams[ret];
    AVCodecID codecId = instream->codecpar->codec_id;
    const char* codecName = avcodec_get_name(codecId);

    /** Find decoder for the video/audio stream */
    const AVCodec* decoder = avcodec_find_decoder(codecId);
    if (!decoder) {
        av_log(nullptr, AV_LOG_ERROR, "Could not find decoder: %s\n",
               codecName);
        return false;
    }

    /** Allocate a new decoding context */
    AVCodecContext* decoderCtx = avcodec_alloc_context3(decoder);
    if (!decoderCtx) {
        av_log(nullptr, AV_LOG_ERROR, "Could not alloc codec context\n");
        return false;
    }

    /** Initialize the stream parameters with demuxer information */
    if (avcodec_parameters_to_context(decoderCtx, instream->codecpar) < 0) {
        avcodec_free_context(&decoderCtx);
        av_log(nullptr, AV_LOG_ERROR, "Could not copy parameters to context\n");
        return false;
    }

    /** Using multithreading can increase performance by one-third */
    decoderCtx->thread_count = kCodecThreadNum;
    decoderCtx->thread_type = FF_THREAD_FRAME;

    if (decoderCtx->codec_type == AVMEDIA_TYPE_VIDEO) {
        decoderCtx->strict_std_compliance = FF_COMPLIANCE_EXPERIMENTAL;
    }

    /** Open the decoder for video/audio stream to use it later */
    if (avcodec_open2(decoderCtx, decoder, nullptr) < 0) {
        avcodec_free_context(&decoderCtx);
        av_log(nullptr, AV_LOG_ERROR, "Could not open decoder: %s\n",
               codecName);
        return false;
    }

    *streamIndex = ret;
    *codecCtx = decoderCtx;

    av_log(nullptr, AV_LOG_INFO,
           "Find stream_index(%d), decoder name(%s) open success\n",
           *streamIndex, codecName);
    return true;
}

bool MediaTranscoder::initOutputContext(const char* outFilename) {
    int encVideoIndex = -1;
    int encAudioIndex = -1;
    bool willBeDeleted = true;
    AVFormatContext* ofmCtx = nullptr;
    AVCodecContext* encVideoCtx = nullptr;
    AVCodecContext* encAudioCtx = nullptr;

    /** Use smart pointer deleters to manage resource release */
    std::function<void(int*)> deleter = [&](int* placeHolder) {
        if (placeHolder) {
            delete placeHolder;
        }
        if (!willBeDeleted) {
            return;
        }
        avcodec_free_context(&encAudioCtx);
        avcodec_free_context(&encVideoCtx);
        avio_closep(&ofmCtx->pb);
        avformat_free_context(ofmCtx);
    };
    std::unique_ptr<int, decltype(deleter)> runOnExit(new int, deleter);

    /** Create a new format context for the output container format. */
    if (!(ofmCtx = avformat_alloc_context())) {
        av_log(nullptr, AV_LOG_ERROR,
               "Could not allocate output format context\n");
        return false;
    }

    /** Open the output file to write to it. */
    if (avio_open(&ofmCtx->pb, outFilename, AVIO_FLAG_WRITE) < 0) {
        av_log(nullptr, AV_LOG_ERROR, "Could not open output file '%s'\n",
               outFilename);
        return false;
    }

    /** Guess the desired container format based on the file extension. */
    if (!(ofmCtx->oformat = av_guess_format(nullptr, outFilename, nullptr))) {
        av_log(nullptr, AV_LOG_ERROR, "Could not find output file format\n");
        return false;
    }

    /** URL rather than old filename field, no length restriction  */
    if (!(ofmCtx->url = av_strdup(outFilename))) {
        av_log(nullptr, AV_LOG_ERROR, "Could not allocate url.\n");
        return false;
    }

    if (!openVideoEncoder(ofmCtx, &encVideoCtx, &encVideoIndex)) {
        av_log(NULL, AV_LOG_ERROR, "Could not open video encoder\n");
        return false;
    }

    if (!openAudioEncoder(ofmCtx, &encAudioCtx, &encAudioIndex)) {
        av_log(NULL, AV_LOG_ERROR, "Could not open audio encoder\n");
        return false;
    }

    /** Print detailed information about the output file */
    av_dump_format(ofmCtx, 0, outFilename, 1);

    willBeDeleted = false;
    mOutFmtCtx = ofmCtx;
    mVideoEncCtx = encVideoCtx;
    mAudioEncCtx = encAudioCtx;
    mEncVideoIndex = encVideoIndex;
    mEncAudioIndex = encAudioIndex;
    return true;
}

bool MediaTranscoder::openVideoEncoder(AVFormatContext* ofmtCtx,
                                       AVCodecContext** encCtx,
                                       int* streamIndex) {
    /** Find video encoder to be used later */
    const char* codecName = avcodec_get_name(mTargetVideoCodecId);
    const AVCodec* encoder = avcodec_find_encoder(mTargetVideoCodecId);
    if (!encoder) {
        av_log(nullptr, AV_LOG_ERROR, "Failed to find encoder: %s\n",
               codecName);
        return false;
    }

    /** Create new video stream in the output file container */
    AVStream* outStream = avformat_new_stream(ofmtCtx, encoder);
    if (!outStream) {
        av_log(nullptr, AV_LOG_ERROR, "Could not create new stream\n");
        return false;
    }

    AVCodecContext* coderCtx = avcodec_alloc_context3(encoder);
    if (!coderCtx) {
        av_log(nullptr, AV_LOG_ERROR,
               "Could not allocate video codec context\n");
        return false;
    }

    coderCtx->codec_id = encoder->id;
    coderCtx->codec_type = AVMEDIA_TYPE_VIDEO;
    coderCtx->pix_fmt = AV_PIX_FMT_YUV420P;
    coderCtx->width = mTargetWidth;
    coderCtx->height = mTargetHeigth;
    coderCtx->bit_rate = kVideoBitRate;
    coderCtx->time_base = (AVRational){1, mTargetFrameRate};
    coderCtx->framerate = (AVRational){mTargetFrameRate, 1};
    coderCtx->qcompress = 0.6;
    coderCtx->qmin = 10;
    coderCtx->qmax = 51;
    coderCtx->gop_size = 10;
    coderCtx->has_b_frames = 2;
    coderCtx->sample_aspect_ratio = AVRational{1, 1};
    coderCtx->thread_count = kCodecThreadNum;
    coderCtx->thread_type = FF_THREAD_FRAME;

    // Set BT.709 color profile to ensure consistent color reproduction
    ApplyVideoColorProfileToCodecContext(GetPlatformRecordingVideoColorProfile(), coderCtx);

    AVDictionary* opts = nullptr;
    av_dict_set(&opts, "preset", "slow", 0);
    if (avcodec_open2(coderCtx, encoder, &opts) < 0) {
        avcodec_free_context(&coderCtx);
        av_log(nullptr, AV_LOG_ERROR, "Could not open codec:%s\n", codecName);
        return false;
    }

    /** Fill the parameters struct based on the supplied codec context */
    if (avcodec_parameters_from_context(outStream->codecpar, coderCtx) < 0) {
        avcodec_free_context(&coderCtx);
        av_log(nullptr, AV_LOG_ERROR, "avcodec_parameters_to_context fail.");
        return false;
    }

    if (ofmtCtx->oformat->flags & AVFMT_GLOBALHEADER)
        ofmtCtx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;

    outStream->codecpar->codec_tag = 0;
    outStream->time_base = AVRational{1, kVideoStreamTimeBase};
    outStream->avg_frame_rate = coderCtx->framerate;

    *streamIndex = outStream->index;
    *encCtx = coderCtx;
    return true;
}

bool MediaTranscoder::openAudioEncoder(AVFormatContext* ofmtCtx,
                                       AVCodecContext** encCtx,
                                       int* streamIndex) {
    /** Find the audio encoder to be used */
    const char* codecName = avcodec_get_name(mTargetAudioCodecId);
    const AVCodec* encoder = avcodec_find_encoder(mTargetAudioCodecId);
    if (!encoder) {
        av_log(nullptr, AV_LOG_ERROR, "Could not find encoder: %s\n",
               codecName);
        return false;
    }

    /** Create new audio stream in the output file container */
    AVStream* outStream = avformat_new_stream(ofmtCtx, nullptr);
    if (!outStream) {
        av_log(nullptr, AV_LOG_ERROR, "Could not create new stream\n");
        return false;
    }

    AVCodecContext* coderCtx = avcodec_alloc_context3(encoder);
    if (!coderCtx) {
        av_log(nullptr, AV_LOG_ERROR,
               "Could not allocate audio codec context\n");
        return false;
    }

    /** Set the basic encoder parameters */
    coderCtx->codec_id = encoder->id;
    coderCtx->codec_type = AVMEDIA_TYPE_AUDIO;
    av_channel_layout_copy(&coderCtx->ch_layout, &mAudioDecCtx->ch_layout);
    coderCtx->sample_rate = mAudioDecCtx->sample_rate;
    coderCtx->sample_fmt = encoder->sample_fmts[0];
    coderCtx->bit_rate = kAudioBitRate;
    coderCtx->thread_count = kCodecThreadNum;
    coderCtx->thread_type = FF_THREAD_FRAME;

    /** Allow the use of the experimental AAC encoder */
    coderCtx->strict_std_compliance = FF_COMPLIANCE_EXPERIMENTAL;

    /** Set the sample rate for the container */
    coderCtx->time_base.den = mAudioDecCtx->sample_rate;
    coderCtx->time_base.num = 1;

    /**
     * Some container formats (like MP4) require global headers to be present
     * Mark the encoder so that it behaves accordingly.
     */
    if (ofmtCtx->oformat->flags & AVFMT_GLOBALHEADER) {
        coderCtx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    }

    /** Open the encoder for the audio stream to use it later */
    if (avcodec_open2(coderCtx, encoder, nullptr) < 0) {
        avcodec_free_context(&coderCtx);
        av_log(nullptr, AV_LOG_ERROR, "Could not open codec:%s\n", codecName);
        return false;
    }

    /** Fill audio stream parameters based on codec context */
    if (avcodec_parameters_from_context(outStream->codecpar, coderCtx) < 0) {
        avcodec_free_context(&coderCtx);
        av_log(NULL, AV_LOG_ERROR, "Could not initialize stream parameters");
        return false;
    }

    *streamIndex = outStream->index;
    *encCtx = coderCtx;
    return true;
}

bool MediaTranscoder::initFilters(const char* filtersDesc) {
    AVFilterGraph* filterGraph = avfilter_graph_alloc();
    AVFilterInOut* outputs = avfilter_inout_alloc();
    AVFilterInOut* inputs = avfilter_inout_alloc();
    if (!outputs || !inputs || !filterGraph) {
        av_log(nullptr, AV_LOG_ERROR, "Could not create filter graph\n");
        return false;
    }

    /** Use smart pointer deleters to manage resource release */
    std::function<void(int*)> deleter = [&](int* placeHolder) {
        if (placeHolder) {
            delete placeHolder;
        }
        avfilter_inout_free(&inputs);
        avfilter_inout_free(&outputs);
    };
    std::unique_ptr<int, decltype(deleter)> runWhenExit(nullptr, deleter);

    AVFilterContext* buffersinkCtx = nullptr;
    AVFilterContext* buffersrcCtx = nullptr;
    const AVFilter* buffersrc = avfilter_get_by_name("buffer");
    const AVFilter* buffersink = avfilter_get_by_name("buffersink");
    const AVRational& framerate = mVideoDecCtx->framerate;
    const AVRational& aspectRatio = mVideoDecCtx->sample_aspect_ratio;
    const AVRational& inTimeBase =
            mInFmtCtx->streams[mDecVideoIndex]->time_base;

    std::stringstream ss;
    ss << "video_size=" << mVideoDecCtx->width << "x" << mVideoDecCtx->height
       << ":pix_fmt=" << mVideoDecCtx->pix_fmt
       << ":time_base=" << inTimeBase.num << "/" << inTimeBase.den
       << ":pixel_aspect=" << aspectRatio.num << "/" << aspectRatio.den
       << ":frame_rate=" << framerate.num << "/" << framerate.den;

    /** buffer video source: decoded frames will be inserted here */
    if (avfilter_graph_create_filter(&buffersrcCtx, buffersrc, "in",
                                     ss.str().c_str(), nullptr,
                                     filterGraph) < 0) {
        av_log(nullptr, AV_LOG_ERROR, "Could not create buffer source\n");
        return false;
    }

    /** buffer video sink: to terminate the filter chain */
    if (avfilter_graph_create_filter(&buffersinkCtx, buffersink, "out", nullptr,
                                     nullptr, filterGraph) < 0) {
        av_log(nullptr, AV_LOG_ERROR, "Could not create buffer sink\n");
        return false;
    }

    /**
     * Set the endpoints for the filter graph. The filter_graph will
     * be linked to the graph described by filters_desc.
     */
    outputs->name = av_strdup("in");
    outputs->filter_ctx = buffersrcCtx;
    outputs->pad_idx = 0;
    outputs->next = nullptr;

    inputs->name = av_strdup("out");
    inputs->filter_ctx = buffersinkCtx;
    inputs->pad_idx = 0;
    inputs->next = nullptr;

    /** Create filter based on string and then insert and link */
    if (avfilter_graph_parse_ptr(filterGraph, filtersDesc, &inputs, &outputs,
                                 nullptr) < 0) {
        av_log(nullptr, AV_LOG_ERROR, "Could not set output pixel format\n");
        return false;
    }

    /** Check validity and configure all the links and formats */
    if (avfilter_graph_config(filterGraph, nullptr) < 0) {
        av_log(nullptr, AV_LOG_ERROR, "Could not set output pixel format\n");
        return false;
    }

    mBufferSrcCtx = buffersrcCtx;
    mBufferSinkCtx = buffersinkCtx;
    mFilterGraph.reset(filterGraph);
    return true;
}

AVFrame* MediaTranscoder::allocVideoOutFrame(AVCodecContext* codecCtx) {
    assert(codecCtx != nullptr);

    AVFrame* picture = av_frame_alloc();
    if (!picture) {
        return nullptr;
    }

    picture->format = codecCtx->pix_fmt;
    picture->width = codecCtx->width;
    picture->height = codecCtx->height;

    // allocate the buffers for the frame data
    if (av_frame_get_buffer(picture, 32) < 0) {
        av_frame_free(&picture);
        av_log(nullptr, AV_LOG_ERROR,
               "Could not allocate video frame data (pix_fmt=%s, w=%d ,h=%d)",
               av_get_pix_fmt_name(codecCtx->pix_fmt), codecCtx->width,
               codecCtx->height);
        return nullptr;
    }

    return picture;
}

SwsContext* MediaTranscoder::getSwsContext(const AVCodecContext* src,
                                           const AVCodecContext* dst) {
    SwsContext* swsCtx = sws_getContext(src->width, src->height, src->pix_fmt,
                                        dst->width, dst->height, dst->pix_fmt,
                                        SWS_BICUBIC, nullptr, nullptr, nullptr);
    if (!swsCtx) {
        av_log(nullptr, AV_LOG_ERROR,
               "Could not initialize the conversion context\n");
        return nullptr;
    }
    return swsCtx;
}

int MediaTranscoder::encodeVideoFrame(AVFrame* frame) {
    int ret = avcodec_send_frame(mVideoEncCtx, frame);
    if (ret < 0) {
        av_log(nullptr, AV_LOG_ERROR, "Video send frame for encoding failed\n");
        return ret;
    }

    InnerUniquePtr<AVPacket> packet(av_packet_alloc());
    while (ret >= 0) {
        ret = avcodec_receive_packet(mVideoEncCtx, packet.get());
        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
            return 0;
        } else if (ret < 0) {
            av_log(nullptr, AV_LOG_ERROR,
                   "Receive packet for encoding failed\n");
            return -1;
        }

        packet->stream_index = mEncVideoIndex;
        AVStream* outstream = mOutFmtCtx->streams[mEncVideoIndex];
        av_packet_rescale_ts(packet.get(), mVideoEncCtx->time_base,
                             outstream->time_base);

        ret = av_interleaved_write_frame(mOutFmtCtx, packet.get());
        if (ret < 0) {
            av_log(nullptr, AV_LOG_ERROR,
                   "Write data to output file occur error\n");
            return -1;
        }

        av_packet_unref(packet.get());
    }
    return 0;
}

int MediaTranscoder::filterVideoFrame(AVFrame* frame) {
    /** Push the decoded frame into the filtergraph */
    if (av_buffersrc_add_frame_flags(mBufferSrcCtx, frame,
                                     AV_BUFFERSRC_FLAG_KEEP_REF) < 0) {
        av_log(nullptr, AV_LOG_ERROR, "Error while feeding the filtergraph\n");
        return -1;
    }

    int ret = 0;
    InnerUniquePtr<AVFrame> filterFrame(av_frame_alloc());

    /** Pull filtered frames from the filtergraph */
    while (true) {
        ret = av_buffersink_get_frame(mBufferSinkCtx, filterFrame.get());
        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
            break;
        } else if (ret < 0) {
            av_log(nullptr, AV_LOG_ERROR, "Get frame from buffersink failed\n");
            return -1;
        }

        /** Frame image resolution and pixel format conversion */
        if (transcodeUseSwsScale()) {
            sws_scale(mVideoSwsCtx.get(), filterFrame->data,
                      filterFrame->linesize, 0, mVideoDecCtx->height,
                      mVideoFrame->data, mVideoFrame->linesize);

            mVideoFrame->pts = filterFrame->pts;
            mVideoFrame->pkt_dts = filterFrame->pkt_dts;
            mVideoFrame->duration = filterFrame->duration;
        }

        if (encodeVideoFrame(filterFrame.get()) < 0) {
            av_log(nullptr, AV_LOG_ERROR, "encode video frame failed\n");
            return -1;
        }

        av_frame_unref(filterFrame.get());
    }
    return 0;
}

int MediaTranscoder::decodeVideoPacket(AVPacket* pkt) {
    if (avcodec_send_packet(mVideoDecCtx, pkt) < 0) {
        av_log(nullptr, AV_LOG_ERROR, "Video send packet failed\n");
        return -1;
    }

    int ret = AVERROR(EAGAIN);
    InnerUniquePtr<AVFrame> frame(av_frame_alloc());
    while (1) {
        ret = avcodec_receive_frame(mVideoDecCtx, frame.get());
        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
            return 0;
        } else if (ret < 0) {
            av_log(nullptr, AV_LOG_ERROR,
                   "Video avcodec receive frame failed\n");
            return -1;
        }

        /** Save uncompressed YUV data for verification */
        if (mSaveYuv2File) {
            writeYuvData(frame.get(), &yuvFWriter());
        }

        frame->pict_type = AV_PICTURE_TYPE_NONE;
        if (frame->pts == AV_NOPTS_VALUE) {
            frame->pts = frame->best_effort_timestamp;
        }

        if (filterVideoFrame(frame.get()) < 0) {
            av_log(nullptr, AV_LOG_ERROR,
                   "Using filter to process frame failed\n");
            return -1;
        }
        av_frame_unref(frame.get());
    }

    return 0;
}

void MediaTranscoder::flushPacketFrame() {
    decodeVideoPacket(nullptr);
    filterVideoFrame(nullptr);
    encodeVideoFrame(nullptr);
    decodeAudioPacket(nullptr);
    encodeAudioFifoData(true);
    encodeAudioFrame(nullptr);
}

AVFrame* MediaTranscoder::allocAudioOutFrame(AVCodecContext* codecCtx,
                                             int samples) {
    AVFrame* audioFrame = av_frame_alloc();
    if (!audioFrame) {
        av_log(nullptr, AV_LOG_ERROR, "Could not allocate audio frame\n");
        return nullptr;
    }

    audioFrame->format = codecCtx->sample_fmt;
    av_channel_layout_copy(&audioFrame->ch_layout, &codecCtx->ch_layout);
    audioFrame->sample_rate = codecCtx->sample_rate;
    audioFrame->nb_samples = samples;

    if (samples > 0) {
        if (av_frame_get_buffer(audioFrame, 0) < 0) {
            av_log(nullptr, AV_LOG_ERROR, "Could not get audio buffer\n");
            return nullptr;
        }
    }

    av_frame_make_writable(audioFrame);
    return audioFrame;
}

SwrContext* MediaTranscoder::initSwrContext(const AVCodecContext* src,
                                            const AVCodecContext* dst) {
    SwrContext* resampleCtx = nullptr;
    int ret = swr_alloc_set_opts2(
            &resampleCtx, &dst->ch_layout, dst->sample_fmt, dst->sample_rate,
            &src->ch_layout, src->sample_fmt, src->sample_rate, 0, nullptr);

    if (ret != 0) {
        av_log(nullptr, AV_LOG_ERROR, "Could not allocate resample context\n");
        return nullptr;
    }

    if (swr_init(resampleCtx) < 0) {
        av_log(nullptr, AV_LOG_ERROR, "Could not open resample context\n");
        swr_free(&resampleCtx);
        return nullptr;
    }
    return resampleCtx;
}

int MediaTranscoder::AddSamples2Fifo(uint8_t** data, const int size) {
    int ret = av_audio_fifo_realloc(
            mAudioFifo.get(), av_audio_fifo_size(mAudioFifo.get()) + size);
    if (ret < 0) {
        av_log(nullptr, AV_LOG_ERROR, "Could not realloc audio fifo\n");
        return AVERROR_EXIT;
    }

    if (av_audio_fifo_write(mAudioFifo.get(), (void**)data, size) != size) {
        av_log(nullptr, AV_LOG_ERROR, "Could not write data to fifo\n");
        return AVERROR_EXIT;
    }
    return 0;
}

int MediaTranscoder::decodeAudioPacket(AVPacket* packet) {
    if (avcodec_send_packet(mAudioDecCtx, packet) < 0) {
        av_log(nullptr, AV_LOG_ERROR, "Audio send packet failed\n");
        return -1;
    }

    int ret = 0;
    InnerUniquePtr<AVFrame> frame(av_frame_alloc());
    while (1) {
        ret = avcodec_receive_frame(mAudioDecCtx, frame.get());
        if ((AVERROR(EAGAIN) == ret) || (AVERROR_EOF == ret)) {
            break;
        } else if (ret < 0) {
            av_log(nullptr, AV_LOG_ERROR, "Audio receive frame failed\n");
            return -1;
        }

        int64_t delay = swr_get_delay(mAudioSwrctx.get(), frame->sample_rate);
        int64_t dstSamples = av_rescale_rnd(delay + frame->nb_samples,
                                            mAudioEncCtx->sample_rate,
                                            frame->sample_rate, AV_ROUND_UP);
        if (dstSamples > mMaxAudioSamples) {
            mMaxAudioSamples = dstSamples;
            mAudioFrame.reset(allocAudioOutFrame(mAudioEncCtx, dstSamples));
        }

        int outSamples =
                swr_convert(mAudioSwrctx.get(), mAudioFrame->data, dstSamples,
                            (const uint8_t**)frame->data, frame->nb_samples);
        if (outSamples < 0) {
            av_log(nullptr, AV_LOG_ERROR, "Audio swr_convert frame failed\n");
            return -1;
        }

        /** We must store a specified amount of data before encoding  */
        if (AddSamples2Fifo(mAudioFrame->data, outSamples) < 0) {
            return -1;
        }
        av_frame_unref(frame.get());

        /** Store the raw pcm data for verification */
        if (mSavePcm2File && writePcmData(mAudioEncCtx, mAudioFrame.get(),
                                          outSamples, &pcmFWriter()) < 0) {
            return -1;
        }
    }

    /** Continuously retrieve data from the buffer queue and encode it.
     *  When decoding is complete, there may still be some data that
     *  is less than 1024, which also needs to be read and encoded
     */
    if (encodeAudioFifoData(false) < 0) {
        av_log(nullptr, AV_LOG_ERROR, "Encode audio fifo data failed\n");
        return -1;
    }
    return 0;
}

int MediaTranscoder::encodeAudioFifoData(bool finished) {
    while ((av_audio_fifo_size(mAudioFifo.get()) >= mAudioSamples) ||
           (finished && (av_audio_fifo_size(mAudioFifo.get())) > 0)) {
        /** Only the last data may be less than 1024 */
        InnerUniquePtr<AVFrame> fifoFrame;
        int curFifoSize = av_audio_fifo_size(mAudioFifo.get());
        int frameSize = FFMIN(curFifoSize, mAudioSamples);
        fifoFrame.reset(allocAudioOutFrame(mAudioEncCtx, frameSize));

        if (av_audio_fifo_read(mAudioFifo.get(), (void**)fifoFrame->data,
                               frameSize) != frameSize) {
            av_log(nullptr, AV_LOG_ERROR, "Audio fifo read data failed\n");
            return -1;
        }

        fifoFrame->pts = mAudioFrameCount;
        mAudioFrameCount += fifoFrame->nb_samples;

        if (encodeAudioFrame(fifoFrame.get()) < 0) {
            av_log(nullptr, AV_LOG_ERROR, "Could not encode audio frame\n");
            return -1;
        }
    }
    return 0;
}

int MediaTranscoder::encodeAudioFrame(AVFrame* frame) {
    int ret = 0;
    if ((ret = avcodec_send_frame(mAudioEncCtx, frame)) < 0) {
        av_log(nullptr, AV_LOG_ERROR,
               "Send audio frame for encoding error: %s\n",
               err2Str(ret).c_str());
        return -1;
    }

    InnerUniquePtr<AVPacket> packet(av_packet_alloc());
    while (1) {
        ret = avcodec_receive_packet(mAudioEncCtx, packet.get());
        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
            return 0;
        } else if (ret < 0) {
            av_log(nullptr, AV_LOG_ERROR,
                   "Audio receive packet for encoding error\n");
            return -1;
        }

        /** Don't forget to add the output stream index */
        AVStream* outstream = mOutFmtCtx->streams[mEncAudioIndex];
        av_packet_rescale_ts(packet.get(), mAudioEncCtx->time_base,
                             outstream->time_base);
        packet->stream_index = mEncAudioIndex;

        ret = av_interleaved_write_frame(mOutFmtCtx, packet.get());
        if (ret < 0) {
            av_log(nullptr, AV_LOG_ERROR,
                   "Audio write data to file occur error\n");
            return -1;
        }

        av_packet_unref(packet.get());
    }

    return 0;
}

bool MediaTranscoder::run() {
    mIsCancelled.store(false);

    auto startTime = high_resolution_clock::now();
    std::function<void(int*)> deleter = [&](int* placeHolder) {
        delete placeHolder;
        auto endTime = high_resolution_clock::now();
        mTotalDuration = duration<double>(endTime - startTime).count();
        av_log(nullptr, AV_LOG_INFO,
               "Transcode finished, cost time: %.2f seconds\n", mTotalDuration);
    };
    std::unique_ptr<int, decltype(deleter)> actionOnExit(new int, deleter);

    if (!mIsValid) {
        av_log(nullptr, AV_LOG_ERROR,
               "MP4 converter was given invalid parameters\n");
        return false;
    }

    if (avformat_write_header(mOutFmtCtx, nullptr) < 0) {
        av_log(nullptr, AV_LOG_ERROR, "Could not write output file header\n");
        return false;
    }

    /** Allocate image conversion frames */
    mVideoFrame.reset(allocVideoOutFrame(mVideoEncCtx));

    /** Initialize video scale context parameters */
    mVideoSwsCtx.reset(getSwsContext(mVideoDecCtx, mVideoEncCtx));

    /** Estimate the maximum number of audio resamples */
    mAudioSamples = mAudioEncCtx->frame_size;
    mMaxAudioSamples = av_rescale_rnd(mAudioSamples, mAudioEncCtx->sample_rate,
                                      mAudioDecCtx->sample_rate, AV_ROUND_UP);
    /** Allocate one audio frame */
    mAudioFrame.reset(allocAudioOutFrame(mAudioEncCtx, mAudioSamples));

    /** Initialize audio context parameters */
    mAudioSwrctx.reset(initSwrContext(mAudioDecCtx, mAudioEncCtx));

    /** Initialize audio fifo queue */
    mAudioFifo.reset(av_audio_fifo_alloc(
            mAudioEncCtx->sample_fmt, mAudioEncCtx->ch_layout.nb_channels, 1));

    int ret = 0, recvVideoPkts = 0;
    int totalVideoPkts = mInFmtCtx->streams[mDecVideoIndex]->nb_frames;
    InnerUniquePtr<AVPacket> packet(av_packet_alloc());
    while (!mIsCancelled.load() &&
           av_read_frame(mInFmtCtx, packet.get()) >= 0) {
        showPacket(mInFmtCtx, packet.get());

        if (packet->stream_index == mDecVideoIndex) {
            ret = decodeVideoPacket(packet.get());
            mProgressCallback(percentTrans(recvVideoPkts++, totalVideoPkts),
                              false);
        } else if (packet->stream_index == mDecAudioIndex) {
            ret = decodeAudioPacket(packet.get());
        }
        av_packet_unref(packet.get());

        if (ret < 0) {
            break;
        }
    }

    flushPacketFrame();
    av_write_trailer(mOutFmtCtx);
    finalizeCleanup();

    if (ret >= 0 && !mIsCancelled.load()) {
        mProgressCallback(100, true);
    }
    return ret >= 0 && !mIsCancelled.load();
}

void MediaTranscoder::stop() {
    mIsCancelled.store(true);
}

bool MediaTranscoder::isCancelled() const {
    return mIsCancelled.load();
}

double MediaTranscoder::elapsedTime() const {
    return mTotalDuration;
}

void MediaTranscoder::finalizeCleanup() {
    mVideoFrame.reset();
    mVideoSwsCtx.reset();
    mAudioFrame.reset();
    mAudioSwrctx.reset();
    mAudioFifo.reset();
    mFilterGraph.reset();

    if (mVideoDecCtx) {
        avcodec_free_context(&mVideoDecCtx);
        mVideoDecCtx = nullptr;
    }

    if (mAudioDecCtx) {
        avcodec_free_context(&mAudioDecCtx);
        mAudioDecCtx = nullptr;
    }

    if (mVideoEncCtx) {
        avcodec_free_context(&mVideoEncCtx);
        mVideoEncCtx = nullptr;
    }

    if (mAudioEncCtx) {
        avcodec_free_context(&mAudioEncCtx);
        mAudioEncCtx = nullptr;
    }

    if (mInFmtCtx) {
        avformat_close_input(&mInFmtCtx);
        avformat_free_context(mInFmtCtx);
        mInFmtCtx = nullptr;
    }
    if (mOutFmtCtx) {
        avio_closep(&mOutFmtCtx->pb);
        avformat_free_context(mOutFmtCtx);
        mOutFmtCtx = nullptr;
    }
}

}  // namespace recording
}  // namespace android
