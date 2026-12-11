// Copyright (C) 2017 The Android Open Source Project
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

#include "host-common/screen-recorder.h"

#include <assert.h>    // for assert
#include <string.h>    // for strlen
#include <algorithm>
#include <atomic>      // for atomic
#include <condition_variable>
#include <functional>  // for __base
#include <memory>      // for unique_ptr
#include <mutex>
#include <string>      // for basic_st...
#include <string_view>
#include <thread>
#include <utility>  // for move

#include "android/android.h"                                 // for android_...
#include "android/console.h"
#include "aemu/base/Log.h"                                // for LOG, Log...
#include "aemu/base/memory/LazyInstance.h"                // for LazyInst...
#include "aemu/base/misc/StringUtils.h"                   // for split
#include "aemu/base/synchronization/ConditionVariable.h"  // for Conditio...
#include "aemu/base/synchronization/Lock.h"               // for Lock
#include "android/base/system/System.h"                      // for System
#include "aemu/base/threads/FunctorThread.h"              // for FunctorT...
#include "android/emulator-window.h"                         // for emulator...
#include "android/framebuffer.h"                             // for qframebu...
#include "android/gpu_frame.h"                               // for gpu_fram...
#include "android/recording/FfmpegRecorder.h"                // for FfmpegRe...
#include "android/recording/Frame.h"                         // for toAVPixe...
#include "android/recording/Producer.h"                      // for Producer
#include "android/recording/audio/AudioProducer.h"           // for createAu...
#include "android/recording/codecs/Codec.h"                  // for CodecParams
#include "android/recording/codecs/audio/VorbisCodec.h"      // for VorbisCodec
#include "android/recording/codecs/video/VP9Codec.h"         // for VP9Codec
#include "android/recording/codecs/audio/AacCodec.h"      // for AacCodec
#include "android/recording/codecs/video/H264Codec.h"         // for H264Codec

#include "android/recording/screen-recorder-constants.h"     // for kMaxTime...
#include "android/recording/video/VideoFrameSharer.h"        // for VideoFra...
#include "android/recording/video/VideoProducer.h"           // for createVi...
#include "android/utils/debug.h"                             // for VERBOSE_...

#define D(...) VERBOSE_PRINT(record, __VA_ARGS__)



namespace {

using android::base::AutoLock;
using android::base::ConditionVariable;
using android::base::FunctorThread;
using android::base::Lock;
using android::recording::AudioFormat;
using android::recording::Codec;
using android::recording::CodecParams;
using android::recording::FfmpegRecorder;
using android::recording::VideoFrameSharer;
using android::recording::VorbisCodec;
using android::recording::VP9Codec;
using android::recording::AacCodec;
using android::recording::H264Codec;

// The incoming audio sample format.
constexpr AudioFormat kInSampleFormat = AudioFormat::AUD_FMT_S16;

// forward declaration
class ScreenRecorder;

struct Globals {
    // Need to lock when accessing this global struct because the console and ui
    // may be accessing this concurrently.
    Lock lock;
    std::unique_ptr<ScreenRecorder> recorder;
    std::unique_ptr<VideoFrameSharer> webrtc_module;
    std::string sharedMemoryHandle;
    const QAndroidDisplayAgent* displayAgent = nullptr;
    const QAndroidMultiDisplayAgent* multiDisplayAgent = nullptr;
    uint32_t fbWidth = 0;
    uint32_t fbHeight = 0;
    QFrameBuffer dummyQf = {};
};

android::base::LazyInstance<Globals> sGlobals = LAZY_INSTANCE_INIT;

struct CursorState {
    std::atomic<uint64_t> seq{0};
    std::atomic<int> x{-1};
    std::atomic<int> y{-1};
    std::atomic<int> buttonsState{0};
    std::atomic<int> displayId{0};
};

struct CursorImageStorage {
    std::vector<uint8_t> rgba;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t strideBytes = 0;
    int32_t hotspotX = 0;
    int32_t hotspotY = 0;
};

struct CursorImages {
    CursorImageStorage normal;
    CursorImageStorage pressed;
    bool hasPressed = false;
};

static CursorState sCursorState;
static android::base::Lock sCursorImagesLock;
static CursorImages sCursorImages;

class ScreenRecorder {
public:
    explicit ScreenRecorder(uint32_t fbWidth,
                            uint32_t fbHeight,
                            const RecordingInfo* info,
                            const QAndroidDisplayAgent* agent,
                            bool centerCrop);

    virtual ~ScreenRecorder();

    bool startRecording(bool async);
    bool stopRecording(bool async);
    bool detachCallbackAndWait(void* opaque);

    RecorderStates getRecorderState() const;

private:
    bool startRecordingWorker();
    bool stopRecordingWorker();

    bool startFfmpegRecorder();
    void sendRecordingStatus(RecordingStatus status);
    bool parseRecordingInfo(RecordingInfo& info);

private:
    std::unique_ptr<Codec<SwsContext*>> mVideoCodec;
    std::unique_ptr<FfmpegRecorder> ffmpegRecorder;
    uint32_t mFbWidth = 0;
    uint32_t mFbHeight = 0;

    std::string mFilename;
    RecordingInfo mInfo = {0};
    const QAndroidDisplayAgent* mAgent = nullptr;
    bool mCenterCrop = false;
    std::atomic<RecorderState> mRecorderState{RECORDER_STARTING};
    std::recursive_mutex mStateTransitionMutex;
    QFrameBuffer mDummyQf;

    FunctorThread mStartThread;
    FunctorThread mStopThread;
    FunctorThread mTimeoutThread;

    // Time-limit stop
    ConditionVariable mCond;
    bool mFinished = false;
    Lock mLock;

    std::mutex mCallbackMutex;
    std::condition_variable mCallbackCondition;
    int mCallbacksInFlight = 0;
};

ScreenRecorder::ScreenRecorder(uint32_t fbWidth,
                               uint32_t fbHeight,
                               const RecordingInfo* info,
                               const QAndroidDisplayAgent* agent,
                               bool centerCrop)
    : mFbWidth(fbWidth),
      mFbHeight(fbHeight),
      mInfo(*info),
      mAgent(agent),
      mCenterCrop(centerCrop),
      mStartThread([this]() { startRecordingWorker(); }),
      mStopThread([this]() { stopRecordingWorker(); }),
      mTimeoutThread([this]() {
          auto timeoutTimeUs = android::base::System::get()->getUnixTimeUs() +
                               mInfo.timeLimit * 1000000;
          {
              AutoLock lock(mLock);
              while (!mFinished && mCond.timedWait(&mLock, timeoutTimeUs))
                  ;
          }

          if (!mFinished) {
              stopRecording(false);
              sendRecordingStatus(RECORD_DURATION_EXCEEDED);
          }
      }) {
    // Copy over the RecordingInfo struct. Need to copy the filename
    // string because info->fileName is pointing to data that we don't own.
    D("RecordingInfo "
      "{\n\tfileName=[%s],\n\twidth=[%u],\n\theight=[%u],\n\tvideoBitrate=[%u],"
      "\n\ttimeLimit=[%u],\n\tdisplay=[%u],\n\tcb=[%p],\n\topaque=[%p]\n}\n",
      info->fileName, info->width, info->height, info->videoBitrate,
      info->timeLimit, info->displayId, info->cb, info->opaque);
    mFilename = info->fileName;
    mInfo.fileName = mFilename.c_str();
}

ScreenRecorder::~ScreenRecorder() {
    AutoLock lock(mLock);
    mFinished = true;
    mCond.signalAndUnlock(&lock);
    mStartThread.wait();
    mStopThread.wait();
    mTimeoutThread.wait();
}

void ScreenRecorder::sendRecordingStatus(RecordingStatus status) {
    RecordingCallback callback = nullptr;
    void* opaque = nullptr;
    {
        std::lock_guard<std::mutex> lock(mCallbackMutex);
        if (!mInfo.cb) {
            return;
        }
        callback = mInfo.cb;
        opaque = mInfo.opaque;
        ++mCallbacksInFlight;
    }

    callback(opaque, status);

    {
        std::lock_guard<std::mutex> lock(mCallbackMutex);
        --mCallbacksInFlight;
    }
    mCallbackCondition.notify_all();
}

bool ScreenRecorder::detachCallbackAndWait(void* opaque) {
    std::unique_lock<std::mutex> lock(mCallbackMutex);
    if (mInfo.opaque != opaque) {
        return false;
    }
    mInfo.cb = nullptr;
    mInfo.opaque = nullptr;
    mCallbackCondition.wait(lock, [this]() { return mCallbacksInFlight == 0; });
    return true;
}

// Start the recording
bool ScreenRecorder::startRecording(bool async) {
    assert(mRecorderState == RECORDER_STARTING);
    if (async) {
        mStartThread.start();
        return true;
    } else {
        return startRecordingWorker();
    }
}

bool ScreenRecorder::startRecordingWorker() {
    sendRecordingStatus(RECORD_START_INITIATED);

    if (!parseRecordingInfo(mInfo)) {
        LOG(ERROR) << "Recording info is invalid";
        mRecorderState = RECORDER_STOPPED;
        sendRecordingStatus(RECORD_START_FAILED);
        return false;
    }

    ffmpegRecorder = FfmpegRecorder::create(mFbWidth, mFbHeight, mFilename,
                                            kContainerFormat);
    if (!ffmpegRecorder->isValid()) {
        LOG(ERROR) << "Unable to create recorder";
        mRecorderState = RECORDER_STOPPED;
        sendRecordingStatus(RECORD_START_FAILED);
        return false;
    }
    D("Created recorder");

    // Add the video track
    auto videoProducer = android::recording::createVideoProducer(
            mFbWidth, mFbHeight, mInfo.fps, mInfo.displayId, mAgent,
            mInfo.captureCursor);
    // Fill in the codec params for the audio and video
    CodecParams videoParams;
    videoParams.width = mInfo.width;
    videoParams.height = mInfo.height;
    videoParams.bitrate = mInfo.videoBitrate;
    videoParams.fps = mInfo.fps;
    videoParams.intra_spacing = kIntraSpacing;

    struct CodecTypes {
#ifdef SCREEN_RECORD_MP4
        using AudioType = AacCodec;
        using VideoType = H264Codec;
#else
        using AudioType = VorbisCodec;
        using VideoType = VP9Codec;
#endif
    };

    mVideoCodec = std::make_unique<CodecTypes::VideoType>(
            std::move(videoParams), mFbWidth, mFbHeight,
            toAVPixelFormat(videoProducer->getFormat().videoFormat));

    if (!ffmpegRecorder->addVideoTrack(std::move(videoProducer),
                                       mVideoCodec.get(), mCenterCrop)) {
        LOG(ERROR) << "Failed to add video track";
        mRecorderState = RECORDER_STOPPED;
        sendRecordingStatus(RECORD_START_FAILED);
        return false;
    }

    // Add the audio track
    auto audioProducer = android::recording::createAudioProducer(
            kAudioSampleRate, kSrcNumSamples, kInSampleFormat,
            kNumAudioChannels);
    CodecParams audioParams;
    audioParams.sample_rate = kAudioSampleRate;
    audioParams.bitrate = kAudioBitrate;

    CodecTypes::AudioType audioCodec(
            std::move(audioParams),
            toAVSampleFormat(audioProducer->getFormat().audioFormat));

    if (!ffmpegRecorder->addAudioTrack(std::move(audioProducer), &audioCodec)) {
        LOG(ERROR) << "Failed to add audio track";
        mRecorderState = RECORDER_STOPPED;
        sendRecordingStatus(RECORD_START_FAILED);
        return false;
    }

    D("Added AV tracks");

    ffmpegRecorder->start();

    {
        std::lock_guard<std::recursive_mutex> lock(mStateTransitionMutex);
        auto expectedState = RECORDER_STARTING;
        if (mRecorderState.compare_exchange_strong(expectedState,
                                                   RECORDER_RECORDING)) {
            // Start the timer before reporting the recorder as active.
            mTimeoutThread.start();
            sendRecordingStatus(RECORD_STARTED);
            return true;
        }

        if (expectedState != RECORDER_STOPPING) {
            return false;
        }
    }

    return stopRecordingWorker();
}

// Function to stop the recording
bool ScreenRecorder::stopRecording(bool async) {
    bool stopAfterStartup = false;
    {
        std::lock_guard<std::recursive_mutex> lock(mStateTransitionMutex);
        auto current = mRecorderState.load(std::memory_order_acquire);
        if (current != RECORDER_STARTING && current != RECORDER_RECORDING) {
            D("Recording already stopping or already stopped\n");
            return false;
        }

        if (!mRecorderState.compare_exchange_strong(current,
                                                    RECORDER_STOPPING)) {
            D("Recorder state changed while stopping\n");
            return false;
        }
        stopAfterStartup = current == RECORDER_STARTING;
    }

    if (stopAfterStartup) {
        return true;
    }
    if (async) {
        mStopThread.start();
        return true;
    }
    return stopRecordingWorker();
}

bool ScreenRecorder::stopRecordingWorker() {
    sendRecordingStatus(RECORD_STOP_INITIATED);

    {
        // Stop the timer thread
        AutoLock lock(mLock);
        mFinished = true;
        mCond.signalAndUnlock(&lock);
    }
    bool has_frames = ffmpegRecorder->stop();
    ffmpegRecorder.reset();

    mRecorderState = RECORDER_STOPPED;
    sendRecordingStatus(has_frames ? RECORD_STOPPED : RECORD_STOP_FAILED);

    return has_frames;
}

bool ScreenRecorder::parseRecordingInfo(RecordingInfo& info) {
    if (info.fileName == nullptr || strlen(info.fileName) == 0) {
        LOG(ERROR) << "Recording filename cannot be empty";
        return false;
    }

    if (info.width <= 0 || info.height <= 0) {
        if (mCenterCrop) {
            uint32_t aspectUnits =
                    std::min(mFbWidth / kCenterCropAspectWidth,
                             mFbHeight / kCenterCropAspectHeight);
            if (aspectUnits == 0) {
                LOG(ERROR) << "Display is too small for 16:9 recording";
                return false;
            }
            info.width = aspectUnits * kCenterCropAspectWidth;
            info.height = aspectUnits * kCenterCropAspectHeight;
            info.height -= info.height % kVideoDimensionAlignment;
            LOG(INFO) << "Using center-crop output size " << info.width << "x"
                      << info.height << " for framebuffer " << mFbWidth << "x"
                      << mFbHeight;
        } else {
            LOG(INFO) << "Defaulting width and height to " << mFbWidth << "x"
                      << mFbHeight;
            info.width = mFbWidth;
            info.height = mFbHeight;
        }
    }

    if (info.videoBitrate < kMinVideoBitrate ||
        info.videoBitrate > kMaxVideoBitrate) {
        D("Defaulting videoBitrate to %d bps", kDefaultVideoBitrate);
        info.videoBitrate = kDefaultVideoBitrate;
    }

    if (info.timeLimit < 1) {
        D("Defaulting time limit to %d seconds", kDefaultTimeLimit);
        info.timeLimit = kDefaultTimeLimit;
    } else if (info.timeLimit > kMaxTimeLimit &&
               !(getConsoleAgents()->settings->has_cmdLineOptions() &&
                 getConsoleAgents()
                         ->settings->android_cmdLineOptions()
                         ->record_session)) {
        // Allow indefinite recording for emulator recording sessions.
        D("Defaulting time limit to %d seconds", kMaxTimeLimit);
        info.timeLimit = kMaxTimeLimit;
    }

    if (info.fps == 0) {
        dinfo("Defaulting fps to %u fps", kFPS);
        info.fps = kFPS;
    }
    return true;
}

RecorderStates ScreenRecorder::getRecorderState() const {
    RecorderStates ret = {mRecorderState, mInfo.displayId};
    return ret;
}
}  // namespace

// C compatibility functions
RecorderStates screen_recorder_state_get(void) {
    auto& globals = *sGlobals;
    RecorderStates ret = {RECORDER_STOPPED, 0};

    AutoLock lock(globals.lock);
    if (globals.recorder) {
        ret = globals.recorder->getRecorderState();
    }
    return ret;
}

bool screen_recorder_stop_for_owner(void* opaque) {
    auto& globals = *sGlobals;

    AutoLock lock(globals.lock);
    if (!globals.recorder ||
        !globals.recorder->detachCallbackAndWait(opaque)) {
        return false;
    }
    globals.recorder->stopRecording(false);
    globals.recorder.reset();
    return true;
}

static void screen_recorder_record_session(const char* cmdLineArgs) {
    // Format is <filename>,<delay[,<duration>].
    // If no duration, then record until the emulator shuts down.
    std::vector<std::string> tokens;
    android::base::split<std::string>(cmdLineArgs, ",", [&tokens](const std::string& s) {
        if (!s.empty()) {
            tokens.push_back(s.data());
        }
    });

    if (tokens.size() < 2) {
        derror("Not enough arguments for record-session");
        return;
    }

    char recordFormat[64] = {0};
    snprintf(recordFormat, sizeof(recordFormat), ".%s", kContainerFormat);

    // Validate filename
    if (!android::base::endsWith(tokens[0], recordFormat)) {
        derror("Filename must end with %s extension", recordFormat);
        return;
    }

    // Get delay
    int delay = atoi(tokens[1].c_str());

    // Get duration
    int duration = INT32_MAX;
    if (tokens.size() > 2) {
        duration = atoi(tokens[2].c_str());
    }

    std::thread(std::bind(
                        [](std::string filename, int delay, int duration) {
                            RecordingInfo info = {};
                            if (delay > 0) {
                                android::base::Thread::sleepMs(delay * 1000);
                            }
                            info.fileName = filename.c_str();
                            info.timeLimit = duration;
                            // Make the quality and fps low, so we don't have so
                            // much cpu usage.
                            info.fps = 3;
                            info.videoBitrate = 500000;
                            info.displayId = 0;
                            screen_recorder_start(&info, true);
                        },
                        tokens[0], delay, duration))
            .detach();
}
void screen_recorder_init(uint32_t w,
                          uint32_t h,
                          const QAndroidDisplayAgent* dpy_agent,
                          const QAndroidMultiDisplayAgent* mdpy_agent) {
    assert(w > 0 && h > 0);
    auto& globals = *sGlobals;
    globals.fbWidth = w;
    globals.fbHeight = h;
    globals.displayAgent = dpy_agent;
    globals.multiDisplayAgent = mdpy_agent;

    if (dpy_agent) {

        if (getConsoleAgents()->settings->android_cmdLineOptions()->no_window) {
            // no-window mode in gpu guest
            // Need to make a dummy producer to use the invalidate and fb check
            // callbacks, so we can request for a repost when we start
            // recording.
            qframebuffer_init_no_window(&globals.dummyQf);
            qframebuffer_fifo_add(&globals.dummyQf);
            dpy_agent->initFrameBufferNoWindow(&globals.dummyQf);
        }
    }

    if (getConsoleAgents()->settings->has_cmdLineOptions() &&
        getConsoleAgents()
                ->settings->android_cmdLineOptions()
                ->record_session) {
        screen_recorder_record_session(
                getConsoleAgents()
                        ->settings->android_cmdLineOptions()
                        ->record_session);
    }

    D("%s(w=%d, h=%d, isGuestMode=%d)", __func__, w, h, dpy_agent != nullptr);
}

static bool screen_recorder_start_internal(const RecordingInfo* info,
                                           bool async,
                                           bool centerCrop) {
    auto& globals = *sGlobals;

    AutoLock lock(globals.lock);
    if (globals.recorder &&
        globals.recorder->getRecorderState().state != RECORDER_STOPPED) {
        return false;
    }

    // Check if the display is created. For guest mode, display 0 return true.
    uint32_t w, h, cb = 0;
    if (globals.multiDisplayAgent->getMultiDisplay(info->displayId, nullptr,
                                                   nullptr, &w, &h, nullptr,
                                                   nullptr, nullptr) == false) {
        return false;
    }

    if (info->displayId != 0) {
        globals.multiDisplayAgent->getDisplayColorBuffer(info->displayId, &cb);
        if (cb == 0) {
            return false;
        }
    }

    if (info->captureCursor) {
        screen_recorder_set_cursor_state(-1, -1, 0, -1);
    }

    if(getConsoleAgents()->emu->getPicoEmulatorMonocular() != 0) {
        w = w / 2;
    }

    globals.recorder.reset(
            new ScreenRecorder(w, h, info, globals.displayAgent, centerCrop));
    return globals.recorder->startRecording(async);
}

bool screen_recorder_start(const RecordingInfo* info, bool async,
                           bool centerCrop) {
    return screen_recorder_start_internal(info, async, centerCrop);
}

bool screen_recorder_stop(bool async) {
    auto& globals = *sGlobals;

    AutoLock lock(globals.lock);

    if (globals.recorder) {
        globals.recorder->stopRecording(async);
        globals.recorder.reset();
        return true;
    }
    return false;
}

const char* start_shared_memory_module(int fps) {
    auto& globals = *sGlobals;

    // emulator name --> shared memory handle.
    // 1. Discovery is easier.
    // 2. If we accidentally leak a region on posix, we can reclaim an clean up
    // on 2nd run.
    globals.sharedMemoryHandle = std::string("videmulator") +
                                 std::to_string(android_serial_number_port);
    if (!globals.webrtc_module) {
        globals.webrtc_module.reset(
                new VideoFrameSharer(globals.fbWidth, globals.fbHeight,
                                     globals.sharedMemoryHandle.c_str()));

        if (!globals.webrtc_module->initialize()) {
            LOG(ERROR) << "Unable to initialize frame sharing.. disabling "
                          "frame sharing.";
            globals.webrtc_module.reset(nullptr);
            return nullptr;
        }
    }

    globals.webrtc_module->start();
    gpu_frame_set_record_mode(true);
    const char* handle = globals.sharedMemoryHandle.c_str();
    D("%s(handle=%s, fps=%d)", __func__, handle, fps);
    return handle;
}

bool stop_shared_memory_module() {
    gpu_frame_set_record_mode(false);
    return true;
}

extern "C" {
const char* start_webrtc(int fps) {
    return start_shared_memory_module(fps);
}

bool stop_webrtc() {
    return stop_shared_memory_module();
}
}

extern "C" void screen_recorder_set_cursor_state(int x,
                                                 int y,
                                                 int buttonsState,
                                                 int displayId) {
    sCursorState.seq.fetch_add(1, std::memory_order_release);
    sCursorState.x.store(x, std::memory_order_relaxed);
    sCursorState.y.store(y, std::memory_order_relaxed);
    sCursorState.buttonsState.store(buttonsState, std::memory_order_relaxed);
    sCursorState.displayId.store(displayId, std::memory_order_relaxed);
    sCursorState.seq.fetch_add(1, std::memory_order_release);
}

extern "C" bool screen_recorder_get_cursor_state(int* x,
                                                 int* y,
                                                 int* buttonsState,
                                                 int* displayId) {
    if (!x || !y || !buttonsState || !displayId) {
        return false;
    }

    while (true) {
        uint64_t seq1 = sCursorState.seq.load(std::memory_order_acquire);
        if (seq1 & 1) {
            continue;
        }

        const int lx = sCursorState.x.load(std::memory_order_relaxed);
        const int ly = sCursorState.y.load(std::memory_order_relaxed);
        const int lbs =
                sCursorState.buttonsState.load(std::memory_order_relaxed);
        const int ldid = sCursorState.displayId.load(std::memory_order_relaxed);

        uint64_t seq2 = sCursorState.seq.load(std::memory_order_acquire);
        if (seq1 != seq2) {
            continue;
        }

        *x = lx;
        *y = ly;
        *buttonsState = lbs;
        *displayId = ldid;
        return (lx >= 0 && ly >= 0);
    }
}

static bool copyCursorImageLocked(CursorImageStorage* dst,
                                  const ScreenRecorderCursorImage* src) {
    dst->rgba.clear();
    dst->width = 0;
    dst->height = 0;
    dst->strideBytes = 0;
    dst->hotspotX = 0;
    dst->hotspotY = 0;

    if (!src || !src->rgba || src->width == 0 || src->height == 0) {
        return false;
    }

    const uint32_t srcStride =
            src->strideBytes ? src->strideBytes : src->width * 4;
    if (srcStride < src->width * 4) {
        return false;
    }

    dst->width = src->width;
    dst->height = src->height;
    dst->strideBytes = dst->width * 4;
    dst->hotspotX = src->hotspotX;
    dst->hotspotY = src->hotspotY;

    dst->rgba.resize(dst->strideBytes * dst->height);
    for (uint32_t row = 0; row < dst->height; ++row) {
        const uint8_t* srcRow = src->rgba + row * srcStride;
        uint8_t* dstRow = dst->rgba.data() + row * dst->strideBytes;
        memcpy(dstRow, srcRow, dst->strideBytes);
    }

    return true;
}

extern "C" bool screen_recorder_set_cursor_images(
        const ScreenRecorderCursorImage* normal,
        const ScreenRecorderCursorImage* pressed) {
    CursorImages newImages{};

    if (!copyCursorImageLocked(&newImages.normal, normal)) {
        return false;
    }

    if (pressed && pressed->rgba && pressed->width > 0 && pressed->height > 0) {
        if (copyCursorImageLocked(&newImages.pressed, pressed)) {
            newImages.hasPressed = true;
        }
    }

    android::base::AutoLock lock(sCursorImagesLock);
    sCursorImages = std::move(newImages);
    return true;
}

extern "C" bool screen_recorder_get_cursor_images(
        ScreenRecorderCursorImage* normalOut,
        ScreenRecorderCursorImage* pressedOut) {
    if (!normalOut || !pressedOut) {
        return false;
    }

    android::base::AutoLock lock(sCursorImagesLock);

    if (sCursorImages.normal.rgba.empty() || sCursorImages.normal.width == 0 ||
        sCursorImages.normal.height == 0) {
        return false;
    }

    normalOut->rgba = sCursorImages.normal.rgba.data();
    normalOut->width = sCursorImages.normal.width;
    normalOut->height = sCursorImages.normal.height;
    normalOut->strideBytes = sCursorImages.normal.strideBytes;
    normalOut->hotspotX = sCursorImages.normal.hotspotX;
    normalOut->hotspotY = sCursorImages.normal.hotspotY;

    if (sCursorImages.hasPressed && !sCursorImages.pressed.rgba.empty()) {
        pressedOut->rgba = sCursorImages.pressed.rgba.data();
        pressedOut->width = sCursorImages.pressed.width;
        pressedOut->height = sCursorImages.pressed.height;
        pressedOut->strideBytes = sCursorImages.pressed.strideBytes;
        pressedOut->hotspotX = sCursorImages.pressed.hotspotX;
        pressedOut->hotspotY = sCursorImages.pressed.hotspotY;
    } else {
        *pressedOut = ScreenRecorderCursorImage{};
    }

    return true;
}
