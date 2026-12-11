/*
 * QEMU OS X CoreAudio audio driver
 *
 * Copyright (c) 2008 The Android Open Source Project
 * Copyright (c) 2005 Mike Kronenberg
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

#include "qemu/osdep.h"

#include <AudioToolbox/AudioToolbox.h>
#include <assert.h>
#include <CoreAudio/CoreAudio.h>
#include <errno.h>
#include <float.h>
#include <pthread.h>            /* pthread_X */
#include <string.h>
#include <sys/time.h>
#include <stdlib.h>
#include <stdio.h>

#include "audio/audio.h"
#include "audio/coreaudio_hash.h"
#include "qemu-common.h"
#include "qemu/atomic.h"
#include "qemu/bytedance/bytedance-glib.h"
#include "qemu/thread.h"
#include "qemu/timer.h"

#define AUDIO_CAP "coreaudio"
#include "audio/audio_int.h"

#ifndef MAC_OS_X_VERSION_10_6
#define MAC_OS_X_VERSION_10_6 1060
#endif

#if !defined(MAC_OS_VERSION_12_0) || \
    (MAC_OS_X_VERSION_MIN_REQUIRED < MAC_OS_VERSION_12_0)
static const AudioObjectPropertyElement
    kAudioObjectPropertyElementMasterOrMain = kAudioObjectPropertyElementMaster;
#else
static const AudioObjectPropertyElement
    kAudioObjectPropertyElementMasterOrMain = kAudioObjectPropertyElementMain;
#endif

#ifndef DEBUG_COREAUDIO
#define DEBUG_COREAUDIO 0
#endif

#define COREAUDIO_PCM_STATS_PEAK_ABS_THRESHOLD 1.0f
#define COREAUDIO_PCM_STATS_MAX_DELTA_THRESHOLD 0.25f
#define COREAUDIO_MAX_FORMAT_CHANGE_LISTENERS 4
#define COREAUDIO_IOPROC_CREATE_TIMEOUT_MS 3000
#define COREAUDIO_IOPROC_CLEANUP_RETRY_MS 1000
#define COREAUDIO_IOPROC_CLEANUP_MAX_ATTEMPTS 3

#if DEBUG_COREAUDIO

#define D(fmt,...) \
    printf("%s:%d " fmt "\n", __func__, __LINE__, ##__VA_ARGS__);

#define DCORE(fmt,...) \
    printf("%s:%d %p input? %d " fmt "\n", __func__, __LINE__, core, isInput, ##__VA_ARGS__);

#else

#define D(...)

#define DCORE(fmt,...)

#endif

#define COREAUDIO_ASSERT(ptr_name) \
    assert(ptr_name && #ptr_name " must not be but is NULL")

static FILE *coreaudio_log_file = NULL;

static void coreaudio_vlog(const char *fmt, va_list ap)
{
    if (!coreaudio_log_file) {
        struct timeval tv_file;
        gettimeofday(&tv_file, NULL);
        struct tm tm_file;
        localtime_r(&tv_file.tv_sec, &tm_file);
        char file_time_str[64];
        strftime(file_time_str, sizeof(file_time_str), "%Y-%m-%d_%H-%M-%S", &tm_file);

        const char *pico_log_path = getenv("PICO_EMU_LOG_PATH");
        char log_path[1024];
        if (pico_log_path) {
            const char *last_slash = strrchr(pico_log_path, '/');
            if (last_slash) {
                snprintf(log_path, sizeof(log_path), "%.*s/coreaudio_%s.log", (int)(last_slash - pico_log_path), pico_log_path, file_time_str);
            } else {
                snprintf(log_path, sizeof(log_path), "coreaudio_%s.log", file_time_str);
            }
        } else {
            snprintf(log_path, sizeof(log_path), "%s/qemu-log/coreaudio_%s.log", g_get_tmp_dir(), file_time_str);
        }
        setenv("PICO_EMU_COREAUDIO_LOG_PATH", log_path, 1);
        coreaudio_log_file = fopen(log_path, "a");
        if (!coreaudio_log_file) {
            coreaudio_log_file = stderr;
        }
    }

    struct timeval tv;
    gettimeofday(&tv, NULL);
    struct tm tm;
    localtime_r(&tv.tv_sec, &tm);
    char time_str[64];
    strftime(time_str, sizeof(time_str), "%Y-%m-%d %H:%M:%S", &tm);

    fprintf(coreaudio_log_file, "[%s.%03d] coreaudio: ", time_str, (int)(tv.tv_usec / 1000));
    vfprintf(coreaudio_log_file, fmt, ap);
    fflush(coreaudio_log_file);
}

static void coreaudio_log(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    coreaudio_vlog(fmt, ap);
    va_end(ap);
}

/* hashset 锁操作必须在 Release 下执行，失败后不能继续访问有效对象集合。 */
#define COREAUDIO_CHECK_MUTEX(call) do { \
    int mutex_result = (call); \
    if (mutex_result != 0) { \
        coreaudio_log("%s: %s failed, result=%d\n", \
                      __func__, #call, mutex_result); \
        abort(); \
    } \
} while (0)

typedef struct CoreaudioIOProcCreateTask {
    QemuMutex mutex;
    QemuSemaphore done_sem;
    AudioDeviceID device_id;
    AudioDeviceIOProc ioproc;
    void *hw;
    AudioDeviceIOProcID ioprocid;
    OSStatus status;
    const char *phase;
    Boolean is_input;
    bool done;
    bool abandoned;
} CoreaudioIOProcCreateTask;

enum {
    COREAUDIO_IOPROC_IDLE,
    COREAUDIO_IOPROC_CREATING,
    COREAUDIO_IOPROC_CLEANING,
    COREAUDIO_IOPROC_QUARANTINED,
};

enum {
    COREAUDIO_IOPROC_OUTPUT,
    COREAUDIO_IOPROC_INPUT,
    COREAUDIO_IOPROC_DIRECTION_COUNT,
};

typedef struct CoreaudioIOProcControl {
    int state;
    int pending_logged;
} CoreaudioIOProcControl;

static CoreaudioIOProcControl
    s_ioproc_control[COREAUDIO_IOPROC_DIRECTION_COUNT];

static CoreaudioIOProcControl *coreaudio_ioproc_control(
    Boolean is_input)
{
    return &s_ioproc_control[
        is_input ? COREAUDIO_IOPROC_INPUT : COREAUDIO_IOPROC_OUTPUT];
}

static void coreaudio_free_ioproc_create_task(
    CoreaudioIOProcCreateTask *task)
{
    qemu_sem_destroy(&task->done_sem);
    qemu_mutex_destroy(&task->mutex);
    g_free(task);
}

static bool coreaudio_cleanup_late_ioproc(
    AudioDeviceID device_id,
    AudioDeviceIOProcID ioprocid,
    Boolean is_input,
    const char *phase,
    OSStatus create_status)
{
    const char *io_type = is_input ? "input" : "output";
    OSStatus status = kAudioHardwareNoError;
    unsigned int attempt;

    for (attempt = 1; attempt <= COREAUDIO_IOPROC_CLEANUP_MAX_ATTEMPTS;
         attempt++) {
        status = AudioDeviceDestroyIOProcID(device_id, ioprocid);
        if (status == kAudioHardwareNoError ||
            status == kAudioHardwareBadObjectError ||
            status == kAudioHardwareBadDeviceError) {
            coreaudio_log(
                "ioproc late cleanup complete io=%s device=%" PRIu32
                " phase=%s create_status=%" PRId32
                " cleanup_status=%" PRId32 " attempts=%u state=idle\n",
                io_type, (uint32_t)device_id, phase, (int32_t)create_status,
                (int32_t)status, attempt);
            return true;
        }
        coreaudio_log(
            "ioproc late cleanup failed io=%s device=%" PRIu32
            " phase=%s status=%" PRId32 " attempt=%u\n",
            io_type, (uint32_t)device_id, phase, (int32_t)status, attempt);
        if (attempt < COREAUDIO_IOPROC_CLEANUP_MAX_ATTEMPTS) {
            g_usleep(COREAUDIO_IOPROC_CLEANUP_RETRY_MS * 1000);
        }
    }

    coreaudio_log(
        "ioproc late cleanup exhausted io=%s device=%" PRIu32
        " phase=%s create_status=%" PRId32
        " cleanup_status=%" PRId32
        " attempts=%u state=quarantined\n",
        io_type, (uint32_t)device_id, phase, (int32_t)create_status,
        (int32_t)status, COREAUDIO_IOPROC_CLEANUP_MAX_ATTEMPTS);
    return false;
}

static void *coreaudio_create_ioproc_worker(void *opaque)
{
    CoreaudioIOProcCreateTask *task = opaque;
    CoreaudioIOProcControl *control =
        coreaudio_ioproc_control(task->is_input);
    AudioDeviceID device_id = task->device_id;
    AudioDeviceIOProcID ioprocid = NULL;
    const char *phase = task->phase;
    OSStatus status;
    Boolean is_input = task->is_input;
    bool abandoned;
    bool cleanup_complete = true;

    status = AudioDeviceCreateIOProcID(
        task->device_id, task->ioproc, task->hw, &ioprocid);

    qemu_mutex_lock(&task->mutex);
    abandoned = task->abandoned;
    if (!abandoned) {
        task->status = status;
        task->ioprocid = ioprocid;
        task->done = true;
        qemu_sem_post(&task->done_sem);
        qemu_mutex_unlock(&task->mutex);
        return NULL;
    }
    qemu_mutex_unlock(&task->mutex);
    coreaudio_free_ioproc_create_task(task);

    if (ioprocid == NULL) {
        coreaudio_log(
            "ioproc create late completion io=%s device=%" PRIu32
            " phase=%s status=%" PRId32
            " ioproc_set=0 state=idle\n",
            is_input ? "input" : "output",
            (uint32_t)device_id,
            phase,
            (int32_t)status);
    } else {
        atomic_set(
            &control->state,
            COREAUDIO_IOPROC_CLEANING);
        /*
         * Do not expose this direction to another create until the late
         * IOProc is gone; otherwise both callbacks could reference the voice.
         */
        cleanup_complete = coreaudio_cleanup_late_ioproc(
            device_id, ioprocid, is_input, phase, status);
    }
    atomic_set(
        &control->pending_logged,
        0);
    atomic_set(
        &control->state,
        cleanup_complete ?
        COREAUDIO_IOPROC_IDLE :
        COREAUDIO_IOPROC_QUARANTINED);
    return NULL;
}

static OSStatus coreaudio_create_ioproc_with_timeout(
    AudioDeviceID device_id,
    AudioDeviceIOProc ioproc,
    void *hw,
    Boolean is_input,
    const char *phase,
    AudioDeviceIOProcID *ioprocid)
{
    CoreaudioIOProcCreateTask *task;
    CoreaudioIOProcControl *control = coreaudio_ioproc_control(is_input);
    QemuThread thread;
    const char *pending_reason;
    OSStatus status;
    int previous_state;
    int wait_result;

    *ioprocid = NULL;
    previous_state = atomic_cmpxchg(
        &control->state,
        COREAUDIO_IOPROC_IDLE,
        COREAUDIO_IOPROC_CREATING);
    if (previous_state != COREAUDIO_IOPROC_IDLE) {
        if (previous_state == COREAUDIO_IOPROC_CLEANING) {
            pending_reason = "late-ioproc-cleanup-pending";
        } else if (previous_state == COREAUDIO_IOPROC_QUARANTINED) {
            pending_reason = "late-ioproc-cleanup-failed";
        } else {
            pending_reason = "previous-create-still-pending";
        }
        if (!atomic_xchg(&control->pending_logged, 1)) {
            coreaudio_log(
                "ioproc create skipped io=%s device=%" PRIu32
                " phase=%s reason=%s\n",
                is_input ? "input" : "output",
                (uint32_t)device_id,
                phase,
                pending_reason);
        }
        return kAudioHardwareNotRunningError;
    }

    task = g_new0(CoreaudioIOProcCreateTask, 1);
    task->device_id = device_id;
    task->ioproc = ioproc;
    task->hw = hw;
    task->phase = phase;
    task->is_input = is_input;
    task->status = kAudioHardwareUnspecifiedError;

    qemu_mutex_init(&task->mutex);
    qemu_sem_init(&task->done_sem, 0);
    qemu_thread_create(
        &thread, "coreaudio-ioproc",
        coreaudio_create_ioproc_worker, task, QEMU_THREAD_DETACHED);

    wait_result = qemu_sem_timedwait(
        &task->done_sem, COREAUDIO_IOPROC_CREATE_TIMEOUT_MS);
    qemu_mutex_lock(&task->mutex);
    if (task->done) {
        status = task->status;
        *ioprocid = task->ioprocid;
        qemu_mutex_unlock(&task->mutex);
        coreaudio_free_ioproc_create_task(task);
        atomic_set(
            &control->pending_logged,
            0);
        atomic_set(
            &control->state,
            COREAUDIO_IOPROC_IDLE);
        return status;
    }

    task->abandoned = true;
    qemu_mutex_unlock(&task->mutex);
    coreaudio_log(
        "ioproc create timeout io=%s device=%" PRIu32
        " phase=%s timeout_ms=%d wait_error=%d create_pending=1"
        " retry_after_cleanup=1\n",
        is_input ? "input" : "output",
        (uint32_t)device_id,
        phase,
        COREAUDIO_IOPROC_CREATE_TIMEOUT_MS,
        wait_result);
    return kAudioHardwareNotRunningError;
}

typedef struct {
    int buffer_frames;
    int nbuffers;
} CoreaudioConf;

typedef struct coreaudioVoiceBase {
    pthread_mutex_t mutex;
    AudioDeviceID deviceID;
    UInt32 audioDevicePropertyBufferFrameSize;

    /* hw/sw stream descriptions describe the audio format running on host
     * hardware versus what's expected by QEMU, respectively.
     * hwBasicDescriptionWorking is a temporary field to hold audio format
     * descriptions in the case where we get a sample rate change at runtime.
     * */
    AudioStreamBasicDescription hwBasicDescription;
    AudioStreamBasicDescription swBasicDescription;

    AudioStreamBasicDescription hwBasicDescriptionWorking;

    AudioDeviceIOProcID ioprocid;
    Boolean isInput;
    float hwSampleRate;
    float wantedSampleRate;
    int live;
    int decr;
    int pos;
    bool shuttingDown;
    int64_t lastOutputCallbackNs;
    bool converterResetPending;
    bool inputIOProcStarted;
    bool inputStartPending;
    bool outputStartPending;
    bool outputDrainPending;
    OSStatus converterResetError;
    OSStatus converterError;
    OSStatus inputConverterError;

    /* QEMU expects struct audsettings' sample rate. However, on macOS, some
     * devices won't support the sample rate that QEMU expects, so we need to
     * do sample rate conversion. We can do this with macOS's AudioConverter
     * api. The following fields hold audio conversion info for using that API.
     * This includes the converter object iself along with intermediate buffers
     * to hold results of audio conversion and to queue up input so that it
     * arrives at the converter in the appropriate size. */
    bool conversionNeeded;
    AudioConverterRef converter;

    uint32_t converterOutputFramesRequired;
    void* converterOutputBuffer;

    uint32_t converterInputFramesRequired;
    uint32_t converterInputFramesCopiedForNextConversion;
    uint32_t converterInputFramesPaddedForNextConversion;
    uint32_t converterInputFrameConsumedPos;
    uint32_t converterInputBufferSizeBytes;
    void* converterInputBuffer;

    /* We use a separate buffer here in the audio conversion callback because
     * if we pass |converterInputBuffer| directly to the callback, it's
     * possible we may edit the buffer while the callback is reading it. */
    void* converterInputBufferForAudioConversion;

    /* When doing sample rate conversion, we would like to reset the frame size
     * of the audio device object in a way that corresponds to the host
     * hardware's analog of QEMU's desired frame size, so that the audio
     * callback is called at a similar frequency to the case where we didn't do
     * sample rate conversion.  This depends on whether we are doing upsampling
     * or downsampling. For example, if we are downsampling to QEMU's data, we
     * increase |audioDeviceActualFrameSizeConsideringConversion| to be called
     * less frequently that it would had the host voice's framesize been set to
     * |audioDevicePropertyBufferFrameSize|. */
    uint32_t audioDeviceActualFrameSizeConsideringConversion;

    /* A link to the other side (if this was input, otherVoice refers to
     * output, and vice versa), along with a specifier for which is which  */
    struct coreaudioVoiceBase* otherVoice;
    bool aliased;
    bool hasAlias;
    bool playing;
    AudioObjectPropertyAddress
        formatChangeAddrs[COREAUDIO_MAX_FORMAT_CHANGE_LISTENERS];
    UInt32 formatChangeListenerCount;
    bool hasStereoRoutingListener;
    bool hasDefaultDeviceListener;
    bool callbackBufferLayoutLogged;
    bool callbackDeviceMismatchLogged;
    UInt32 stereoChannelLeft;
    UInt32 stereoChannelRight;
    bool hasPreferredStereoChannels;
    union {
        HWVoiceOut *out;
        HWVoiceIn *in;
    } hw;
    struct audsettings current_audio_setting;
} coreaudioVoiceBase;

typedef struct coreaudioVoiceOut {
    HWVoiceOut hw;
    coreaudioVoiceBase core;
} coreaudioVoiceOut;

typedef struct coreaudioVoiceIn {
    HWVoiceIn hw;
    coreaudioVoiceBase core;
} coreaudioVoiceIn;

typedef struct CoreaudioPcmStats {
    bool valid;
    UInt32 sampleCount;
    UInt32 nanCount;
    UInt32 infCount;
    float peakAbs;
    float maxDeltaAbs;
    float lastSample;
} CoreaudioPcmStats;

static coreaudioVoiceIn* sInputVoice = NULL;
static coreaudioVoiceOut* sOutputVoice = NULL;

static void coreaudio_reset_output_converter_state(coreaudioVoiceBase *core)
{
    core->converterInputFramesCopiedForNextConversion = 0;
    core->converterInputFramesPaddedForNextConversion = 0;
    core->converterInputFrameConsumedPos = 0;
    core->converterResetPending = false;
    core->converterResetError = kAudioHardwareNoError;
    core->converterError = kAudioHardwareNoError;
}

static void coreaudio_reset_output_runtime_state(coreaudioVoiceBase *core)
{
    if (!core || core->isInput) {
        return;
    }

    core->live = 0;
    core->decr = 0;
    core->pos = core->hw.out ? core->hw.out->rpos : core->pos;
    coreaudio_reset_output_converter_state(core);
    core->outputStartPending = false;
    core->outputDrainPending = false;
}

static int coreaudio_output_start_threshold(coreaudioVoiceBase *core)
{
    int threshold;

    if (!core || core->isInput) {
        return 0;
    }

    threshold = core->conversionNeeded ?
        core->converterInputFramesRequired :
        core->audioDevicePropertyBufferFrameSize;
    threshold *= 2;

    if (core->hw.out && threshold > core->hw.out->samples) {
        threshold = core->hw.out->samples;
    }

    return threshold > 0 ? threshold : 1;
}

/*
 * Mutex between QEMU callbacks and coreaudio callbacks.
 *
 * Note that coreaudio_fini_base() and coreaudio_handle_voice_change can be
 * invoked concurrently with the same core pointer. The problem is that
 * coreaudio_fini_base is invalidate the core pointer and its mutex. Even
 * though coreaudio_fini_base soon disables coreaudio_handle_voice_change
 * with the same core, the callbacks that were already scheduled by CoreAudio
 * cannot be cancelled. That synchronization cannot rely on the core->mutex.
 *
 * Thus, the synchronization between CoreAudio callbacks and coreaudio_fini_base
 * relies on another mutex that outlives the core pointer, which isn't freed by
 * coreaudio_fini_base, and the hash set of "core" pointers protected by the
 * "another mutex"
 *
 */
static pthread_mutex_t s_hashset_mutex;
static CoreAudioHashSet *s_active_core_pointers;
static void coreaudio_init_static_hashset()
{
    /* C will initialize this as 0, and QEMU coding style is against explicit
     * initialization of a static bool variable.
     */
    static bool initialized;
    if (!initialized) {
        initialized = true;
        s_active_core_pointers = NULL;
    }
    /*
     * this might have become NULL by coreaudio_audio_fini()
     */
    if (!s_active_core_pointers) {
        s_active_core_pointers = coreaudio_create_set();
    }
}

/**
 * g_auto(CoreaudioScopedStaticHashLock) lock = coreaudio_hashset_lock();
 * // will be destroyed on the control going beyond the scope
 */
typedef struct CoreaudioScopedStaticHashLock {
    bool locked;
} CoreaudioScopedStaticHashLock;
static CoreaudioScopedStaticHashLock coreaudio_hashset_lock()
{
    CoreaudioScopedStaticHashLock scoped_lock = { false };
    COREAUDIO_CHECK_MUTEX(pthread_mutex_lock(&s_hashset_mutex));
    scoped_lock.locked = true;
    return scoped_lock;
}

/* 实时回调不等待生命周期锁：设备切换期间静音或跳过采集。 */
static CoreaudioScopedStaticHashLock coreaudio_hashset_trylock(void)
{
    CoreaudioScopedStaticHashLock scoped_lock = { false };
    int err = pthread_mutex_trylock(&s_hashset_mutex);

    if (err == EBUSY) {
        return scoped_lock;
    }
    COREAUDIO_CHECK_MUTEX(err);
    scoped_lock.locked = true;
    return scoped_lock;
}
/*
 * do not call this directly!
 */
static void coreaudio_hashset_unlock_impl(CoreaudioScopedStaticHashLock *lock)
{
    COREAUDIO_ASSERT(lock);
    if (lock->locked) {
        COREAUDIO_CHECK_MUTEX(pthread_mutex_unlock(&s_hashset_mutex));
        lock->locked = false;
    }
}

G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC(CoreaudioScopedStaticHashLock, \
                                 coreaudio_hashset_unlock_impl);

// Set to true when atexit() is running.
static bool gIsAtExit = false;

static void coreaudio_atexit(void) {
    gIsAtExit = true;
}

static const char* audio_format_to_string(audfmt_e fmt) {
    switch (fmt) {
        case AUD_FMT_U8:
            return "AUD_FMT_U8";
        case AUD_FMT_S8:
            return "AUD_FMT_S8";
        case AUD_FMT_U16:
            return "AUD_FMT_U16";
        case AUD_FMT_S16:
            return "AUD_FMT_S16";
        case AUD_FMT_U32:
            return "AUD_FMT_U32";
        case AUD_FMT_S32:
            return "AUD_FMT_S32";
        default:
            coreaudio_log("%s: warning: unknown AUD format 0x%x\n",
                          __func__, (uint32_t)fmt);
            return "Unknown AUD format";
    }
}

#define COREAUDIO_FLAG_STRING_FORMAT_PIECE(flag,flagbit) (((flag) & (flagbit)) ? (#flagbit " | ") : "")

static const char* coreaudio_show_linear_pcm_flags(AudioFormatFlags flags) {
    static char linear_pcm_flags_buffer[4096];
    snprintf(linear_pcm_flags_buffer, sizeof(linear_pcm_flags_buffer),
            "%s%s%s%s%s%s%s%s%s%s%s%s%s%s%s%s%s%s%s%s%s%s",
            COREAUDIO_FLAG_STRING_FORMAT_PIECE(flags, kAudioFormatFlagIsFloat),
            COREAUDIO_FLAG_STRING_FORMAT_PIECE(flags, kAudioFormatFlagIsBigEndian),
            COREAUDIO_FLAG_STRING_FORMAT_PIECE(flags, kAudioFormatFlagIsSignedInteger),
            COREAUDIO_FLAG_STRING_FORMAT_PIECE(flags, kAudioFormatFlagIsPacked),
            COREAUDIO_FLAG_STRING_FORMAT_PIECE(flags, kAudioFormatFlagIsAlignedHigh),
            COREAUDIO_FLAG_STRING_FORMAT_PIECE(flags, kAudioFormatFlagIsNonInterleaved),
            COREAUDIO_FLAG_STRING_FORMAT_PIECE(flags, kAudioFormatFlagIsNonMixable),
            COREAUDIO_FLAG_STRING_FORMAT_PIECE(flags, kLinearPCMFormatFlagsSampleFractionShift),
            COREAUDIO_FLAG_STRING_FORMAT_PIECE(flags, kLinearPCMFormatFlagsSampleFractionMask),
            COREAUDIO_FLAG_STRING_FORMAT_PIECE(flags, kAudioFormatFlagsAreAllClear),
            COREAUDIO_FLAG_STRING_FORMAT_PIECE(flags, kLinearPCMFormatFlagIsFloat),
            COREAUDIO_FLAG_STRING_FORMAT_PIECE(flags, kLinearPCMFormatFlagIsBigEndian),
            COREAUDIO_FLAG_STRING_FORMAT_PIECE(flags, kLinearPCMFormatFlagIsSignedInteger),
            COREAUDIO_FLAG_STRING_FORMAT_PIECE(flags, kLinearPCMFormatFlagIsPacked),
            COREAUDIO_FLAG_STRING_FORMAT_PIECE(flags, kLinearPCMFormatFlagIsAlignedHigh),
            COREAUDIO_FLAG_STRING_FORMAT_PIECE(flags, kLinearPCMFormatFlagIsNonInterleaved),
            COREAUDIO_FLAG_STRING_FORMAT_PIECE(flags, kLinearPCMFormatFlagIsNonMixable),
            COREAUDIO_FLAG_STRING_FORMAT_PIECE(flags, kLinearPCMFormatFlagsAreAllClear),
            COREAUDIO_FLAG_STRING_FORMAT_PIECE(flags, kAppleLosslessFormatFlag_16BitSourceData),
            COREAUDIO_FLAG_STRING_FORMAT_PIECE(flags, kAppleLosslessFormatFlag_20BitSourceData),
            COREAUDIO_FLAG_STRING_FORMAT_PIECE(flags, kAppleLosslessFormatFlag_24BitSourceData),
            COREAUDIO_FLAG_STRING_FORMAT_PIECE(flags, kAppleLosslessFormatFlag_32BitSourceData));

    return linear_pcm_flags_buffer;
}

static const char* coreaudio_get_format_name_from_id(AudioFormatID formatId) {
    switch (formatId) {
        case kAudioFormatLinearPCM:
            return "kAudioFormatLinearPCM";
        case kAudioFormatAC3:
            return "kAudioFormatACe";
        case kAudioFormat60958AC3:
            return "kAudioFormat60958AC3";
        case kAudioFormatAppleIMA4:
            return "kAudioFormatAppleIMA4";
        case kAudioFormatMPEG4CELP:
            return "kAudioFormatMPEG4CELP";
        case kAudioFormatMPEG4HVXC:
            return "kAudioFormatMPEG4HVXC";
        case kAudioFormatMPEG4TwinVQ:
            return "kAudioFormatMPEG4TwinVQ";
        case kAudioFormatMACE3:
            return "kAudioFormatMACE3";
        case kAudioFormatMACE6:
            return "kAudioFormatMACE6";
        case kAudioFormatULaw:
            return "kAudioFormatULaw";
        case kAudioFormatALaw:
            return "kAudioFormatALaw";
        case kAudioFormatQDesign:
            return "kAudioFormatQDesign";
        case kAudioFormatQDesign2:
            return "kAudioFormatQDesign2";
        case kAudioFormatQUALCOMM:
            return "kAudioFormatQUALCOMM";
        case kAudioFormatMPEGLayer1:
            return "kAudioFormatMPEGLayer1";
        case kAudioFormatMPEGLayer2:
            return "kAudioFormatMPEGLayer2";
        case kAudioFormatMPEGLayer3:
            return "kAudioFormatMPEGLayer3";
        case kAudioFormatTimeCode:
            return "kAudioFormatTimeCode";
        case kAudioFormatMIDIStream:
            return "kAudioFormatMIDIStream";
        case kAudioFormatParameterValueStream:
            return "kAudioFormatParameterValueStream";
        case kAudioFormatAppleLossless:
            return "kAudioFormatAppleLossless";
        case kAudioFormatMPEG4AAC_HE:
            return "kAudioFormatMPEG4AAC_HE";
        case kAudioFormatMPEG4AAC_LD:
            return "kAudioFormatMPEG4AAC_LD";
        case kAudioFormatMPEG4AAC_ELD_SBR:
            return "kAudioFormatMPEG4AAC_ELD_SBR";
        case kAudioFormatMPEG4AAC_HE_V2:
            return "kAudioFormatMPEG4AAC_HE_V2";
        case kAudioFormatMPEG4AAC_Spatial:
            return "kAudioFormatMPEG4AAC_Spatial";
        case kAudioFormatAMR:
            return "kAudioFormatAMR";
        case kAudioFormatAudible:
            return "kAudioFormatAMR";
        case kAudioFormatDVIIntelIMA:
            return "kAudioFormatDVIIntelIMA";
        case kAudioFormatMicrosoftGSM:
            return "kAudioFormatMicrosoftGSM";
        case kAudioFormatAES3:
            return "kAudioFormatAES3";
        case kAudioFormatAMR_WB:
            return "kAudioFormatAMR_WB";
        case kAudioFormatEnhancedAC3:
            return "kAudioFormatEnhancedAC3";
        case kAudioFormatMPEG4AAC_ELD_V2:
            return "kAudioFormatMPEG4AAC_ELD_V2";
        case kAudioFormatFLAC:
            return "kAudioFormatFLAC";
        case kAudioFormatMPEGD_USAC:
            return "kAudioFormatMPEGD_USAC";
        case kAudioFormatOpus:
            return "kAudioFormatOpus";
        default:
            coreaudio_log("%s: warning: unknown audio format id 0x%x\n",
                          __func__, formatId);
            return "Unknown audio format";
    }
}

static void coreaudio_fourcc_to_string(uint32_t value, char out[5])
{
    int i;

    for (i = 0; i < 4; ++i) {
        unsigned char ch = (value >> (24 - i * 8)) & 0xff;
        out[i] = ch >= 32 && ch <= 126 ? ch : '.';
    }
    out[4] = '\0';
}

static OSStatus coreaudio_get_cfstring_property(
    AudioObjectID object,
    AudioObjectPropertySelector selector,
    char *buffer,
    size_t buffer_size)
{
    AudioObjectPropertyAddress addr = {
        selector,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMasterOrMain
    };
    CFStringRef value = NULL;
    UInt32 size = sizeof(value);
    OSStatus status;

    if (!buffer || !buffer_size) {
        return kAudioHardwareIllegalOperationError;
    }
    buffer[0] = '\0';

    status = AudioObjectGetPropertyData(
        object, &addr, 0, NULL, &size, &value);
    if (status != kAudioHardwareNoError) {
        return status;
    }
    if (!value ||
        !CFStringGetCString(value, buffer, buffer_size,
                            kCFStringEncodingUTF8)) {
        if (value) {
            CFRelease(value);
        }
        return kAudioHardwareUnspecifiedError;
    }

    CFRelease(value);
    return kAudioHardwareNoError;
}

static void coreaudio_log_device_identity(
    AudioDeviceID device,
    Boolean is_input,
    const char *phase)
{
    AudioObjectPropertyAddress transport_addr = {
        kAudioDevicePropertyTransportType,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMasterOrMain
    };
    char name[256];
    char uid[256];
    char transport_fourcc[5];
    UInt32 transport = 0;
    UInt32 size = sizeof(transport);
    OSStatus name_status;
    OSStatus uid_status;
    OSStatus transport_status;

    name_status = coreaudio_get_cfstring_property(
        device, kAudioDevicePropertyDeviceNameCFString, name, sizeof(name));
    uid_status = coreaudio_get_cfstring_property(
        device, kAudioDevicePropertyDeviceUID, uid, sizeof(uid));
    transport_status = AudioObjectGetPropertyData(
        device, &transport_addr, 0, NULL, &size, &transport);
    coreaudio_fourcc_to_string(transport, transport_fourcc);

    coreaudio_log(
        "device identity phase=%s io=%s id=%" PRIu32
        " name=\"%s\" name_status=%" PRId32
        " uid=\"%s\" uid_status=%" PRId32
        " transport=0x%08" PRIx32 "('%s') transport_status=%" PRId32 "\n",
        phase ? phase : "unknown",
        is_input ? "input" : "output",
        (uint32_t)device,
        name_status == kAudioHardwareNoError ? name : "<unavailable>",
        (int32_t)name_status,
        uid_status == kAudioHardwareNoError ? uid : "<unavailable>",
        (int32_t)uid_status,
        (uint32_t)transport,
        transport_fourcc,
        (int32_t)transport_status);
}

static void coreaudio_log_stream_format(
    AudioDeviceID device,
    Boolean is_input,
    const char *phase,
    const AudioStreamBasicDescription *format)
{
    char format_fourcc[5];

    if (!format) {
        return;
    }

    coreaudio_fourcc_to_string(format->mFormatID, format_fourcc);
    coreaudio_log(
        "stream format phase=%s io=%s device=%" PRIu32
        " rate=%.2f format=0x%08" PRIx32 "('%s') flags=0x%08" PRIx32
        " channels=%" PRIu32 " bits=%" PRIu32
        " bytes_per_frame=%" PRIu32 " bytes_per_packet=%" PRIu32
        " frames_per_packet=%" PRIu32 " interleaved=%d\n",
        phase ? phase : "unknown",
        is_input ? "input" : "output",
        (uint32_t)device,
        format->mSampleRate,
        (uint32_t)format->mFormatID,
        format_fourcc,
        (uint32_t)format->mFormatFlags,
        format->mChannelsPerFrame,
        format->mBitsPerChannel,
        format->mBytesPerFrame,
        format->mBytesPerPacket,
        format->mFramesPerPacket,
        !(format->mFormatFlags & kAudioFormatFlagIsNonInterleaved));
}

static void coreaudio_update_preferred_stereo_channels(
    struct coreaudioVoiceBase *core,
    const char *phase)
{
    AudioObjectPropertyAddress addr = {
        kAudioDevicePropertyPreferredChannelsForStereo,
        core->isInput ? kAudioDevicePropertyScopeInput :
                        kAudioDevicePropertyScopeOutput,
        kAudioObjectPropertyElementMasterOrMain
    };
    UInt32 raw_channels[2] = { 0, 0 };
    UInt32 size = sizeof(raw_channels);
    UInt32 channel_count = core->hwBasicDescription.mChannelsPerFrame;
    const char *reason = "accepted";
    OSStatus status;

    core->stereoChannelLeft = 0;
    core->stereoChannelRight = channel_count > 1 ? 1 : 0;
    core->hasPreferredStereoChannels = false;

    status = AudioObjectGetPropertyData(
        core->deviceID, &addr, 0, NULL, &size, raw_channels);
    if (status != kAudioHardwareNoError) {
        reason = "property-query-failed";
    } else if (size != sizeof(raw_channels)) {
        reason = "property-size-mismatch";
    } else if (!raw_channels[0] || !raw_channels[1] ||
               raw_channels[0] > channel_count ||
               raw_channels[1] > channel_count) {
        reason = "channel-out-of-range";
    } else if (channel_count > 1 &&
               raw_channels[0] == raw_channels[1]) {
        reason = "duplicate-stereo-channels";
    } else {
        core->stereoChannelLeft = raw_channels[0] - 1;
        core->stereoChannelRight = raw_channels[1] - 1;
        core->hasPreferredStereoChannels = true;
    }

    coreaudio_log(
        "stereo routing phase=%s io=%s device=%" PRIu32
        " hardware_channels=%" PRIu32
        " raw_left=%" PRIu32 " raw_right=%" PRIu32
        " effective_left=%" PRIu32 " effective_right=%" PRIu32
        " source=%s reason=%s status=%" PRId32
        " property_size=%" PRIu32 "\n",
        phase ? phase : "unknown",
        core->isInput ? "input" : "output",
        (uint32_t)core->deviceID,
        channel_count,
        raw_channels[0],
        raw_channels[1],
        core->stereoChannelLeft + 1,
        core->stereoChannelRight + 1,
        core->hasPreferredStereoChannels ? "device-property" : "fallback",
        reason,
        (int32_t)status,
        size);
}

static void coreaudio_log_stream_configuration(
    AudioDeviceID device,
    Boolean is_input,
    const char *phase)
{
    AudioObjectPropertyAddress addr = {
        kAudioDevicePropertyStreamConfiguration,
        is_input ? kAudioDevicePropertyScopeInput :
                   kAudioDevicePropertyScopeOutput,
        kAudioObjectPropertyElementMasterOrMain
    };
    AudioBufferList *buffers;
    AudioObjectPropertyAddress stereo_addr = {
        kAudioDevicePropertyPreferredChannelsForStereo,
        is_input ? kAudioDevicePropertyScopeInput :
                   kAudioDevicePropertyScopeOutput,
        kAudioObjectPropertyElementMasterOrMain
    };
    UInt32 stereo_channels[2] = { 0, 0 };
    UInt32 stereo_size = sizeof(stereo_channels);
    UInt32 size = 0;
    UInt32 i;
    OSStatus status;
    OSStatus stereo_status;

    stereo_status = AudioObjectGetPropertyData(
        device, &stereo_addr, 0, NULL, &stereo_size, stereo_channels);
    coreaudio_log(
        "preferred stereo channels phase=%s io=%s device=%" PRIu32
        " left=%" PRIu32 " right=%" PRIu32 " status=%" PRId32 "\n",
        phase ? phase : "unknown",
        is_input ? "input" : "output",
        (uint32_t)device,
        stereo_channels[0],
        stereo_channels[1],
        (int32_t)stereo_status);

    status = AudioObjectGetPropertyDataSize(
        device, &addr, 0, NULL, &size);
    if (status != kAudioHardwareNoError || !size) {
        coreaudio_log(
            "stream configuration phase=%s io=%s device=%" PRIu32
            " query_status=%" PRId32 " size=%" PRIu32 "\n",
            phase ? phase : "unknown",
            is_input ? "input" : "output",
            (uint32_t)device,
            (int32_t)status,
            size);
        return;
    }

    buffers = malloc(size);
    if (!buffers) {
        coreaudio_log(
            "stream configuration phase=%s io=%s device=%" PRIu32
            " allocation_failed size=%" PRIu32 "\n",
            phase ? phase : "unknown",
            is_input ? "input" : "output",
            (uint32_t)device,
            size);
        return;
    }

    status = AudioObjectGetPropertyData(
        device, &addr, 0, NULL, &size, buffers);
    if (status != kAudioHardwareNoError) {
        coreaudio_log(
            "stream configuration phase=%s io=%s device=%" PRIu32
            " read_status=%" PRId32 " size=%" PRIu32 "\n",
            phase ? phase : "unknown",
            is_input ? "input" : "output",
            (uint32_t)device,
            (int32_t)status,
            size);
        free(buffers);
        return;
    }

    coreaudio_log(
        "stream configuration phase=%s io=%s device=%" PRIu32
        " buffers=%" PRIu32 " property_size=%" PRIu32 "\n",
        phase ? phase : "unknown",
        is_input ? "input" : "output",
        (uint32_t)device,
        buffers->mNumberBuffers,
        size);
    for (i = 0; i < buffers->mNumberBuffers; ++i) {
        coreaudio_log(
            "stream configuration buffer=%" PRIu32
            " channels=%" PRIu32 " bytes=%" PRIu32 "\n",
            i,
            buffers->mBuffers[i].mNumberChannels,
            buffers->mBuffers[i].mDataByteSize);
    }
    free(buffers);
}

static void coreaudio_log_callback_buffer_layout(
    struct coreaudioVoiceBase *core,
    AudioDeviceID callback_device,
    const AudioBufferList *buffers)
{
    UInt32 i;

    if (!core || !buffers || core->callbackBufferLayoutLogged) {
        return;
    }

    core->callbackBufferLayoutLogged = true;
    coreaudio_log(
        "callback buffer layout io=%s device=%" PRIu32
        " callback_device=%" PRIu32
        " buffers=%" PRIu32 " configured_channels=%" PRIu32
        " configured_bytes_per_frame=%" PRIu32
        " stereo_left=%" PRIu32 " stereo_right=%" PRIu32
        " stereo_source=%s\n",
        core->isInput ? "input" : "output",
        (uint32_t)core->deviceID,
        (uint32_t)callback_device,
        buffers->mNumberBuffers,
        core->hwBasicDescription.mChannelsPerFrame,
        core->hwBasicDescription.mBytesPerFrame,
        core->stereoChannelLeft + 1,
        core->stereoChannelRight + 1,
        core->hasPreferredStereoChannels ? "device-property" : "fallback");
    for (i = 0; i < buffers->mNumberBuffers; ++i) {
        coreaudio_log(
            "callback buffer=%" PRIu32 " channels=%" PRIu32
            " bytes=%" PRIu32 " data=%p\n",
            i,
            buffers->mBuffers[i].mNumberChannels,
            buffers->mBuffers[i].mDataByteSize,
            buffers->mBuffers[i].mData);
    }
    if (buffers->mNumberBuffers != 1 ||
        !buffers->mNumberBuffers ||
        buffers->mBuffers[0].mNumberChannels !=
            core->hwBasicDescription.mChannelsPerFrame) {
        coreaudio_log(
            "callback layout unsupported io=%s device=%" PRIu32
            " reason=buffer-layout-mismatch expected_buffers=1"
            " expected_channels=%" PRIu32 "\n",
            core->isInput ? "input" : "output",
            (uint32_t)core->deviceID,
            core->hwBasicDescription.mChannelsPerFrame);
    }
}

static bool coreaudio_callback_device_matches(
    struct coreaudioVoiceBase *core,
    AudioDeviceID callback_device)
{
    if (callback_device == core->deviceID) {
        return true;
    }
    if (!core->callbackDeviceMismatchLogged) {
        core->callbackDeviceMismatchLogged = true;
        coreaudio_log(
            "callback device mismatch io=%s configured_device=%" PRIu32
            " callback_device=%" PRIu32 " action=drop\n",
            core->isInput ? "input" : "output",
            (uint32_t)core->deviceID,
            (uint32_t)callback_device);
    }
    return false;
}

#if MAC_OS_X_VERSION_MAX_ALLOWED >= MAC_OS_X_VERSION_10_6
/* The APIs used here only become available from 10.6 */

void coreaudio_print_device_name(AudioDeviceID device) {
    UInt32 size;
    CFStringRef deviceName;
    CFIndex deviceNameLen, deviceNameBufferSize;
    OSStatus res;
    bool deviceNameValid;
    char* deviceNameBuf;

    AudioObjectPropertyAddress addr = {
        kAudioDevicePropertyDeviceNameCFString, kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMasterOrMain
    };

    size = sizeof(deviceName);
    res = AudioObjectGetPropertyData(device,
                                     &addr, 0, 0, &size, &deviceName);

    if (res != kAudioHardwareNoError) return;

    // Use a malloced temp array for the device name, so we
    // don't take chances on stack space / buffer overflow.

    deviceNameLen = CFStringGetLength(deviceName);
    deviceNameBufferSize =
        CFStringGetMaximumSizeForEncoding(deviceNameLen,
                                          kCFStringEncodingUTF8) + 1;

    deviceNameBuf = (char *)malloc(deviceNameBufferSize);

    if (!deviceNameBuf) return;

    memset(deviceNameBuf, 0x0, deviceNameBufferSize);

    deviceNameValid =
        CFStringGetCString(deviceName, deviceNameBuf,
                           deviceNameBufferSize, kCFStringEncodingUTF8);

    if (deviceNameValid) {
        D("CoreAudio device name: %s", deviceNameBuf);
    }

    free(deviceNameBuf);
}

static OSStatus coreaudio_get_voice(AudioDeviceID *id, Boolean isInput)
{
    UInt32 size, numDevices, numStreams;
    UInt32 transportType;
    OSStatus res, transportTypeQueryRes, currentQueryResult;
    AudioDeviceID* allDevices;

    // Select the default input or output device

    size = sizeof(*id);
    AudioObjectPropertyAddress addr = {
        isInput ? kAudioHardwarePropertyDefaultInputDevice :
                  kAudioHardwarePropertyDefaultOutputDevice,
        kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMasterOrMain
    };

    res =
        AudioObjectGetPropertyData(kAudioObjectSystemObject,
                                   &addr,
                                   0,
                                   NULL,
                                   &size,
                                   id);

    // We're going to be using hardcoded return values later on, so if this is
    // anything other than 'no error', return that right away.
    if (res != kAudioHardwareNoError) return res;

    // Bluetooth audio inputs should not be activated since they cause an
    // unexpected drop in audio output quality. Protect users from this nasty
    // surprise by avoiding such audio inputs.

    // Check if this audio device is bluetooth. If not, just go with that
    // default audio device.

    addr.mSelector = kAudioDevicePropertyTransportType;
    transportType = 0;
    size = sizeof(UInt32);
    transportTypeQueryRes =
        AudioObjectGetPropertyData(*id, &addr, 0, 0, &size, &transportType);

    // For now, re-enable Bluetooth audio devices.
    // TODO: Figure out what to do w/ the sample rate degradation.
    goto defaultExit;

    // Can't query the transport type, just go with the previous behavior.
    // Or, the audio device is not Bluetooth.
    if (transportTypeQueryRes != kAudioHardwareNoError ||
        (transportType != kAudioDeviceTransportTypeBluetooth &&
         transportType != kAudioDeviceTransportTypeBluetoothLE)) {
        goto defaultExit;
    }

    // At this point, *id is a Bluetooth audio device. Avoid at all costs.

    D("Warning: Bluetooth is currently "
      "the default audio device. "
      "This will degrade audio output quality. "
      "Attempting to find and use "
      "an alternative non-Bluetooth audio device...");

    // Try to find a different audio device and fail with no audio
    // devices if it cannot be found.
    *id = 0;
    res = -1;

    // Obtain the number and IDs of all audio devices
    addr.mSelector = kAudioHardwarePropertyDevices;
    currentQueryResult =
        AudioObjectGetPropertyDataSize(kAudioObjectSystemObject,
                                       &addr, 0, NULL, &size);

    // Can't query number of audio devices, error out.
    if (currentQueryResult != kAudioHardwareNoError) goto bluetoothFail;

    // Alloc temp array for the devices.

    numDevices = size / sizeof(AudioDeviceID);

    allDevices = (AudioDeviceID*)malloc(size);
    currentQueryResult =
        AudioObjectGetPropertyData(kAudioObjectSystemObject,
                                   &addr, 0, NULL, &size, allDevices);

    // Can't query device IDs, error out.
    if (currentQueryResult != kAudioHardwareNoError) goto freeDevicesBluetoothFail;

    for (UInt32 i = 0; i < numDevices; i++) {
        size = 4;
        addr.mSelector = kAudioDevicePropertyTransportType;
        currentQueryResult =
            AudioObjectGetPropertyData(allDevices[i],
                                       &addr, 0, 0, &size, &transportType);
        if (currentQueryResult != kAudioHardwareNoError) continue;

        if (isInput) {
            addr.mScope = kAudioDevicePropertyScopeInput;
        } else {
            addr.mScope = kAudioDevicePropertyScopeOutput;
        }

        addr.mSelector = kAudioDevicePropertyStreams;
        currentQueryResult =
            AudioObjectGetPropertyDataSize(allDevices[i],
                                           &addr, 0, NULL, &size);
        if (currentQueryResult != kAudioHardwareNoError) continue;

        numStreams = size / sizeof(AudioStreamID);

        // Skip devices with no streams of the desired type.
        if (numStreams == 0) continue;

        switch (transportType) {
        case kAudioDeviceTransportTypeBluetooth:
        case kAudioDeviceTransportTypeBluetoothLE:
            // Is bluetooth, continue to avoid.
            break;
        default:
            // A valid non-bluetooth device. Use it.
            D("Success: Found alternative non-bluetooth audio device.");
            *id = allDevices[i];
            // Print its name if possible.
            coreaudio_print_device_name(allDevices[i]);
            // Early out, we got what we came for.
            goto freeDevicesBluetoothSuccess;
        }
    }

// Failure cleanup path.
freeDevicesBluetoothFail:
    free(allDevices);
bluetoothFail:
    coreaudio_log(
            "Failure: No non-bluetooth audio devices available, deactivating audio. "
            "Consider using an analog or USB sound device.\n");
    return -1;
// Success cleanup path.
freeDevicesBluetoothSuccess:
    free(allDevices);
defaultExit:
    return kAudioHardwareNoError;
}

static OSStatus coreaudio_get_framesizerange(AudioDeviceID id,
                                             AudioValueRange *framerange,
                                             Boolean isInput)
{
    UInt32 size = sizeof(*framerange);
    AudioObjectPropertyAddress addr = {
        kAudioDevicePropertyBufferFrameSizeRange,
        isInput ? kAudioDevicePropertyScopeInput :
                  kAudioDevicePropertyScopeOutput,
        kAudioObjectPropertyElementMasterOrMain
    };

    return AudioObjectGetPropertyData(id,
                                      &addr,
                                      0,
                                      NULL,
                                      &size,
                                      framerange);
}

static OSStatus coreaudio_get_framesize(AudioDeviceID id,
                                        UInt32 *framesize,
                                        Boolean isInput)
{
    UInt32 size = sizeof(*framesize);
    AudioObjectPropertyAddress addr = {
        kAudioDevicePropertyBufferFrameSize,
        isInput ? kAudioDevicePropertyScopeInput :
                  kAudioDevicePropertyScopeOutput,
        kAudioObjectPropertyElementMasterOrMain
    };

    return AudioObjectGetPropertyData(id,
                                      &addr,
                                      0,
                                      NULL,
                                      &size,
                                      framesize);
}

static OSStatus coreaudio_set_framesize(AudioDeviceID id,
                                        UInt32 *framesize,
                                        Boolean isInput)
{
    UInt32 size = sizeof(*framesize);
    AudioObjectPropertyAddress addr = {
        kAudioDevicePropertyBufferFrameSize,
        isInput ? kAudioDevicePropertyScopeInput :
                  kAudioDevicePropertyScopeOutput,
        kAudioObjectPropertyElementMasterOrMain
    };

    return AudioObjectSetPropertyData(id,
                                      &addr,
                                      0,
                                      NULL,
                                      size,
                                      framesize);
}

static OSStatus coreaudio_get_streamformat(AudioDeviceID id,
                                           AudioStreamBasicDescription *d,
                                           Boolean isInput)
{
    UInt32 size = sizeof(*d);
    AudioObjectPropertyAddress addr = {
        kAudioDevicePropertyStreamFormat,
        isInput ? kAudioDevicePropertyScopeInput :
                  kAudioDevicePropertyScopeOutput,
        kAudioObjectPropertyElementMasterOrMain
    };

    return AudioObjectGetPropertyData(id,
                                      &addr,
                                      0,
                                      NULL,
                                      &size,
                                      d);
}

static OSStatus coreaudio_set_streamformat(AudioDeviceID id,
                                           AudioStreamBasicDescription *d,
                                           Boolean isInput)
{
    UInt32 size = sizeof(*d);
    AudioObjectPropertyAddress addr = {
        kAudioDevicePropertyStreamFormat,
        isInput ? kAudioDevicePropertyScopeInput :
                  kAudioDevicePropertyScopeOutput,
        kAudioObjectPropertyElementMasterOrMain
    };

    return AudioObjectSetPropertyData(id,
                                      &addr,
                                      0,
                                      NULL,
                                      size,
                                      d);
}

static OSStatus coreaudio_get_isrunning(AudioDeviceID id,
                                        UInt32 *result,
                                        Boolean isInput)
{
    UInt32 size = sizeof(*result);
    AudioObjectPropertyAddress addr = {
        kAudioDevicePropertyDeviceIsRunning,
        isInput ? kAudioDevicePropertyScopeInput :
                  kAudioDevicePropertyScopeOutput,
        kAudioObjectPropertyElementMasterOrMain
    };

    return AudioObjectGetPropertyData(id,
                                      &addr,
                                      0,
                                      NULL,
                                      &size,
                                      result);
}
#else
/* Legacy versions of functions using deprecated APIs */

static OSStatus coreaudio_get_voice(AudioDeviceID *id, Boolean isInput)
{
    UInt32 size = sizeof(*id);

    return AudioHardwareGetProperty(
        isInput ? kAudioHardwarePropertyDefaultInputDevice
                : kAudioHardwarePropertyDefaultOutputDevice,
        &size,
        id);
}

static OSStatus coreaudio_get_framesizerange(AudioDeviceID id,
                                             AudioValueRange *framerange,
                                             Boolean isInput)
{
    UInt32 size = sizeof(*framerange);

    return AudioDeviceGetProperty(
        id,
        0,
        isInput,
        kAudioDevicePropertyBufferFrameSizeRange,
        &size,
        framerange);
}

static OSStatus coreaudio_get_framesize(AudioDeviceID id,
                                        UInt32 *framesize,
                                        Boolean isInput)
{
    UInt32 size = sizeof(*framesize);

    return AudioDeviceGetProperty(
        id,
        0,
        isInput,
        kAudioDevicePropertyBufferFrameSize,
        &size,
        framesize);
}

static OSStatus coreaudio_set_framesize(AudioDeviceID id,
                                        UInt32 *framesize,
                                        Boolean isInput)
{
    UInt32 size = sizeof(*framesize);

    return AudioDeviceSetProperty(
        id,
        NULL,
        0,
        isInput,
        kAudioDevicePropertyBufferFrameSize,
        size,
        framesize);
}

static OSStatus coreaudio_get_streamformat(AudioDeviceID id,
                                           AudioStreamBasicDescription *d,
                                           Boolean isInput)
{
    UInt32 size = sizeof(*d);

    return AudioDeviceGetProperty(
        id,
        0,
        isInput,
        kAudioDevicePropertyStreamFormat,
        &size,
        d);
}

static OSStatus coreaudio_set_streamformat(AudioDeviceID id,
                                           AudioStreamBasicDescription *d,
                                           Boolean isInput)
{
    UInt32 size = sizeof(*d);

    return AudioDeviceSetProperty(
        id,
        0,
        0,
        isInput,
        kAudioDevicePropertyStreamFormat,
        size,
        d);
}

static OSStatus coreaudio_get_isrunning(AudioDeviceID id,
                                        UInt32 *result,
                                        Boolean isInput)
{
    UInt32 size = sizeof(*result);

    return AudioDeviceGetProperty(
        id,
        0,
        isInput,
        kAudioDevicePropertyDeviceIsRunning,
        &size,
        result);
}
#endif

static void coreaudio_logstatus (OSStatus status)
{
    const char *str = "unknown";
    char status_fourcc[5];

    switch(status) {
    case kAudioHardwareNoError:
        str = "kAudioHardwareNoError";
        break;

    case kAudioHardwareNotRunningError:
        str = "kAudioHardwareNotRunningError";
        break;

    case kAudioHardwareUnspecifiedError:
        str = "kAudioHardwareUnspecifiedError";
        break;

    case kAudioHardwareUnknownPropertyError:
        str = "kAudioHardwareUnknownPropertyError";
        break;

    case kAudioHardwareBadPropertySizeError:
        str = "kAudioHardwareBadPropertySizeError";
        break;

    case kAudioHardwareIllegalOperationError:
        str = "kAudioHardwareIllegalOperationError";
        break;

    case kAudioHardwareBadDeviceError:
        str = "kAudioHardwareBadDeviceError";
        break;

    case kAudioHardwareBadStreamError:
        str = "kAudioHardwareBadStreamError";
        break;

    case kAudioHardwareUnsupportedOperationError:
        str = "kAudioHardwareUnsupportedOperationError";
        break;

    case kAudioDeviceUnsupportedFormatError:
        str = "kAudioDeviceUnsupportedFormatError";
        break;

    case kAudioDevicePermissionsError:
        str = "kAudioDevicePermissionsError";
        break;

    default:
        break;
    }

    coreaudio_fourcc_to_string((uint32_t)status, status_fourcc);
    coreaudio_log(
        "Reason: %s status=%" PRId32 " hex=0x%08" PRIx32
        " fourcc='%s'\n",
        str,
        (int32_t)status,
        (uint32_t)status,
        status_fourcc);
}

static void GCC_FMT_ATTR (2, 3) coreaudio_logerr (
    OSStatus status,
    const char *fmt,
    ...
    )
{
    va_list ap;

    va_start (ap, fmt);
    coreaudio_vlog(fmt, ap);
    va_end (ap);

    coreaudio_logstatus (status);
}

static void GCC_FMT_ATTR (3, 4) coreaudio_logerr2 (
    OSStatus status,
    const char *typ,
    const char *fmt,
    ...
    )
{
    va_list ap;
    va_list coreaudio_ap;

    coreaudio_log( "Could not initialize %s\n", typ);

    va_start (ap, fmt);
    va_copy(coreaudio_ap, ap);
    coreaudio_vlog(fmt, coreaudio_ap);
    va_end(coreaudio_ap);
    AUD_vlog (AUDIO_CAP, fmt, ap);
    va_end (ap);

    coreaudio_logstatus (status);
}

static inline UInt32 isPlaying (AudioDeviceID deviceID, Boolean isInput)
{
    OSStatus status;
    UInt32 result = 0;
    status = coreaudio_get_isrunning(deviceID, &result, isInput);
    if (status != kAudioHardwareNoError) {
        coreaudio_logerr(status,
                         "Could not determine whether Device is playing\n");
    }
    return result;
}

static int coreaudio_lock (coreaudioVoiceBase *core, const char *fn_name)
{
    int err;

    err = pthread_mutex_lock (&core->mutex);
    if (err) {
        dolog ("Could not lock voice for %s\nReason: %s\n",
               fn_name, strerror (err));
        return -1;
    }
    return 0;
}

static int coreaudio_unlock (coreaudioVoiceBase *core, const char *fn_name)
{
    int err;

    err = pthread_mutex_unlock (&core->mutex);
    if (err) {
        dolog ("Could not unlock voice for %s\nReason: %s\n",
               fn_name, strerror (err));
        return -1;
    }
    return 0;
}

/**
 * std::scoped_lock<std::mutex>-like struct
 *
 * {   // some scope
 *     g_auto(CoreAudioScopedLock) lock;
 *     coreaudio_scoped_lock(&lock, core);
 *     // will be unlocked automatically
 * }
 */
typedef struct CoreAudioScopedLock_ {
    coreaudioVoiceBase *core_;
    Boolean locked_;
    const char *owner_func_;
} CoreAudioScopedLock;

/**
 * Do not call this function directly!
 *
 * The function acquires core->mutex, and if successful, initializes the
 * CoreAudioScopedLock object, *scoped_lock. scoped_lock must be verified to
 * point to valid, non-null object
 *
 * The function is a hidden implementation of coreaudio_scoped_lock().
 * It is only coreaudio_scoped_lock() that is supposed to be directly invoked.
 */
static void coreaudio_scoped_lock_impl(CoreAudioScopedLock *scoped_lock,
                                       coreaudioVoiceBase *core,
                                       const char *fn_name)
{
    int err = 0;
    COREAUDIO_ASSERT(scoped_lock);
    COREAUDIO_ASSERT(core);
    COREAUDIO_ASSERT(fn_name);
    err = coreaudio_lock(core, fn_name);
    assert(err == 0 && "Failed to lock the mutex even after blocking wait");
    scoped_lock->core_ = core;
    scoped_lock->locked_ = true;
    scoped_lock->owner_func_ = fn_name;
    return true;
}
#define coreaudio_scoped_lock(scoped_lock, core) \
    coreaudio_scoped_lock_impl(scoped_lock, core, __func__)

/*
 * Do not call this function directly! This is an automatic clean up function
 * for CoreAudioScopedLock.
 */
static void coreaudio_scoped_unlock(CoreAudioScopedLock *scoped_lock)
{
    int err = 0;
    if (!scoped_lock || !scoped_lock->core_) {
        return;
    }
    assert(scoped_lock->locked_ && "Trying to unlock an unlocked mutex");
    err = coreaudio_unlock(scoped_lock->core_, scoped_lock->owner_func_);
    assert(err == 0 && "mutext is held by this thread but failed to unlock.");
    scoped_lock->owner_func_ = NULL;
    scoped_lock->core_ = NULL;
    scoped_lock->locked_ = false;
}

static int64_t coreaudio_record_output_callback_delta_ns(
    coreaudioVoiceBase *core,
    int64_t now_ns)
{
    int64_t delta_ns = -1;

    if (!core) {
        return -1;
    }

    if (core->lastOutputCallbackNs) {
        delta_ns = now_ns - core->lastOutputCallbackNs;
    }
    core->lastOutputCallbackNs = now_ns;

    return delta_ns;
}

static void coreaudio_silence_output_buffers(AudioBufferList *out_output_data)
{
    UInt32 i;

    if (!out_output_data) {
        return;
    }

    for (i = 0; i < out_output_data->mNumberBuffers; ++i) {
        void *data = out_output_data->mBuffers[i].mData;
        UInt32 size = out_output_data->mBuffers[i].mDataByteSize;

        if (data && size) {
            memset(data, 0, size);
        }
    }
}

static const char *coreaudio_property_selector_to_string(
    AudioObjectPropertySelector selector)
{
    switch (selector) {
    case kAudioDevicePropertyStreamFormat:
        return "stream-format";
    case kAudioDevicePropertyNominalSampleRate:
        return "nominal-sample-rate";
    case kAudioDevicePropertyStreamConfiguration:
        return "stream-configuration";
    case kAudioDevicePropertyPreferredChannelsForStereo:
        return "preferred-stereo-channels";
    case kAudioHardwarePropertyDefaultInputDevice:
        return "default-input-device";
    case kAudioHardwarePropertyDefaultOutputDevice:
        return "default-output-device";
    default:
        return "unknown-selector";
    }
}

static const char *coreaudio_property_scope_to_string(
    AudioObjectPropertyScope scope)
{
    switch (scope) {
    case kAudioObjectPropertyScopeGlobal:
        return "global";
    case kAudioDevicePropertyScopeInput:
        return "input";
    case kAudioDevicePropertyScopeOutput:
        return "output";
    default:
        return "unknown-scope";
    }
}

static void coreaudio_log_device_event(
    coreaudioVoiceBase *core,
    const char *event_name,
    AudioObjectID object_id,
    const AudioObjectPropertyAddress *address,
    UInt32 in_number_addresses)
{
    if (!core || !event_name || !address) {
        return;
    }

    coreaudio_log(
            "device event=%s object=%" PRIu32
            " selector=%s scope=%s element=%" PRIu32
            " addresses=%" PRIu32
            " is_input=%d device=%" PRIu32
            " wanted_rate=%.2f hw_rate=%.2f buffer_frames=%" PRIu32
            " actual_frames=%" PRIu32 "\n",
            event_name,
            (uint32_t)object_id,
            coreaudio_property_selector_to_string(address->mSelector),
            coreaudio_property_scope_to_string(address->mScope),
            address->mElement,
            in_number_addresses,
            core->isInput,
            (uint32_t)core->deviceID,
            core->wantedSampleRate,
            core->hwSampleRate,
            core->audioDevicePropertyBufferFrameSize,
            core->audioDeviceActualFrameSizeConsideringConversion);
}

static float coreaudio_abs_sample(float sample)
{
    return sample < 0.0f ? -sample : sample;
}

static bool coreaudio_sample_is_nan(float sample)
{
    return sample != sample;
}

static bool coreaudio_sample_is_inf(float sample)
{
    return sample > FLT_MAX || sample < -FLT_MAX;
}

static void coreaudio_pcm_stats_update(
    CoreaudioPcmStats *stats,
    const float *samples,
    UInt32 sample_count)
{
    UInt32 i;
    bool have_prev;
    float prev;

    if (!stats || !samples || !sample_count) {
        return;
    }

    have_prev = stats->valid;
    prev = stats->lastSample;

    for (i = 0; i < sample_count; ++i) {
        float sample = samples[i];

        if (!stats->valid) {
            stats->valid = true;
            stats->lastSample = sample;
            prev = sample;
            have_prev = true;
        }

        if (coreaudio_sample_is_nan(sample)) {
            stats->nanCount++;
        } else if (coreaudio_sample_is_inf(sample)) {
            stats->infCount++;
        } else {
            float abs_sample = coreaudio_abs_sample(sample);

            if (abs_sample > stats->peakAbs) {
                stats->peakAbs = abs_sample;
            }
            if (have_prev &&
                !coreaudio_sample_is_nan(prev) &&
                !coreaudio_sample_is_inf(prev)) {
                float delta_abs = coreaudio_abs_sample(sample - prev);

                if (delta_abs > stats->maxDeltaAbs) {
                    stats->maxDeltaAbs = delta_abs;
                }
            }
        }

        stats->lastSample = sample;
        prev = sample;
        have_prev = true;
        stats->sampleCount++;
    }
}

static CoreaudioPcmStats coreaudio_collect_pcm_stats_from_bytes(
    const void *data,
    UInt32 byte_count)
{
    CoreaudioPcmStats stats = { 0 };

    if (!data || byte_count < sizeof(float)) {
        return stats;
    }

    coreaudio_pcm_stats_update(
            &stats, data, byte_count / sizeof(float));
    return stats;
}

static CoreaudioPcmStats coreaudio_collect_pcm_stats_from_output(
    const AudioBufferList *out_output_data,
    UInt32 requested_frames,
    UInt32 bytes_per_frame)
{
    CoreaudioPcmStats stats = { 0 };
    UInt32 i;

    if (!out_output_data) {
        return stats;
    }

    for (i = 0; i < out_output_data->mNumberBuffers; ++i) {
        const void *data = out_output_data->mBuffers[i].mData;
        UInt32 size = out_output_data->mBuffers[i].mDataByteSize;

        if (!data) {
            continue;
        }
        if (requested_frames && bytes_per_frame && i == 0) {
            size = MIN(size, requested_frames * bytes_per_frame);
        }
        coreaudio_pcm_stats_update(&stats, data, size / sizeof(float));
    }

    return stats;
}

static bool coreaudio_pcm_stats_is_anomalous(
    const CoreaudioPcmStats *stats)
{
    return stats && stats->valid &&
           (stats->nanCount ||
            stats->infCount ||
            stats->peakAbs > COREAUDIO_PCM_STATS_PEAK_ABS_THRESHOLD ||
            stats->maxDeltaAbs > COREAUDIO_PCM_STATS_MAX_DELTA_THRESHOLD);
}

static void coreaudio_log_pcm_stats_if_needed(
    coreaudioVoiceBase *core,
    const char *scope,
    const char *reason,
    const CoreaudioPcmStats *stats,
    UInt32 frames,
    UInt32 channels,
    int64_t callback_delta_ns)
{
    if (!core || !scope || !reason || !stats ||
        !coreaudio_pcm_stats_is_anomalous(stats)) {
        return;
    }

    coreaudio_log(
            "pcm anomaly scope=%s reason=%s"
            " samples=%" PRIu32 " frames=%" PRIu32
            " channels=%" PRIu32
            " peak_abs=%.9g max_delta=%.9g"
            " nan=%" PRIu32 " inf=%" PRIu32
            " callback_delta_us=%" PRId64
            " live=%d conversion=%d\n",
            scope,
            reason,
            stats->sampleCount,
            frames,
            channels,
            stats->peakAbs,
            stats->maxDeltaAbs,
            stats->nanCount,
            stats->infCount,
            callback_delta_ns >= 0 ? callback_delta_ns / 1000LL : -1,
            core->live,
            core->conversionNeeded);
}

static void coreaudio_log_ring_buffer_wrap_copy(
    const char *path,
    int rpos,
    UInt32 frames,
    int samples,
    int live_frames,
    UInt32 bytes_per_frame,
    UInt32 channels,
    bool conversion,
    int64_t callback_delta_ns)
{
    UInt32 first_chunk;
    UInt32 second_chunk;

    if (!path || !frames || samples <= 0 || rpos < 0 ||
        rpos >= samples ||
        (uint64_t)rpos + frames <= (uint64_t)samples) {
        return;
    }

    first_chunk = samples - rpos;
    second_chunk = frames - first_chunk;
}

static void coreaudio_copy_mix_ring_frames(
    void *dst,
    const struct st_sample *mix_buf,
    int samples,
    int rpos,
    UInt32 frames,
    UInt32 bytes_per_frame)
{
    UInt32 first_chunk;
    UInt32 second_chunk;

    if (!dst || !mix_buf || samples <= 0 || rpos < 0 ||
        rpos >= samples || !frames) {
        return;
    }

    first_chunk = frames;
    if ((uint64_t)rpos + frames > (uint64_t)samples) {
        first_chunk = samples - rpos;
    }
    second_chunk = frames - first_chunk;

    memcpy(dst, mix_buf + rpos, first_chunk * bytes_per_frame);
    if (second_chunk) {
        memcpy((uint8_t *)dst + first_chunk * bytes_per_frame,
               mix_buf,
               second_chunk * bytes_per_frame);
    }
}

static void coreaudio_copy_mix_ring_left_channel(
    void *dst,
    const struct st_sample *mix_buf,
    int samples,
    int rpos,
    UInt32 frames,
    UInt32 bytes_per_frame)
{
    UInt32 frame;

    if (!dst || !mix_buf || samples <= 0 || rpos < 0 ||
        rpos >= samples || !frames) {
        return;
    }

    for (frame = 0; frame < frames; frame++) {
        UInt32 mix_index = ((UInt32)rpos + frame) % (UInt32)samples;
        memcpy((uint8_t *)dst + frame * bytes_per_frame,
               &mix_buf[mix_index].l,
               bytes_per_frame);
    }
}

static void coreaudio_copy_mix_ring_multichannel(
    void *dst,
    const struct st_sample *mix_buf,
    int samples,
    int rpos,
    UInt32 frames,
    UInt32 channels,
    UInt32 left_channel,
    UInt32 right_channel)
{
    float *out = dst;
    UInt32 frame;
    UInt32 channel;

    if (!dst || !mix_buf || samples <= 0 || rpos < 0 ||
        rpos >= samples || !frames || channels < 2 ||
        left_channel >= channels || right_channel >= channels) {
        return;
    }

    for (frame = 0; frame < frames; ++frame) {
        UInt32 mix_index = ((UInt32)rpos + frame) % (UInt32)samples;
        const struct st_sample *sample = &mix_buf[mix_index];

        for (channel = 0; channel < channels; ++channel) {
            if (channel == left_channel) {
                *out++ = sample->l;
            } else if (channel == right_channel) {
                *out++ = sample->r;
            } else {
                *out++ = 0.0f;
            }
        }
    }
}

static void coreaudio_map_converter_output_channels(
    float *output,
    const float *input,
    UInt32 frames,
    UInt32 input_channels,
    UInt32 output_channels,
    UInt32 input_left_channel,
    UInt32 input_right_channel,
    UInt32 output_left_channel,
    UInt32 output_right_channel)
{
    UInt32 frame;
    UInt32 channel;

    if (!output || !input || !frames || !input_channels ||
        !output_channels || input_left_channel >= input_channels ||
        input_right_channel >= input_channels ||
        output_left_channel >= output_channels ||
        output_right_channel >= output_channels) {
        return;
    }

    for (frame = 0; frame < frames; ++frame) {
        float left = input[input_left_channel];
        float right = input[input_right_channel];

        if (output_channels == 1 ||
            output_left_channel == output_right_channel) {
            output[0] = input_channels > 1 ?
                (left + right) * 0.5f : left;
            input += input_channels;
            output += output_channels;
            continue;
        }

        for (channel = 0; channel < output_channels; ++channel) {
            if (channel == output_left_channel) {
                output[channel] = left;
            } else if (channel == output_right_channel) {
                output[channel] = right;
            } else {
                output[channel] = 0.0f;
            }
        }
        input += input_channels;
        output += output_channels;
    }
}

static void coreaudio_write_output_frame(
    float *output,
    UInt32 channels,
    UInt32 left_channel,
    UInt32 right_channel,
    float left,
    float right)
{
    UInt32 channel;

    if (!output || !channels ||
        left_channel >= channels || right_channel >= channels) {
        return;
    }
    if (channels == 1 || left_channel == right_channel) {
        output[0] = (left + right) * 0.5f;
        return;
    }

    for (channel = 0; channel < channels; ++channel) {
        if (channel == left_channel) {
            output[channel] = left;
        } else if (channel == right_channel) {
            output[channel] = right;
        } else {
            output[channel] = 0.0f;
        }
    }
}

static void coreaudio_copy_input_frames_to_ring(
    HWVoiceIn *hw,
    int wpos,
    const float *input,
    UInt32 frames,
    UInt32 channels,
    UInt32 left_channel,
    UInt32 right_channel)
{
    UInt32 frame;

    if (!hw || !hw->conv_buf || hw->samples <= 0 || !input ||
        !channels || left_channel >= channels ||
        right_channel >= channels) {
        return;
    }

    for (frame = 0; frame < frames; ++frame) {
        const float *input_frame = input + frame * channels;
        struct st_sample *output =
            &hw->conv_buf[((UInt32)wpos + frame) % hw->samples];

#ifdef FLOAT_MIXENG
        output->l = input_frame[left_channel];
        output->r = input_frame[right_channel];
#else
#ifdef RECIPROCAL
        output->l = input_frame[left_channel] * (1.f / UINT_MAX);
        output->r = input_frame[right_channel] * (1.f / UINT_MAX);
#else
        output->l = input_frame[left_channel] / UINT_MAX;
        output->r = input_frame[right_channel] / UINT_MAX;
#endif
#endif
    }
}

G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC(CoreAudioScopedLock, coreaudio_scoped_unlock)

static void coreaudio_destroy_sample_rate_conversion_object(coreaudioVoiceBase* core)
{
    if (core->converter) {
        AudioConverterDispose(core->converter);
        core->converter = 0;
        free(core->converterInputBuffer);
        free(core->converterInputBufferForAudioConversion);
        free(core->converterOutputBuffer);
        core->converterInputBuffer = NULL;
        core->converterInputBufferForAudioConversion = NULL;
        core->converterOutputBuffer = NULL;
        core->converterInputBufferSizeBytes = 0;
        core->converterInputFramesCopiedForNextConversion = 0;
        core->converterInputFramesPaddedForNextConversion = 0;
        core->converterInputFrameConsumedPos = 0;
    }
}

static inline const char *coreaudio_io_type(Boolean is_input)
{
    return is_input ? "record" : "playback";
}

static OSStatus coreaudio_init_or_redo_sample_rate_conversion(
    coreaudioVoiceBase* core, Boolean isInput)
{
    OSStatus status;
    int requiredInputBufferSize;
    int requiredOutputBufferSize;
    int minOutputBufferSize;
    int bytesPerFrame = core->hwBasicDescription.mBytesPerFrame;
    int currentBufferFrameSizeBytes =
        core->audioDevicePropertyBufferFrameSize *
        core->hwBasicDescription.mBytesPerFrame;
    int size = sizeof(uint32_t);
    const char *typ = coreaudio_io_type(isInput);

    DCORE("Seeing if we need to redo sample rate conversion.");

    core->hwSampleRate = (float)core->hwBasicDescription.mSampleRate;

    if (core->hwSampleRate == core->wantedSampleRate) {
        coreaudio_destroy_sample_rate_conversion_object(core);
        core->conversionNeeded = false;
        coreaudio_log(
            "conversion bypass io=%s device=%" PRIu32
            " rate=%.2f channels=%" PRIu32 "\n",
            typ,
            (uint32_t)core->deviceID,
            core->hwSampleRate,
            core->hwBasicDescription.mChannelsPerFrame);
        return kAudioHardwareNoError;
    }

    DCORE("Conversion needed for sample rate change.");

    core->conversionNeeded = true;
    core->swBasicDescription = core->hwBasicDescription;
    core->swBasicDescription.mSampleRate = core->wantedSampleRate;

    coreaudio_destroy_sample_rate_conversion_object(core);

    /* In the case of input, we need to convert the HW side's microphone
     * samples to the SW side's microphone samples for use in the guest.  For
     * output, we need to conver the SW side's speaker samples to the HW side's
     * speaker samples for use on the host. */

    if (isInput) {
        status = AudioConverterNew(&core->hwBasicDescription, &core->swBasicDescription, &core->converter);
    } else {
        AudioStreamBasicDescription output_desc = core->hwBasicDescription;
        output_desc.mChannelsPerFrame =
            core->swBasicDescription.mChannelsPerFrame;
        output_desc.mBytesPerFrame =
            output_desc.mChannelsPerFrame *
            (output_desc.mBitsPerChannel / CHAR_BIT);
        output_desc.mBytesPerPacket = output_desc.mBytesPerFrame;

        status = AudioConverterNew(
            &core->swBasicDescription, &output_desc, &core->converter);
    }

    if (status != kAudioHardwareNoError) {
        coreaudio_logerr2 (status, typ,
                "Could not create suitable audio conversion object for converting between "
                "%f Hz (hw) and %f Hz (sw)\n", core->hwSampleRate, core->wantedSampleRate);
        core->deviceID = kAudioDeviceUnknown;
        return -1;
    } else {
        DCORE("Successfully created audio conversion object for %f Hz to %f Hz",
                core->hwSampleRate,
                core->wantedSampleRate);
    }

    DCORE("Current frame size in # bytes: %d", currentBufferFrameSizeBytes);

    /* We use a convention here where we always keep the SW side's buffer sizes
     * and counts the same, and only adjust the HW side in each case.
     *
     * Input: SW buffers are the output frames (audio microphone data for use
     * in the guest), so we keep the output count in line with QEMU's
     * expectations, and allow the required input frame count to be something
     * that lets us still generate the required number of output frames each
     * callback. 
     *
     * Output: SW buffers are the input frames (speaker data for playback on
     * the host), so we keep the input count in line with QEMU's expectations,
     * and allow the required output frame count to be something that lets us
     * still process the required number of input frames each callback.
     *
     * After determining what the HW frame counts should be to maintain our SW
     * frame counts, we reset the frame size to that on the HW side.
     */

    if (isInput) {
        core->converterOutputFramesRequired = currentBufferFrameSizeBytes / bytesPerFrame;

        requiredInputBufferSize = core->converterOutputFramesRequired * bytesPerFrame;

        AudioConverterGetProperty(
                core->converter, kAudioConverterPropertyCalculateInputBufferSize,
                &size, &requiredInputBufferSize);

        DCORE("Raw required input buffer size for %d output frames: %d packets: %d",
                core->converterOutputFramesRequired,
                requiredInputBufferSize,
                requiredInputBufferSize / bytesPerFrame);

        core->converterInputFramesRequired = requiredInputBufferSize / bytesPerFrame;

        DCORE("using a converter input buffer requiring %d packets and output requiring %d packets.",
                core->converterInputFramesRequired,
                core->converterOutputFramesRequired);

        if (!core->aliased) {
            /* Use the resulting value to adjust the number of device frames used for input. */
            DCORE("Adjusting device frame size to %d", core->converterInputFramesRequired);

            core->audioDeviceActualFrameSizeConsideringConversion =
                core->converterInputFramesRequired;

            status = coreaudio_set_framesize(core->deviceID,
                    &core->audioDeviceActualFrameSizeConsideringConversion,
                    isInput);

            if (status != kAudioHardwareNoError) {
                coreaudio_logerr2 (status, typ,
                        "Could not set device buffer frame size %" PRIu32
                        " for conversion purposes\n",
                        (uint32_t)core->audioDeviceActualFrameSizeConsideringConversion);
                return -1;
            } else {
                DCORE("No error on set. Required now: %d",
                        core->audioDeviceActualFrameSizeConsideringConversion);
            }
        }
    } else {
        core->converterInputFramesRequired = currentBufferFrameSizeBytes / bytesPerFrame;

        requiredOutputBufferSize = currentBufferFrameSizeBytes;
        AudioConverterGetProperty(
                core->converter, kAudioConverterPropertyCalculateOutputBufferSize,
                &size, &requiredOutputBufferSize);

        DCORE("Raw required output buffer size for %d input frames: %d packets: %d",
                core->converterInputFramesRequired,
                requiredOutputBufferSize,
                requiredOutputBufferSize / bytesPerFrame);

        core->converterOutputFramesRequired = requiredOutputBufferSize / bytesPerFrame;

        DCORE("using a converter input buffer requiring %d packets and output requiring %d packets.",
                core->converterInputFramesRequired,
                core->converterOutputFramesRequired);

        /* Use the resulting value to adjust the number of device frames used for output. */
        DCORE("Adjusting device frame size to %d", core->converterOutputFramesRequired);

        core->audioDeviceActualFrameSizeConsideringConversion =
            core->converterOutputFramesRequired;

        status = coreaudio_set_framesize(core->deviceID,
                &core->audioDeviceActualFrameSizeConsideringConversion,
                isInput);

        if (status != kAudioHardwareNoError) {
            coreaudio_logerr2 (status, typ,
                    "Could not set device buffer frame size %" PRIu32
                    " for conversion purposes\n",
                    (uint32_t)core->audioDeviceActualFrameSizeConsideringConversion);
            return -1;
        } else {
            DCORE("No error on set. Required now: %d",
                    core->audioDeviceActualFrameSizeConsideringConversion);
        }
    }

    /* Now we allocate the input and output conversion buffers. We need slack
     * in input and output because we may not perfectly consume everything in
     * input/ouput buffers in one call to AudioConverterFillComplexBuffer. */

    const uint32_t slack = 65536; /* Need some slack due to reading directly from live packets */
    core->converterInputBufferSizeBytes = core->converterInputFramesRequired * bytesPerFrame +
        core->audioDeviceActualFrameSizeConsideringConversion * bytesPerFrame + slack;
    core->converterInputBuffer =
        malloc(core->converterInputBufferSizeBytes);
    core->converterInputBufferForAudioConversion =
        malloc(core->converterInputFramesRequired * bytesPerFrame);

    if (!core->converterInputBuffer ||
        !core->converterInputBufferForAudioConversion) {
        coreaudio_log(
            "conversion allocation failed io=%s device=%" PRIu32
            " input_bytes=%" PRIu32 " staging_bytes=%" PRIu32 "\n",
            typ,
            (uint32_t)core->deviceID,
            core->converterInputBufferSizeBytes,
            core->converterInputFramesRequired * bytesPerFrame);
        coreaudio_destroy_sample_rate_conversion_object(core);
        core->deviceID = kAudioDeviceUnknown;
        return -1;
    }

    core->converterOutputBuffer = malloc(
            core->converterOutputFramesRequired * bytesPerFrame +
            core->audioDeviceActualFrameSizeConsideringConversion * bytesPerFrame);

    if (!core->converterOutputBuffer) {
        coreaudio_log(
            "conversion allocation failed io=%s device=%" PRIu32
            " output_frames=%" PRIu32 " actual_frames=%" PRIu32
            " bytes_per_frame=%d\n",
            typ,
            (uint32_t)core->deviceID,
            core->converterOutputFramesRequired,
            core->audioDeviceActualFrameSizeConsideringConversion,
            bytesPerFrame);
        coreaudio_destroy_sample_rate_conversion_object(core);
        core->deviceID = kAudioDeviceUnknown;
        return -1;
    }

    /* Set copy tracking counters to 0. */
    core->converterInputFramesCopiedForNextConversion = 0;
    core->converterInputFrameConsumedPos = 0;

    coreaudio_log(
            "conversion setup io=%s device=%" PRIu32
            " wanted_rate=%.2f hw_rate=%.2f"
            " buffer_frames=%" PRIu32 " actual_frames=%" PRIu32
            " required_in=%" PRIu32 " required_out=%" PRIu32
            " format=%s\n",
            typ,
            (uint32_t)core->deviceID,
            core->wantedSampleRate,
            core->hwSampleRate,
            core->audioDevicePropertyBufferFrameSize,
            core->audioDeviceActualFrameSizeConsideringConversion,
            core->converterInputFramesRequired,
            core->converterOutputFramesRequired,
            coreaudio_get_format_name_from_id(
                    core->hwBasicDescription.mFormatID));

    return kAudioHardwareNoError;
}

static OSStatus coreaudio_handle_voice_change(
    AudioObjectID in_object_id,
    UInt32 in_number_addresses,
    const AudioObjectPropertyAddress *in_addresses,
    coreaudioVoiceBase *core);

static bool coreaudio_stream_formats_equal(
    const AudioStreamBasicDescription *left,
    const AudioStreamBasicDescription *right)
{
    return left->mSampleRate == right->mSampleRate &&
           left->mFormatID == right->mFormatID &&
           left->mFormatFlags == right->mFormatFlags &&
           left->mBytesPerPacket == right->mBytesPerPacket &&
           left->mFramesPerPacket == right->mFramesPerPacket &&
           left->mBytesPerFrame == right->mBytesPerFrame &&
           left->mChannelsPerFrame == right->mChannelsPerFrame &&
           left->mBitsPerChannel == right->mBitsPerChannel;
}

static OSStatus coreaudio_handle_stereo_routing_change(
    AudioDeviceID device,
    const AudioObjectPropertyAddress *address,
    UInt32 number_addresses,
    coreaudioVoiceBase *core)
{
    g_auto(CoreaudioScopedStaticHashLock) static_scoped_lock =
        coreaudio_hashset_lock();
    const char *event_name;

    if (!coreaudio_has_item_in_set(s_active_core_pointers, core)) {
        return kAudioHardwareNoError;
    }

    event_name = core->isInput ? "input-stereo-routing-change" :
                                 "output-stereo-routing-change";
    g_auto(CoreAudioScopedLock) scoped_lock;
    coreaudio_scoped_lock(&scoped_lock, core);
    coreaudio_log_device_event(
        core, event_name, device, address, number_addresses);
    coreaudio_update_preferred_stereo_channels(
        core, "routing-change");
    return kAudioHardwareNoError;
}

/* Callback for handling sample rate conversion changes. We listen to changes
 * in sample rate using AudioObjectAddPropertyListener and this is the callback
 * for input voices. */
static OSStatus audioFormatChangeListenerProcForInput(
    AudioDeviceID inDevice,
    UInt32 inNumberAddresses,
    const AudioObjectPropertyAddress* inAddresses,
    void* inClientData) {

    uint32_t i = 0;
    coreaudioVoiceBase *core = (coreaudioVoiceBase*)inClientData;

    D("call for num addreses: %u", inNumberAddresses);

    for (; i < inNumberAddresses; ++i) {
        if (inAddresses[i].mSelector ==
            kAudioDevicePropertyPreferredChannelsForStereo) {
            coreaudio_handle_stereo_routing_change(
                inDevice, &inAddresses[i], inNumberAddresses, core);
            continue;
        }
        if (inAddresses[i].mSelector != kAudioDevicePropertyStreamFormat &&
            inAddresses[i].mSelector != kAudioDevicePropertyNominalSampleRate)
            continue;

        return coreaudio_handle_voice_change(
            inDevice, 1, &inAddresses[i], core);
    }

    return kAudioHardwareNoError;
}

/* Callback for handling sample rate conversion changes. We listen to changes
 * in sample rate using AudioObjectAddPropertyListener and this is the callback
 * for input voices. */
static OSStatus audioFormatChangeListenerProcForOutput(
    AudioDeviceID inDevice,
    UInt32 inNumberAddresses,
    const AudioObjectPropertyAddress* inAddresses,
    void* inClientData) {

    uint32_t i = 0;
    coreaudioVoiceBase *core = (coreaudioVoiceBase*)inClientData;

    D("call for num addreses: %u", inNumberAddresses);

    for (; i < inNumberAddresses; ++i) {
        if (inAddresses[i].mSelector ==
            kAudioDevicePropertyPreferredChannelsForStereo) {
            coreaudio_handle_stereo_routing_change(
                inDevice, &inAddresses[i], inNumberAddresses, core);
            continue;
        }
        if (inAddresses[i].mSelector != kAudioDevicePropertyStreamFormat &&
            inAddresses[i].mSelector != kAudioDevicePropertyNominalSampleRate)
            continue;

        return coreaudio_handle_voice_change(
            inDevice, 1, &inAddresses[i], core);
    }

    return kAudioHardwareNoError;
}

static bool coreaudio_is_float32_interleaved(
    const AudioStreamBasicDescription *format)
{
    if (!format || !format->mChannelsPerFrame) {
        return false;
    }

    return format->mFormatID == kAudioFormatLinearPCM &&
           (format->mFormatFlags & kAudioFormatFlagIsFloat) &&
           (format->mFormatFlags & kAudioFormatFlagIsPacked) &&
           !(format->mFormatFlags & kAudioFormatFlagIsBigEndian) &&
           !(format->mFormatFlags & kAudioFormatFlagIsNonInterleaved) &&
           format->mBitsPerChannel == sizeof(float) * CHAR_BIT &&
           format->mFramesPerPacket == 1 &&
           format->mBytesPerFrame ==
               format->mChannelsPerFrame * sizeof(float) &&
           format->mBytesPerPacket == format->mBytesPerFrame;
}

/*
 * The mixing engine is stereo, but CoreAudio hardware may expose more
 * channels.
 */
static OSStatus coreaudio_check_and_fixup_streamformat(coreaudioVoiceBase* core, Boolean isInput)
{
    AudioStreamBasicDescription actual_format;
    OSStatus status;
    const char *typ = coreaudio_io_type(isInput);

    coreaudio_log_stream_format(
        core->deviceID, isInput, "format-check",
        &core->hwBasicDescription);

    if (coreaudio_is_float32_interleaved(&core->hwBasicDescription)) {

        coreaudio_log(
            "stream format accepted io=%s device=%" PRIu32
            " channels=%" PRIu32 "\n",
            typ,
            (uint32_t)core->deviceID,
            core->hwBasicDescription.mChannelsPerFrame);

    } else {
        if (!core->hwBasicDescription.mChannelsPerFrame) {
            coreaudio_log(
                "stream format rejected io=%s device=%" PRIu32
                " reason=zero-channels\n",
                typ,
                (uint32_t)core->deviceID);
            return kAudioDeviceUnsupportedFormatError;
        }

        coreaudio_log("%s: core %p input? %d warning, unexpected format for stream. "
                      "format id 0x%x name %s flags 0x%x (%s) channels per frame %d\n",
                      __func__,
                      core, isInput,
                      core->hwBasicDescription.mFormatID,
                      coreaudio_get_format_name_from_id(
                          core->hwBasicDescription.mFormatID),
                      core->hwBasicDescription.mFormatFlags,
                      coreaudio_show_linear_pcm_flags(
                          core->hwBasicDescription.mFormatFlags),
                      core->hwBasicDescription.mChannelsPerFrame);

        coreaudio_log(
            "%s: core %p input? %d trying interleaved Float32 PCM\n",
            __func__, core, isInput);
        core->hwBasicDescription.mFormatID = kAudioFormatLinearPCM;
        core->hwBasicDescription.mFormatFlags =
            kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
        core->hwBasicDescription.mBitsPerChannel = sizeof(float) * CHAR_BIT;
        core->hwBasicDescription.mFramesPerPacket = 1;
        core->hwBasicDescription.mBytesPerFrame =
            core->hwBasicDescription.mChannelsPerFrame * sizeof(float);
        core->hwBasicDescription.mBytesPerPacket =
            core->hwBasicDescription.mBytesPerFrame;
        core->hwBasicDescription.mReserved = 0;

        coreaudio_log_stream_format(
            core->deviceID, isInput, "format-fix-request",
            &core->hwBasicDescription);
        status = coreaudio_set_streamformat(core->deviceID, &core->hwBasicDescription, isInput);
        if (status != kAudioHardwareNoError) {
            coreaudio_logerr2 (status, typ, "Could not fix up stream format\n");
            core->deviceID = kAudioDeviceUnknown;
            return status;
        }

        status = coreaudio_get_streamformat(
            core->deviceID, &actual_format, isInput);
        if (status != kAudioHardwareNoError) {
            coreaudio_logerr2(
                status, typ,
                "Could not read stream format after format fix\n");
            core->deviceID = kAudioDeviceUnknown;
            return status;
        }
        core->hwBasicDescription = actual_format;
        coreaudio_log_stream_format(
            core->deviceID, isInput, "format-fix-result",
            &core->hwBasicDescription);
        if (!coreaudio_is_float32_interleaved(
                &core->hwBasicDescription)) {
            coreaudio_log(
                "stream format rejected io=%s device=%" PRIu32
                " reason=not-interleaved-float32-after-fix\n",
                typ,
                (uint32_t)core->deviceID);
            core->deviceID = kAudioDeviceUnknown;
            return kAudioDeviceUnsupportedFormatError;
        }
    }

    if (core->hwBasicDescription.mChannelsPerFrame != 2) {
        coreaudio_log(
            "channel mapping io=%s device=%" PRIu32
            " hardware_channels=%" PRIu32
            " policy=preferred-stereo-channels\n",
            typ,
            (uint32_t)core->deviceID,
            core->hwBasicDescription.mChannelsPerFrame);
    }
    return kAudioHardwareNoError;
}

/*
 *
 * @param number of status accepted as a result of AudioDeviceDestroyIOProcID()
 * @param ... the variadic list of accepted status
 */
static void coreaudio_fini_device(coreaudioVoiceBase *core)
{
    OSStatus status;
    AudioDeviceID device_id;
    AudioDeviceIOProcID ioprocid;
    Boolean is_input;

    core->shuttingDown = true;

    device_id = core->deviceID;
    ioprocid = core->ioprocid;
    is_input = core->isInput;

    if (device_id == kAudioDeviceUnknown || ioprocid == NULL) {
        core->deviceID = kAudioDeviceUnknown;
        core->ioprocid = NULL;
        return;
    }

    if (!core->aliased && isPlaying(device_id, is_input)) {
        status = AudioDeviceStop(device_id, ioprocid);
        if (status != kAudioHardwareNoError) {
            coreaudio_logerr(status, "Could not stop %s\n",
                             coreaudio_io_type(is_input));
        }
    }

    status = AudioDeviceDestroyIOProcID(device_id, ioprocid);
    if (status != kAudioHardwareBadDeviceError &&
        status != kAudioHardwareNoError) {
        coreaudio_logerr(status, "Could not remove IOProc\n");
    }

    core->deviceID = kAudioDeviceUnknown;
    core->ioprocid = NULL;
}

/**
 * Runs device if not running
 *
 * Copied from coreaudio_update_device_playback_state in QEMU 9.0 and modified
 */
static int coreaudio_update_device_playback_state(coreaudioVoiceBase *core,
                                                  AudioDeviceIOProc ioproc)
{
    const char *typ = coreaudio_io_type(core->isInput);
    AudioDeviceIOProcID ioprocid = NULL;
    OSStatus status;
#if DEBUG_COREAUDIO
    Boolean isInput = core->isInput;
#endif
    void *hw = (core->isInput ? core->hw.in : core->hw.out);
    DCORE("Create ioproc %p for device id %p", ioproc, core->deviceID);
    if (core->isInput) {
        core->inputIOProcStarted = false;
    }
    coreaudio_log(
        "ioproc create begin io=%s device=%" PRIu32
        " alias=%d phase=initial\n",
        core->isInput ? "input" : "output",
        (uint32_t)core->deviceID,
        core->aliased);
    status = coreaudio_create_ioproc_with_timeout(
        core->deviceID, ioproc, hw, core->isInput, "initial", &ioprocid);
    core->ioprocid = ioprocid;
    coreaudio_log(
        "ioproc create io=%s device=%" PRIu32
        " status=%" PRId32 " ioproc_set=%d alias=%d\n",
        core->isInput ? "input" : "output",
        (uint32_t)core->deviceID,
        (int32_t)status,
        core->ioprocid != NULL,
        core->aliased);
    if (status != kAudioHardwareNoError || core->ioprocid == NULL) {
        coreaudio_logerr2(status, typ, "Could not set IOProc\n");
        return -1;
    }

    if (core->aliased || !core->isInput) {
        return 0;
    }
    /* start Playback */
    if (!isPlaying(core->deviceID, core->isInput)) {
        OSStatus status = AudioDeviceStart(core->deviceID, core->ioprocid);
        coreaudio_log(
            "device start io=%s device=%" PRIu32
            " status=%" PRId32 " phase=initial\n",
            core->isInput ? "input" : "output",
            (uint32_t)core->deviceID,
            (int32_t)status);
        if (status != kAudioHardwareNoError) {
            coreaudio_logerr2(status, typ, "Could not start playback\n");
            AudioDeviceDestroyIOProcID(core->deviceID, core->ioprocid);
            core->ioprocid = NULL;
            return -1;
        }
        core->playing = true;
        core->inputIOProcStarted = true;
    }
    return 0;
}

static OSStatus audioOutputDeviceIOProc(AudioDeviceID inDevice,
                                        const AudioTimeStamp *inNow,
                                        const AudioBufferList *inInputData,
                                        const AudioTimeStamp *inInputTime,
                                        AudioBufferList *outOutputData,
                                        const AudioTimeStamp *inOutputTime,
                                        void *hwptr);

static OSStatus audioInputDeviceIOProc(AudioDeviceID inDevice,
                                       const AudioTimeStamp *inNow,
                                       const AudioBufferList *inInputData,
                                       const AudioTimeStamp *inInputTime,
                                       AudioBufferList *outOutputData,
                                       const AudioTimeStamp *inOutputTime,
                                       void *hwptr);

static int coreaudio_init_base_impl(coreaudioVoiceBase *core,
                                    UInt32 desired_frame_size,
                                    AudioDeviceIOProc ioproc);

/*
 * core-mutex must be already held by the calling thread
 */
static OSStatus coreaudio_voice_change_fini(coreaudioVoiceBase *core)
{
    AudioDeviceID device_id = core->deviceID;
    AudioDeviceIOProcID ioprocid = core->ioprocid;
    Boolean is_input = core->isInput;
    bool is_aliased = core->aliased;
    OSStatus status;

    core->shuttingDown = true;
    if (device_id == kAudioDeviceUnknown || ioprocid == NULL) {
        core->deviceID = kAudioDeviceUnknown;
        core->ioprocid = NULL;
        return kAudioHardwareNoError;
    }

    /* stop playback */
    assert(coreaudio_unlock(core, __func__) == 0 &&
           "unlock failed in coreaudio_voice_change_fini");
    if (!is_aliased && isPlaying(device_id, is_input)) {
        status = AudioDeviceStop(device_id, ioprocid);
        if (status != kAudioHardwareNoError) {
            coreaudio_logerr(status, "Could not stop %s\n",
                             coreaudio_io_type(is_input));
        }
    }

    /* remove callback */
    status = AudioDeviceDestroyIOProcID(device_id, ioprocid);
    assert(coreaudio_lock(core, __func__) == 0 &&
           "lock failed in coreaudio_voice_change_fini");
    if (status != kAudioHardwareBadDeviceError &&
        status != kAudioHardwareNoError) {
        coreaudio_logerr(status, "Could not remove IOProc\n");
        if (is_input && !is_aliased) {
            core->inputIOProcStarted = false;
        }
        core->shuttingDown = !is_aliased;
        return status;
    }
    core->deviceID = kAudioDeviceUnknown;
    core->ioprocid = NULL;
    if (is_input && !is_aliased) {
        core->inputIOProcStarted = false;
    }
    return kAudioHardwareNoError;
}

/**
 * core->mutex has to be held by the calling thread
 */
static int coreaudio_voice_change_update_dev_playback(coreaudioVoiceBase *core,
                                                      AudioDeviceIOProc ioproc,
                                                      bool was_aliased)
{
    const char *typ = coreaudio_io_type(core->isInput);
    OSStatus status;
    Boolean isInput = core->isInput;
    void *hw = (core->isInput ? core->hw.in : core->hw.out);
    AudioDeviceIOProcID ioprocid = NULL;
    AudioDeviceID device_id = core->deviceID;

    DCORE("Create ioproc %p for device id %p", ioproc, core->deviceID);
    assert(coreaudio_unlock(core, __func__) == 0 &&
           "unlock failed at #1 in "
           "coreaudio_voice_change_update_dev_playback");
    coreaudio_log(
        "ioproc create begin io=%s device=%" PRIu32
        " alias=%d phase=device-switch\n",
        isInput ? "input" : "output",
        (uint32_t)device_id,
        core->aliased);
    status = coreaudio_create_ioproc_with_timeout(
        device_id, ioproc, hw, isInput, "device-switch", &ioprocid);
    assert(coreaudio_lock(core, __func__) == 0 &&
           "lock failed at #1 in "
           "coreaudio_voice_change_update_dev_playback");
    coreaudio_log(
        "ioproc create io=%s device=%" PRIu32
        " status=%" PRId32
        " ioproc_set=%d alias=%d phase=device-switch\n",
        isInput ? "input" : "output",
        (uint32_t)device_id,
        (int32_t)status,
        ioprocid != NULL,
        core->aliased);
    if (status != kAudioHardwareNoError || ioprocid == NULL) {
        core->ioprocid = NULL;
        coreaudio_logerr2(status, typ, "Could not set IOProc\n");
        return -1;
    }
    core->ioprocid = ioprocid;

    if (isInput) {
        if (!core->playing) {
            core->inputIOProcStarted = false;
            core->inputStartPending = false;
        } else if (!core->aliased || !was_aliased) {
            core->inputIOProcStarted = false;
            core->inputStartPending = true;
        }
        return 0;
    }
    core->outputStartPending = core->playing;
    return 0;
}

/*
 * s_hashset_mutex and core->mutex must be held by the calling thread.
 */
static void coreaudio_update_alias_state_after_rebuild(coreaudioVoiceBase *core,
                                                       bool allow_alias)
{
    coreaudioVoiceBase *other = core->otherVoice;
    AudioDeviceID other_device_id = kAudioDeviceUnknown;
    bool previous_alias =
        core->isInput ? core->aliased : core->hasAlias;
    bool alias_active = false;

    core->aliased = false;
    core->hasAlias = false;
    if (!other || other == core ||
        !coreaudio_has_item_in_set(s_active_core_pointers, other)) {
        return;
    }

    assert(coreaudio_lock(other, __func__) == 0 &&
           "other voice lock failed while updating alias state");
    other_device_id = other->deviceID;
    alias_active =
        allow_alias &&
        !other->shuttingDown &&
        core->deviceID != kAudioDeviceUnknown &&
        core->deviceID == other_device_id;
    if (core->isInput) {
        core->aliased = alias_active;
        other->hasAlias = alias_active;
    } else {
        core->hasAlias = alias_active;
        other->aliased = alias_active;
        if (other->playing && (previous_alias || alias_active)) {
            other->inputIOProcStarted = false;
            other->inputStartPending = true;
        }
    }
    assert(coreaudio_unlock(other, __func__) == 0 &&
           "other voice unlock failed while updating alias state");

    coreaudio_log(
        "alias state refreshed io=%s device=%" PRIu32
        " other_device=%" PRIu32 " allow=%d active=%d\n",
        core->isInput ? "input" : "output",
        (uint32_t)core->deviceID,
        (uint32_t)other_device_id,
        allow_alias,
        alias_active);
}

/*
 * core->mutex must be already held by the calling thread
 */
static int coreaudio_voice_change_init(coreaudioVoiceBase *core,
                                       UInt32 desired_frame_size,
                                       AudioDeviceIOProc ioproc,
                                       bool allow_alias)
{
    OSStatus status;
    int err;
    const char *typ = coreaudio_io_type(core->isInput);
    AudioValueRange frameRange;
    Boolean isInput = core->isInput;
    AudioDeviceID device_id = core->deviceID;
    UInt32 audio_dev_prop_buf_frame_size;
    AudioStreamBasicDescription hw_basic_description;

    core->ioprocid = NULL;
    core->shuttingDown = false;
    coreaudio_update_alias_state_after_rebuild(core, false);

    assert(coreaudio_unlock(core, __func__) == 0 &&
           "unlock failed at #1 in "
           "coreaudio_voice_change_init");
    status = coreaudio_get_voice(&device_id, isInput);
    assert(coreaudio_lock(core, __func__) == 0 &&
           "lock failed at #1 in "
           "coreaudio_voice_change_init");
    core->deviceID = device_id;
    if (status != kAudioHardwareNoError) {
        coreaudio_logerr2(status, typ,
                          "Could not get default %s device\n", typ);
        return -1;
    }
    if (core->deviceID == kAudioDeviceUnknown) {
        dolog("Could not initialize %s - Unknown Audiodevice\n", typ);
        return -1;
    }
    core->callbackBufferLayoutLogged = false;
    core->callbackDeviceMismatchLogged = false;
    assert(coreaudio_unlock(core, __func__) == 0 &&
           "unlock failed while logging selected device");
    coreaudio_log_device_identity(device_id, isInput, "device-switch");
    coreaudio_log_stream_configuration(
        device_id, isInput, "device-switch");
    assert(coreaudio_lock(core, __func__) == 0 &&
           "lock failed after logging selected device");

    core->playing = false;
    coreaudio_update_alias_state_after_rebuild(core, allow_alias);

    assert(coreaudio_unlock(core, __func__) == 0 &&
           "unlock failed at #2 in "
           "coreaudio_voice_change_init");
    status = coreaudio_get_framesizerange(device_id, &frameRange, isInput);

    assert(coreaudio_lock(core, __func__) == 0 &&
           "lock failed at #2 in "
           "coreaudio_voice_change_init");
    if (status != kAudioHardwareNoError) {
        coreaudio_logerr2(status, typ,
                          "Could not get device buffer frame range\n");
        return -1;
    }
    coreaudio_log(
        "buffer frame range phase=device-switch io=%s device=%" PRIu32
        " requested=%" PRIu32 " min=%.0f max=%.0f\n",
        isInput ? "input" : "output",
        (uint32_t)device_id,
        desired_frame_size,
        frameRange.mMinimum,
        frameRange.mMaximum);

    DCORE("frame size range: %u %u",
          (uint32_t)frameRange.mMinimum,
          (uint32_t)frameRange.mMaximum);

    if (frameRange.mMinimum > desired_frame_size) {
        core->audioDevicePropertyBufferFrameSize = (UInt32) frameRange.mMinimum;
        dolog("warning: Upsizing Buffer Frames to %f\n", frameRange.mMinimum);
    } else if (frameRange.mMaximum < desired_frame_size) {
        core->audioDevicePropertyBufferFrameSize = (UInt32) frameRange.mMaximum;
        dolog("warning: Downsizing Buffer Frames to %f\n", frameRange.mMaximum);
    } else {
        core->audioDevicePropertyBufferFrameSize = desired_frame_size;
    }
    audio_dev_prop_buf_frame_size = core->audioDevicePropertyBufferFrameSize;
    DCORE("wanted framesize of %d", core->audioDevicePropertyBufferFrameSize);
    assert(coreaudio_unlock(core, __func__) == 0 &&
           "unlock failed at #3 in "
           "coreaudio_voice_change_init");
    status = coreaudio_set_framesize(device_id, &audio_dev_prop_buf_frame_size,
                                     isInput);
    if (status == kAudioHardwareNoError) {
        status = coreaudio_get_framesize(device_id,
                                         &audio_dev_prop_buf_frame_size,
                                         isInput);
    }
    assert(coreaudio_lock(core, __func__) == 0 &&
           "lock failed at #3 in "
           "coreaudio_voice_change_init");
    core->audioDevicePropertyBufferFrameSize = audio_dev_prop_buf_frame_size;
    if (status != kAudioHardwareNoError) {
        coreaudio_logerr2(status, typ,
                          "Could not set device buffer frame"
                          "size %" PRIu32 "\n",
                          (uint32_t)core->audioDevicePropertyBufferFrameSize);
        return -1;
    }
    coreaudio_log(
        "buffer frame size phase=device-switch io=%s device=%" PRIu32
        " requested=%" PRIu32 " actual=%" PRIu32 "\n",
        isInput ? "input" : "output",
        (uint32_t)device_id,
        desired_frame_size,
        core->audioDevicePropertyBufferFrameSize);

    core->audioDeviceActualFrameSizeConsideringConversion =
        core->audioDevicePropertyBufferFrameSize;

    assert(coreaudio_unlock(core, __func__) == 0 &&
           "unlock failed at #4 in "
           "coreaudio_voice_change_init");
    /* get StreamFormat */
    status =
        coreaudio_get_streamformat(device_id, &hw_basic_description, isInput);
    assert(coreaudio_lock(core, __func__) == 0 &&
           "lock failed at #4 in "
           "coreaudio_voice_change_init");
    core->hwBasicDescription = hw_basic_description;
    if (status != kAudioHardwareNoError) {
        coreaudio_logerr2(status, typ,
                          "Could not get Device Stream properties\n");
        core->deviceID = kAudioDeviceUnknown;
        return -1;
    }
    assert(coreaudio_unlock(core, __func__) == 0 &&
           "unlock failed at #5 in "
           "coreaudio_voice_change_init");
    /*
     * strictly speaking, this should be protected by mutex.
     *
     * However, mostly, it's read-only access. The field to be written
     * is not competed by any other thread. And, it calls set_streamformat,
     * which should be outside the critical section.
     */
    status = coreaudio_check_and_fixup_streamformat(core, isInput);
    if (status == kAudioHardwareNoError) {
        coreaudio_update_preferred_stereo_channels(
            core, "device-switch");
    }
    assert(coreaudio_lock(core, __func__) == 0 &&
           "lock failed at #5 in "
           "coreaudio_voice_change_init");
    if (status != kAudioHardwareNoError) {
            coreaudio_logerr2(status, typ,
                              "Stream format needed fixing, "
                              "but could not fixup stream format\n");
        core->deviceID = kAudioDeviceUnknown;
        return -1;
    }

    /*
     * At this point, we have a stream format that we're happy with, and now
     * decide to do conversion or not.  We also take advantage of the fact that
     * linear PCM means 1 : 1 frames and packets on this platform
     */

    core->conversionNeeded = false;
    core->converter = 0;
    core->hwSampleRate = (float)core->hwBasicDescription.mSampleRate;
    core->wantedSampleRate = (float)core->current_audio_setting.freq;

    DCORE("sw format properties:");
    DCORE("sample rate: %f", (float)core->current_audio_setting.freq);
    DCORE("num channels: %d", core->current_audio_setting.nchannels);
    DCORE("format: 0x%x %s", (uint32_t)core->current_audio_setting.fmt,
          audio_format_to_string(core->current_audio_setting.fmt));
    DCORE("endianness: 0x%x", core->current_audio_setting.endianness);

    DCORE("sample rate: hw: %f wanted: %f hwframesize: %d",
          core->hwSampleRate,
          core->wantedSampleRate,
          core->audioDevicePropertyBufferFrameSize);

    DCORE("other hw format properties:");
    DCORE("bits per channel: %d", core->hwBasicDescription.mBitsPerChannel);
    DCORE("bytes per frame: %d", core->hwBasicDescription.mBytesPerFrame);
    DCORE("bytes per packet: %d", core->hwBasicDescription.mBytesPerPacket);
    DCORE("channels per frame: %d", core->hwBasicDescription.mChannelsPerFrame);
    assert(coreaudio_unlock(core, __func__) == 0 &&
           "unlock failed at #6 in "
           "coreaudio_voice_change_init");
    DCORE("format flags: 0x%x linear pcm flags: %s",
          hw_basic_description.mFormatFlags,
          coreaudio_show_linear_pcm_flags(hw_basic_description.mFormatFlags));
    assert(coreaudio_lock(core, __func__) == 0 &&
           "lock failed at #6 in "
           "coreaudio_voice_change_init");
    DCORE("format id: 0x%x %s",
          core->hwBasicDescription.mFormatID,
          coreaudio_get_format_name_from_id(core->hwBasicDescription.mFormatID));
    DCORE("frames per packet: %d", core->hwBasicDescription.mFramesPerPacket);
    DCORE("sample rate: %f", core->hwBasicDescription.mSampleRate);
    assert(coreaudio_unlock(core, __func__) == 0 &&
           "unlock failed at #7 in "
           "coreaudio_voice_change_init");
    /* Setup sample rate conversion if necessary. */
    err = coreaudio_init_or_redo_sample_rate_conversion(core, isInput);
    assert(coreaudio_lock(core, __func__) == 0 &&
           "unlock failed at #7 in "
           "coreaudio_voice_change_init");
    if (err) {
        coreaudio_logerr2(err, typ,
                          "Could not create suitable audio conversion object"
                          "for converting between %f Hz (hw) and %f Hz (sw)\n",
                          core->hwSampleRate, core->wantedSampleRate);
        return -1;
    }

    core->ioprocid = NULL;
    return 0;
}

static OSStatus coreaudio_add_format_change_listener(
    coreaudioVoiceBase *core,
    const char *typ);
static void coreaudio_remove_format_change_listener(
    AudioDeviceID device_id,
    coreaudioVoiceBase *core);

/*
 * s_hashset_mutex and core->mutex must be held by the calling thread.
 */
static void coreaudio_rollback_voice_change(
    coreaudioVoiceBase *core,
    bool remove_format_listener,
    bool wanted_playing)
{
    AudioDeviceID failed_device_id = core->deviceID;

    if (remove_format_listener &&
        failed_device_id != kAudioDeviceUnknown) {
        assert(coreaudio_unlock(core, __func__) == 0 &&
               "unlock failed while removing failed format listener");
        coreaudio_remove_format_change_listener(failed_device_id, core);
        assert(coreaudio_lock(core, __func__) == 0 &&
               "lock failed after removing failed format listener");
    }

    coreaudio_fini_device(core);
    coreaudio_destroy_sample_rate_conversion_object(core);
    coreaudio_update_alias_state_after_rebuild(core, false);
    core->playing = wanted_playing;
    core->shuttingDown = true;
    if (core->isInput) {
        core->inputIOProcStarted = false;
        core->inputStartPending = wanted_playing;
        core->inputConverterError = kAudioHardwareNoError;
    } else {
        coreaudio_reset_output_converter_state(core);
        core->outputStartPending = false;
        core->outputDrainPending = false;
    }
}

static OSStatus coreaudio_handle_voice_change(
    AudioObjectID in_object_id, UInt32 in_number_addresses,
    const AudioObjectPropertyAddress *in_addresses, coreaudioVoiceBase *core)
{
    const char *event_name = "voice-change";
    AudioStreamBasicDescription observed_format;
    UInt32 desired_frame_size = 0;
    AudioDeviceID old_device_id;
    OSStatus status;
    int err = 0;
    int playback_state_update_result = 0;
    Boolean is_input;
    AudioDeviceIOProc ioproc;
    bool format_event = false;
    bool was_aliased;
    bool was_playing;
    bool had_alias;

    g_auto(CoreaudioScopedStaticHashLock) static_scoped_lock =
        coreaudio_hashset_lock();
    if (!coreaudio_has_item_in_set(s_active_core_pointers, core)) {
        /*
         * this is destroyed by coreaudio_fini_base and/or its caller
         */
        return kAudioHardwareNoError;
    }

    g_auto(CoreAudioScopedLock) scoped_lock;
    coreaudio_scoped_lock(&scoped_lock, core);
    is_input = core->isInput;
    was_aliased = core->aliased;
    was_playing = core->playing;
    had_alias = core->hasAlias;
    old_device_id = core->deviceID;
    if (in_number_addresses > 0 && in_addresses) {
        switch (in_addresses[0].mSelector) {
        case kAudioHardwarePropertyDefaultInputDevice:
        case kAudioHardwarePropertyDefaultOutputDevice:
            event_name = "default-device-change";
            break;
        case kAudioDevicePropertyStreamFormat:
        case kAudioDevicePropertyNominalSampleRate:
            event_name = "format-change-rebuild";
            format_event = true;
            break;
        default:
            break;
        }
        coreaudio_log_device_event(
            core,
            event_name,
            in_object_id,
            &in_addresses[0],
            in_number_addresses);
    }
    if (format_event && core->deviceID != kAudioDeviceUnknown) {
        status = coreaudio_get_streamformat(
            core->deviceID, &observed_format, is_input);
        if (status == kAudioHardwareNoError) {
            coreaudio_log_stream_format(
                core->deviceID, is_input, "format-event",
                &observed_format);
            if (coreaudio_stream_formats_equal(
                    &core->hwBasicDescription, &observed_format)) {
                coreaudio_log(
                    "format event coalesced io=%s device=%" PRIu32
                    " reason=unchanged-asbd\n",
                    is_input ? "input" : "output",
                    (uint32_t)core->deviceID);
                return kAudioHardwareNoError;
            }
        } else {
            coreaudio_logerr(
                status,
                "Could not query format before voice rebuild"
                " io=%s device=%" PRIu32 "\n",
                is_input ? "input" : "output",
                (uint32_t)core->deviceID);
        }
    }
    ioproc = is_input ? audioInputDeviceIOProc : audioOutputDeviceIOProc;
    if (core->deviceID != kAudioDeviceUnknown) {
        assert(coreaudio_unlock(core, __func__) == 0 &&
               "unlock failed before removing format listener");
        coreaudio_remove_format_change_listener(old_device_id, core);
        assert(coreaudio_lock(core, __func__) == 0 &&
               "lock failed after removing format listener");
        status = coreaudio_voice_change_fini(core);
        if (status != kAudioHardwareNoError) {
            if (!is_input && had_alias) {
                coreaudio_update_alias_state_after_rebuild(core, false);
            }
            coreaudio_log(
                "device switch failed io=%s old_device=%" PRIu32
                " stage=old-ioproc-destroy status=%" PRId32 "\n",
                is_input ? "input" : "output",
                (uint32_t)old_device_id,
                (int32_t)status);
            return kAudioHardwareIllegalOperationError;
        }
        coreaudio_destroy_sample_rate_conversion_object(core);
    }
    desired_frame_size = core->audioDevicePropertyBufferFrameSize;
    err = coreaudio_voice_change_init(
        core, desired_frame_size, ioproc, is_input || had_alias);
    if (err) {
        coreaudio_rollback_voice_change(core, false, was_playing);
        coreaudio_log(
            "device switch failed io=%s old_device=%" PRIu32
            " stage=voice-init\n",
            is_input ? "input" : "output",
            (uint32_t)old_device_id);
        return kAudioHardwareIllegalOperationError;
    }
    if (!is_input) {
        coreaudio_reset_output_converter_state(core);
        core->outputStartPending = false;
        core->outputDrainPending = false;
    }
    core->playing = was_playing;
    playback_state_update_result =
        coreaudio_voice_change_update_dev_playback(
            core, ioproc, was_aliased);
    if (playback_state_update_result != 0) {
        AudioDeviceID failed_device_id = core->deviceID;

        coreaudio_rollback_voice_change(core, false, was_playing);
        coreaudio_log(
            "device switch failed io=%s old_device=%" PRIu32
            " new_device=%" PRIu32 " stage=ioproc-create\n",
            is_input ? "input" : "output",
            (uint32_t)old_device_id,
            (uint32_t)failed_device_id);
        return kAudioHardwareIllegalOperationError;
    }
    assert(coreaudio_unlock(core, __func__) == 0 &&
           "unlock failed before adding format listener");
    status = coreaudio_add_format_change_listener(
        core, coreaudio_io_type(is_input));
    assert(coreaudio_lock(core, __func__) == 0 &&
           "lock failed after adding format listener");
    if (status != kAudioHardwareNoError) {
        AudioDeviceID failed_device_id = core->deviceID;

        coreaudio_rollback_voice_change(core, true, was_playing);
        coreaudio_log(
            "device switch failed io=%s old_device=%" PRIu32
            " new_device=%" PRIu32 " stage=format-listener"
            " status=%" PRId32 "\n",
            is_input ? "input" : "output",
            (uint32_t)old_device_id,
            (uint32_t)failed_device_id,
            (int32_t)status);
        return kAudioHardwareIllegalOperationError;
    }
    coreaudio_log(
        "voice rebuild complete reason=%s io=%s old_device=%" PRIu32
        " new_device=%" PRIu32 " restored_playing=%d\n",
        event_name,
        is_input ? "input" : "output",
        (uint32_t)old_device_id,
        (uint32_t)core->deviceID,
        was_playing);
    return kAudioHardwareNoError;
}

static void coreaudio_remove_format_change_listener(
    AudioDeviceID device_id,
    coreaudioVoiceBase *core)
{
    AudioObjectPropertyAddress stereo_addr = {
        kAudioDevicePropertyPreferredChannelsForStereo,
        core->isInput ? kAudioDevicePropertyScopeInput :
                        kAudioDevicePropertyScopeOutput,
        kAudioObjectPropertyElementMasterOrMain
    };
    AudioObjectPropertyListenerProc callback;
    UInt32 i;
    OSStatus status;

    if (device_id == kAudioDeviceUnknown) {
        return;
    }

    callback = core->isInput ? audioFormatChangeListenerProcForInput :
                               audioFormatChangeListenerProcForOutput;
    for (i = 0; i < core->formatChangeListenerCount; ++i) {
        AudioObjectPropertyAddress *addr =
            &core->formatChangeAddrs[i];

        status = AudioObjectRemovePropertyListener(
            device_id, addr, callback, core);
        coreaudio_log(
            "format listener remove io=%s device=%" PRIu32
            " selector=%s scope=%s status=%" PRId32 "\n",
            core->isInput ? "input" : "output",
            (uint32_t)device_id,
            coreaudio_property_selector_to_string(
                addr->mSelector),
            coreaudio_property_scope_to_string(
                addr->mScope),
            (int32_t)status);
    }
    core->formatChangeListenerCount = 0;
    if (core->hasStereoRoutingListener) {
        status = AudioObjectRemovePropertyListener(
            device_id, &stereo_addr, callback, core);
        coreaudio_log(
            "stereo routing listener remove io=%s device=%" PRIu32
            " scope=%s status=%" PRId32 "\n",
            core->isInput ? "input" : "output",
            (uint32_t)device_id,
            coreaudio_property_scope_to_string(stereo_addr.mScope),
            (int32_t)status);
        core->hasStereoRoutingListener = false;
    }
}

static OSStatus coreaudio_add_format_change_listener(
    coreaudioVoiceBase *core,
    const char *typ)
{
    Boolean is_input = core->isInput;
    AudioObjectPropertyAddress candidates[] = {
        {
            kAudioDevicePropertyNominalSampleRate,
            is_input ? kAudioDevicePropertyScopeInput :
                       kAudioDevicePropertyScopeOutput,
            kAudioObjectPropertyElementMasterOrMain
        },
        {
            kAudioDevicePropertyStreamFormat,
            is_input ? kAudioDevicePropertyScopeInput :
                       kAudioDevicePropertyScopeOutput,
            kAudioObjectPropertyElementMasterOrMain
        },
        {
            kAudioDevicePropertyNominalSampleRate,
            kAudioObjectPropertyScopeGlobal,
            kAudioObjectPropertyElementMasterOrMain
        },
        {
            kAudioDevicePropertyStreamFormat,
            kAudioObjectPropertyScopeGlobal,
            kAudioObjectPropertyElementMasterOrMain
        },
    };
    AudioObjectPropertyListenerProc callback =
        is_input ? audioFormatChangeListenerProcForInput :
                   audioFormatChangeListenerProcForOutput;
    AudioObjectPropertyAddress stereo_addr = {
        kAudioDevicePropertyPreferredChannelsForStereo,
        is_input ? kAudioDevicePropertyScopeInput :
                   kAudioDevicePropertyScopeOutput,
        kAudioObjectPropertyElementMasterOrMain
    };
    OSStatus status = kAudioHardwareUnknownPropertyError;
    size_t i;

    core->formatChangeListenerCount = 0;
    core->hasStereoRoutingListener = false;
    for (i = 0; i < ARRAY_SIZE(candidates); ++i) {
        bool has_property =
            AudioObjectHasProperty(core->deviceID, &candidates[i]);

        coreaudio_log(
            "format listener probe io=%s device=%" PRIu32
            " candidate=%zu selector=%s scope=%s has_property=%d\n",
            is_input ? "input" : "output",
            (uint32_t)core->deviceID,
            i,
            coreaudio_property_selector_to_string(
                candidates[i].mSelector),
            coreaudio_property_scope_to_string(
                candidates[i].mScope),
            has_property);
        if (!has_property) {
            continue;
        }

        status = AudioObjectAddPropertyListener(
            core->deviceID, &candidates[i], callback, core);
        coreaudio_log(
            "format listener add io=%s device=%" PRIu32
            " candidate=%zu selector=%s scope=%s status=%" PRId32 "\n",
            is_input ? "input" : "output",
            (uint32_t)core->deviceID,
            i,
            coreaudio_property_selector_to_string(
                candidates[i].mSelector),
            coreaudio_property_scope_to_string(
                candidates[i].mScope),
            (int32_t)status);
        if (status == kAudioHardwareNoError) {
            core->formatChangeAddrs[
                core->formatChangeListenerCount++] = candidates[i];
        }
    }

    if (!core->formatChangeListenerCount) {
        coreaudio_logerr2(
            status, typ,
            "Could not set audio format change listener"
            " for device=%" PRIu32 "\n",
            (uint32_t)core->deviceID);
        return status;
    }
    coreaudio_log(
        "format listeners active io=%s device=%" PRIu32
        " count=%" PRIu32 "\n",
        is_input ? "input" : "output",
        (uint32_t)core->deviceID,
        core->formatChangeListenerCount);

    if (AudioObjectHasProperty(core->deviceID, &stereo_addr)) {
        status = AudioObjectAddPropertyListener(
            core->deviceID, &stereo_addr, callback, core);
        core->hasStereoRoutingListener =
            status == kAudioHardwareNoError;
    } else {
        status = kAudioHardwareUnknownPropertyError;
    }
    coreaudio_log(
        "stereo routing listener add io=%s device=%" PRIu32
        " scope=%s status=%" PRId32 " active=%d\n",
        is_input ? "input" : "output",
        (uint32_t)core->deviceID,
        coreaudio_property_scope_to_string(stereo_addr.mScope),
        (int32_t)status,
        core->hasStereoRoutingListener);

    return kAudioHardwareNoError;
}

static void coreaudio_remove_listeners(AudioDeviceID device_id,
                                      Boolean is_input,
                                      coreaudioVoiceBase *core)
{
    AudioObjectPropertySelector selector =
        is_input ? kAudioHardwarePropertyDefaultInputDevice :
                   kAudioHardwarePropertyDefaultOutputDevice;
    const AudioObjectPropertyAddress voice_addr = {
        selector, kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMasterOrMain
    };
    OSStatus status;

    coreaudio_remove_format_change_listener(device_id, core);
    if (!core->hasDefaultDeviceListener) {
        return;
    }

    status = AudioObjectRemovePropertyListener(
        kAudioObjectSystemObject, &voice_addr,
        coreaudio_handle_voice_change, core);
    coreaudio_log(
        "default device listener remove io=%s selector=%s status=%" PRId32 "\n",
        is_input ? "input" : "output",
        coreaudio_property_selector_to_string(selector),
        (int32_t)status);
    core->hasDefaultDeviceListener = false;
}

static OSStatus coreaudio_add_listners(coreaudioVoiceBase *core,
                                       const char *typ)
{
    OSStatus status;
    Boolean is_input = core->isInput;

    if (core->deviceID != kAudioDeviceUnknown) {
        coreaudio_remove_listeners(core->deviceID, is_input, core);
    }

    status = coreaudio_add_format_change_listener(core, typ);
    if (status != kAudioHardwareNoError) {
        core->deviceID = kAudioDeviceUnknown;
        return status;
    }

    AudioObjectPropertySelector selector =
        is_input ? kAudioHardwarePropertyDefaultInputDevice :
                   kAudioHardwarePropertyDefaultOutputDevice;
    const AudioObjectPropertyAddress voice_addr = {
        selector, kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMasterOrMain
    };

    status =
        AudioObjectAddPropertyListener(kAudioObjectSystemObject, &voice_addr,
                                       coreaudio_handle_voice_change, core);
    coreaudio_log(
        "default device listener add io=%s selector=%s status=%" PRId32 "\n",
        is_input ? "input" : "output",
        coreaudio_property_selector_to_string(selector),
        (int32_t)status);
    if (status != kAudioHardwareNoError) {
        coreaudio_logerr2(status, typ,
                          "Could not set voice property change listener\n");
        AudioObjectRemovePropertyListener(kAudioObjectSystemObject, &voice_addr,
                                          coreaudio_handle_voice_change, core);
        coreaudio_remove_format_change_listener(core->deviceID, core);
    } else {
        core->hasDefaultDeviceListener = true;
    }

    return status;
}

static int coreaudio_init_base_impl(coreaudioVoiceBase *core,
                                    UInt32 desired_frame_size,
                                    AudioDeviceIOProc ioproc)
{
    OSStatus status;
    int err;
    const char *typ = coreaudio_io_type(core->isInput);
    AudioValueRange frameRange;

#if DEBUG_COREAUDIO
    Boolean isInput = core->isInput;
#endif
    core->shuttingDown = false;

    status = coreaudio_get_voice(&core->deviceID, core->isInput);
    if (status != kAudioHardwareNoError) {
        coreaudio_logerr2 (status, typ,
                           "Could not get default %s device\n", typ);
        return -1;
    }
    if (core->deviceID == kAudioDeviceUnknown) {
        dolog ("Could not initialize %s - Unknown Audiodevice\n", typ);
        return -1;
    }
    core->callbackBufferLayoutLogged = false;
    core->callbackDeviceMismatchLogged = false;
    coreaudio_log_device_identity(
        core->deviceID, core->isInput, "initialization");
    coreaudio_log_stream_configuration(
        core->deviceID, core->isInput, "initialization");

    core->aliased = false;
    core->hasAlias = false;
    core->playing = false;

    if (core->isInput) {
        if (sOutputVoice) {
            if (sOutputVoice->core.deviceID == core->deviceID) {
                DCORE("Input is using the same device id as output!");
                core->aliased = true;
                sOutputVoice->core.hasAlias = true;
            }
        }
    }

    /* get minimum and maximum buffer frame sizes */
    status = coreaudio_get_framesizerange(core->deviceID, &frameRange,
                                          core->isInput);
    if (status != kAudioHardwareNoError) {
        coreaudio_logerr2 (status, typ,
                           "Could not get device buffer frame range\n");
        return -1;
    }
    coreaudio_log(
        "buffer frame range phase=initialization io=%s device=%" PRIu32
        " requested=%" PRIu32 " min=%.0f max=%.0f\n",
        core->isInput ? "input" : "output",
        (uint32_t)core->deviceID,
        desired_frame_size,
        frameRange.mMinimum,
        frameRange.mMaximum);

    DCORE("frame size range: %u %u",
          (uint32_t)frameRange.mMinimum,
          (uint32_t)frameRange.mMaximum);

    if (frameRange.mMinimum > desired_frame_size) {
        core->audioDevicePropertyBufferFrameSize = (UInt32) frameRange.mMinimum;
        dolog ("warning: Upsizing Buffer Frames to %f\n", frameRange.mMinimum);
    } else if (frameRange.mMaximum < desired_frame_size) {
        core->audioDevicePropertyBufferFrameSize = (UInt32) frameRange.mMaximum;
        dolog ("warning: Downsizing Buffer Frames to %f\n", frameRange.mMaximum);
    } else {
        core->audioDevicePropertyBufferFrameSize = desired_frame_size;
    }

    DCORE("wanted framesize of %d", core->audioDevicePropertyBufferFrameSize);

    /* set Buffer Frame Size */
    status = coreaudio_set_framesize(core->deviceID,
                                     &core->audioDevicePropertyBufferFrameSize,
                                     core->isInput);
    if (status != kAudioHardwareNoError) {
        coreaudio_logerr2 (status, typ,
                           "Could not set device buffer frame size %" PRIu32 "\n",
                           (uint32_t)core->audioDevicePropertyBufferFrameSize);
        return -1;
    }
    core->audioDeviceActualFrameSizeConsideringConversion =
        core->audioDevicePropertyBufferFrameSize;

    /* get Buffer Frame Size */
    status = coreaudio_get_framesize(core->deviceID,
                                     &core->audioDevicePropertyBufferFrameSize,
                                     core->isInput);
    if (status != kAudioHardwareNoError) {
        coreaudio_logerr2 (status, typ,
                           "Could not get device buffer frame size\n");
        return -1;
    }
    coreaudio_log(
        "buffer frame size phase=initialization io=%s device=%" PRIu32
        " requested=%" PRIu32 " actual=%" PRIu32 "\n",
        core->isInput ? "input" : "output",
        (uint32_t)core->deviceID,
        desired_frame_size,
        core->audioDevicePropertyBufferFrameSize);

    /* get StreamFormat */
    status = coreaudio_get_streamformat(
        core->deviceID, &core->hwBasicDescription, core->isInput);
    if (status != kAudioHardwareNoError) {
        coreaudio_logerr2 (status, typ,
                           "Could not get Device Stream properties\n");
        core->deviceID = kAudioDeviceUnknown;
        return -1;
    }

    status = coreaudio_check_and_fixup_streamformat(core, core->isInput);

    if (status != kAudioHardwareNoError) {
        coreaudio_logerr2 (status, typ,
                           "Stream format needed fixing, but could not fixup stream format\n");
        core->deviceID = kAudioDeviceUnknown;
        return -1;
    }
    coreaudio_update_preferred_stereo_channels(
        core, "initialization");

    /* At this point, we have a stream format that we're happy with, and now
     * decide to do conversion or not.  We also take advantage of the fact that
     * linear PCM means 1 : 1 frames and packets on this platform */

    core->conversionNeeded = false;
    core->converter = 0;
    core->hwSampleRate = (float)core->hwBasicDescription.mSampleRate;
    core->wantedSampleRate = (float)core->current_audio_setting.freq;

    DCORE("sw format properties:");
    DCORE("sample rate: %f", (float)core->current_audio_setting.freq);
    DCORE("num channels: %d", core->current_audio_setting.nchannels);
    DCORE("format: 0x%x %s", (uint32_t)core->current_audio_setting.fmt,
          audio_format_to_string(core->current_audio_setting.fmt));
    DCORE("endianness: 0x%x", core->current_audio_setting.endianness);

    DCORE("sample rate: hw: %f wanted: %f hwframesize: %d",
          core->hwSampleRate,
          core->wantedSampleRate,
          core->audioDevicePropertyBufferFrameSize);

    DCORE("other hw format properties:");
    DCORE("bits per channel: %d", core->hwBasicDescription.mBitsPerChannel);
    DCORE("bytes per frame: %d", core->hwBasicDescription.mBytesPerFrame);
    DCORE("bytes per packet: %d", core->hwBasicDescription.mBytesPerPacket);
    DCORE("channels per frame: %d", core->hwBasicDescription.mChannelsPerFrame);
    DCORE("format flags: 0x%x linear pcm flags: %s",
          core->hwBasicDescription.mFormatFlags,
          coreaudio_show_linear_pcm_flags(core->hwBasicDescription.mFormatFlags));
    DCORE("format id: 0x%x %s",
          core->hwBasicDescription.mFormatID,
          coreaudio_get_format_name_from_id(core->hwBasicDescription.mFormatID) );
    DCORE("frames per packet: %d", core->hwBasicDescription.mFramesPerPacket);
    DCORE("sample rate: %f", core->hwBasicDescription.mSampleRate);

    /* Setup sample rate conversion if necessary. */
    err = coreaudio_init_or_redo_sample_rate_conversion(core, core->isInput);

    if (err)
    {
        coreaudio_logerr2 (err, typ,
            "Could not create suitable audio conversion object for converting between "
            "%f Hz (hw) and %f Hz (sw)\n", core->hwSampleRate, core->wantedSampleRate);
        return -1;
    }

    core->ioprocid = NULL;
    return 0;
}

static int coreaudio_init_base(coreaudioVoiceBase *core, struct audsettings *as,
                               void *drv_opaque, AudioDeviceIOProc ioproc,
                               Boolean is_input)
{
    OSStatus status;
    CoreaudioConf *conf = drv_opaque;
    const char *typ = coreaudio_io_type(core->isInput);
    int err;

    core->formatChangeListenerCount = 0;
    core->hasStereoRoutingListener = false;
    core->hasDefaultDeviceListener = false;
    core->callbackBufferLayoutLogged = false;
    core->callbackDeviceMismatchLogged = false;
    core->inputIOProcStarted = false;
    core->inputStartPending = false;
    err = pthread_mutex_init(&core->mutex, NULL);
    if (err) {
        dolog("Could not create mutex\nReason: %s\n", strerror(err));
        return -1;
    }

    {
        g_auto(CoreaudioScopedStaticHashLock) static_scoped_lock =
            coreaudio_hashset_lock();
        if (!coreaudio_has_item_in_set(s_active_core_pointers, core)) {
            coreaudio_insert_to_set(s_active_core_pointers, core);
        }
    }

    core->current_audio_setting = *as;
    coreaudio_log(
        "voice initialization begin io=%s requested_rate=%d"
        " requested_channels=%d requested_format=%s"
        " buffer_frames=%d buffer_count=%d\n",
        is_input ? "input" : "output",
        as->freq,
        as->nchannels,
        audio_format_to_string(as->fmt),
        conf->buffer_frames,
        conf->nbuffers);

    err = coreaudio_init_base_impl(core, conf->buffer_frames, ioproc);
    if (err) {
        goto fail;
    }

    err = coreaudio_update_device_playback_state(core, ioproc);
    if (err) {
        goto fail;
    }

    status = coreaudio_add_listners(core, typ);
    if (status != kAudioHardwareNoError) {
        err = -1;
        goto fail;
    }

    coreaudio_log(
        "voice initialization complete io=%s device=%" PRIu32
        " alias=%d has_alias=%d conversion=%d channels=%" PRIu32
        " buffer_frames=%" PRIu32
        " stereo_left=%" PRIu32 " stereo_right=%" PRIu32
        " stereo_source=%s stereo_listener=%d\n",
        core->isInput ? "input" : "output",
        (uint32_t)core->deviceID,
        core->aliased,
        core->hasAlias,
        core->conversionNeeded,
        core->hwBasicDescription.mChannelsPerFrame,
        core->audioDevicePropertyBufferFrameSize,
        core->stereoChannelLeft + 1,
        core->stereoChannelRight + 1,
        core->hasPreferredStereoChannels ? "device-property" : "fallback",
        core->hasStereoRoutingListener);
    return 0;

fail:
    coreaudio_log(
        "voice initialization failed io=%s device=%" PRIu32
        " stage=setup err=%d\n",
        is_input ? "input" : "output",
        (uint32_t)core->deviceID,
        err);
    coreaudio_remove_listeners(core->deviceID, core->isInput, core);

    coreaudio_fini_device(core);
    coreaudio_destroy_sample_rate_conversion_object(core);

    {
        g_auto(CoreaudioScopedStaticHashLock) static_scoped_lock =
            coreaudio_hashset_lock();
        coreaudio_remove_from_set(s_active_core_pointers, core);
    }

    pthread_mutex_destroy(&core->mutex);
    return err ? err : -1;
}

static void coreaudio_fini_base(coreaudioVoiceBase *core)
{
    int err;
    AudioDeviceID device_id = core->deviceID;

    {
        g_auto(CoreaudioScopedStaticHashLock) static_scoped_lock =
            coreaudio_hashset_lock();
        coreaudio_remove_from_set(s_active_core_pointers, core);
    }

    coreaudio_remove_listeners(device_id, core->isInput, core);

    coreaudio_fini_device(core);
    coreaudio_destroy_sample_rate_conversion_object(core);

    err = pthread_mutex_destroy(&core->mutex);
    if (err && err != EINVAL) {
        dolog("Could not destroy mutex\nReason: %s\n", strerror(err));
    }
}

static const char *coreaudio_ctl_command_string(int cmd)
{
    switch (cmd) {
    case VOICE_ENABLE:
        return "VOICE_ENABLE";
    case VOICE_DISABLE:
        return "VOICE_DISABLE";
    default:
        return "VOICE_UNKNOWN";
    }
}

static int coreaudio_ctl_base (coreaudioVoiceBase *core, int cmd)
{
    OSStatus status = kAudioHardwareNoError;
    Boolean isInput;
    const char *cmd_str = coreaudio_ctl_command_string(cmd);
    AudioDeviceID device_id;
    AudioDeviceIOProcID ioprocid;
    bool playing;
    bool other_voice_playing = false;
    bool aliased;
    bool has_alias;
    bool input_ioproc_started;

    g_auto(CoreaudioScopedStaticHashLock) static_scoped_lock =
        coreaudio_hashset_lock();
    if (!coreaudio_has_item_in_set(s_active_core_pointers, core)) {
        /*
         * already fini'ed
         */
        return 0;
    }

    /*
     * at least, core is not destroyed
     */
    isInput = core->isInput;
    device_id = core->deviceID;

    DCORE("Calling coreaudio_ctl_base with device %p: cmd(%s)",
          core->deviceID, cmd_str);

    {
        g_auto(CoreAudioScopedLock) scoped_lock;
        coreaudio_scoped_lock(&scoped_lock, core);
        playing = core->playing;
        aliased = core->aliased;
        has_alias = core->hasAlias;
        input_ioproc_started = core->inputIOProcStarted;
        if ((aliased || has_alias) && core->otherVoice) {
            other_voice_playing = core->otherVoice->playing;
        }
        ioprocid = core->ioprocid;
    }


    /* For aliased audio device IDs, we need to only start in HW if we go from
     * both voices stopped to one of them playing, * and to stop only if both
     * sides transition from playing to stopped. */
    switch (cmd) {
    case VOICE_ENABLE:
        /* start playback */
        {
            g_auto(CoreAudioScopedLock) scoped_lock;
            coreaudio_scoped_lock(&scoped_lock, core);
            if (core->isInput) {
                core->converterInputFramesCopiedForNextConversion = 0;
                core->converterInputFrameConsumedPos = 0;
                core->inputConverterError = kAudioHardwareNoError;
            } else {
                coreaudio_reset_output_runtime_state(core);
                core->converterResetPending = core->conversionNeeded;
                core->outputStartPending = true;
            }
        }

        if (!isInput) {
            playing = true;
        } else {
            if (!input_ioproc_started) {
                g_auto(CoreAudioScopedLock) scoped_lock;
                coreaudio_scoped_lock(&scoped_lock, core);
                core->inputStartPending = true;
            }
            playing = true;
        }
        break;

    case VOICE_DISABLE:
        /* stop playback */
        {
            g_auto(CoreAudioScopedLock) scoped_lock;
            coreaudio_scoped_lock(&scoped_lock, core);
            coreaudio_reset_output_runtime_state(core);
            if (core->isInput) {
                core->inputIOProcStarted = false;
                core->inputStartPending = false;
            }
        }
        if (!audio_is_cleaning_up()) {
            if (aliased || has_alias) {
                playing = false;
                bool stopDevice = !playing && !other_voice_playing;
                if (stopDevice) {
                    AudioDeviceIOProcID stop_ioprocid = ioprocid;

                    if (aliased && core->otherVoice &&
                        core->otherVoice->ioprocid) {
                        stop_ioprocid = core->otherVoice->ioprocid;
                    }
                    status = AudioDeviceStop(device_id, stop_ioprocid);
                    if (status != kAudioHardwareNoError) {
                        coreaudio_logerr (status, "Could not pause %s\n",
                                          isInput ? "recording" : "playback");
                    }
                }
            } else {
                if (isPlaying(device_id, isInput)) {
                    status = AudioDeviceStop(device_id, ioprocid);
                    if (status != kAudioHardwareNoError) {
                        coreaudio_logerr (status, "Could not pause %s\n",
                                          isInput ? "recording" : "playback");
                    }
                }
            }
        }
        playing = false;
        break;
    }
    {
        g_auto(CoreAudioScopedLock) scoped_lock;
        coreaudio_scoped_lock(&scoped_lock, core);
        core->playing = playing;
    }
    coreaudio_log(
            "voice event cmd=%s status=%d is_input=%d device=%" PRIu32
            " playing=%d conversion=%d\n",
            cmd_str,
            (int)status,
            core->isInput,
            (uint32_t)core->deviceID,
            playing,
            core->conversionNeeded);
    return 0;
}

static int coreaudio_run_out (HWVoiceOut *hw, int live)
{
    int decr;
    coreaudioVoiceBase *core = &((coreaudioVoiceOut *)hw)->core;
    bool start_output = false;
    AudioDeviceID start_device_id = kAudioDeviceUnknown;
    AudioDeviceIOProcID start_ioprocid = NULL;
    int start_threshold = 0;
    OSStatus converter_reset_error = kAudioHardwareNoError;
    OSStatus converter_error = kAudioHardwareNoError;

    if (coreaudio_lock (core, "coreaudio_run_out")) {
        return 0;
    }

    if (core->decr > live) {
        ldebug ("core->decr %d live %d core->live %d\n",
                core->decr,
                live,
                core->live);
    }

    decr = audio_MIN (core->decr, live);
    core->decr -= decr;

    core->live = live - decr;
    hw->rpos = core->pos;
    core->outputDrainPending = hw->pending_disable && core->live > 0;
    converter_reset_error = core->converterResetError;
    core->converterResetError = kAudioHardwareNoError;
    converter_error = core->converterError;
    core->converterError = kAudioHardwareNoError;
    if (core->outputStartPending) {
        start_threshold = coreaudio_output_start_threshold(core);
        if ((core->live >= start_threshold || core->outputDrainPending) &&
            core->deviceID != kAudioDeviceUnknown &&
            core->ioprocid) {
            core->outputStartPending = false;
            start_output = true;
            start_device_id = core->deviceID;
            start_ioprocid = core->ioprocid;
        }
    }

    coreaudio_unlock (core, "coreaudio_run_out");
    if (converter_reset_error != kAudioHardwareNoError) {
        coreaudio_logerr(converter_reset_error,
                         "Could not reset output converter in callback\n");
    }
    if (converter_error != kAudioHardwareNoError) {
        coreaudio_logerr(converter_error,
                         "Output converter failed in callback\n");
    }
    if (start_output) {
        OSStatus status = kAudioHardwareNoError;

        if (!isPlaying(start_device_id, false)) {
            status = AudioDeviceStart(start_device_id, start_ioprocid);
        }
        coreaudio_log(
            "device delayed start io=output device=%" PRIu32
            " status=%" PRId32 " live=%d threshold=%d\n",
            (uint32_t)start_device_id,
            (int32_t)status,
            live,
            start_threshold);
        if (status != kAudioHardwareNoError) {
            coreaudio_logerr(status, "Could not start delayed playback\n");
            if (!coreaudio_lock(core, "coreaudio_run_out(start_failed)")) {
                core->outputStartPending = true;
                coreaudio_unlock(core, "coreaudio_run_out(start_failed)");
            }
        }
    }
    return decr;
}

static OSStatus converterInputDataProc(
    AudioConverterRef converter,
    UInt32* numFramesConsumeInOut,
    AudioBufferList* bufferList,
    AudioStreamPacketDescription* outFrameDescription,
    void* userData)
{
    OSStatus err;
    coreaudioVoiceBase *core = (coreaudioVoiceBase *) userData;
    uint32_t consumeWanted;
    uint32_t consumeActual;
    uint32_t consumeRemaining;
    int bytesPerFrame;
    int numChannels;
    g_auto(CoreAudioScopedLock) scoped_lock;

    coreaudio_scoped_lock(&scoped_lock, core);
    consumeWanted = *numFramesConsumeInOut;
    consumeActual = core->converterInputFramesRequired;
    bytesPerFrame = core->hwBasicDescription.mBytesPerFrame;
    numChannels = core->hwBasicDescription.mChannelsPerFrame;
    (void)outFrameDescription;

    D("consume wanted: %u", consumeWanted);
    D("consumed packet pos: %u", core->converterInputFrameConsumedPos);
    D("input packet count: %u", core->converterInputFramesRequired);
    consumeRemaining =
        consumeActual - core->converterInputFrameConsumedPos;
    *numFramesConsumeInOut =
        consumeWanted < consumeRemaining ? consumeWanted : consumeRemaining;
    D("consuming %d", *numFramesConsumeInOut);

    if (core->converterInputFrameConsumedPos == 0) {
        memcpy(core->converterInputBufferForAudioConversion,
                core->converterInputBuffer,
                core->converterInputFramesRequired * bytesPerFrame);
    }

    bufferList->mNumberBuffers = 1;
    bufferList->mBuffers[0].mData =
        core->converterInputBufferForAudioConversion +
            core->converterInputFrameConsumedPos * bytesPerFrame;
    bufferList->mBuffers[0].mDataByteSize = *numFramesConsumeInOut * bytesPerFrame;
    bufferList->mBuffers[0].mNumberChannels = numChannels;
    core->converterInputFrameConsumedPos += *numFramesConsumeInOut;

    return kAudioHardwareNoError;
}

static OSStatus audioOutputDeviceIOProc(
    AudioDeviceID inDevice,
    const AudioTimeStamp* inNow,
    const AudioBufferList* inInputData,
    const AudioTimeStamp* inInputTime,
    AudioBufferList* outOutputData,
    const AudioTimeStamp* inOutputTime,
    void* hwptr);

static OSStatus audioInputDeviceIOProc(
    AudioDeviceID inDevice,
    const AudioTimeStamp* inNow,
    const AudioBufferList* inInputData,
    const AudioTimeStamp* inInputTime,
    AudioBufferList* outOutputData,
    const AudioTimeStamp* inOutputTime,
    void* hwptr);

static OSStatus audioInputDeviceIOProcLocked(
    AudioDeviceID inDevice,
    const AudioTimeStamp* inNow,
    const AudioBufferList* inInputData,
    const AudioTimeStamp* inInputTime,
    AudioBufferList* outOutputData,
    const AudioTimeStamp* inOutputTime,
    void* hwptr);

/* Sometimes we can create an audio device where both input and output voices
 * map to the same CoreAudio handle. This is common with some USB headsets and
 * microphones like the Elgato Wave:3 that are capable of both input and
 * output. In these cases, we detect that one coreaudioVoiceBase is actually an
 * alias of another (and assume that input is always the alias of output), and
 * then re-purpose audioOutputDeviceIOProc to perform both input and output
 * processing. */
static void coreaudio_run_input_proc_for_alias(
    coreaudioVoiceBase* core,
    const AudioTimeStamp* inNow,
    const AudioBufferList* inInputData,
    const AudioTimeStamp* inInputTime,
    AudioBufferList* outOutputData,
    const AudioTimeStamp* inOutputTime) {
    coreaudioVoiceBase *input_core = core->otherVoice;

    if (core->hasAlias &&
        input_core &&
        coreaudio_has_item_in_set(s_active_core_pointers, input_core) &&
        input_core->aliased &&
        input_core->deviceID == core->deviceID) {
        if (inInputData && inInputData->mNumberBuffers &&
            inInputData->mBuffers[0].mDataByteSize) {
            audioInputDeviceIOProcLocked(
                    core->deviceID,
                    inNow,
                    inInputData,
                    inInputTime,
                    outOutputData,
                    inOutputTime,
                    input_core->hw.in);
        }
    }
}

/* callback to feed audiooutput buffer */
static OSStatus audioOutputDeviceIOProc(
    AudioDeviceID inDevice,
    const AudioTimeStamp* inNow,
    const AudioBufferList* inInputData,
    const AudioTimeStamp* inInputTime,
    AudioBufferList* outOutputData,
    const AudioTimeStamp* inOutputTime,
    void* hwptr)
{
    g_auto(CoreaudioScopedStaticHashLock) static_scoped_lock =
        coreaudio_hashset_trylock();
    if (!static_scoped_lock.locked) {
        coreaudio_silence_output_buffers(outOutputData);
        coreaudio_log(
            "%s: hashset trylock busy io=output device=%" PRIu32
            " reason=hashset-busy action=silence\n",
            __func__, (uint32_t)inDevice);
        return kAudioHardwareNoError;
    }
    OSStatus err = kAudioHardwareNoError;
    UInt32 frame, frameCount, frameCountHw;
    UInt32 requestedFrameCount = 0;
    UInt32 convertedFrameCount = 0;
    const char *outputReason = "rendered";
    int64_t callback_delta_ns;
    CoreaudioPcmStats inputStats = { 0 };
    CoreaudioPcmStats outputStats = { 0 };
    float *out;
    HWVoiceOut *hw = hwptr;
    coreaudioVoiceBase *core = &((coreaudioVoiceOut *) hw)->core;
    if (!coreaudio_has_item_in_set(s_active_core_pointers, core)) {
        return 0;
    }
    int bytesPerFrame;
    int numChannels;
    int rpos, live;
    AudioConverterRef copiedConverter;

#ifndef FLOAT_MIXENG
#ifdef RECIPROCAL
    const float scale = 1.f / UINT_MAX;
#else
    const float scale = UINT_MAX;
#endif
#endif

    if (core->shuttingDown) {
        return 0;
    }
    if (!outOutputData || !outOutputData->mNumberBuffers ||
        !outOutputData->mBuffers[0].mData) {
        coreaudio_run_input_proc_for_alias(
            core, inNow, inInputData, inInputTime,
            outOutputData, inOutputTime);
        return 0;
    }

    if (coreaudio_lock (core, "audioOutputDeviceIOProc")) {
        inInputTime = 0;
        return 0;
    }

    if (!coreaudio_callback_device_matches(core, inDevice)) {
        coreaudio_silence_output_buffers(outOutputData);
        coreaudio_unlock(core, "audioOutputDeviceIOProc(stale_device)");
        return 0;
    }
    coreaudio_log_callback_buffer_layout(core, inDevice, outOutputData);
    if (outOutputData->mNumberBuffers != 1 ||
        outOutputData->mBuffers[0].mNumberChannels !=
            core->hwBasicDescription.mChannelsPerFrame) {
        coreaudio_silence_output_buffers(outOutputData);
        coreaudio_unlock(core, "audioOutputDeviceIOProc(unsupported_layout)");
        coreaudio_run_input_proc_for_alias(
            core, inNow, inInputData, inInputTime,
            outOutputData, inOutputTime);
        return 0;
    }
    out = outOutputData->mBuffers[0].mData;
    frameCount = core->audioDevicePropertyBufferFrameSize;
    numChannels = core->hwBasicDescription.mChannelsPerFrame;
    bytesPerFrame = core->hwBasicDescription.mBytesPerFrame;
    frameCountHw = bytesPerFrame > 0 ?
        outOutputData->mBuffers[0].mDataByteSize / bytesPerFrame : 0;
    frameCount = MIN(frameCount, frameCountHw);
    if (core->outputStartPending) {
        coreaudio_silence_output_buffers(outOutputData);
        coreaudio_unlock(core, "audioOutputDeviceIOProc(start_pending)");
        coreaudio_run_input_proc_for_alias(core, inNow, inInputData, inInputTime,
                                           outOutputData, inOutputTime);
        return 0;
    }
    if (core->converterResetPending && core->converter) {
        OSStatus reset_status = AudioConverterReset(core->converter);
        core->converterInputFramesCopiedForNextConversion = 0;
        core->converterInputFramesPaddedForNextConversion = 0;
        core->converterInputFrameConsumedPos = 0;
        core->converterResetPending = false;
        if (reset_status != kAudioHardwareNoError) {
            core->converterResetError = reset_status;
        }
    }
    live = core->live;
    callback_delta_ns = coreaudio_record_output_callback_delta_ns(
        core, qemu_clock_get_ns(QEMU_CLOCK_REALTIME));

    /* If there are no samples, keep the whole callback silent. */
    if (!live) {
        inInputTime = 0;
        coreaudio_silence_output_buffers(outOutputData);
        coreaudio_unlock (core, "audioOutputDeviceIOProc(empty)");

        /* If we're aliased, it's possible that we still have some input to read though. So try that. */
        coreaudio_run_input_proc_for_alias(core, inNow, inInputData, inInputTime, outOutputData, inOutputTime);

        return 0;
    }

    rpos = core->pos;

    /*
     * Feed the converter from the QEMU ring, then map into hardware channels.
     */
    if (core->conversionNeeded) {
        bytesPerFrame = core->hwBasicDescription.mBytesPerFrame;
        frameCountHw = outOutputData->mBuffers[0].mDataByteSize
            / bytesPerFrame;

        if (core->converterInputFramesCopiedForNextConversion * bytesPerFrame >
            core->converterInputBufferSizeBytes) {
            inInputTime = 0;
            D("backpressure. live wanted %d but copied %d frames already",
              live, core->converterInputFramesCopiedForNextConversion);

        } else if (core->converterInputFramesCopiedForNextConversion <
                   core->converterInputFramesRequired) {
            /* Copy in enough of |live| so we can run a conversion. */
            uint32_t copied = core->converterInputFramesCopiedForNextConversion;
            uint32_t available = live > copied ? live - copied : 0;
            uint32_t needed = core->converterInputFramesRequired -
                core->converterInputFramesCopiedForNextConversion;
            uint32_t todo = available > needed ? needed : available;
            int copy_rpos = (rpos + copied) % hw->samples;

            coreaudio_log_ring_buffer_wrap_copy(
                    "converter-input-copy",
                    copy_rpos,
                    todo,
                    hw->samples,
                    live,
                    bytesPerFrame,
                    numChannels,
                    true,
                    callback_delta_ns);

            /* Account for if the user has mono speakers. This is common when
             * using Bluetooth headphones with microphone at the same time. We
             * currently deal with this by copying over every other sample
             * (left channel) */
            if (numChannels < 2) {
                uint8_t* dst  = ((uint8_t*)core->converterInputBuffer) +
                    core->converterInputFramesCopiedForNextConversion * bytesPerFrame;
                coreaudio_copy_mix_ring_left_channel(
                        dst, hw->mix_buf, hw->samples, copy_rpos,
                        todo, bytesPerFrame);
                inputStats = coreaudio_collect_pcm_stats_from_bytes(
                        dst, todo * bytesPerFrame);
            } else if (numChannels == 2 &&
                       core->stereoChannelLeft == 0 &&
                       core->stereoChannelRight == 1) {
                void *dst = ((uint8_t *)core->converterInputBuffer) +
                    core->converterInputFramesCopiedForNextConversion * bytesPerFrame;
                coreaudio_copy_mix_ring_frames(
                        dst, hw->mix_buf, hw->samples, copy_rpos,
                        todo, bytesPerFrame);
                inputStats = coreaudio_collect_pcm_stats_from_bytes(
                        dst, bytesPerFrame * todo);
            } else {
                void *dst = ((uint8_t *)core->converterInputBuffer) +
                    core->converterInputFramesCopiedForNextConversion *
                    bytesPerFrame;
                coreaudio_copy_mix_ring_multichannel(
                    dst, hw->mix_buf, hw->samples, copy_rpos,
                    todo, numChannels,
                    core->stereoChannelLeft,
                    core->stereoChannelRight);
                inputStats = coreaudio_collect_pcm_stats_from_bytes(
                    dst, bytesPerFrame * todo);
            }

            coreaudio_log_pcm_stats_if_needed(
                    core,
                    "converter-input",
                    "converter-input-copy",
                    &inputStats,
                    todo,
                    numChannels,
                    callback_delta_ns);

            core->converterInputFramesCopiedForNextConversion += todo;

            D("converter input copy. live: %d actual copied: %d copied now: %d",
              live, todo, core->converterInputFramesCopiedForNextConversion);
        }

        if (core->outputDrainPending &&
            !core->converterInputFramesPaddedForNextConversion &&
            core->converterInputFramesCopiedForNextConversion <
                core->converterInputFramesRequired &&
            core->converterInputFramesCopiedForNextConversion >= live) {
            uint32_t padding = core->converterInputFramesRequired -
                core->converterInputFramesCopiedForNextConversion;
            uint8_t *padding_start = (uint8_t *)core->converterInputBuffer +
                core->converterInputFramesCopiedForNextConversion *
                    bytesPerFrame;

            memset(padding_start, 0, padding * bytesPerFrame);
            core->converterInputFramesCopiedForNextConversion += padding;
            core->converterInputFramesPaddedForNextConversion = padding;
        }

        if (core->converterInputFramesCopiedForNextConversion <
                core->converterInputFramesRequired) {
            coreaudio_silence_output_buffers(outOutputData);
            coreaudio_unlock (core, "audioOutputDeviceIOProc(empty)");
            coreaudio_run_input_proc_for_alias(
                core, inNow, inInputData, inInputTime,
                outOutputData, inOutputTime);
            return 0;
        }

        /* At this point, we have enough and will do a conversion. */
        D("doing input conversion for required %d packets",
                core->converterInputFramesRequired);

        core->converterInputFrameConsumedPos = 0;
        requestedFrameCount =
            outOutputData->mBuffers[0].mDataByteSize / bytesPerFrame;
        convertedFrameCount = requestedFrameCount;
        D("Number buffers for output data: %d",
                outOutputData->mNumberBuffers);
        D("Channels for first buffer: %d",
                outOutputData->mBuffers[0].mNumberChannels);

        AudioBufferList outputBufferList;
        outputBufferList.mNumberBuffers = 1;
        outputBufferList.mBuffers[0].mNumberChannels =
            core->swBasicDescription.mChannelsPerFrame;
        outputBufferList.mBuffers[0].mDataByteSize =
            convertedFrameCount * core->swBasicDescription.mBytesPerFrame;
        outputBufferList.mBuffers[0].mData = core->converterOutputBuffer;

        copiedConverter = core->converter;
        coreaudio_unlock(core, "audioInputDeviceIOProc");
        err = AudioConverterFillComplexBuffer(
            copiedConverter,
            converterInputDataProc,
            core,
            &convertedFrameCount,
            &outputBufferList,
            0 /* null output packet descriptions */);
        coreaudio_lock(core, "audioInputDeviceIOProc");

        if (err != kAudioHardwareNoError) {
            uint32_t frames_to_release =
                core->converterInputFramesCopiedForNextConversion;
            core->converterError = err;
            outputReason = "converter-error";
            /*
             * Do not trust partially converted data after an AudioConverter
             * error. Keep this callback silent and drop local conversion
             * state so later short sounds do not inherit a bad phase.
             */
            coreaudio_silence_output_buffers(outOutputData);
            convertedFrameCount = 0;
            core->converterInputFrameConsumedPos = frames_to_release;
        } else {
            const float *in_samples = core->converterOutputBuffer;
            float *out_samples = outOutputData->mBuffers[0].mData;
            const int q_channels =
                core->swBasicDescription.mChannelsPerFrame;
            const int h_channels =
                core->hwBasicDescription.mChannelsPerFrame;
            UInt32 q_left;
            UInt32 q_right;

            coreaudio_silence_output_buffers(outOutputData);
            q_left = core->stereoChannelLeft < (UInt32)q_channels ?
                core->stereoChannelLeft : 0;
            q_right = core->stereoChannelRight < (UInt32)q_channels ?
                core->stereoChannelRight :
                (q_channels > 1 ? 1 : 0);
            coreaudio_map_converter_output_channels(
                out_samples,
                in_samples,
                convertedFrameCount,
                q_channels,
                h_channels,
                q_left,
                q_right,
                core->stereoChannelLeft,
                core->stereoChannelRight);
            outputReason = convertedFrameCount < requestedFrameCount ?
                "converter-partial" : "rendered";
        }

        D("after: convertedFrameCount %u", convertedFrameCount);

        frameCountHw = convertedFrameCount;

        {
            uint32_t copied =
                core->converterInputFramesCopiedForNextConversion;
            uint32_t padded =
                core->converterInputFramesPaddedForNextConversion;
            uint32_t consumed = core->converterInputFrameConsumedPos;
            uint32_t real_copied;
            uint32_t real_consumed;
            uint32_t real_remaining;

            if (padded > copied) {
                padded = copied;
            }
            if (consumed > copied) {
                consumed = copied;
            }
            real_copied = copied - padded;
            real_consumed = consumed < real_copied ?
                consumed : real_copied;
            real_remaining = real_copied - real_consumed;

            if (real_consumed) {
                rpos = (core->pos + real_consumed) % hw->samples;
                core->decr += real_consumed;
                core->live = core->live > real_consumed ?
                    core->live - real_consumed : 0;
                core->pos = rpos;
            }

            if (real_remaining && consumed) {
                memmove(
                    core->converterInputBuffer,
                    (uint8_t *)core->converterInputBuffer +
                        consumed * bytesPerFrame,
                    real_remaining * bytesPerFrame);
            }

            core->converterInputFrameConsumedPos = consumed;
            core->converterInputFramesCopiedForNextConversion =
                real_remaining;
            core->converterInputFramesPaddedForNextConversion = 0;
        }

        if (core->converterInputFrameConsumedPos) {
            D("converter consumed %d frames",
              core->converterInputFrameConsumedPos);
        }
    }

    /* If we aren't doing conversion, write directly to our HW's output buffers and increment. */

    if (!core->conversionNeeded) {
        frameCountHw = live < (int)frameCount ? (UInt32)live : frameCount;
        if (frameCountHw < frameCount) {
            coreaudio_silence_output_buffers(outOutputData);
            outputReason = "direct-partial";
        }

        coreaudio_log_ring_buffer_wrap_copy(
                "direct-output",
                rpos,
                frameCountHw,
                hw->samples,
                live,
                bytesPerFrame,
                numChannels,
                false,
                callback_delta_ns);

        /* Map stereo QEMU samples to the selected hardware channels. */
        for (frame = 0; frame < frameCountHw; frame++) {
            const struct st_sample *sample =
                &hw->mix_buf[((UInt32)rpos + frame) % (UInt32)hw->samples];
#ifdef FLOAT_MIXENG
            coreaudio_write_output_frame(
                out,
                numChannels,
                core->stereoChannelLeft,
                core->stereoChannelRight,
                sample->l,
                sample->r);
#else
            float left;
            float right;

#ifdef RECIPROCAL
            left = sample->l * scale;
            right = sample->r * scale;
#else
            left = sample->l / scale;
            right = sample->r / scale;
#endif
            coreaudio_write_output_frame(
                out,
                numChannels,
                core->stereoChannelLeft,
                core->stereoChannelRight,
                left,
                right);
#endif
            out += numChannels;
        }
    }

    if (core->conversionNeeded) {
        D("actually consumed %d and converted %d. output frames wanted; %d",
          core->converterInputFrameConsumedPos, frameCountHw,
          outOutputData->mBuffers[0].mDataByteSize / bytesPerFrame);
    } else {
        rpos = (rpos + frameCountHw) % hw->samples;
        core->decr += frameCountHw;
        requestedFrameCount = frameCount;
        convertedFrameCount = frameCountHw;
        core->live -= frameCountHw;
        core->pos = rpos;
    }

    outputStats = coreaudio_collect_pcm_stats_from_output(
            outOutputData,
            requestedFrameCount,
            bytesPerFrame);
    coreaudio_log_pcm_stats_if_needed(
            core,
            "output",
            outputReason,
            &outputStats,
            requestedFrameCount,
            numChannels,
            callback_delta_ns);

    coreaudio_unlock (core, "audioOutputDeviceIOProc");

    /* Do we need to handle input for our alias too? */
    coreaudio_run_input_proc_for_alias(core, inNow, inInputData, inInputTime, outOutputData, inOutputTime);

    return 0;
}

static int coreaudio_write (SWVoiceOut *sw, void *buf, int len)
{
    return audio_pcm_sw_write (sw, buf, len);
}

static void coreaudio_link(void* obj, bool calledFromInput)
{
    if (calledFromInput) {
        coreaudioVoiceIn* hwVoiceIn = (coreaudioVoiceIn*)obj;
        sInputVoice = hwVoiceIn;
    } else {
        coreaudioVoiceOut* hwVoiceOut = (coreaudioVoiceOut*)obj;
        sOutputVoice = hwVoiceOut;
    }

    if (sInputVoice && sOutputVoice) {
        sInputVoice->core.otherVoice = &sOutputVoice->core;
        sOutputVoice->core.otherVoice = &sInputVoice->core;
    }
}

static int coreaudio_init_out(HWVoiceOut *hw, struct audsettings *as,
                              void *drv_opaque)
{
    COREAUDIO_ASSERT(hw);
    COREAUDIO_ASSERT(as);
    COREAUDIO_ASSERT(drv_opaque);

    coreaudioVoiceBase *core = &((coreaudioVoiceOut *) hw)->core;
    CoreaudioConf *conf = drv_opaque;

    COREAUDIO_ASSERT(core);
    core->isInput = false;
    core->hw.out = hw;

    as->fmt = AUD_FMT_S32;
    audio_pcm_init_info (&hw->info, as);

    if (coreaudio_init_base(core, as, drv_opaque, audioOutputDeviceIOProc,
                            false) < 0) {
        return -1;
    }

    hw->samples = conf->nbuffers * core->audioDevicePropertyBufferFrameSize;

    coreaudio_link(hw, false /* not called from input */);

    return 0;
}
static void coreaudio_fini_out (HWVoiceOut *hw)
{
    coreaudioVoiceBase *core = &((coreaudioVoiceOut *) hw)->core;
    coreaudio_fini_base(core);
}

static int coreaudio_ctl_out (HWVoiceOut *hw, int cmd, ...)
{
    coreaudioVoiceBase *core = &((coreaudioVoiceOut *) hw)->core;
    return coreaudio_ctl_base(core, cmd);
}

/*
 * s_hashset_mutex and the input core mutex must be held by the caller.
 */
static bool coreaudio_get_input_start_target(
    coreaudioVoiceBase *input_core,
    AudioDeviceID *device_id,
    AudioDeviceIOProcID *ioprocid,
    bool *already_running)
{
    coreaudioVoiceBase *owner = input_core;
    bool valid;

    *already_running = false;
    if (input_core->aliased) {
        owner = input_core->otherVoice;
        if (!owner ||
            !coreaudio_has_item_in_set(s_active_core_pointers, owner)) {
            return false;
        }
        assert(coreaudio_lock(owner, __func__) == 0 &&
               "output owner lock failed while resolving input start");
        valid =
            owner->hasAlias &&
            !owner->shuttingDown &&
            owner->deviceID == input_core->deviceID &&
            owner->deviceID != kAudioDeviceUnknown &&
            owner->ioprocid != NULL;
        if (valid) {
            *device_id = owner->deviceID;
            *ioprocid = owner->ioprocid;
            *already_running =
                owner->playing && !owner->outputStartPending;
        }
        assert(coreaudio_unlock(owner, __func__) == 0 &&
               "output owner unlock failed while resolving input start");
        return valid;
    }

    valid =
        !owner->shuttingDown &&
        owner->deviceID != kAudioDeviceUnknown &&
        owner->ioprocid != NULL;
    if (valid) {
        *device_id = owner->deviceID;
        *ioprocid = owner->ioprocid;
    }
    return valid;
}

static bool coreaudio_take_input_start_request(
    coreaudioVoiceBase *core,
    AudioDeviceID *device_id,
    AudioDeviceIOProcID *ioprocid)
{
    bool already_running = false;
    bool start = false;

    {
        g_auto(CoreaudioScopedStaticHashLock) static_scoped_lock =
            coreaudio_hashset_lock();

        if (!coreaudio_has_item_in_set(s_active_core_pointers, core) ||
            coreaudio_lock(core, __func__)) {
            return false;
        }
        if (core->inputStartPending && core->playing &&
            coreaudio_get_input_start_target(
                core, device_id, ioprocid, &already_running)) {
            core->inputStartPending = false;
            core->inputIOProcStarted = already_running;
            start = !already_running;
        }
        coreaudio_unlock(core, __func__);
    }

    return start;
}

static void coreaudio_complete_input_start(
    coreaudioVoiceBase *core,
    AudioDeviceID started_device_id,
    AudioDeviceIOProcID started_ioprocid,
    OSStatus status)
{
    AudioDeviceID current_device_id = kAudioDeviceUnknown;
    AudioDeviceIOProcID current_ioprocid = NULL;
    bool already_running;
    bool current_target = false;
    bool stop_stale_start = false;

    {
        g_auto(CoreaudioScopedStaticHashLock) static_scoped_lock =
            coreaudio_hashset_lock();

        if (!coreaudio_has_item_in_set(s_active_core_pointers, core)) {
            stop_stale_start = status == kAudioHardwareNoError;
        } else {
            assert(coreaudio_lock(core, __func__) == 0 &&
                   "input lock failed after deferred start");
            current_target = coreaudio_get_input_start_target(
                core, &current_device_id, &current_ioprocid,
                &already_running);
            current_target =
                current_target &&
                current_device_id == started_device_id &&
                current_ioprocid == started_ioprocid;
            if (status != kAudioHardwareNoError ||
                !current_target ||
                !core->playing) {
                core->inputIOProcStarted = false;
                if (core->playing && !core->shuttingDown) {
                    core->inputStartPending = true;
                }
                stop_stale_start =
                    status == kAudioHardwareNoError &&
                    (!current_target || !core->playing);
            } else {
                core->inputIOProcStarted = true;
                core->inputStartPending = false;
            }
            coreaudio_unlock(core, __func__);
        }
    }

    if (stop_stale_start) {
        OSStatus stop_status =
            AudioDeviceStop(started_device_id, started_ioprocid);
        if (stop_status != kAudioHardwareNoError &&
            stop_status != kAudioHardwareBadDeviceError) {
            coreaudio_logerr(
                stop_status, "Could not stop stale input IOProc\n");
        }
    }
}

static int coreaudio_run_in (HWVoiceIn *hw)
{
    AudioDeviceID start_device_id = kAudioDeviceUnknown;
    AudioDeviceIOProcID start_ioprocid = NULL;
    int decr;
    OSStatus converter_error;
    OSStatus start_status;
    bool start_input;

    coreaudioVoiceBase *core = &((coreaudioVoiceIn *)hw)->core;

    if (gIsAtExit || coreaudio_lock (core, "coreaudio_run_in")) {
        return 0;
    }
    decr        = core->decr;
    core->decr -= decr;
    hw->wpos    = core->pos;
    converter_error = core->inputConverterError;
    core->inputConverterError = kAudioHardwareNoError;

    coreaudio_unlock (core, "coreaudio_run_in");
    start_input = coreaudio_take_input_start_request(
        core, &start_device_id, &start_ioprocid);
    if (start_input) {
        start_status = AudioDeviceStart(start_device_id, start_ioprocid);
        coreaudio_log(
            "device deferred start io=input device=%" PRIu32
            " status=%" PRId32 "\n",
            (uint32_t)start_device_id,
            (int32_t)start_status);
        if (start_status != kAudioHardwareNoError) {
            coreaudio_logerr(
                start_status, "Could not start deferred input IOProc\n");
        }
        coreaudio_complete_input_start(
            core, start_device_id, start_ioprocid, start_status);
    }
    if (converter_error != kAudioHardwareNoError) {
        coreaudio_logerr(converter_error,
                         "Input converter failed in callback\n");
    }
    return decr;
}

/* Input processing with s_hashset_mutex already held by the caller. */
static OSStatus audioInputDeviceIOProcLocked(
    AudioDeviceID inDevice,
    const AudioTimeStamp* inNow,
    const AudioBufferList* inInputData,
    const AudioTimeStamp* inInputTime,
    AudioBufferList* outOutputData,
    const AudioTimeStamp* inOutputTime,
    void* hwptr)
{
    OSStatus err = kAudioHardwareNoError;
    UInt32 frameCountHw, frameCount;
    float *in;
    HWVoiceIn *hw = hwptr;
    coreaudioVoiceBase *core = &((coreaudioVoiceIn *)hw)->core;
    int bytesPerFrame = core->hwBasicDescription.mBytesPerFrame;
    int numChannels = core->hwBasicDescription.mChannelsPerFrame;
    int wpos, avail;
    AudioConverterRef copiedConverter;

    if (core->shuttingDown) {
        return 0;
    }
    if (!inInputData || !inInputData->mNumberBuffers ||
        !inInputData->mBuffers[0].mData) {
        return 0;
    }

    if (coreaudio_lock (core, "audioInputDeviceIOProc")) {
        inInputTime = 0;
        return 0;
    }

    if (!coreaudio_callback_device_matches(core, inDevice)) {
        coreaudio_unlock(core, "audioInputDeviceIOProc(stale_device)");
        return 0;
    }
    coreaudio_log_callback_buffer_layout(core, inDevice, inInputData);
    if (inInputData->mNumberBuffers != 1 ||
        inInputData->mBuffers[0].mNumberChannels !=
            core->hwBasicDescription.mChannelsPerFrame) {
        coreaudio_unlock(core, "audioInputDeviceIOProc(unsupported_layout)");
        return 0;
    }
    in = inInputData->mBuffers[0].mData;
    frameCount = core->audioDevicePropertyBufferFrameSize;
    frameCountHw = bytesPerFrame > 0 ?
        inInputData->mBuffers[0].mDataByteSize / bytesPerFrame : 0;
    avail      = hw->samples - hw->total_samples_captured - core->decr;

    if (avail <= 0) {
        inInputTime = 0;
        coreaudio_unlock (core, "audioInputDeviceIOProc(empty)");
        return 0;
    }
    frameCount = MIN(frameCount, MIN(frameCountHw, (UInt32)avail));

    wpos = core->pos;

    /* If we are doing conversion for an input voice, we first read the hw
     * microphone's contents into the conversion input buffer.
     * AudioConverterFillComplexBuffer will then generate the right data to
     * pass to the guest. However, we don't directly feed |dst| to
     * AudioConverterFillComplexBuffer because we need to handle the case where
     * there is a mono microphone (very common, even though this backend
     * assumes stereo throughout for both input and output voices) */
    if (core->conversionNeeded) {

        frameCountHw = inInputData->mBuffers[0].mDataByteSize / bytesPerFrame;
        frameCount = 0;

        D("input conversion. hw frame count %d sw frame count %d",
          frameCountHw, frameCount);
        if (core->converterInputFramesCopiedForNextConversion <
            core->converterInputFramesRequired) {
            UInt32 buffer_capacity_frames =
                core->converterInputBufferSizeBytes / bytesPerFrame;
            UInt32 frames_to_copy = MIN(
                frameCountHw,
                buffer_capacity_frames -
                    core->converterInputFramesCopiedForNextConversion);
            void* dst = ((uint8_t*)core->converterInputBuffer) +
                core->converterInputFramesCopiedForNextConversion * bytesPerFrame;
            memcpy(dst, in, bytesPerFrame * frames_to_copy);
            core->converterInputFramesCopiedForNextConversion += frames_to_copy;
        }

        /* Unlike with output voices, we can't immediately increment our
         * counters here because we haven't actually gave the guest any usable
         * audio data yet. */

        if (core->converterInputFramesCopiedForNextConversion <
                core->converterInputFramesRequired) {
            /* not enough, set signal and return */
            coreaudio_unlock (core, "audioInputDeviceIOProc(empty)");
            return 0;
        }

        /* At this point, we have enough and will do a conversion. */
        core->converterInputFrameConsumedPos = 0;
        D("doing input conversion for required %d packets (should equal required)",
                core->converterInputFramesRequired);

        UInt32 convertedFrameCount = MIN(
            core->converterOutputFramesRequired, (UInt32)avail);
        AudioBufferList outputBufferList;
        outputBufferList.mNumberBuffers = 1;
        outputBufferList.mBuffers[0].mNumberChannels =
            core->swBasicDescription.mChannelsPerFrame;
        outputBufferList.mBuffers[0].mDataByteSize =
            convertedFrameCount *
            core->swBasicDescription.mBytesPerFrame;
        outputBufferList.mBuffers[0].mData = core->converterOutputBuffer;

        copiedConverter = core->converter;
        coreaudio_unlock(core, "audioInputDeviceIOProc");
        err = AudioConverterFillComplexBuffer(
            copiedConverter,
            converterInputDataProc,
            core,
            &convertedFrameCount,
            &outputBufferList,
            0 /* null output packet descriptions */);
        coreaudio_lock(core, "audioInputDeviceIOProc");
        if (err != kAudioHardwareNoError) {
            core->inputConverterError = err;
            core->converterInputFramesCopiedForNextConversion = 0;
            core->converterInputFrameConsumedPos = 0;
            coreaudio_unlock(core, "audioInputDeviceIOProc(converter_error)");
            return 0;
        }

        D("after: convertedFrameCount %u", convertedFrameCount);

        frameCount = MIN(convertedFrameCount, (UInt32)avail);
        in = (float*)core->converterOutputBuffer;
        numChannels = core->swBasicDescription.mChannelsPerFrame;

        /* Move any remaining slack over. */
        if (core->converterInputFrameConsumedPos < core->converterInputFramesCopiedForNextConversion) {
            memmove(
                core->converterInputBuffer,
                ((uint8_t*)core->converterInputBuffer) + core->converterInputFrameConsumedPos * bytesPerFrame,
                (core->converterInputFramesCopiedForNextConversion - core->converterInputFrameConsumedPos) * bytesPerFrame);

            D("slack: copied %d packets but converted %d: remainder of %d packets",
                    core->converterInputFramesCopiedForNextConversion,
                    core->converterInputFrameConsumedPos,
                    (core->converterInputFramesCopiedForNextConversion - core->converterInputFrameConsumedPos));
        }

        core->converterInputFramesCopiedForNextConversion -= core->converterInputFrameConsumedPos;
    }

    if (core->conversionNeeded && !frameCount) {
        /* We didn't convert enough hw microphone buffers to QEMU format this time around */
        coreaudio_unlock (core, "audioInputDeviceIOProc");
        return 0;
    }

    coreaudio_copy_input_frames_to_ring(
        hw,
        wpos,
        in,
        frameCount,
        numChannels,
        core->stereoChannelLeft,
        core->stereoChannelRight);

    wpos = (wpos + frameCount) % hw->samples;
    core->decr += frameCount;
    core->pos   = wpos;

    coreaudio_unlock (core, "audioInputDeviceIOProc");

    return 0;
}

/* callback to feed audioinput buffer */
static OSStatus audioInputDeviceIOProc(
    AudioDeviceID inDevice,
    const AudioTimeStamp* inNow,
    const AudioBufferList* inInputData,
    const AudioTimeStamp* inInputTime,
    AudioBufferList* outOutputData,
    const AudioTimeStamp* inOutputTime,
    void* hwptr)
{
    g_auto(CoreaudioScopedStaticHashLock) static_scoped_lock =
        coreaudio_hashset_trylock();
    if (!static_scoped_lock.locked) {
        coreaudio_log(
            "%s: hashset trylock busy io=input device=%" PRIu32
            " reason=hashset-busy action=skip-capture\n",
            __func__, (uint32_t)inDevice);
        return kAudioHardwareNoError;
    }
    coreaudioVoiceBase *core =
        &((coreaudioVoiceIn *)hwptr)->core;

    if (!coreaudio_has_item_in_set(s_active_core_pointers, core)) {
        return 0;
    }

    return audioInputDeviceIOProcLocked(
        inDevice, inNow, inInputData, inInputTime,
        outOutputData, inOutputTime, hwptr);
}

static int coreaudio_read (SWVoiceIn *sw, void *buf, int len)
{
    return audio_pcm_sw_read (sw, buf, len);
}

static int coreaudio_init_in(HWVoiceIn *hw, struct audsettings *as,
                             void *drv_opaque)
{
    COREAUDIO_ASSERT(hw);
    COREAUDIO_ASSERT(as);
    COREAUDIO_ASSERT(drv_opaque);

    coreaudioVoiceBase *core = &((coreaudioVoiceIn *) hw)->core;
    CoreaudioConf *conf = drv_opaque;

    COREAUDIO_ASSERT(core);
    core->isInput = true;
    core->hw.in = hw;

    as->fmt = AUD_FMT_S32;
    audio_pcm_init_info (&hw->info, as);

    if (coreaudio_init_base(core, as, drv_opaque, audioInputDeviceIOProc,
                            true) < 0) {
        return -1;
    }

    hw->samples = conf->nbuffers * core->audioDevicePropertyBufferFrameSize;

    coreaudio_link(hw, true /* called from input */);
    return 0;
}
static void coreaudio_fini_in (HWVoiceIn *hw)
{
    coreaudioVoiceBase *core = &((coreaudioVoiceIn *) hw)->core;
    coreaudio_fini_base(core);
}

static int coreaudio_ctl_in (HWVoiceIn *hw, int cmd, ...)
{
    coreaudioVoiceBase *core = &((coreaudioVoiceIn *) hw)->core;
    return coreaudio_ctl_base(core, cmd);
}

static CoreaudioConf glob_conf = {
    .buffer_frames = 512,
    .nbuffers = 4,
};

static void *coreaudio_audio_init (void)
{
    /*
     * C initializes this as 0
     */
    static bool hashset_mutex_initialized;
    CoreaudioConf *conf = g_malloc(sizeof(CoreaudioConf));
    *conf = glob_conf;

    if (!hashset_mutex_initialized) {
        COREAUDIO_CHECK_MUTEX(pthread_mutex_init(&s_hashset_mutex, NULL));
        hashset_mutex_initialized = true;
    }
    {
        g_auto(CoreaudioScopedStaticHashLock) scoped_lock =
            coreaudio_hashset_lock();
        coreaudio_init_static_hashset();
    }
    atexit(coreaudio_atexit);
    return conf;
}

static void coreaudio_audio_fini (void *opaque)
{
    g_auto(CoreaudioScopedStaticHashLock) scoped_lock =
        coreaudio_hashset_lock();
    if (s_active_core_pointers) {
        coreaudio_destroy_set(s_active_core_pointers);
        s_active_core_pointers = NULL;
    }
    g_free(opaque);
}

static struct audio_option coreaudio_options[] = {
    {
        .name  = "BUFFER_SIZE",
        .tag   = AUD_OPT_INT,
        .valp  = &glob_conf.buffer_frames,
        .descr = "Size of the buffer in frames"
    },
    {
        .name  = "BUFFER_COUNT",
        .tag   = AUD_OPT_INT,
        .valp  = &glob_conf.nbuffers,
        .descr = "Number of buffers"
    },
    { /* End of list */ }
};

static struct audio_pcm_ops coreaudio_pcm_ops = {
    .init_out = coreaudio_init_out,
    .fini_out = coreaudio_fini_out,
    .run_out  = coreaudio_run_out,
    .write    = coreaudio_write,
    .ctl_out  = coreaudio_ctl_out,

    .init_in = coreaudio_init_in,
    .fini_in = coreaudio_fini_in,
    .run_in  = coreaudio_run_in,
    .read    = coreaudio_read,
    .ctl_in  = coreaudio_ctl_in
};

static struct audio_driver coreaudio_audio_driver = {
    .name           = "coreaudio",
    .descr          = "CoreAudio http://developer.apple.com/audio/coreaudio.html",
    .options        = coreaudio_options,
    .init           = coreaudio_audio_init,
    .fini           = coreaudio_audio_fini,
    .pcm_ops        = &coreaudio_pcm_ops,
    .can_be_default = 1,
    .max_voices_out = 1,
    .max_voices_in  = 1,
    .voice_size_out = sizeof (coreaudioVoiceOut),
    .voice_size_in  = sizeof (coreaudioVoiceIn),
};

static void register_audio_coreaudio(void)
{
    audio_driver_register(&coreaudio_audio_driver);
}
type_init(register_audio_coreaudio);
