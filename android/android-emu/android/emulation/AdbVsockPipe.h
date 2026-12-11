// Copyright 2016 The Android Open Source Project
//
// This software is licensed under the terms of the GNU General Public
// License version 2, as published by the Free Software Foundation, and
// may be copied, distributed, and modified under those terms.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.

#pragma once

#include "aemu/base/async/Looper.h"
#include "aemu/base/files/Stream.h"
#include "aemu/base/sockets/ScopedSocket.h"
#include "android/emulation/AdbTypes.h"
#include "android/emulation/SocketBuffer.h"
#include "android/emulation/virtio_vsock_device.h"

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <queue>
#include <thread>
#include <vector>

namespace android {
namespace emulation {

class AdbVsockPipe {
public:
    static constexpr int kGuestAdbdPort = 5555;

    class Service : public AdbGuestAgent {
    public:
        Service(AdbHostAgent* hostAgent);
        ~Service();

        void onHostConnection(android::base::ScopedSocket socket,
                              AdbPortType portType) override;

        void resetActiveGuestPipeConnection() override;

        static void save(base::Stream* stream);
        static bool load(base::Stream* stream);
        static IVsockHostCallbacks* getHostCallbacks(uint64_t key);

    private:
        friend AdbVsockPipe;

        void destroyPipesThreadLoop();
        void destroyPipe(AdbVsockPipe *);

        void pollGuestAdbdThreadLoop();

        void reset();
        void saveImpl(base::Stream* stream) const;
        bool loadImpl(base::Stream* stream);
        IVsockHostCallbacks* getHostCallbacksImpl(uint64_t key) const;

        AdbHostAgent* mHostAgent;
        std::atomic<bool> mGuestAdbdPollingThreadRunning = true;
        std::vector<std::unique_ptr<AdbVsockPipe>> mPipes;
        std::deque<AdbVsockPipe*> mPipesToDestroy;
        std::condition_variable mPipesToDestroyCv;
        std::thread mGuestAdbdPollingThread;
        std::thread mDestroyPipesThread;
        mutable std::mutex mPipesMtx;
        mutable std::mutex mPipesToDestroyMtx;
    };

    static std::unique_ptr<AdbVsockPipe> create(
        Service *service,
        android::base::ScopedSocket socket,
        AdbPortType portType);

    AdbVsockPipe(Service *service);

    AdbVsockPipe(Service *service,
                 android::base::ScopedSocket socket,
                 AdbPortType portType);

    ~AdbVsockPipe();

    struct Proxy {
        enum class EventBits {
            None = 0,
            HostClosed = 1u << 0,
            GuestClosed = 1u << 1,
            WantWrite = 1u << 2,
            DontWantWrite = 1u << 3,
            WantRead = 1u << 4,
            DontWantRead = 1u << 5,
        };

        virtual ~Proxy() {}
        virtual AdbPortType portType() const = 0;
        virtual EventBits onHostSocketEvent(int fd, uint64_t guestKey, unsigned events) = 0;
        virtual EventBits onGuestSend(const void *data, size_t size) = 0;
        virtual void onSave(base::Stream* stream) const {}
    };

private:
    struct CallbackState;
    class CallbackScope;
    struct WatcherContext;

    struct DataVsockCallbacks : public IVsockHostCallbacks {
        explicit DataVsockCallbacks(std::shared_ptr<CallbackState> state);
        ~DataVsockCallbacks() override;

        void onConnect() override {}
        void onReceive(const void* data, size_t size) override;
        void onClose() override;

        bool isValid() const;
        uint64_t streamKey() const;
        void setStreamKey(uint64_t key);
        void reset();
        void close();

    private:
        std::shared_ptr<CallbackState> mState;
        std::atomic<uint64_t> mStreamKey{0};
    };

    struct CallbackState {
        explicit CallbackState(AdbVsockPipe* p) : pipe(p) {}

        AdbVsockPipe* pipe;
        std::mutex mutex;
        std::condition_variable cv;
        bool destroying = false;
        int activeCallbacks = 0;
    };

    class CallbackScope {
    public:
        CallbackScope() = default;
        CallbackScope(CallbackState* state, AdbVsockPipe* pipe);
        ~CallbackScope();

        CallbackScope(CallbackScope&& other) noexcept;
        CallbackScope& operator=(CallbackScope&& other) noexcept;
        CallbackScope(const CallbackScope&) = delete;
        CallbackScope& operator=(const CallbackScope&) = delete;

        explicit operator bool() const { return mPipe != nullptr; }
        AdbVsockPipe* pipe() const { return mPipe; }

    private:
        void release();

        CallbackState* mState = nullptr;
        AdbVsockPipe* mPipe = nullptr;
    };

    struct WatcherContext {
        explicit WatcherContext(std::shared_ptr<CallbackState> state)
            : callbackState(std::move(state)) {}

        std::atomic<android::base::Looper*> ownerLooper{nullptr};
        std::shared_ptr<CallbackState> callbackState;
        std::unique_ptr<android::base::Looper::FdWatch> watcher;
        std::atomic<unsigned> desiredEvents{0};
        std::atomic<bool> applyPosted{false};
        std::atomic<bool> closed{false};
        std::atomic<uint64_t> generation{0};
        std::atomic<unsigned> appliedEvents{0};
    };

    friend Service;
    friend DataVsockCallbacks;

    void onHostSocketEvent(int hostFd, unsigned events);
    void onGuestSend(const void *data, size_t size);
    void onGuestClose();
    static CallbackScope tryEnterCallback(
            const std::shared_ptr<CallbackState>& state);
    static bool bindWatcherOwner(
            const std::shared_ptr<WatcherContext>& watcherContext,
            android::base::Looper* ownerLooper);
    static void postToWatcherOwner(
            const std::shared_ptr<WatcherContext>& watcherContext,
            std::function<void()> task);
    static void applyWatcherState(
            const std::shared_ptr<WatcherContext>& watcherContext,
            uint64_t generation);
    void processProxyEventBits(Proxy::EventBits bits);
    void setSocket(android::base::ScopedSocket socket);
    void updateWatcherEvents(unsigned setMask, unsigned clearMask);
    void scheduleWatcherApply(
            const std::shared_ptr<WatcherContext>& watcherContext);

    void save(base::Stream* stream) const;
    bool loadImpl(base::Stream* stream);
    static std::unique_ptr<AdbVsockPipe> load(Service* service, base::Stream* stream);
    bool isLoaded() const { return !!mProxy; }

    Service *const mService;
    android::base::ScopedSocket mSocket;
    std::unique_ptr<Proxy> mProxy;
    std::shared_ptr<CallbackState> mCallbackState;
    std::shared_ptr<WatcherContext> mWatcherContext;
    std::shared_ptr<DataVsockCallbacks> mVsockCallbacks;
};

}  // namespace emulation
}  // namespace android
