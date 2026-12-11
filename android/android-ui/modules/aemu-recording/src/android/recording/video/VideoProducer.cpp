// Copyright (C) 2018 The Android Open Source Project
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

#include "android/recording/video/VideoProducer.h"

#include <assert.h>  // for assert
#include <algorithm>  // for transform
#include <cstdint>     // for uint8_t
#include <functional>  // for __base, fun...
#include <memory>      // for unique_ptr
#include <new>         // for operator new
#include <utility>     // for move
#include <vector>      // for vector

#include "host-common/hw-config.h"
#include "host-common/hw-lcd.h"
#include "aemu/base/Optional.h"                        // for Optional
#include "aemu/base/synchronization/MessageChannel.h"  // for MessageChannel
#include "android/base/system/System.h"                   // for System
#include "aemu/base/threads/Async.h"                   // for async
#include "host-common/display_agent.h"      // for QAndroidDis...
#include "android/gpu_frame.h"                            // for gpu_frame_s...
#include "android/skin/rect.h"
#include "android/emulation/control/globals_agent.h"
#include "android/console.h"
#include "android/emulation/resizable_display_config.h"
#include "android/skin/file.h"
#include "android/hw-sensors.h"

#include "host-common/opengles.h"                             // for android_red...
#include "android/recording/Frame.h"                      // for Frame, AVFo...
#include "android/recording/Producer.h"                   // for Producer
#include "android/recording/video/GuestReadbackWorker.h"  // for GuestReadba...
#include "android/utils/debug.h"                          // for VERBOSE_PRINT

#define D(...) VERBOSE_PRINT(record, __VA_ARGS__);

namespace android {
namespace recording {

using android::base::MessageChannel;

namespace {

// Real implementation of Producer for video data
// There are two threads at work: one is grabbing the frames at a user-specified
// fps and another thread is sending each frame received to the callback. We
// separate the frame fetching and encoding because sometimes, the encoder will
// need extra time (usually frames marked as key frames). By separating the
// fetching and encoding and also using multiple buffers we can feed the encoder
// a relatively constant rate of frames.
class VideoProducer : public Producer {
public:
    VideoProducer(uint32_t fbWidth,
                  uint32_t fbHeight,
                  uint8_t fps,
                  uint32_t displayId,
                  const QAndroidDisplayAgent* dpyAgent,
                  bool captureCursor)
        : mFbWidth(fbWidth),
          mFbHeight(fbHeight),
          mFps(fps),
          mCaptureCursor(captureCursor),
          mDisplayId(displayId) {
        mTimeDeltaMs = 1000 / mFps;
        // Is |dpyAgent| was supplied, then assume we are in guest mode.
        if (dpyAgent) {
            mIsGuestMode = true;
            mGuestReadbackWorker =
                    GuestReadbackWorker::create(dpyAgent, mFbWidth, mFbHeight);
            mFormat.videoFormat = mGuestReadbackWorker->getPixelFormat();
        } else {
            // The host framebuffer is always using RGBA8888.
            mFormat.videoFormat = VideoFormat::RGBA8888;
        }

        // Prefill the free queue with empty frames
        auto sz =
                mFbWidth * mFbHeight * getVideoFormatSize(mFormat.videoFormat);
        for (int i = 0; i < kMaxFrames; ++i) {
            Frame f(sz);
            f.format.videoFormat = mFormat.videoFormat;
            mFreeQueue.send(std::move(f));
        }
        mPixels.resize(sz);
    }

bool getDisplayWidthHeightRotation(int displayId, uint32_t* displayWidth, uint32_t* displayHeight, SkinRotation* rotation) {
    *rotation = SKIN_ROTATION_0;
    SkinLayout* layout = (SkinLayout*)getConsoleAgents()->emu->getLayout();
    if (layout) {
        *rotation = layout->orientation;
    }
    *displayWidth = mFbWidth;
    *displayHeight = mFbHeight;
    const auto& renderer = android_getOpenglesRenderer();
    if (renderer.get()) {
        unsigned int bpp = 4;
        gfxstream::Rect rect = {{0, 0}, {0, 0}};
        unsigned int desiredWidth = 0;
        unsigned int desiredHeight = 0;
        unsigned int finalWidth = 0;
        unsigned int finalHeight = 0;
        uint8_t *pixels = nullptr;
        size_t cPixels = 0;
        const int ret = renderer.get()->getScreenshot(
                       bpp, &finalWidth, &finalHeight, pixels, &cPixels, displayId,
                       desiredWidth, desiredHeight, *rotation, rect);

        if (ret == -2) {
            *displayWidth = finalWidth;
            *displayHeight = finalHeight;
        }
    }

    // need to swap if it is landscape
    if (*rotation == SKIN_ROTATION_90 || *rotation == SKIN_ROTATION_270) {
        std::swap(*displayWidth, *displayHeight);
    }
    return true;
}

    bool getScreenshotSimple() {
    // Screenshots can come from either the gl renderer, or the guest.
    const auto& renderer = android_getOpenglesRenderer();
    SkinRotation desiredRotation = SKIN_ROTATION_0;
    unsigned int effectiveW = 0;
    unsigned int effectiveH = 0;
    int displayId = mDisplayId;
    uint32_t fbWidth = mFbWidth;
    uint32_t fbHeight = mFbHeight;
    if (android_foldable_is_pixel_fold()) {
        auto hw = getConsoleAgents()->settings->hw();
        if (android_foldable_is_folded()) {
            displayId = android_foldable_pixel_fold_second_display_id();
            fbWidth = hw->hw_displayRegion_0_1_width;
            fbHeight = hw->hw_displayRegion_0_1_height;
        } else if (resizableEnabled34()) {
            displayId = 0;
            auto resizeid = getResizableActiveConfigId();
            PresetEmulatorSizeInfo info;
            getResizableConfig(resizeid, &info);
            fbWidth = info.width;
            fbHeight = info.height;
        } else {
            fbWidth = hw->hw_lcd_width;
            fbHeight = hw->hw_lcd_height;
            displayId = 0;
        }
    }
    // TODO handle legacy resizable
    mLastScreenshotDisplayId = (uint32_t)displayId;
    getDisplayWidthHeightRotation(displayId, &effectiveW, &effectiveH, &desiredRotation);
    mEffectiveWidth = effectiveW;
    mEffectiveHeight = effectiveH;
    const int bpp = 4;
    const int newSize = mEffectiveWidth * mEffectiveHeight * bpp;
    if (newSize != mPixels.size()) {
        mPixels.resize(newSize);
    }
    if (renderer.get()) {
        unsigned int finalWidth = 0;
        unsigned int finalHeight = 0;
        unsigned int bpp = 4;
        SkinRect rect;
        rect.pos.x = 0;
        rect.pos.y = 0;
        rect.size.w = 0;
        rect.size.h = 0;
        uint8_t* pixels = mPixels.data();
        size_t cPixels = mPixels.size();
        const int ret = renderer.get()->getScreenshot(
                       bpp, &finalWidth, &finalHeight, pixels, &cPixels, displayId,
                       fbWidth, fbHeight, desiredRotation,
                       {{rect.pos.x, rect.pos.y}, {rect.size.w, rect.size.h}});
        if (ret == 0) {
            return true;
        } else if (ret == -2) {
            // need to allocate more memory, this should not happen
            return false;
        }
    }

    return true;
}

    virtual ~VideoProducer() {}

    intptr_t main() final {
        assert(mCallback);
        mIsStopped = false;
        if (!mIsGuestMode) {
            // Force a repost
            android_redrawOpenglesWindow();
        }

        android::base::async([this]() { sendFramesWorker(); });

        while (true) {
            // Consumer
            // Blocks until either we get a frame or the queue is closed.
            auto frame = mDataQueue.receive();
            if (!frame) {
                break;
            }

            mCallback(&*frame);

            // Blocks until there is space in the queue or is closed.
            if (!mFreeQueue.send(std::move(*frame))) {
                break;
            }
        }

        return 0;
    }

    void pokeReceiver() {
        mSignal.send(1);
    }

    void waitForPoke() {
        mSignal.receive();
    }

    virtual void stop() override {
        mIsStopped = true;
        mDataQueue.stop();
        mFreeQueue.stop();
        waitForPoke();
    }

private:
    static inline void alphaBlendRGBA(uint8_t* dstRgba,
                                      uint8_t srcR,
                                      uint8_t srcG,
                                      uint8_t srcB,
                                      uint8_t srcA) {
        const uint32_t a = srcA;
        const uint32_t ia = 255 - a;

        dstRgba[0] = (uint8_t)((srcR * a + dstRgba[0] * ia + 127) / 255);
        dstRgba[1] = (uint8_t)((srcG * a + dstRgba[1] * ia + 127) / 255);
        dstRgba[2] = (uint8_t)((srcB * a + dstRgba[2] * ia + 127) / 255);
        dstRgba[3] = 255;
    }

    static void overlayCursorRGBA8888(uint8_t* frameRgba,
                                      uint32_t frameW,
                                      uint32_t frameH,
                                      const ScreenRecorderCursorImage& cursor,
                                      int hotspotX,
                                      int hotspotY,
                                      int cursorX,
                                      int cursorY) {
        if (!frameRgba || frameW == 0 || frameH == 0) {
            return;
        }
        if (!cursor.rgba || cursor.width == 0 || cursor.height == 0) {
            return;
        }

        const uint32_t cursorStride =
                cursor.strideBytes ? cursor.strideBytes : cursor.width * 4;
        if (cursorStride < cursor.width * 4) {
            return;
        }

        const int dstLeft = cursorX - hotspotX;
        const int dstTop = cursorY - hotspotY;

        const int startX = std::max(0, dstLeft);
        const int startY = std::max(0, dstTop);
        const int endX = std::min<int>(frameW, dstLeft + (int)cursor.width);
        const int endY = std::min<int>(frameH, dstTop + (int)cursor.height);

        if (startX >= endX || startY >= endY) {
            return;
        }

        const uint32_t frameStride = frameW * 4;
        const int copyWidthPx = endX - startX;

        const uint8_t* srcRow = cursor.rgba +
                                (uint64_t)(startY - dstTop) * cursorStride +
                                (uint64_t)(startX - dstLeft) * 4;

        uint8_t* dstRow = frameRgba + (uint64_t)startY * frameStride +
                          (uint64_t)startX * 4;

        for (int y = startY; y < endY; ++y) {
            const uint8_t* src = srcRow;
            uint8_t* dst = dstRow;

            for (int i = 0; i < copyWidthPx; ++i) {
                const uint8_t a = src[3];
                if (a == 255) {
                    memcpy(dst, src, 4);
                } else if (a != 0) {
                    alphaBlendRGBA(dst, src[0], src[1], src[2], a);
                }
                src += 4;
                dst += 4;
            }

            srcRow += cursorStride;
            dstRow += frameStride;
        }
    }

    void maybeOverlayCursor(Frame* frame) {
        if (!mCaptureCursor || !frame) {
            return;
        }
        if (frame->format.videoFormat != VideoFormat::RGBA8888) {
            return;
        }
        if (frame->width == 0 || frame->height == 0) {
            return;
        }
        if (frame->dataVec.size() < (size_t)frame->width * frame->height * 4) {
            return;
        }

        int x = -1;
        int y = -1;
        int buttonsState = 0;
        int displayId = -1;
        if (!screen_recorder_get_cursor_state(&x, &y, &buttonsState,
                                              &displayId)) {
            return;
        }
        if (displayId != (int)mLastFrameDisplayId) {
            return;
        }

        ScreenRecorderCursorImage normal{};
        ScreenRecorderCursorImage pressed{};
        if (!screen_recorder_get_cursor_images(&normal, &pressed)) {
            return;
        }

        const bool isPressed = (buttonsState & 1) != 0;
        const ScreenRecorderCursorImage& img =
                (isPressed && pressed.rgba) ? pressed : normal;

        overlayCursorRGBA8888(frame->dataVec.data(), frame->width,
                              frame->height, img, (int)img.hotspotX,
                              (int)img.hotspotY, x, y);
    }

    // Helper to send frames at the user-specified FPS
    void sendFramesWorker() {
        int i = 0;

        while (true) {
            if (mIsStopped) {
              break;
            }
            long long currTimeMs =
                    android::base::System::get()->getHighResTimeUs() / 1000;

            auto frame = mFreeQueue.receive();
            if (!frame) {
                if (mFreeQueue.isStopped()) {
                    break;
                }
                continue;
            }

            frame->tsUs = android::base::System::get()->getHighResTimeUs();
            bool gotFrame = false;
            if (!mIsGuestMode) {
                const bool success = getScreenshotSimple();
                if (success) {
                    frame->width = mEffectiveWidth;
                    frame->height = mEffectiveHeight;
                    frame->dataVec.swap(mPixels);
                    mLastFrameDisplayId = mLastScreenshotDisplayId;
                    gotFrame = true;
                }
            } else {
                auto f = mGuestReadbackWorker->getFrame();
                if (f) {
                    frame->width = mFbWidth;
                    frame->height = mFbHeight;
                    frame->dataVec.assign(f->dataVec.begin(), f->dataVec.end());
                    mLastFrameDisplayId = mDisplayId;
                    gotFrame = true;
                }
            }

            if (gotFrame) {
                D("sending video frame %d", i++);
                maybeOverlayCursor(&*frame);
                mDataQueue.send(std::move(*frame));
            } else {
                mFreeQueue.send(std::move(*frame));
            }

            // TODO(joshuaduong): Replace this with high precision timers.
            //
            // Need to do some calculation here so we are calling
            // gpu_frame_get_record_frame() at mFPS.
            long long newTimeMs =
                    android::base::System::get()->getHighResTimeUs() / 1000;

            // Stop recording if time limit is reached
            //            if (newTimeMs - startMs >= mTimeLimitSecs * 1000) {
            //                D("Time limit reached (%lld ms). Stopping the
            //                recording",
            //                  newTimeMs - startMs);
            //                stop();
            //                break;
            //            }

            if (gotFrame) {
                D("Video frame sent in [%u] ms", newTimeMs - currTimeMs);
            }

            if (newTimeMs - currTimeMs < mTimeDeltaMs) {
                D("Video sending thread sleeping for [%u] ms\n",
                  mTimeDeltaMs - newTimeMs + currTimeMs);
                android::base::System::get()->sleepMs(mTimeDeltaMs - newTimeMs +
                                                      currTimeMs);
            }
        }

        D("Finished sending video frames");
        pokeReceiver();
    }

    uint32_t mEffectiveWidth = 0;
    uint32_t mEffectiveHeight = 0;
    uint32_t mFbWidth = 0;
    uint32_t mFbHeight = 0;
    uint32_t mTimeDeltaMs = 0;
    uint32_t mDisplayId = 0;
    uint32_t mLastScreenshotDisplayId = 0;
    uint32_t mLastFrameDisplayId = 0;
    uint8_t mFps = 0;
    uint8_t mTimeLimitSecs = 0;
    bool mIsGuestMode = false;
    bool mCaptureCursor = false;
    std::vector<uint8_t> mPixels;

    // mDataQueue contains filled video frames and mFreeQueue has available
    // video frames that the producer can use. The workflow is as follows:
    // Producer:
    //   1) get an video frame from mFreeQueue
    //   2) write data into frame
    //   3) push frame to mDataQueue
    // Consumer:
    //   1) wait for video frame in mDataQueue
    //   2) process video frame
    //   3) Push frame back to mFreeQueue
    static constexpr int kMaxFrames = 3;
    MessageChannel<Frame, kMaxFrames> mDataQueue;
    MessageChannel<Frame, kMaxFrames> mFreeQueue;
    MessageChannel<int, 1> mSignal;
    bool mIsStopped = false;

    // In guest mode, the frames are already triple-buffered in the readback
    // worker, so we don't need to use the messaage channel.
    std::unique_ptr<GuestReadbackWorker> mGuestReadbackWorker;
};  // class VideoProducer
}  // namespace

std::unique_ptr<Producer> createVideoProducer(
        uint32_t fbWidth,
        uint32_t fbHeight,
        uint8_t fps,
        uint32_t displayId,
        const QAndroidDisplayAgent* dpyAgent,
        bool captureCursor) {
    return std::unique_ptr<Producer>(new VideoProducer(
            fbWidth, fbHeight, fps, displayId, dpyAgent, captureCursor));
}

}  // namespace recording
}  // namespace android
