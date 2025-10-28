#include "aemu/base/trackingEvent.h"

#include "aemu/base/ScopeGuard.h"
#include "aemu/base/async/AsyncSocketServer.h"
#include "aemu/base/async/DefaultLooper.h"
#include "aemu/base/async/ScopedSocketWatch.h"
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
static constexpr char kSnHead_CN[] = "PA8A1";
static constexpr char kSnHead_US[] = "PA8AY";
static constexpr char kDefaultSn_CN[] = "PA8A10EGGB089999C";
static constexpr char kDefaultSn_US[] = "PA8AY0EGGB089999C";

struct DeviceIdGlobals {
    std::string did;
    std::mutex lock;
    std::condition_variable cv;
};
static android::base::LazyInstance<DeviceIdGlobals> sGlobals = {};

namespace android {
namespace base {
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
        D("TrackingEventClient::TrackingEventClient\n");
        mLooperThread =
                std::make_unique<std::thread>([this]() { workFunction(); });
        mKeepAlive = mLooper.createTimer(
                [](void* this_ptr, Looper::Timer* timer) {
                    auto* borrowed_this =
                            static_cast<TrackingEventClient*>(this_ptr);
                    borrowed_this->activeTimerCallback(timer);
                },
                static_cast<void*>(this), Looper::ClockType::kHost);
        startActiveTimer();
    }

    ~TrackingEventClient() {
        D("TrackingEventClient::~TrackingEventClient\n");
        stopeActiveTimer();
        auto forceQuitTimer = mLooper.createTimer(
                [](void* opaque, android::base::Looper::Timer* timer) {
                    auto looper = static_cast<Looper*>(opaque);
                    D("~TrackingEventClient looper force quit\n");
                    looper->forceQuit();
                },
                &mLooper, Looper::ClockType::kHost);

        forceQuitTimer->startAbsolute(0);
        mLooperThread->join();
        D("TrackingEventClient::~TrackingEventClient looper thread join "
          "ok\n");
    }

    void send(int eventType, const std::string& msg) {
        std::lock_guard<std::mutex> lock(mtx);
        std::pair<int, std::string> eventMsg = std::make_pair(eventType, msg);
        mSendQueue.push(eventMsg);
    }

    void workFunction() {
        D("TrackingEventClient workFunction\n");
        mSocketServer =
                android::base::AsyncSocketServer::createTcpLoopbackServer(
                        20179,
                        [this](int socket) {
                            return onHostServerConnection(socket);
                        },
                        AsyncSocketServer::kIPv4, &mLooper);

        startListening();
        startClient();

        mLooper.runWithDeadlineMs(Looper::Timeout::kDurationInfinite);
    }

    void startListening() {
        if (mSocketServer) {
            mSocketServer->startListening();
        }
    }

    void startActiveTimer() {
        if (mKeepAlive) {
            mKeepAlive->startRelative(1000);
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
        auto progDirSystem =
                android::base::System::get()->getProgramDirectory();
        D("TrackingEventClient start Client progDirSystem %s\n",
          progDirSystem.c_str());
        auto parts = PathUtils::decompose(progDirSystem);
        parts.emplace_back("..");
        parts.emplace_back("..");
        PathUtils::simplifyComponents(&parts);
        progDirSystem = PathUtils::recompose(parts);
#ifdef _WIN32
        std::string clientAppPath =
                PathUtils::join(progDirSystem, "emulator-eventTracker.exe");
#else
        std::string clientAppPath =
                PathUtils::join(progDirSystem, "emulator-eventTracker");
#endif

        if (android::base::System::get()->pathIsFile(clientAppPath)) {
            std::vector<std::string> cmdArgs;
            std::string isOverSea = mIsOverSea ? "1" : "0";
            std::string isReleaseVersion = mIsReleaseVersion ? "1" : "0";
            std::string isSpaceOS = mIsSpaceOS ? "1" : "0";

            cmdArgs.push_back(clientAppPath);
            cmdArgs.push_back(mVersion);
            cmdArgs.push_back(isOverSea);
            cmdArgs.push_back(isReleaseVersion);
            cmdArgs.push_back(isSpaceOS);
            System::get()->runCommand(cmdArgs);
        } else {
            D("TrackingEventClient start Client clientAppPath %s  not "
              "exist\n",
              clientAppPath.c_str());
        }
    }

    static std::string sDeviceSn;
    bool isOversea() const { return mIsOverSea; }

private:
    bool onHostServerConnection(int socket) {
        D("TrackingEventClient onHostServerConnection\n");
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
    // if no data is sent within 2 seconds, send keep alive data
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
            if (loopCount == 1) {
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
        D("TrackingEventClient on ReadDataCallback ret is %d\n", ret);
#ifdef _WIN32
        if (ret == -1) {
            D("TrackingEventClient on ReadDataCallback Client "
              "disconnected\n");
            resetEventClient(eventClient);
        }
#else
        if (ret == 0) {
            D("TrackingEventClient on ReadDataCallback Client "
              "disconnected\n");
            resetEventClient(eventClient);
        }
#endif
        else if (ret < 0) {
            D("TrackingEventClient on ReadDataCallback Error "
              "reading from client\n");
        } else {
            D("TrackingEventClient on ReadDataCallback receive "
              "data %ld bytes\n",
              ret);
            parseDataFromClient(buffer, ret);
        }
    }

    static void parseDataFromClient(const char* data, int length) {
        int eventType = 0;
        memcpy(&eventType, data, sizeof(int));
        eventType = ntohl(eventType);

        int messageLen = 0;
        memcpy(&messageLen, data + sizeof(int), sizeof(int));
        messageLen = ntohl(messageLen);

        std::vector<char> buffer;
        buffer.reserve(messageLen + 1);
        const char* msgStartPos = data + sizeof(eventType) + sizeof(messageLen);
        buffer.insert(buffer.end(), msgStartPos, msgStartPos + messageLen);

        D("TrackingEventClient message: type(%d) len(%d). msg is:%s\n",
          eventType, messageLen, buffer.data());

        if (eventType == kDeviceIdMsg) {
            std::lock_guard<std::mutex> locker(sGlobals->lock);
            sGlobals->did = std::string(buffer.begin(), buffer.end());
            sGlobals->cv.notify_one();
        }
        if (length != buffer.size() + sizeof(eventType) + sizeof(messageLen)) {
            std::cerr << "Received data was " << buffer.size() << " bytes "
                      << " but only " << length << " was used by " << __func__
                      << std::endl;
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

    std::unique_lock<std::mutex> locker(sGlobals->lock);
    if (sGlobals->cv.wait_for(locker, std::chrono::seconds(5),
                              [] { return !sGlobals->did.empty(); })) {
        D("tracking_event_init: get device_id is %s\n", sGlobals->did.data());
        return;
    }
    D("tracking_event_init: get device_id timeout\n");
}

void tracking_event_send(int eventType, const std::string& msg) {
    D("tracking_event_send  eventType %d\n", eventType);
    if (sTrackingEventClient && sTrackingEventClient->hasClientConnected()) {
        sTrackingEventClient->send(eventType, msg);
    }
}

void tracking_event_destroy() {
    D("tracking_event_destroy \n");
    if (sTrackingEventClient != nullptr) {
        delete sTrackingEventClient;
        sTrackingEventClient = nullptr;
    }
}

std::string tracking_event_deviceSn(bool isOverSea) {
    std::lock_guard<std::mutex> locker(sGlobals->lock);
    if (!sGlobals->did.empty() && sGlobals->did.size() >= 12) {
        return isOverSea ? kSnHead_US + sGlobals->did.substr(0, 12)
                         : kSnHead_CN + sGlobals->did.substr(0, 12);
    }
    return isOverSea ? kDefaultSn_US : kDefaultSn_CN;
}

std::string tracking_event_deviceId() {
    std::lock_guard<std::mutex> locker(sGlobals->lock);
    return sGlobals->did.data();
}

}  // namespace base
}  // namespace android
