/*
 * Copyright (C) 2011 The Android Open Source Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

/*
 * Contains code that is used to capture video frames from a camera device
 * on Mac. This code uses AVFoundation and Accelerate framework.
 */

#include "android/camera/camera-capture.h"
#include "android/camera/camera-common.h"
#include "android/camera/camera-format-converters.h"
#include "android/hw-sensors.h"
#include "android/utils/debug.h"
#include "android/utils/path.h"
#include "android/utils/system.h"

#define  E(...)    derror(__VA_ARGS__)
#define  W(...)    dwarning(__VA_ARGS__)
#define  D(...)    VERBOSE_PRINT(camera,__VA_ARGS__)

#import <Accelerate/Accelerate.h>
#import <AVFoundation/AVFoundation.h>
#include <errno.h>
#include <dispatch/dispatch.h>
#include <os/lock.h>
#include <signal.h>
#include <stdatomic.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#ifdef __APPLE__
#include <crt_externs.h>
#define environ (*_NSGetEnviron())
#else
extern char** environ;
#endif

typedef struct CameraFrame {
    uint8_t* data;
    size_t size;
    size_t capacity;
    int width;
    int height;
    int stride;
    uint32_t pixel_format;
} CameraFrame;

struct MacCameraDevice;
typedef struct MacCameraDevice MacCameraDevice;

static atomic_int gRawFrameEnabled = 0;

static const int kCaptureServerNaturalExitTimeoutMs = 1000;
static const int kCaptureServerSigtermExitTimeoutMs = 500;
static const int kCaptureServerSigkillExitTimeoutMs = 500;

/* Converts CoreVideo pixel format to our internal FOURCC value for
 * conversion to the right guest format. */
static uint32_t
FourCCToInternal(uint32_t cm_pix_format)
{
  switch (cm_pix_format) {
    case kCVPixelFormatType_24RGB:
      D("%s: is kCVPixelFormatType_24RGB\n", __func__);
      return V4L2_PIX_FMT_RGB24;

    case kCVPixelFormatType_24BGR:
      D("%s: is kCVPixelFormatType_24BGR\n", __func__);
      return V4L2_PIX_FMT_BGR32;

    case kCVPixelFormatType_32ARGB:
      D("%s: is kCVPixelFormatType_32ARGB\n", __func__);
      return V4L2_PIX_FMT_ARGB32;
    case kCVPixelFormatType_32RGBA:
      D("%s: is kCVPixelFormatType_32RGBA\n", __func__);
      return V4L2_PIX_FMT_RGB32;

    case kCVPixelFormatType_32BGRA:
    case kCVPixelFormatType_32ABGR:
      D("%s: is kCVPixelFormatType_32BGRA/32ABGR\n", __func__);
      return V4L2_PIX_FMT_BGR32;

    case kCVPixelFormatType_422YpCbCr8:
      D("%s: is kCVPixelFormatType_422YpCbCr8\n", __func__);
      return V4L2_PIX_FMT_UYVY;

    case kCVPixelFormatType_420YpCbCr8Planar:
    case kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange:
      D("%s: is kCVPixelFormatType_422YpCbCr8Planar/BiPlanarVideoRange\n", __func__);
      return V4L2_PIX_FMT_YVU420;

    case kCVPixelFormatType_422YpCbCr8_yuvs:
      D("%s: is kCVPixelFormatType_422YpCbCr8_yuvs\n", __func__);
      return V4L2_PIX_FMT_YUYV;

    default:
      E("Unrecognized pixel format '%.4s'", (const char*)&cm_pix_format);
      return 0;
  }
}

static uint32_t FourCCToInternalQuiet(uint32_t cm_pix_format) {
  switch (cm_pix_format) {
    case kCVPixelFormatType_24RGB:
      return V4L2_PIX_FMT_RGB24;
    case kCVPixelFormatType_24BGR:
      return V4L2_PIX_FMT_BGR32;
    case kCVPixelFormatType_32ARGB:
      return V4L2_PIX_FMT_ARGB32;
    case kCVPixelFormatType_32RGBA:
      return V4L2_PIX_FMT_RGB32;
    case kCVPixelFormatType_32BGRA:
    case kCVPixelFormatType_32ABGR:
      return V4L2_PIX_FMT_BGR32;
    case kCVPixelFormatType_422YpCbCr8:
      return V4L2_PIX_FMT_UYVY;
    case kCVPixelFormatType_420YpCbCr8Planar:
    case kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange:
      return V4L2_PIX_FMT_YVU420;
    case kCVPixelFormatType_422YpCbCr8_yuvs:
      return V4L2_PIX_FMT_YUYV;
    default:
      return 0;
  }
}

static int camera_frame_dim_equals(const CameraFrameDim* dim,
                                   int width,
                                   int height) {
    return dim && dim->width == width && dim->height == height;
}

static void add_unique_frame_dim(CameraFrameDim* dims,
                                 int* dims_num,
                                 int dims_max,
                                 int width,
                                 int height) {
    if (!dims || !dims_num || *dims_num >= dims_max ||
        width <= 0 || height <= 0) {
        return;
    }
    for (int i = 0; i < *dims_num; ++i) {
        if (camera_frame_dim_equals(&dims[i], width, height)) {
            return;
        }
    }
    dims[*dims_num].width = width;
    dims[*dims_num].height = height;
    ++(*dims_num);
}

static void frame_dims_to_string(const CameraFrameDim* dims,
                                 int dims_num,
                                 char* out,
                                 size_t out_size) {
    if (!out || out_size == 0) {
        return;
    }
    out[0] = '\0';
    for (int i = 0; dims && i < dims_num; ++i) {
        const size_t len = strlen(out);
        if (len >= out_size - 1) {
            return;
        }
        snprintf(out + len, out_size - len, "%s%dx%d",
                 len ? ", " : "", dims[i].width, dims[i].height);
    }
}

static void camera_frame_release(CameraFrame* frame) {
    if (!frame) {
        return;
    }
    free(frame->data);
    frame->data = NULL;
    frame->size = 0;
    frame->capacity = 0;
    frame->width = 0;
    frame->height = 0;
    frame->stride = 0;
    frame->pixel_format = 0;
}

static int align16(int x) {
    return (x + 15) & ~15;
}

static void fill_black_frame(CameraFrame* frame, int width, int height, uint32_t pixel_format) {
    if (!frame || width <= 0 || height <= 0) {
        return;
    }

    size_t total = 0;
    int stride = width;
    
    switch (pixel_format) {
        case V4L2_PIX_FMT_YUV420:
        case V4L2_PIX_FMT_YVU420:
        {
            // YUV420 format
            stride = align16(width);
            const int uv_stride = align16(stride / 2);
            const int uv_h = (height + 1) / 2;
            const size_t y_size = (size_t)stride * (size_t)height;
            const size_t uv_size = (size_t)uv_stride * (size_t)uv_h;
            total = y_size + 2 * uv_size;
            
            if (frame->capacity < total) {
                uint8_t* new_data = (uint8_t*)realloc(frame->data, total);
                if (!new_data) {
                    return;
                }
                frame->data = new_data;
                frame->capacity = total;
            }
            
            // Fill YUV420 black frame
            memset(frame->data, 16, y_size);      // Y plane (black)
            memset(frame->data + y_size, 128, uv_size);  // U plane (neutral)
            memset(frame->data + y_size + uv_size, 128, uv_size);  // V plane (neutral)
            break;
        }
        case V4L2_PIX_FMT_RGB32:
        case V4L2_PIX_FMT_ARGB32:
        case V4L2_PIX_FMT_BGR32:
        {
            // RGB formats (4 bytes per pixel)
            total = (size_t)width * (size_t)height * 4;
            
            if (frame->capacity < total) {
                uint8_t* new_data = (uint8_t*)realloc(frame->data, total);
                if (!new_data) {
                    return;
                }
                frame->data = new_data;
                frame->capacity = total;
            }
            
            // Fill RGB black frame (0x00000000 or equivalent)
            memset(frame->data, 0, total);
            break;
        }
        case V4L2_PIX_FMT_YUYV:
        case V4L2_PIX_FMT_YUY2:
        case V4L2_PIX_FMT_YUNV:
        case V4L2_PIX_FMT_V422:
        {
            // YUYV formats (2 bytes per pixel)
            total = (size_t)width * (size_t)height * 2;
            
            if (frame->capacity < total) {
                uint8_t* new_data = (uint8_t*)realloc(frame->data, total);
                if (!new_data) {
                    return;
                }
                frame->data = new_data;
                frame->capacity = total;
            }
            
            // Fill YUYV black frame (Y=16, U=128, V=128)
            uint8_t* data = frame->data;
            for (size_t i = 0; i < total; i += 2) {
                data[i] = 16;   // Y
                data[i+1] = 128; // U/V
            }
            break;
        }
        default:
        {
            // Default to YUV420
            stride = align16(width);
            const int uv_stride = align16(stride / 2);
            const int uv_h = (height + 1) / 2;
            const size_t y_size = (size_t)stride * (size_t)height;
            const size_t uv_size = (size_t)uv_stride * (size_t)uv_h;
            total = y_size + 2 * uv_size;
            
            if (frame->capacity < total) {
                uint8_t* new_data = (uint8_t*)realloc(frame->data, total);
                if (!new_data) {
                    return;
                }
                frame->data = new_data;
                frame->capacity = total;
            }
            
            // Fill YUV420 black frame
            memset(frame->data, 16, y_size);
            memset(frame->data + y_size, 128, uv_size);
            memset(frame->data + y_size + uv_size, 128, uv_size);
            break;
        }
    }

    frame->size = total;
    frame->width = width;
    frame->height = height;
    frame->stride = stride;
    frame->pixel_format = pixel_format;
}

static int send_all(int fd, const void* data, size_t len) {
    const uint8_t* p = (const uint8_t*)data;
    size_t remaining = len;
    while (remaining > 0) {
        const ssize_t n = write(fd, p, remaining);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        if (n == 0) {
            return -1;
        }
        p += (size_t)n;
        remaining -= (size_t)n;
    }
    return 0;
}

static int recv_all(int fd, void* data, size_t len) {
    uint8_t* p = (uint8_t*)data;
    size_t remaining = len;
    while (remaining > 0) {
        const ssize_t n = read(fd, p, remaining);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        if (n == 0) {
            return -1;
        }
        p += (size_t)n;
        remaining -= (size_t)n;
    }
    return 0;
}

static int send_line(int fd, const char* line) {
    return send_all(fd, line, strlen(line));
}

typedef struct __attribute__((packed)) CameraReplyHeader {
    uint32_t magic;
    int32_t status;
    int32_t width;
    int32_t height;
    int32_t stride;
    int32_t size;
    uint32_t pixel_format;
} CameraReplyHeader;

static const uint32_t kCameraMagic = 0xAE00CAFEu;

static int connect_unix_socket(const char* path) {
    const int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        return -1;
    }
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, path, sizeof(addr.sun_path) - 1);
    if (connect(fd, (struct sockaddr*)&addr, sizeof(addr)) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static int build_server_path(char* outPath, size_t outSize) {
    const char* overridePath = getenv("AEMU_CAMERA_SERVER_PATH");
    if (overridePath && *overridePath) {
        D("server path override: %s", overridePath);
        snprintf(outPath, outSize, "%s", overridePath);
        return 0;
    }

    const char* launcherDir = getenv("ANDROID_EMULATOR_LAUNCHER_DIR");
    if (launcherDir && *launcherDir) {
        char candidate[PATH_MAX];
        snprintf(candidate, sizeof(candidate), "%s/%s", launcherDir,
                 "aemu-camera-mac-server");
        if (path_exists(candidate)) {
            snprintf(outPath, outSize, "%s", candidate);
            D("server path from launcher directory: %s", outPath);
            return 0;
        }
    }

    char exePath[PATH_MAX];
    uint32_t bufSize = (uint32_t)sizeof(exePath);
    if (_NSGetExecutablePath(exePath, &bufSize) != 0) {
        D("_NSGetExecutablePath failed, need=%u", bufSize);
        return -1;
    }

    char dirPath[PATH_MAX];
    snprintf(dirPath, sizeof(dirPath), "%s", exePath);
    char* lastSlash = strrchr(dirPath, '/');
    if (!lastSlash) {
        return -1;
    }
    *lastSlash = '\0';

    for (int up = 0; up <= 5; up++) {
        char base[PATH_MAX];
        snprintf(base, sizeof(base), "%s", dirPath);
        for (int i = 0; i < up; i++) {
            strncat(base, "/..", sizeof(base) - strlen(base) - 1);
        }

        char candidate[PATH_MAX];
        snprintf(candidate, sizeof(candidate), "%s/%s", base, "aemu-camera-mac-server");
        if (path_exists(candidate)) {
            snprintf(outPath, outSize, "%s", candidate);
            D("server path inferred: %s", outPath);
            return 0;
        }

        snprintf(candidate, sizeof(candidate), "%s/%s/%s", base, "distribution/picoemulator",
                 "aemu-camera-mac-server");
        if (path_exists(candidate)) {
            snprintf(outPath, outSize, "%s", candidate);
            D("server path inferred: %s", outPath);
            return 0;
        }
    }

    snprintf(outPath, outSize, "%s/%s", dirPath, "aemu-camera-mac-server");
    D("server path not found, last tried: %s", outPath);
    return -1;
}

struct MacCameraDevice {
    CameraDevice header;
    char* device_name;
    int input_channel;

    pthread_t thread;
    pthread_mutex_t state_lock;
    pthread_cond_t state_cond;
    int thread_started;
    int should_exit;
    int capturing_requested;
    int started;
    int desired_width;
    int desired_height;
    int actual_width;
    int actual_height;
    uint32_t pixel_format;
    char direction[8];

    pthread_mutex_t frame_lock;
    CameraFrame frame_a;
    CameraFrame frame_b;
    CameraFrame* latest_frame;
    CameraFrame* shadow_frame;
    int latest_frame_updated;
    CameraFrame raw_frame_a;
    CameraFrame raw_frame_b;
    CameraFrame* latest_raw_frame;
    CameraFrame* shadow_raw_frame;
    int latest_raw_frame_updated;

    pid_t server_pid;
    int sock_fd;
    char socket_path[sizeof(((struct sockaddr_un*)0)->sun_path)];
    uint8_t* capture_buf;
    size_t capture_capacity;
    uint8_t* i420_stage;
    size_t i420_stage_capacity;

    vImage_Buffer rotate_buf;
    vImage_Buffer scale_buf;
    void* scale_temp;
};

static int update_raw_frame(MacCameraDevice* dev,
                            const CameraReplyHeader* hdr,
                            const uint8_t* raw_data,
                            size_t raw_size) {
    pthread_mutex_lock(&dev->frame_lock);
    CameraFrame* raw_shadow = dev->shadow_raw_frame;
    CameraFrame* raw_frame =
            (raw_shadow == &dev->raw_frame_a) ? &dev->raw_frame_b : &dev->raw_frame_a;
    pthread_mutex_unlock(&dev->frame_lock);

    if (raw_frame->capacity < raw_size) {
        uint8_t* new_data = (uint8_t*)realloc(raw_frame->data, raw_size);
        if (!new_data) {
            return -1;
        }
        raw_frame->data = new_data;
        raw_frame->capacity = raw_size;
    }

    memcpy(raw_frame->data, raw_data, raw_size);
    raw_frame->size = raw_size;
    raw_frame->width = hdr->width;
    raw_frame->height = hdr->height;
    raw_frame->stride = hdr->stride;
    raw_frame->pixel_format = hdr->pixel_format;

    pthread_mutex_lock(&dev->frame_lock);
    dev->latest_raw_frame = raw_frame;
    dev->latest_raw_frame_updated = 1;
    pthread_mutex_unlock(&dev->frame_lock);

    return 0;
}

static size_t calculate_frame_size(uint32_t pixel_format, int width, int height, int* out_stride);

static void set_black_shadow_frame(MacCameraDevice* dev, ClientFrame* result_frame) {
    // Directly update result_frame instead of dev->frame_a
    if (result_frame->framebuffers_count > 0 && result_frame->framebuffers) {
        ClientFrameBuffer* dst_buffer = &result_frame->framebuffers[0];
        if (dst_buffer->framebuffer) {
            int width = dst_buffer->width;
            int height = dst_buffer->height;
            uint32_t pixel_format = dst_buffer->pixel_format;
            
            // Calculate frame size based on pixel format
            size_t frame_size = calculate_frame_size(pixel_format, width, height, NULL);
            // Fill with black color
            memset(dst_buffer->framebuffer, 0, frame_size);
        }
    }
}

static int get_env_int(const char* name, int def, int min_v, int max_v) {
    const char* v = getenv(name);
    if (!v || !*v) {
        return def;
    }
    char* endp = NULL;
    long parsed = strtol(v, &endp, 10);
    if (!endp || endp == v) {
        return def;
    }
    if (parsed < min_v) {
        return min_v;
    }
    if (parsed > max_v) {
        return max_v;
    }
    return (int)parsed;
}

static uint64_t monotonic_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)ts.tv_nsec / 1000ULL;
}

static MacCameraDevice* camera_device_cast(CameraDevice* cd) {
    if (!cd || !cd->opaque) {
        return NULL;
    }
    return (MacCameraDevice*)cd->opaque;
}

static MacCameraDevice* camera_device_alloc(void) {
    MacCameraDevice* dev = (MacCameraDevice*)calloc(1, sizeof(MacCameraDevice));
    if (!dev) {
        return NULL;
    }
    dev->header.opaque = dev;
    pthread_mutex_init(&dev->state_lock, NULL);
    pthread_cond_init(&dev->state_cond, NULL);
    pthread_mutex_init(&dev->frame_lock, NULL);
    dev->server_pid = -1;
    dev->sock_fd = -1;
    dev->socket_path[0] = '\0';
    dev->capture_buf = NULL;
    dev->capture_capacity = 0;
    snprintf(dev->direction, sizeof(dev->direction), "front");
    return dev;
}

static AVCaptureDevice* find_capture_device(const char* device_name) {
    if (device_name && *device_name) {
        NSString* deviceName = [NSString stringWithUTF8String:device_name];
        return [AVCaptureDevice deviceWithUniqueID:deviceName];
    }
    return [AVCaptureDevice defaultDeviceWithMediaType:AVMediaTypeVideo];
}

static int select_preferred_wide_capture_size(const char* device_name,
                                              int requested_width,
                                              int requested_height,
                                              int* selected_width,
                                              int* selected_height) {
    if (!selected_width || !selected_height) {
        return -1;
    }

    @autoreleasepool {
        AVCaptureDevice* captureDevice = find_capture_device(device_name);
        if (!captureDevice) {
            W("mac camera wide selection: no capture device found");
            return -1;
        }

        int widest_width = 0;
        int widest_height = 1;
        for (AVCaptureDeviceFormat* format in [captureDevice formats]) {
            CMFormatDescriptionRef desc = [format formatDescription];
            const CMVideoDimensions dims =
                    CMVideoFormatDescriptionGetDimensions(desc);
            const FourCharCode subtype = CMFormatDescriptionGetMediaSubType(desc);
            if (subtype != kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange ||
                dims.width <= 0 || dims.height <= 0) {
                continue;
            }
            if (widest_width == 0 ||
                (int64_t)dims.width * widest_height >
                        (int64_t)widest_width * dims.height) {
                widest_width = dims.width;
                widest_height = dims.height;
            }
        }

        if (widest_width == 0) {
            W("mac camera wide selection: no supported NV12 native format");
            return -1;
        }

        int best_width = 0;
        int best_height = 0;
        int64_t best_distance = INT64_MAX;
        for (AVCaptureDeviceFormat* format in [captureDevice formats]) {
            CMFormatDescriptionRef desc = [format formatDescription];
            const CMVideoDimensions dims =
                    CMVideoFormatDescriptionGetDimensions(desc);
            const FourCharCode subtype = CMFormatDescriptionGetMediaSubType(desc);
            if (subtype != kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange ||
                dims.width <= 0 || dims.height <= 0) {
                continue;
            }
            if ((int64_t)dims.width * widest_height !=
                (int64_t)widest_width * dims.height) {
                continue;
            }

            const int64_t width_distance =
                    llabs((int64_t)dims.width - requested_width);
            const int64_t height_distance =
                    llabs((int64_t)dims.height - requested_height);
            const int64_t distance = width_distance + height_distance;
            if (distance < best_distance) {
                best_distance = distance;
                best_width = dims.width;
                best_height = dims.height;
            }
        }

        if (best_width <= 0 || best_height <= 0) {
            return -1;
        }

        *selected_width = best_width;
        *selected_height = best_height;
        D("mac camera wide selection requested=%dx%d selected=%dx%d widest_aspect=%dx%d device=%s",
          requested_width, requested_height, best_width, best_height,
          widest_width, widest_height, [[captureDevice localizedName] UTF8String]);
        return 0;
    }
}

static int wait_capture_server_exit_for(pid_t pid, int timeout_ms) {
    int status = 0;
    int waited_ms = 0;
    const int sleep_ms = 10;

    while (waited_ms < timeout_ms) {
        const pid_t ret = waitpid(pid, &status, WNOHANG);
        if (ret == pid) {
            W("camera server pid=%d exited status=%d waited_ms=%d",
              (int)pid, status, waited_ms);
            return 1;
        }
        if (ret < 0) {
            if (errno == EINTR) {
                continue;
            }
            if (errno == ECHILD) {
                W("camera server pid=%d already reaped waited_ms=%d",
                  (int)pid, waited_ms);
                return 1;
            }
            W("waitpid camera server pid=%d failed errno=%d", (int)pid, errno);
            return 1;
        }

        usleep((useconds_t)sleep_ms * 1000);
        waited_ms += sleep_ms;
    }

    W("camera server wait timeout pid=%d waited_ms=%d", (int)pid, waited_ms);
    return 0;
}

static void wait_capture_server_exit(pid_t pid) {
    if (pid <= 0) {
        return;
    }

    W("camera server exit wait pid=%d", (int)pid);
    if (wait_capture_server_exit_for(pid, kCaptureServerNaturalExitTimeoutMs)) {
        return;
    }

    W("camera server pid=%d did not exit after QUIT; sending SIGTERM", (int)pid);
    if (kill(pid, SIGTERM) != 0 && errno == ESRCH) {
        return;
    }
    if (wait_capture_server_exit_for(pid, kCaptureServerSigtermExitTimeoutMs)) {
        return;
    }

    W("camera server pid=%d did not exit after SIGTERM; sending SIGKILL", (int)pid);
    if (kill(pid, SIGKILL) != 0 && errno == ESRCH) {
        return;
    }
    if (!wait_capture_server_exit_for(pid, kCaptureServerSigkillExitTimeoutMs)) {
        W("camera server pid=%d still not reaped after SIGKILL", (int)pid);
    }
}

static void camera_device_free(MacCameraDevice* dev) {
    if (!dev) {
        return;
    }
    W("camera_device_free dev=%p pid=%d fd=%d socket=%s", (void*)dev,
      (int)dev->server_pid, dev->sock_fd,
      dev->socket_path[0] ? dev->socket_path : "(none)");
    camera_frame_release(&dev->frame_a);
    camera_frame_release(&dev->frame_b);
    camera_frame_release(&dev->raw_frame_a);
    camera_frame_release(&dev->raw_frame_b);
    free(dev->device_name);
    if (dev->sock_fd >= 0) {
        if (send_line(dev->sock_fd, "QUIT\n") != 0) {
            W("send QUIT failed errno=%d", errno);
        }
        close(dev->sock_fd);
        dev->sock_fd = -1;
    }
    if (dev->server_pid > 0) {
        W("camera_device_free wait server pid=%d", (int)dev->server_pid);
        wait_capture_server_exit(dev->server_pid);
        dev->server_pid = -1;
    }
    if (dev->socket_path[0]) {
        unlink(dev->socket_path);
        dev->socket_path[0] = '\0';
    }
    free(dev->capture_buf);
    dev->capture_buf = NULL;
    dev->capture_capacity = 0;
    free(dev->i420_stage);
    dev->i420_stage = NULL;
    dev->i420_stage_capacity = 0;
    free(dev->rotate_buf.data);
    dev->rotate_buf.data = NULL;
    free(dev->scale_buf.data);
    dev->scale_buf.data = NULL;
    free(dev->scale_temp);
    dev->scale_temp = NULL;
    pthread_mutex_destroy(&dev->frame_lock);
    pthread_cond_destroy(&dev->state_cond);
    pthread_mutex_destroy(&dev->state_lock);
    free(dev);
}

static int launch_capture_server(MacCameraDevice* dev) {
    if (!dev) {
        return -1;
    }
    if (dev->sock_fd >= 0 && dev->server_pid > 0) {
        return 0;
    }

    const char* tmp = getenv("ANDROID_TMP");
    if (!tmp || !*tmp) {
        tmp = "/tmp";
    }
    char socket_template[PATH_MAX];
    snprintf(socket_template, sizeof(socket_template), "%s/aemu_cam_XXXXXX", tmp);
    const int tmpfd = mkstemp(socket_template);
    if (tmpfd < 0) {
        return -1;
    }
    close(tmpfd);
    unlink(socket_template);
    strncpy(dev->socket_path, socket_template, sizeof(dev->socket_path) - 1);
    dev->socket_path[sizeof(dev->socket_path) - 1] = '\0';
    D("server socket path: %s", dev->socket_path);

    char server_path[PATH_MAX];
    if (build_server_path(server_path, sizeof(server_path)) != 0) {
        D("build_server_path failed");
        return -1;
    }
    if (!path_exists(server_path)) {
        D("server binary not found: %s", server_path);
        return -1;
    }

    const char* argv[] = {
            server_path,
            "--socket",
            dev->socket_path,
            "--device",
            dev->device_name ? dev->device_name : "",
            NULL,
    };

    pid_t pid = -1;
    const int spawn_res = posix_spawn(&pid, server_path, NULL, NULL, (char* const*)argv, environ);
    if (spawn_res != 0 || pid <= 0) {
        D("posix_spawn failed: %d path=%s", spawn_res, server_path);
        dev->socket_path[0] = '\0';
        return -1;
    }
    dev->server_pid = pid;
    D("server spawned pid=%d", (int)pid);

    for (int i = 0; i < 200; i++) {
        int fd = connect_unix_socket(dev->socket_path);
        if (fd >= 0) {
            dev->sock_fd = fd;
            D("server connected fd=%d", fd);
            return 0;
        }
        usleep(10 * 1000);
    }

    if (dev->sock_fd >= 0) {
        close(dev->sock_fd);
        dev->sock_fd = -1;
    }
    if (dev->server_pid > 0) {
        kill(dev->server_pid, SIGTERM);
        int status = 0;
        waitpid(dev->server_pid, &status, 0);
        dev->server_pid = -1;
    }
    if (dev->socket_path[0]) {
        unlink(dev->socket_path);
        dev->socket_path[0] = '\0';
    }
    D("server connect timeout");
    return -1;
}

static size_t calculate_frame_size(uint32_t pixel_format, int width, int height, int* out_stride) {
    size_t total = 0;
    int stride = width;
    
    switch (pixel_format) {
        case V4L2_PIX_FMT_YUV420:
        case V4L2_PIX_FMT_YVU420:
            // YUV420 format
            stride = align16(width);
            const size_t y_size = (size_t)stride * (size_t)height;
            const size_t uv_size = (size_t)(stride / 2) * (size_t)((height + 1) / 2);
            total = y_size + 2 * uv_size;
            break;
        case V4L2_PIX_FMT_RGB32:
        case V4L2_PIX_FMT_ARGB32:
        case V4L2_PIX_FMT_BGR32:
            // RGB formats (4 bytes per pixel)
            total = (size_t)width * (size_t)height * 4;
            break;
        case V4L2_PIX_FMT_YUYV:
        case V4L2_PIX_FMT_YUY2:
        case V4L2_PIX_FMT_YUNV:
        case V4L2_PIX_FMT_V422:
            // YUYV formats (2 bytes per pixel)
            total = (size_t)width * (size_t)height * 2;
            break;
        default:
            // Default to YUV420
            stride = align16(width);
            const size_t default_y_size = (size_t)stride * (size_t)height;
            const size_t default_uv_size = (size_t)(stride / 2) * (size_t)((height + 1) / 2);
            total = default_y_size + 2 * default_uv_size;
            break;
    }
    
    if (out_stride) {
        *out_stride = stride;
    }
    
    return total;
}

static int start_capture(MacCameraDevice* dev) {
    if (!dev) {
        return -1;
    }
    if (launch_capture_server(dev) != 0) {
        return -1;
    }
    char line[128];
    snprintf(line, sizeof(line), "START %d %d %s\n", dev->desired_width, dev->desired_height,
             dev->direction);
    D("send: %s", line);
    return send_line(dev->sock_fd, line);
}

static void stop_capture(MacCameraDevice* dev) {
    if (!dev || dev->sock_fd < 0) {
        return;
    }
    D("send: STOP");
    send_line(dev->sock_fd, "STOP\n");
}

static int request_frame(MacCameraDevice* dev, int out_w, int out_h) {
    if (!dev || out_w <= 0 || out_h <= 0) {
        return 1;
    }
    if (launch_capture_server(dev) != 0) {
        return -1;
    }

    char line[64];
    snprintf(line, sizeof(line), "GET 0 %s 1\n", dev->direction);
    D("send: %s", line);
    if (send_line(dev->sock_fd, line) != 0) {
        D("send GET failed");
        return -1;
    }

    CameraReplyHeader hdr;
    if (recv_all(dev->sock_fd, &hdr, sizeof(hdr)) != 0) {
        D("recv header failed");
        return -1;
    }
    if (hdr.magic != kCameraMagic) {
        D("bad magic: 0x%x", hdr.magic);
        return -1;
    }
    if (hdr.status != 0) {
        D("server status=%d", hdr.status);
        return hdr.status;
    }
    if (hdr.size <= 0 || hdr.size > (int32_t)(64 * 1024 * 1024) || hdr.width <= 0 ||
        hdr.height <= 0 || hdr.stride <= 0) {
        D("bad header: w=%d h=%d stride=%d size=%d", hdr.width, hdr.height, hdr.stride,
                    hdr.size);
        return -1;
    }
    D("recv frame: w=%d h=%d stride=%d bytes=%d fmt=%.4s", hdr.width, hdr.height,
                hdr.stride, hdr.size, (const char*)&hdr.pixel_format);

    const size_t needed = (size_t)hdr.size;
    if (dev->capture_capacity < needed) {
        uint8_t* new_data = (uint8_t*)realloc(dev->capture_buf, needed);
        if (!new_data) {
            return -1;
        }
        dev->capture_buf = new_data;
        dev->capture_capacity = needed;
    }
    if (recv_all(dev->sock_fd, dev->capture_buf, needed) != 0) {
        D("recv payload failed bytes=%zu", needed);
        return -1;
    }
    if (camera_is_raw_frame_enabled() &&
        update_raw_frame(dev, &hdr, dev->capture_buf, needed) != 0) {
        return -1;
    }

    pthread_mutex_lock(&dev->frame_lock);
    CameraFrame* shadow = dev->shadow_frame;
    CameraFrame* frame = (shadow == &dev->frame_a) ? &dev->frame_b : &dev->frame_a;
    pthread_mutex_unlock(&dev->frame_lock);

    // Create a ClientFrame structure for convert_frame
    ClientFrame client_frame;
    client_frame.framebuffers_count = 1;
    
    // Allocate framebuffer
    ClientFrameBuffer framebuffer;
    framebuffer.pixel_format = dev->pixel_format;
    framebuffer.width = out_w;
    framebuffer.height = out_h;
    
    // Calculate required size based on pixel format
    int stride = 0;
    size_t total = calculate_frame_size(dev->pixel_format, out_w, out_h, &stride);
    
    // Ensure frame has enough capacity
    if (frame->capacity < total) {
        uint8_t* new_data = (uint8_t*)realloc(frame->data, total);
        if (!new_data) {
            return -1;
        }
        frame->data = new_data;
        frame->capacity = total;
    }
    
    framebuffer.framebuffer = frame->data;
    
    // Initialize staging buffer
    static uint8_t* staging_buffer = NULL;
    static size_t staging_buffer_size = 0;
    client_frame.framebuffers = &framebuffer;
    client_frame.staging_framebuffer = &staging_buffer;
    client_frame.staging_framebuffer_size = &staging_buffer_size;
    client_frame.frame_time = 0;

    // Call convert_frame to process the frame
    uint32_t pixel_format = hdr.pixel_format ? hdr.pixel_format : V4L2_PIX_FMT_NV12;
    D("convert src fmt=%.4s, dst fmt=%.4s", (const char*)&pixel_format, (const char*)&dev->pixel_format);
    D("convert src w=%d h=%d", hdr.width, hdr.height);
    D("convert dst w=%d h=%d", out_w, out_h);
    int r = convert_frame(dev->capture_buf, pixel_format, needed, hdr.width, hdr.height,
                         &client_frame, 1.0f, 1.0f, 1.0f, 1.0f, "front", get_coarse_orientation());
    if (r != 0) {
        return -1;
    }

    // Update frame metadata
    frame->size = total;
    frame->width = out_w;
    frame->height = out_h;
    frame->stride = stride;

    pthread_mutex_lock(&dev->frame_lock);
    dev->latest_frame = frame;
    dev->latest_frame_updated = 1;
    pthread_mutex_unlock(&dev->frame_lock);

    return 0;
}

static void* camera_thread_main(void* opaque) {
    MacCameraDevice* dev = (MacCameraDevice*)opaque;
    const int fps = get_env_int("AEMU_CAMERA_FPS", 30, 1, 120);
    const uint64_t frame_period_us = 1000000ULL / (uint64_t)fps;

    @autoreleasepool {
    for (;;) {
        pthread_mutex_lock(&dev->state_lock);
        while (!dev->should_exit && !dev->capturing_requested) {
            pthread_cond_wait(&dev->state_cond, &dev->state_lock);
        }
        const int should_exit = dev->should_exit;
        pthread_mutex_unlock(&dev->state_lock);

        if (should_exit) {
            break;
        }

        pthread_mutex_lock(&dev->state_lock);
        if (!dev->started) {
            const int w = dev->desired_width > 0 ? dev->desired_width : 640;
            const int h = dev->desired_height > 0 ? dev->desired_height : 480;
            pthread_mutex_unlock(&dev->state_lock);
            if (start_capture(dev) != 0) {
                break;
            }
            pthread_mutex_lock(&dev->state_lock);
            dev->started = 1;
        }
        pthread_mutex_unlock(&dev->state_lock);

        for (;;) {
            pthread_mutex_lock(&dev->state_lock);
            const int local_should_exit = dev->should_exit;
            const int capturing = dev->capturing_requested;
            const int out_w = dev->desired_width > 0 ? dev->desired_width : 640;
            const int out_h = dev->desired_height > 0 ? dev->desired_height : 480;
            pthread_mutex_unlock(&dev->state_lock);

            if (local_should_exit || !capturing) {
                break;
            }

            const uint64_t start_us = monotonic_us();
            const int r = request_frame(dev, out_w, out_h);
            if (r < 0) {
                usleep(50 * 1000);
            } else if (r == 0) {
                const uint64_t elapsed_us = monotonic_us() - start_us;
                if (elapsed_us < frame_period_us) {
                    usleep((useconds_t)(frame_period_us - elapsed_us));
                }
            } else {
                usleep(10 * 1000);
            }
        }

        pthread_mutex_lock(&dev->state_lock);
        if (dev->started) {
            W("camera_thread_main stop_capture dev=%p", (void*)dev);
            stop_capture(dev);
            dev->started = 0;
        }
        pthread_mutex_unlock(&dev->state_lock);
    }
    W("camera_thread_main final stop_capture dev=%p", (void*)dev);
    stop_capture(dev);
    }
    return NULL;
}

CameraDevice* camera_device_open(const char* name, int inp_channel) {
    MacCameraDevice* dev = camera_device_alloc();
    if (!dev) {
        return NULL;
    }
    dev->device_name = ASTRDUP(name ? name : "");
    dev->input_channel = inp_channel;

    dev->thread_started = 1;
    if (pthread_create(&dev->thread, NULL, camera_thread_main, dev) != 0) {
        dev->thread_started = 0;
        camera_device_free(dev);
        return NULL;
    }

    return &dev->header;
}

int camera_device_start_capturing(CameraDevice* cd,
                                  uint32_t pixel_format,
                                  int frame_width,
                                  int frame_height) {
    return camera_device_start_capturing_with_flags(
            cd, pixel_format, frame_width, frame_height,
            CAMERA_START_DEFAULT);
}

int camera_device_start_capturing_with_flags(CameraDevice* cd,
                                             uint32_t pixel_format,
                                             int frame_width,
                                             int frame_height,
                                             int flags) {
    MacCameraDevice* dev = camera_device_cast(cd);
    if (!dev) {
        return -1;
    }

    int selected_width = frame_width;
    int selected_height = frame_height;
    if (flags & CAMERA_START_PREFER_WIDE_ASPECT_RATIO) {
        if (select_preferred_wide_capture_size(dev->device_name, frame_width,
                                               frame_height, &selected_width,
                                               &selected_height) != 0) {
            selected_width = frame_width;
            selected_height = frame_height;
        }
    }

    pthread_mutex_lock(&dev->state_lock);
    dev->desired_width = selected_width;
    dev->desired_height = selected_height;
    dev->actual_width = selected_width;
    dev->actual_height = selected_height;
    dev->pixel_format = pixel_format;
    dev->started = 0;
    dev->capturing_requested = 1;
    pthread_cond_signal(&dev->state_cond);
    pthread_mutex_unlock(&dev->state_lock);

    return 0;
}

int camera_device_get_capturing_frame_size(CameraDevice* cd,
                                           int* frame_width,
                                           int* frame_height) {
    MacCameraDevice* dev = camera_device_cast(cd);
    if (!dev || !frame_width || !frame_height) {
        return -1;
    }

    pthread_mutex_lock(&dev->state_lock);
    const int width = dev->actual_width;
    const int height = dev->actual_height;
    pthread_mutex_unlock(&dev->state_lock);

    if (width <= 0 || height <= 0) {
        return -1;
    }

    *frame_width = width;
    *frame_height = height;
    return 0;
}

int camera_device_stop_capturing(CameraDevice* cd) {
    MacCameraDevice* dev = camera_device_cast(cd);
    if (!dev) {
        return -1;
    }

    pthread_mutex_lock(&dev->state_lock);
    dev->capturing_requested = 0;
    pthread_cond_signal(&dev->state_cond);
    pthread_mutex_unlock(&dev->state_lock);

    pthread_mutex_lock(&dev->frame_lock);
    dev->latest_frame = NULL;
    dev->shadow_frame = NULL;
    dev->latest_frame_updated = 0;
    dev->latest_raw_frame = NULL;
    dev->shadow_raw_frame = NULL;
    dev->latest_raw_frame_updated = 0;
    pthread_mutex_unlock(&dev->frame_lock);

    return 0;
}

int camera_device_read_frame(CameraDevice* cd,
                             ClientFrame* result_frame,
                             float r_scale,
                             float g_scale,
                             float b_scale,
                             float exp_comp,
                             const char* direction) {
    MacCameraDevice* dev = camera_device_cast(cd);
    if (!dev) {
        return -1;
    }

    pthread_mutex_lock(&dev->state_lock);
    if (direction && *direction) {
        strncpy(dev->direction, direction, sizeof(dev->direction) - 1);
        dev->direction[sizeof(dev->direction) - 1] = '\0';
    }
    
    // Update dev->pixel_format to match the result_frame's format
    if (result_frame->framebuffers_count > 0 && result_frame->framebuffers) {
        ClientFrameBuffer* dst_buffer = &result_frame->framebuffers[0];
        dev->pixel_format = dst_buffer->pixel_format;
    }
    
    if (!dev->capturing_requested) {
        dev->capturing_requested = 1;
        pthread_cond_signal(&dev->state_cond);
    }
    pthread_mutex_unlock(&dev->state_lock);

    pthread_mutex_lock(&dev->frame_lock);
    if (dev->latest_frame_updated) {
        dev->shadow_frame = dev->latest_frame;
        dev->latest_frame_updated = 0;
    }
    CameraFrame* frame = dev->shadow_frame;
    pthread_mutex_unlock(&dev->frame_lock);

    if (!frame || !frame->data) {
        set_black_shadow_frame(dev, result_frame);
        return 0;
    }
    
    // Copy data directly from shadow_frame to result_frame
    // Assuming result_frame has a buffer that can hold the data
    // If not, return error
    if (result_frame->framebuffers_count > 0 && result_frame->framebuffers) {
        ClientFrameBuffer* dst_buffer = &result_frame->framebuffers[0];
        if (dst_buffer->framebuffer) {
            // Assume the framebuffer is large enough
            memcpy(dst_buffer->framebuffer, frame->data, frame->size);
            dst_buffer->width = frame->width;
            dst_buffer->height = frame->height;
        } else {
            return -1;
        }
    } else {
        return -1;
    }
    return 0;
}

int camera_device_read_frame_no_rotation(CameraDevice* cd,
                                         ClientFrame* result_frame,
                                         float r_scale,
                                         float g_scale,
                                         float b_scale,
                                         float exp_comp,
                                         const char* direction) {
    (void)r_scale;
    (void)g_scale;
    (void)b_scale;
    MacCameraDevice* dev = camera_device_cast(cd);
    if (!dev || !result_frame) {
        return -1;
    }

    pthread_mutex_lock(&dev->state_lock);
    if (direction && *direction) {
        strncpy(dev->direction, direction, sizeof(dev->direction) - 1);
        dev->direction[sizeof(dev->direction) - 1] = '\0';
    }
    if (!dev->capturing_requested) {
        dev->capturing_requested = 1;
        pthread_cond_signal(&dev->state_cond);
    }
    pthread_mutex_unlock(&dev->state_lock);

    pthread_mutex_lock(&dev->frame_lock);
    if (dev->latest_raw_frame_updated) {
        dev->shadow_raw_frame = dev->latest_raw_frame;
        dev->latest_raw_frame_updated = 0;
    }
    CameraFrame* frame = dev->shadow_raw_frame;
    pthread_mutex_unlock(&dev->frame_lock);

    if (!frame || !frame->data) {
        set_black_shadow_frame(dev, result_frame);
        return 0;
    }

    return convert_frame_fast(frame->data, frame->pixel_format, frame->size,
                              frame->width, frame->height, result_frame,
                              exp_comp, 0) == 0
                   ? 0
                   : -1;
}

int camera_device_read_frame_raw(CameraDevice* cd,
                                 CameraRawFrame* result_frame,
                                 const char* direction) {
    MacCameraDevice* dev = camera_device_cast(cd);
    if (!dev || !result_frame) {
        return -1;
    }

    pthread_mutex_lock(&dev->state_lock);
    if (direction && *direction) {
        strncpy(dev->direction, direction, sizeof(dev->direction) - 1);
        dev->direction[sizeof(dev->direction) - 1] = '\0';
    }
    if (!dev->capturing_requested) {
        dev->capturing_requested = 1;
        pthread_cond_signal(&dev->state_cond);
    }
    pthread_mutex_unlock(&dev->state_lock);

    pthread_mutex_lock(&dev->frame_lock);
    if (dev->latest_raw_frame_updated) {
        dev->shadow_raw_frame = dev->latest_raw_frame;
        dev->latest_raw_frame_updated = 0;
    }
    CameraFrame* frame = dev->shadow_raw_frame;
    pthread_mutex_unlock(&dev->frame_lock);

    if (!frame || !frame->data) {
        return 1;
    }

    result_frame->framebuffer = frame->data;
    result_frame->size = frame->size;
    result_frame->width = frame->width;
    result_frame->height = frame->height;
    result_frame->stride = frame->stride;
    result_frame->pixel_format = frame->pixel_format;
    return 0;
}

void camera_set_raw_frame_enabled(int enabled) {
    atomic_store(&gRawFrameEnabled, enabled ? 1 : 0);
}

int camera_is_raw_frame_enabled(void) {
    return atomic_load(&gRawFrameEnabled);
}

void camera_device_close(CameraDevice* cd) {
    MacCameraDevice* dev = camera_device_cast(cd);
    if (!dev) {
        return;
    }

    W("camera_device_close dev=%p pid=%d fd=%d thread_started=%d", (void*)dev,
      (int)dev->server_pid, dev->sock_fd, dev->thread_started);
    pthread_mutex_lock(&dev->state_lock);
    dev->should_exit = 1;
    dev->capturing_requested = 0;
    pthread_cond_signal(&dev->state_cond);
    const int sock_fd = dev->sock_fd;
    pthread_mutex_unlock(&dev->state_lock);

    if (sock_fd >= 0) {
        W("camera_device_close shutdown fd=%d", sock_fd);
        if (shutdown(sock_fd, SHUT_RDWR) != 0) {
            W("camera_device_close shutdown failed fd=%d errno=%d", sock_fd, errno);
        }
    }

    if (dev->thread_started) {
        const uint64_t join_start_us = monotonic_us();
        W("camera_device_close pthread_join dev=%p", (void*)dev);
        pthread_join(dev->thread, NULL);
        const uint64_t join_elapsed_ms = (monotonic_us() - join_start_us) / 1000;
        if (join_elapsed_ms > 500) {
            W("camera_device_close pthread_join slow elapsed_ms=%llu",
              (unsigned long long)join_elapsed_ms);
        }
        dev->thread_started = 0;
    }

    W("camera_device_close free dev=%p", (void*)dev);
    camera_device_free(dev);
}

int camera_enumerate_devices(CameraInfo* cis, int max) {
  /* Array containing emulated webcam frame dimensions
   * expected by framework. */
  static const CameraFrameDim _emulate_dims[] = {
    /* Emulates 640x480 frame. */
    {640, 480},
    /* Emulates 352x288 frame (required by camera framework). */
    {352, 288},
    /* Emulates 320x240 frame (required by camera framework). */
    {320, 240},
    /* Emulates 176x144 frame (required by camera framework). */
    {176, 144},
    /* Emulates 1280x720 frame (required by camera framework). */
    {1280, 720},
    /* Emulates 1280x960 frame. */
    {1280, 960}};

  NSArray* captureDeviceType = @[
    AVCaptureDeviceTypeBuiltInWideAngleCamera,
    AVCaptureDeviceTypeExternalUnknown,  /* deprecated in 14.0+ */
  ];

  AVCaptureDeviceDiscoverySession* deviceDescoverySession =
    [AVCaptureDeviceDiscoverySession
      discoverySessionWithDeviceTypes:captureDeviceType
      mediaType:AVMediaTypeVideo
      position:AVCaptureDevicePositionUnspecified];

  NSArray *videoDevicesUnsorted = deviceDescoverySession.devices;
  if (!videoDevicesUnsorted) {
    E("No web cameras are connected to the host.");
    return 0;
  }
  dinfo("AVFoundation camera enumeration found %lu device(s).",
        (unsigned long)[videoDevicesUnsorted count]);

  NSArray* videoDevices = [videoDevicesUnsorted
                           sortedArrayUsingComparator:^(id lhs, id rhs){
    const int r = strcmp([[lhs uniqueID] UTF8String],
                         [[rhs uniqueID] UTF8String]);

    if (r > 0) {
      return (NSComparisonResult)NSOrderedDescending;
    } else if (r < 0) {
      return (NSComparisonResult)NSOrderedAscending;
    } else {
      return (NSComparisonResult)NSOrderedSame;
    }
  }];

  int found = 0;
  for (AVCaptureDevice *videoDevice in videoDevices) {
    enum { kMaxNativeDims = 128 };
    CameraFrameDim native_dims[kMaxNativeDims];
    int native_dims_num = 0;
    uint32_t pixel_format = 0;
    for(AVCaptureDeviceFormat *vFormat in [videoDevice formats]) {
      CMFormatDescriptionRef description = vFormat.formatDescription;
      const CMVideoDimensions dims =
          CMVideoFormatDescriptionGetDimensions(description);
      const FourCharCode subtype =
          CMFormatDescriptionGetMediaSubType(description);
      const uint32_t format = FourCCToInternalQuiet(subtype);
      if (format) {
        if (subtype == kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange) {
          add_unique_frame_dim(native_dims, &native_dims_num, kMaxNativeDims,
                               dims.width, dims.height);
        }
      }
      if (!pixel_format && format) {
        pixel_format = format;
      }
    }
    if (pixel_format == 0) {
      /* Unsupported pixel format. */
      char native_dims_string[1024];
      frame_dims_to_string(native_dims, native_dims_num, native_dims_string,
                           sizeof(native_dims_string));
      dinfo("AVFoundation camera enumeration skipped device=%s localized=%s "
            "manufacturer=%s native_dims=[%s] reason=unsupported_pixel_format",
            [[videoDevice uniqueID] UTF8String],
            [[videoDevice localizedName] UTF8String],
            [[videoDevice manufacturer] UTF8String],
            native_dims_string);
      E("Pixel format reported by the camera device is unsupported");
      continue;
    }

    /* Initialize camera info structure. */
    cis[found].frame_sizes = (CameraFrameDim*)malloc(sizeof(_emulate_dims));
    if (cis[found].frame_sizes != NULL) {
      char *user_name;
      asprintf(&user_name, "webcam%d", found);
      char *device_name = [[videoDevice uniqueID] UTF8String];
      cis[found].frame_sizes_num = sizeof(_emulate_dims) / sizeof(*_emulate_dims);
      memcpy(cis[found].frame_sizes, _emulate_dims, sizeof(_emulate_dims));
      cis[found].device_name = ASTRDUP(device_name);
      cis[found].inp_channel = 0;
      cis[found].display_name = user_name;
      cis[found].pixel_format = pixel_format;
      cis[found].in_use = 0;
      char exported_dims_string[256];
      char native_dims_string[1024];
      frame_dims_to_string(_emulate_dims, cis[found].frame_sizes_num,
                           exported_dims_string,
                           sizeof(exported_dims_string));
      frame_dims_to_string(native_dims, native_dims_num,
                           native_dims_string,
                           sizeof(native_dims_string));
      dinfo("AVFoundation camera enumeration selected webcam%d device=%s "
            "localized=%s manufacturer=%s pixel_format=%.4s "
            "exported_supported_dims=[%s] native_dims=[%s] "
            "exported_frame_sizes=%d",
            found,
            device_name,
            [[videoDevice localizedName] UTF8String],
            [[videoDevice manufacturer] UTF8String],
            (const char*)&cis[found].pixel_format,
            exported_dims_string,
            native_dims_string,
            cis[found].frame_sizes_num);

      D("Found Video Device id='%s' (%s) name='%s'", device_name,
        [[videoDevice manufacturer] UTF8String], user_name);

      found++;
      if (found == max) {
        W("Number of Cameras exceeds max limit %d", max);
        break;
      }
    } else {
      E("Unable to allocate memory for camera information.");
      return 0;
    }
  }

  dinfo("AVFoundation camera enumeration exported %d webcam(s).", found);
  return found;
}
