// Copyright 2018 The Android Open Source Project
//
// This software is licensed under the terms of the GNU General Public
// License version 2, as published by the Free Software Foundation, and
// may be copied, distributed, and modified under those terms.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.

#pragma once

#ifdef __cplusplus
extern "C" {
#endif
#include <libavcodec/avcodec.h>
#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>
#include <libavformat/avformat.h>
#include <libavutil/audio_fifo.h>
#include <libavutil/avutil.h>
#include <libavutil/opt.h>
#include <libavutil/parseutils.h>
#include <libavutil/pixdesc.h>
#include <libavutil/timestamp.h>
#include <libavutil/version.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
#ifdef __cplusplus
}
#endif

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string_view>

#include "android/recording/AVScopedPtr.h"
#include "android/recording/GifConverterImpl.h"

namespace android {
namespace recording {

class GifConverter {
public:
    using ProgressNotifier = GifConverterImpl::ProgressNotifier;

    /**
     * @brief Constructs a GifConverter.
     *
     * @param cb Progress callback.
     * @param inFile Input video file path.
     * @param outFile Output GIF file path.
     * @param videoSize GIF dimensions (default: "1440x1440").
     * @param frameRate Frames per second (default: 24).
     */
    static std::unique_ptr<GifConverter> create(
            ProgressNotifier cb,
            std::string_view inFile,
            std::string_view outFile,
            std::string_view videoSize = "1440x1440",
            int frameRate = 24);

    /**
     * @brief Starts the GIF conversion.
     *
     * @return true if successful, false otherwise.
     */
    bool start();

    /**
     * @brief Stops the GIF conversion.
     *
     * @return true if stopped, false if not running.
     */
    bool stop();

    /**
     * @brief Returns whether the operation has been cancelled.
     *
     * @return true if cancelled, false otherwise.
     */
    bool isCancelled() const;

    /**
     * @brief Gets elapsed time since conversion started.
     *
     * @return Elapsed time in seconds.
     */
    int64_t elapsedTimeSecs() const;

private:
    GifConverter(ProgressNotifier cb,
                 int outVideoWidth,
                 int outVideoHeight,
                 int frameRate);
    bool initialize(std::string_view inFile, std::string_view outFile);
    bool initInputContext(std::string_view inputFilename);
    static AVScopedPtr<AVCodecContext> openVideoDecoder(
            int streamIndex,
            AVFormatContext* fmtCtx);

    bool initOutputContext(std::string_view outputFilename);
    bool openVideoEncoder(AVFormatContext* ofmtCtx,
                          AVStream* outStream,
                          AVScopedPtr<AVCodecContext>& codecCtx);
    bool initFilters(const char* filtDesc);

    bool runThreadTaskAwait();

private:
    static constexpr int DEFAULT_VIDEO_WIDTH = 1440;
    static constexpr int DEFAULT_VIDEO_HEIGHT = 1440;
    static constexpr int DEFAULT_VIDEO_FPS = 24;

    ProgressNotifier mProgressCallback;
    int mOutVideoWidth = DEFAULT_VIDEO_WIDTH;
    int mOutVideoHeight = DEFAULT_VIDEO_HEIGHT;
    int mOutVideoFrameRate = DEFAULT_VIDEO_FPS;

    AVScopedPtr<AVFormatContext> mInputContext;
    AVScopedPtr<AVFormatContext> mOutputContext;
    AVScopedPtr<AVCodecContext> mInVideoCodecCxt;
    AVScopedPtr<AVCodecContext> mOutVideoCodecCxt;
    AVStream* mInVideoStream = nullptr;
    AVStream* mOutVideoStream = nullptr;

    AVFilterContext* mBufferSinkCtx = nullptr;
    AVFilterContext* mBufferSrcCtx = nullptr;
    AVScopedPtr<AVFilterGraph> mFilterGraph;

    int64_t mTotalVideoPackets = 0;
    double mConversionTimeSecs = 0;

    std::atomic_bool mIsCancelled;

    /**
     *  The field is set for a new GifConverterImpl on each start() call and is
     *  reset to nullptr at the end of start().
     */
    std::mutex mImplMutex;
    GifConverterImpl* mImplThisRound;

};  // class GifConverter

}  // namespace recording
}  // namespace android
