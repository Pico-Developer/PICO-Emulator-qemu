#include "aemu/base/trackingEvent.h"

#include "aemu/base/ScopeGuard.h"
#include "aemu/base/async/AsyncSocketServer.h"
#include "aemu/base/async/DefaultLooper.h"
#include "aemu/base/async/ScopedSocketWatch.h"
#include "android/base/files/IniFile.h"
#include "aemu/base/files/PathUtils.h"
#include "aemu/base/memory/LazyInstance.h"
#include "aemu/base/sockets/ScopedSocket.h"
#include "aemu/base/sockets/SocketUtils.h"
#include "android/base/system/System.h"

#include <errno.h>
#include <stdio.h>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <iostream>
#include <memory>
#include <mutex>
#include <queue>
#include <thread>
#include <utility>

#ifdef _WIN32
#include <winsock2.h>
#else
#include <arpa/inet.h>
#endif

#define DEBUG 0

#if DEBUG
#include "android/utils/debug.h"
#define D(...) VERBOSE_PRINT(trackingEvent, __VA_ARGS__)
#else
#define D(...) ((void)0)
#endif

static constexpr int kDeviceIdMsg = 888;
static constexpr int kDeviceIdMinLength = 12;
static constexpr int kActiveTimerIntervalMs = 200;
static constexpr int kKeepAliveIntervalMs = 1000;
static constexpr int kKeepAliveTimerTicks =
        kKeepAliveIntervalMs / kActiveTimerIntervalMs;
static constexpr char kSnHead_CN[] = "PA8A1";
static constexpr char kSnHead_US[] = "PA8AY";
static constexpr char kDefaultSn_CN[] = "PA8A10EGGB089999C";
static constexpr char kDefaultSn_US[] = "PA8AY0EGGB089999C";
static constexpr char kDeviceIdConfigKey[] = "pico.tracking.device_id";

struct DeviceIdGlobals {
    std::string did;
    std::string configIniPath;
    std::mutex lock;
    std::condition_variable cv;
};
static android::base::LazyInstance<DeviceIdGlobals> sGlobals = {};

namespace android {
namespace base {

void tracking_event_wait_for_device_id();
namespace {

std::string normalizeDeviceId(std::string did) {
    did.erase(std::remove(did.begin(), did.end(), '\0'), did.end());
    did.erase(std::remove(did.begin(), did.end(), '\r'), did.end());
    did.erase(std::remove(did.begin(), did.end(), '\n'), did.end());
    return did;
}

bool readDeviceIdFromConfig() {
    if (!sGlobals->did.empty() || sGlobals->configIniPath.empty()) {
        return !sGlobals->did.empty();
    }

    IniFile configIni(sGlobals->configIniPath);
    if (!configIni.read(false /* don't keep comments */)) {
        return false;
    }

    std::string did = normalizeDeviceId(
            configIni.getString(kDeviceIdConfigKey, ""));
    if (did.size() < kDeviceIdMinLength) {
        return false;
    }

    sGlobals->did = std::move(did);
    dinfo("tracking_event_init: get cached device_id %s from %s",
          sGlobals->did.c_str(), sGlobals->configIniPath.c_str());
    return true;
}

void writeDeviceIdToConfig(const std::string& did) {
    std::string configIniPath;
    {
        std::lock_guard<std::mutex> locker(sGlobals->lock);
        configIniPath = sGlobals->configIniPath;
    }
    if (configIniPath.empty()) {
        return;
    }

    IniFile configIni(configIniPath);
    if (!configIni.read(false)) {
        dwarning("tracking_event_init: could not read config.ini %s",
                 configIniPath.c_str());
        return;
    }

    const std::string normalizedDid = normalizeDeviceId(did);
    if (normalizedDid.empty() ||
        configIni.getString(kDeviceIdConfigKey, "") == normalizedDid) {
        return;
    }

    configIni.setString(kDeviceIdConfigKey, normalizedDid);
    if (!configIni.writeIfChanged()) {
        dwarning("tracking_event_init: could not write device_id to %s",
                 configIniPath.c_str());
    }
}

bool tracking_event_wait_for_device_id_locked(
        std::unique_lock<std::mutex>& locker) {
    return false;
}

void tracking_event_wait_for_device_id_once() {
    static std::once_flag sWaitOnce;
    std::call_once(sWaitOnce, [] { tracking_event_wait_for_device_id(); });
}

}  // namespace

class TrackingEventClient {
public:
    TrackingEventClient(const std::string& version,
                        bool isOverSea,
                        bool isReleaseVersion,
                        bool isSpaceOS)
        : mVersion(version),
          mIsOverSea(isOverSea),
          mIsReleaseVersion(isReleaseVersion),
          mIsSpaceOS(isSpaceOS) {
    }

    ~TrackingEventClient() {
    }

    void send(int eventType, const std::string& msg) {
    }

    void workFunction() {
    }

    void startListening() {
        if (mSocketServer) {
            mSocketServer->startListening();
        }
    }

    void startActiveTimer() {
        if (mKeepAlive) {
            mKeepAlive->startRelative(kActiveTimerIntervalMs);
        }
    }

    void stopeActiveTimer() {
        if (mKeepAlive) {
            mKeepAlive->stop();
            delete mKeepAlive;
            mKeepAlive = nullptr;
        }
    }

    void wantRead(int socket) {
        mClientSocket.reset(
                mLooper.createFdWatch(socket, onReadDataCallback, this));
        mClientSocket->wantRead();
        mClientConnected = true;
    }

    void donotWantRead() {
        if (mClientSocket) {
            mClientSocket->dontWantRead();
            mClientSocket.reset();
        }
        mClientConnected = false;
    }

    bool hasClientConnected() { return mClientConnected; }

    void startClient() {
    }

    static std::string sDeviceSn;
    bool isOversea() const { return mIsOverSea; }

private:
    bool onHostServerConnection(int socket) {
        dinfo("TrackingEventClient onHostServerConnection");
        wantRead(socket);
        return true;
    }

    static void resetEventClient(TrackingEventClient* eventClient) {
        eventClient->donotWantRead();
        eventClient->startListening();
        eventClient->startClient();
        eventClient->mFailCount = 0;
    }

    void pushToVector(uint32_t data, std::vector<char>& buffer) {
        char* start_pos = reinterpret_cast<char*>(&data);
        buffer.insert(buffer.end(), start_pos, start_pos + sizeof(data));
    }

    bool sendData(uint32_t eventType, const std::string& msg) {
        int len = msg.size();
        uint32_t nEventType = htonl(eventType);
        uint32_t nLen = htonl(len);

        std::vector<char> buffer;
        size_t total_size = std::min<size_t>(
                msg.size() + sizeof(nEventType) + sizeof(nLen), 4096);
        buffer.reserve(total_size);
        pushToVector(nEventType, buffer);
        pushToVector(nLen, buffer);

        size_t msg_send_size = total_size - buffer.size();
        std::string_view msg_view(msg);
        msg_view = msg_view.substr(0, msg_send_size);
        buffer.insert(buffer.end(), msg_view.begin(), msg_view.end());
        return socketSendAll(mClientSocket->fd(), buffer.data(), buffer.size());
    }

    // if have data to send, don't send keep alive data
    // if no data is sent within 1 second, send keep alive data
    void activeTimerCallback(Looper::Timer* timer) {
        std::lock_guard<std::mutex> lock(mtx);
        ScopeGuard returnAction([this]() { startActiveTimer(); });
        if (!mClientSocket) {
            D("TrackingEventClient activeTimer Callback no client socket, "
              "return\n");
            return;
        }
        static int loopCount = 0;
        // 0:no data send; -1: send data fail; 1:send data success
        int sendDataResult = 0;
        if (mSendQueue.size() == 0) {
            if (loopCount == kKeepAliveTimerTicks - 1) {
                int eventType = 1;  // keep alive;
                std::string msg = "keep alive";
                bool rv = sendData(eventType, msg);
                sendDataResult = rv ? 1 : -1;
                loopCount = 0;
                D("TrackingEventClient activeTimer Callback  send keep "
                  "alive success:%d\n",
                  rv);
            } else {
                loopCount++;
            }
        } else {
            loopCount = 0;
            while (mSendQueue.size() > 0) {
                auto eventMsg = mSendQueue.front();
                mSendQueue.pop();
                if (mClientSocket) {
                    int eventType = eventMsg.first;
                    int len = eventMsg.second.size();

                    bool rv = sendData(eventType, eventMsg.second);
                    sendDataResult = rv ? 1 : -1;

                    D("TrackingEventClient activeTimer Callback  socket "
                      "send all return  %d,eventType: %d, len %d\n",
                      rv, eventType, sizeof(eventType) + sizeof(len) + len);
                } else {
                    D("TrackingEventClient activeTimer Callback  no client "
                      "socket\n");
                }
            }
        }

        if (sendDataResult == 1) {
            mFailCount = 0;
        } else if (sendDataResult == -1) {
            mFailCount++;
            D("TrackingEventClient activeTimer Callback  send data fail "
              "count is :%d\n",
              mFailCount);
            if (mFailCount >= 3) {
                resetEventClient(this);
            }
        }
    }

    static void onReadDataCallback(void* opaque, int fd, unsigned events) {
        auto eventClient = reinterpret_cast<TrackingEventClient*>(opaque);

        char buffer[1024];
        ssize_t ret = socketRecv(fd, buffer, sizeof(buffer));

        if (ret <= 0) {
            dinfo("TrackingEventClient on ReadDataCallback Error "
              "reading from client");
            eventClient->donotWantRead();
        } else {
            parseDataFromClient(buffer, ret);
        }
    }

    static void parseDataFromClient(const char* data, int length) {
        constexpr int kHeaderSize = 2 * sizeof(int);
        if (length < kHeaderSize) {
            dwarning("TrackingEventClient received incomplete header");
            return;
        }

        int eventType = 0;
        memcpy(&eventType, data, sizeof(eventType));
        eventType = ntohl(eventType);

        int messageLen = 0;
        memcpy(&messageLen, data + sizeof(eventType), sizeof(messageLen));
        messageLen = ntohl(messageLen);
        if (messageLen < 0 || messageLen > length - kHeaderSize) {
            dwarning("TrackingEventClient received invalid message length %d",
                     messageLen);
            return;
        }

        const char* message = data + kHeaderSize;
        if (eventType != kDeviceIdMsg) {
            dinfo("TrackingEventClient received type=%d len=%d message=%.*s",
                eventType, messageLen, messageLen, message);
            return;
        }

        const std::string receivedDid =
                normalizeDeviceId(std::string(message, messageLen));
        dinfo("TrackingEventClient received device_id=%s", receivedDid.c_str());
        bool shouldCacheDid = false;
        std::unique_lock<std::mutex> locker(sGlobals->lock);
        if (!readDeviceIdFromConfig() && !receivedDid.empty()) {
            sGlobals->did = receivedDid;
            shouldCacheDid = true;
        }
        sGlobals->cv.notify_all();
        locker.unlock();

        if (shouldCacheDid) {
            writeDeviceIdToConfig(receivedDid);
        }
    }

private:
    // Looper
    android::base::DefaultLooper mLooper;
    std::unique_ptr<std::thread> mLooperThread{nullptr};
    std::unique_ptr<android::base::AsyncSocketServer> mSocketServer{nullptr};
    android::base::ScopedSocketWatch mClientSocket;
    android::base::Looper::Timer* mKeepAlive{nullptr};
    bool mClientConnected{false};
    std::queue<std::pair<int, std::string> > mSendQueue;
    std::mutex mtx;
    int mFailCount = 0;
    std::string mVersion;
    bool mIsOverSea = false;
    bool mIsReleaseVersion = false;
    bool mIsSpaceOS = false;
};

std::string TrackingEventClient::sDeviceSn = std::string();
static TrackingEventClient* sTrackingEventClient = nullptr;
void tracking_event_init(const std::string& version,
                         bool isOverSea,
                         bool isReleaseVersion,
                         bool isSpaceOS) {
    if (sTrackingEventClient == nullptr) {
        sTrackingEventClient = new TrackingEventClient(
                version, isOverSea, isReleaseVersion, isSpaceOS);
    }
}

void tracking_event_set_config_ini_path(const std::string& configIniPath) {
    std::lock_guard<std::mutex> locker(sGlobals->lock);
    sGlobals->configIniPath = configIniPath;
}

void tracking_event_wait_for_device_id() {
    std::unique_lock<std::mutex> locker(sGlobals->lock);
    tracking_event_wait_for_device_id_locked(locker);
}

void tracking_event_send(int eventType, const std::string& msg) {
    D("tracking_event_send  eventType %d\n", eventType);
    const bool clientConnected =
            sTrackingEventClient &&
            sTrackingEventClient->hasClientConnected();

    if (clientConnected) {
        sTrackingEventClient->send(eventType, msg);
    }
}

void tracking_event_destroy() {
    dinfo("tracking_event_destroy");
    if (sTrackingEventClient != nullptr) {
        delete sTrackingEventClient;
        sTrackingEventClient = nullptr;
    }
}

std::string tracking_event_deviceSn(bool isOverSea) {
    return "0000000000000000";
}

std::string tracking_event_deviceId() {
    return "";
}

}  // namespace base
}  // namespace android
