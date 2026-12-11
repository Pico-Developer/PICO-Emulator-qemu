#import <AVFoundation/AVFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#include <dispatch/dispatch.h>

#include <errno.h>
#include <inttypes.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>
#include <unistd.h>

// Define V4L2_PIX_FMT_NV12 since we can't include linux/videodev2.h on Mac
#define V4L2_PIX_FMT_NV12 0x3231564e

static const uint32_t kCameraMagic = 0xAE00CAFEu;

static int DebugEnabled(void) {
    static int sInit = 0;
    static int sEnabled = 0;
    if (!sInit) {
        const char* v = getenv("AEMU_CAMERA_MAC_SERVER_DEBUG");
        sEnabled = (v && *v && strcmp(v, "0") != 0 && strcmp(v, "false") != 0 && strcmp(v, "False") != 0);
        sInit = 1;
    }
    return sEnabled;
}

static void DebugLog(const char* fmt, ...) {
    if (!DebugEnabled()) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "[aemu-camera-mac-server] ");
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
    fflush(stderr);
}

static void StartupLog(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "[aemu-camera-mac-server] ");
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
    fflush(stderr);
}

static void FourCCToString(uint32_t fourcc, char out[5]) {
    out[0] = (char)((fourcc >> 24) & 0xff);
    out[1] = (char)((fourcc >> 16) & 0xff);
    out[2] = (char)((fourcc >> 8) & 0xff);
    out[3] = (char)(fourcc & 0xff);
    out[4] = '\0';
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

static int SendAll(int fd, const void* data, size_t len) {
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

static int SendReply(int fd,
                      int32_t status,
                      int32_t width,
                      int32_t height,
                      int32_t stride,
                      uint32_t pixel_format,
                      const void* payload,
                      int32_t payload_size) {
    DebugLog("reply status=%d w=%d h=%d stride=%d bytes=%d fmt=%.4s", status, width, height, stride, payload_size, (const char*)&pixel_format);
    CameraReplyHeader hdr = {
            .magic = kCameraMagic,
            .status = status,
            .width = width,
            .height = height,
            .stride = stride,
            .size = payload_size,
            .pixel_format = pixel_format,
    };
    if (SendAll(fd, &hdr, sizeof(hdr)) != 0) {
        return -1;
    }
    if (payload_size > 0 && payload) {
        if (SendAll(fd, payload, (size_t)payload_size) != 0) {
            return -1;
        }
    }
    return 0;
}

static int CreateServerSocket(const char* socket_path) {
    DebugLog("listen socket=%s", socket_path ? socket_path : "(null)");
    const int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        DebugLog("socket(AF_UNIX) failed: %d", errno);
        return -1;
    }
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, socket_path, sizeof(addr.sun_path) - 1);
    unlink(socket_path);
    if (bind(fd, (struct sockaddr*)&addr, sizeof(addr)) != 0) {
        DebugLog("bind(%s) failed: %d", socket_path, errno);
        close(fd);
        return -1;
    }
    if (listen(fd, 1) != 0) {
        DebugLog("listen failed: %d", errno);
        close(fd);
        return -1;
    }
    return fd;
}

static int AcceptClient(int server_fd) {
    for (;;) {
        const int fd = accept(server_fd, NULL, NULL);
        if (fd < 0) {
            if (errno == EINTR) {
                continue;
            }
            DebugLog("accept failed: %d", errno);
            return -1;
        }
        DebugLog("client connected");
        return fd;
    }
}

static ssize_t ReadLine(int fd, char* buf, size_t cap) {
    if (!buf || cap == 0) {
        return -1;
    }
    size_t n = 0;
    while (n + 1 < cap) {
        char c;
        const ssize_t r = read(fd, &c, 1);
        if (r < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        if (r == 0) {
            break;
        }
        if (c == '\n') {
            break;
        }
        buf[n++] = c;
    }
    buf[n] = '\0';
    return (ssize_t)n;
}

@interface AemuMacCameraServerCapture : NSObject<AVCaptureVideoDataOutputSampleBufferDelegate>
- (int)startCapture:(const char*)device_name width:(int)width height:(int)height;
- (void)stopCapture;
- (CMSampleBufferRef)copyLatestSample;
@end

static AVCaptureDeviceFormat* FindExactFormat(AVCaptureDevice* device,
                                               int width,
                                               int height,
                                               FourCharCode pixelFormat) {
    if (!device || width <= 0 || height <= 0) {
        return nil;
    }

    for (AVCaptureDeviceFormat* format in [device formats]) {
        CMFormatDescriptionRef desc = [format formatDescription];
        const CMVideoDimensions dims = CMVideoFormatDescriptionGetDimensions(desc);
        const FourCharCode subtype = CMFormatDescriptionGetMediaSubType(desc);
        char fourcc[5];
        FourCCToString((uint32_t)subtype, fourcc);
        StartupLog("camera format candidate=%dx%d fourcc=%s",
                   dims.width,
                   dims.height,
                   fourcc);
        if (dims.width == width && dims.height == height &&
            subtype == pixelFormat) {
            return format;
        }
    }
    return nil;
}

static void LogActiveFormat(AVCaptureDevice* device,
                            const char* stage,
                            int requestedWidth,
                            int requestedHeight,
                            BOOL locked) {
    if (!device || ![device activeFormat]) {
        StartupLog("camera stage=%s requested=%dx%d active=none locked=%d",
                   stage ? stage : "",
                   requestedWidth,
                   requestedHeight,
                   locked ? 1 : 0);
        return;
    }

    CMFormatDescriptionRef desc = [[device activeFormat] formatDescription];
    const CMVideoDimensions dims = CMVideoFormatDescriptionGetDimensions(desc);
    const FourCharCode subtype = CMFormatDescriptionGetMediaSubType(desc);
    char fourcc[5];
    FourCCToString((uint32_t)subtype, fourcc);
    StartupLog("camera stage=%s requested=%dx%d active=%dx%d fourcc=%s locked=%d",
               stage ? stage : "",
               requestedWidth,
               requestedHeight,
               dims.width,
               dims.height,
               fourcc,
               locked ? 1 : 0);
}

@implementation AemuMacCameraServerCapture {
    pthread_mutex_t lock_;
    CMSampleBufferRef latest_;

    AVCaptureDevice* captureDevice_;
    AVCaptureDeviceInput* inputDevice_;
    AVCaptureVideoDataOutput* outputDevice_;
    dispatch_queue_t outputQueue_;
    AVCaptureSession* captureSession_;
}

- (id)init {
    self = [super init];
    if (self) {
        pthread_mutex_init(&lock_, NULL);
        latest_ = NULL;
        captureDevice_ = nil;
        inputDevice_ = nil;
        outputDevice_ = nil;
        outputQueue_ = NULL;
        captureSession_ = nil;
    }
    return self;
}

- (void)dealloc {
    [self stopCapture];
    pthread_mutex_lock(&lock_);
    if (latest_) {
        CFRelease(latest_);
        latest_ = NULL;
    }
    pthread_mutex_unlock(&lock_);
    pthread_mutex_destroy(&lock_);
    [super dealloc];
}

- (int)startCapture:(const char*)device_name width:(int)width height:(int)height {
    if (captureSession_) {
        DebugLog("startCapture already running");
        return 0;
    }

    AVCaptureDevice* captureDevice = nil;
    if (device_name && *device_name) {
        NSString* deviceName = [NSString stringWithUTF8String:device_name];
        captureDevice = [AVCaptureDevice deviceWithUniqueID:deviceName];
    } else {
        captureDevice = [AVCaptureDevice defaultDeviceWithMediaType:AVMediaTypeVideo];
    }
    if (!captureDevice) {
        DebugLog("no capture device found");
        return -1;
    }
    if ([captureDevice isInUseByAnotherApplication]) {
        DebugLog("capture device in use by another application");
        return -1;
    }
    const int requestedWidth = width > 0 ? width : 640;
    const int requestedHeight = height > 0 ? height : 480;
    AVCaptureDeviceFormat* requestedFormat =
            FindExactFormat(captureDevice, requestedWidth, requestedHeight,
                            kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange);
    StartupLog("camera start requested=%dx%d device=%s exact_format=%d",
               requestedWidth,
               requestedHeight,
               [[captureDevice localizedName] UTF8String],
               requestedFormat ? 1 : 0);

    AVCaptureSession* captureSession = [[AVCaptureSession alloc] init];
    NSError* videoDeviceError = nil;
    AVCaptureDeviceInput* inputDevice =
            [[AVCaptureDeviceInput alloc] initWithDevice:captureDevice error:&videoDeviceError];
    if (!inputDevice) {
        DebugLog("AVCaptureDeviceInput init failed");
        [captureSession release];
        return -1;
    }
    if ([captureSession canAddInput:inputDevice]) {
        [captureSession addInput:inputDevice];
    } else {
        [inputDevice release];
        [captureSession release];
        return -1;
    }

    AVCaptureVideoDataOutput* outputDevice = [[AVCaptureVideoDataOutput alloc] init];
    if ([captureSession canAddOutput:outputDevice]) {
        [captureSession addOutput:outputDevice];
    } else {
        DebugLog("canAddOutput failed");
        [outputDevice release];
        [inputDevice release];
        [captureSession release];
        return -1;
    }

    dispatch_queue_t outputQueue = dispatch_queue_create(
            "com.google.goldfish.mac.camera.capture.server", DISPATCH_QUEUE_SERIAL);
    if (!outputQueue) {
        DebugLog("dispatch_queue_create failed");
        [outputDevice release];
        [inputDevice release];
        [captureSession release];
        return -1;
    }

    if (requestedFormat) {
        outputDevice.videoSettings = @{
            (id)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange),
            (id)kCVPixelBufferWidthKey : @(requestedWidth),
            (id)kCVPixelBufferHeightKey : @(requestedHeight),
        };
    } else {
        outputDevice.videoSettings = @{
            (id)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange),
        };
    }
    outputDevice.alwaysDiscardsLateVideoFrames = YES;
    [outputDevice setSampleBufferDelegate:self queue:outputQueue];

    captureDevice_ = [captureDevice retain];
    inputDevice_ = inputDevice;
    outputDevice_ = outputDevice;
    outputQueue_ = outputQueue;
    captureSession_ = captureSession;

    NSError* lockError = nil;
    const BOOL locked = requestedFormat && [captureDevice lockForConfiguration:&lockError];
    if (locked) {
        captureDevice.activeFormat = requestedFormat;
        const CMTime frameDuration = CMTimeMake(1, 30);
        for (AVFrameRateRange* range in [requestedFormat videoSupportedFrameRateRanges]) {
            if ([range minFrameRate] <= 30.0 && [range maxFrameRate] >= 30.0) {
                captureDevice.activeVideoMinFrameDuration = frameDuration;
                captureDevice.activeVideoMaxFrameDuration = frameDuration;
                break;
            }
        }
    }
    [captureSession startRunning];
    LogActiveFormat(captureDevice, "after_start", requestedWidth, requestedHeight, locked);
    if (locked) {
        [captureDevice unlockForConfiguration];
    }
    DebugLog("capture started");
    return 0;
}

- (void)stopCapture {
    if (!captureSession_) {
        return;
    }

    DebugLog("capture stopping");
    if (outputDevice_) {
        [outputDevice_ setSampleBufferDelegate:nil queue:nil];
    }

    [captureSession_ stopRunning];

    if (outputDevice_) {
        [captureSession_ removeOutput:outputDevice_];
    }
    if (inputDevice_) {
        [captureSession_ removeInput:inputDevice_];
    }

    [captureSession_ release];
    captureSession_ = nil;
    [captureDevice_ release];
    captureDevice_ = nil;
    [inputDevice_ release];
    inputDevice_ = nil;
    [outputDevice_ release];
    outputDevice_ = nil;

    if (outputQueue_) {
        dispatch_release(outputQueue_);
        outputQueue_ = NULL;
    }

    pthread_mutex_lock(&lock_);
    if (latest_) {
        CFRelease(latest_);
        latest_ = NULL;
    }
    pthread_mutex_unlock(&lock_);
    DebugLog("capture stopped");
}

- (CMSampleBufferRef)copyLatestSample {
    pthread_mutex_lock(&lock_);
    CMSampleBufferRef out = latest_;
    if (out) {
        CFRetain(out);
    }
    pthread_mutex_unlock(&lock_);
    return out;
}

- (void)captureOutput:(AVCaptureOutput*)captureOutput
 didOutputSampleBuffer:(CMSampleBufferRef)sampleBuffer
        fromConnection:(AVCaptureConnection*)connection {
    (void)captureOutput;
    (void)connection;
    CFRetain(sampleBuffer);
    pthread_mutex_lock(&lock_);
    if (latest_) {
        CFRelease(latest_);
    }
    latest_ = sampleBuffer;
    pthread_mutex_unlock(&lock_);
}

@end

static int HandleGet(int client_fd, AemuMacCameraServerCapture* cap) {
    CMSampleBufferRef sample = [cap copyLatestSample];
    if (!sample) {
        DebugLog("GET: no sample yet");
        return SendReply(client_fd, 1, 0, 0, 0, 0, NULL, 0);
    }

    CVPixelBufferRef pb = CMSampleBufferGetImageBuffer(sample);
    if (!pb) {
        CFRelease(sample);
        DebugLog("GET: no pixel buffer");
        return SendReply(client_fd, 1, 0, 0, 0, 0, NULL, 0);
    }

    const uint32_t pb_format = (uint32_t)CVPixelBufferGetPixelFormatType(pb);
    uint32_t pixel_format = 0;
    int ret = 0;

    if (pb_format == (uint32_t)kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange) {
        // Use NV12 format directly
        pixel_format = V4L2_PIX_FMT_NV12;
        CVPixelBufferLockBaseAddress(pb, kCVPixelBufferLock_ReadOnly);
        const int32_t width = (int32_t)CVPixelBufferGetWidth(pb);
        const int32_t height = (int32_t)CVPixelBufferGetHeight(pb);
        const int32_t y_stride = (int32_t)CVPixelBufferGetBytesPerRowOfPlane(pb, 0);
        const int32_t uv_stride = (int32_t)CVPixelBufferGetBytesPerRowOfPlane(pb, 1);
        const int32_t y_size = y_stride * height;
        const int32_t uv_size = uv_stride * (height / 2);
        const int32_t total_size = y_size + uv_size;
        uint8_t* y_base = (uint8_t*)CVPixelBufferGetBaseAddressOfPlane(pb, 0);
        uint8_t* uv_base = (uint8_t*)CVPixelBufferGetBaseAddressOfPlane(pb, 1);

        if (!y_base || !uv_base || y_stride <= 0 || uv_stride <= 0 || width <= 0 || height <= 0) {
            DebugLog("GET: invalid YUV buffer y_stride=%d uv_stride=%d w=%d h=%d", y_stride, uv_stride, width, height);
            ret = SendReply(client_fd, 1, 0, 0, 0, pixel_format, NULL, 0);
        } else {
            uint8_t* buffer = (uint8_t*)malloc(total_size);
            if (!buffer) {
                DebugLog("GET: malloc failed");
                ret = SendReply(client_fd, -1, 0, 0, 0, pixel_format, NULL, 0);
            } else {
                // Copy Y plane (with padding)
                memcpy(buffer, y_base, y_size);
                // Copy UV plane (with padding)
                memcpy(buffer + y_size, uv_base, uv_size);
                ret = SendReply(client_fd, 0, width, height, y_stride, pixel_format, buffer, total_size);
                free(buffer);
            }
        }
        CVPixelBufferUnlockBaseAddress(pb, kCVPixelBufferLock_ReadOnly);
    } else {
        DebugLog("GET: unsupported pixel_format=0x%x", pb_format);
        CFRelease(sample);
        return SendReply(client_fd, -1, 0, 0, 0, 0, NULL, 0);
    }

    CFRelease(sample);
    return ret;
}

static void ServeOneClient(const char* socket_path, const char* device_name) {
    const int server_fd = CreateServerSocket(socket_path);
    if (server_fd < 0) {
        _exit(2);
    }
    const int client_fd = AcceptClient(server_fd);
    if (client_fd < 0) {
        close(server_fd);
        _exit(3);
    }

    AemuMacCameraServerCapture* cap = [[AemuMacCameraServerCapture alloc] init];
    DebugLog("device=%s", device_name ? device_name : "");

    char line[256];
    for (;;) {
        const ssize_t n = ReadLine(client_fd, line, sizeof(line));
        if (n <= 0) {
            break;
        }
        char* p = line;
        while (*p == ' ' || *p == '\t' || *p == '\r') {
            ++p;
        }
        if (!*p) {
            continue;
        }

        char cmd[32];
        cmd[0] = '\0';
        int a = 0;
        int b = 0;
        char s[32];
        s[0] = '\0';

        if (sscanf(p, "%31s", cmd) != 1) {
            SendReply(client_fd, -1, 0, 0, 0, 0, NULL, 0);
            continue;
        }

        if (strcmp(cmd, "QUIT") == 0) {
            DebugLog("cmd QUIT");
            break;
        } else if (strcmp(cmd, "START") == 0) {
            DebugLog("cmd START");
            if (sscanf(p, "%31s %d %d %31s", cmd, &a, &b, s) >= 1) {
                (void)s;
                if ([cap startCapture:device_name width:a height:b] != 0) {
                    SendReply(client_fd, -1, 0, 0, 0, 0, NULL, 0);
                }
            }
        } else if (strcmp(cmd, "STOP") == 0) {
            DebugLog("cmd STOP");
            [cap stopCapture];
        } else if (strcmp(cmd, "GET") == 0) {
            DebugLog("cmd GET");
            if (HandleGet(client_fd, cap) != 0) {
                break;
            }
        } else {
            DebugLog("cmd unknown: %s", cmd);
            SendReply(client_fd, -1, 0, 0, 0, 0, NULL, 0);
        }
    }

    [cap release];
    DebugLog("shutdown");
    close(client_fd);
    close(server_fd);
    unlink(socket_path);
}

int main(int argc, char** argv) {
    const char* socket_path = NULL;
    const char* device_name = "";
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--socket") == 0 && i + 1 < argc) {
            socket_path = argv[++i];
            continue;
        }
        if (strcmp(argv[i], "--device") == 0 && i + 1 < argc) {
            device_name = argv[++i];
            continue;
        }
    }

    if (!socket_path || !*socket_path) {
        return 1;
    }

    signal(SIGPIPE, SIG_IGN);
    @autoreleasepool {
        ServeOneClient(socket_path, device_name);
    }
    return 0;
}
