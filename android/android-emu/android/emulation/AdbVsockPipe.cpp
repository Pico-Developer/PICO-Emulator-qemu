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

#include "aemu/base/async/ThreadLooper.h"
#include "android/emulation/AdbHub.h"
#include "android/emulation/AdbMessageSniffer.h"
#include "android/emulation/AdbVsockPipe.h"
#include "host-common/crash-handler.h"
#include "host-common/hw-config.h"
#include "android/console.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <future>
#include <numeric>

namespace {
using FdWatch = android::base::Looper::FdWatch;

uint64_t empty_virtio_vsock_device_stream_open(uint32_t guest_port,
                                               IVsockHostCallbacks *) {
    return 0;
}

size_t empty_virtio_vsock_device_stream_send(uint64_t key,
                                             const void *data, size_t size) {
    return 0;
}

bool empty_virtio_vsock_device_stream_ping(uint64_t key) {
    return false;
}

bool empty_virtio_vsock_device_stream_close(uint64_t key) {
    return false;
}

const virtio_vsock_device_ops_t empty_ops = {
    .open = &empty_virtio_vsock_device_stream_open,
    .send = &empty_virtio_vsock_device_stream_send,
    .ping = empty_virtio_vsock_device_stream_ping,
    .close = &empty_virtio_vsock_device_stream_close,
};

const virtio_vsock_device_ops_t *g_vsock_ops = &empty_ops;

android::emulation::AdbVsockPipe::Service *g_service = nullptr;

}  // namespace

const virtio_vsock_device_ops_t *
virtio_vsock_device_set_ops(const virtio_vsock_device_ops_t *ops) {
    const virtio_vsock_device_ops_t *old = g_vsock_ops;
    g_vsock_ops = ops ? ops : &empty_ops;
    return old;
}

namespace android {
namespace emulation {
namespace {

struct VsockAdbProxy : public AdbVsockPipe::Proxy {
    VsockAdbProxy(const int snifferLogLevel)
        : mReceivedMesg(AdbMessageSniffer::create("HOST==>GUEST",  snifferLogLevel))
        , mSendingMesg(AdbMessageSniffer::create("HOST<==GUEST",  snifferLogLevel))
    {}

    AdbPortType portType() const override { return AdbPortType::RegularAdb; }

    EventBits onHostSocketEvent(const int hostFd,
                                const uint64_t guestKey,
                                const unsigned events) override {
        char buf[2048];

        EventBits result = EventBits::None;

        if (events & FdWatch::kEventRead) {
            while (true) {
                const ssize_t received =
                        android::base::socketRecv(hostFd, buf, sizeof(buf));
                if (received == 0) {
                    result |= EventBits::HostClosed;
                    break;
                }

                if (received < 0) {
                    if (errno == EINTR) {
                        continue;
                    }
                    if (errno == EAGAIN || errno == EWOULDBLOCK) {
                        break;
                    }
                    result |= EventBits::HostClosed;
                    break;
                }

                const size_t receivedSize = static_cast<size_t>(received);
                logToAdbSniffer(mReceivedMesg.get(), buf, receivedSize);

                const size_t sent =
                        (*g_vsock_ops->send)(guestKey, buf, receivedSize);
                if (sent != receivedSize) {
                    result |= EventBits::GuestClosed;
                    break;
                }
            }
        }

        if (events & FdWatch::kEventWrite) {
            while (true) {
                size_t sz;

                {
                    // we can't run android::base::socketSend under this lock
                    std::lock_guard<std::mutex> guard(mGuestToHostMutex);
                    const auto chunk = mGuestToHost.peek();
                    if (chunk.second) {
                        sz = std::min(sizeof(buf), chunk.second);
                        memcpy(buf, chunk.first, sz);
                    } else {
                        result |= EventBits::DontWantWrite;
                        break;
                    }
                }

                const ssize_t sent = android::base::socketSend(hostFd, buf, sz);
                if (sent == 0) {
                    result |= EventBits::HostClosed;
                    break;
                }
                if (sent < 0) {
                    if (errno == EINTR) {
                        continue;
                    }
                    if (errno == EAGAIN || errno == EWOULDBLOCK) {
                        break;
                    }
                    result |= EventBits::HostClosed;
                    break;
                }

                const size_t sentSize = static_cast<size_t>(sent);
                logToAdbSniffer(mSendingMesg.get(), buf, sentSize);

                std::lock_guard<std::mutex> guard(mGuestToHostMutex);
                mGuestToHost.consume(sentSize);
            }
        }

        return result;
    }

    EventBits onGuestSend(const void *data, size_t size) override {
        std::lock_guard<std::mutex> guard(mGuestToHostMutex);
        mGuestToHost.append(data, size);
        return EventBits::WantWrite;
    }

    void logToAdbSniffer(AdbMessageSniffer* sniffer, const void* data, size_t size) {
        AndroidPipeBuffer buf;
        buf.data = static_cast<uint8_t*>(const_cast<void*>(data));
        buf.size = size;
        sniffer->read(&buf, 1, size);
    }

    static std::unique_ptr<VsockAdbProxy> load(base::Stream* stream) {
        return nullptr;  // not supported
    }

    SocketBuffer mGuestToHost;
    std::unique_ptr<AdbMessageSniffer> mReceivedMesg;
    std::unique_ptr<AdbMessageSniffer> mSendingMesg;
    mutable std::mutex mGuestToHostMutex;
};

struct VsockJdwpProxy : public AdbVsockPipe::Proxy {
    AdbPortType portType() const override { return AdbPortType::Jdwp; }

    EventBits onHostSocketEvent(const int hostFd,
                                const uint64_t guestKey,
                                const unsigned events) override {
        EventBits result = EventBits::None;

        mAdbHub.onHostSocketEvent(hostFd, events, [this, &result]() {
            result = EventBits::HostClosed;
        });

        if (result != EventBits::None) {
            return result;
        }

        uint8_t buf[2048];
        AndroidPipeBuffer abuf;
        abuf.data = buf;
        abuf.size = sizeof(buf);

        while (true) {
            const int sz = mAdbHub.onGuestRecvData(&abuf, 1);
            if (sz > 0) {
                if ((*g_vsock_ops->send)(guestKey, buf, sz) != sz) {
                    result |= EventBits::GuestClosed;  // guestKey is closed
                    break;
                }
            } else {
                break;
            }
        }

        if (result != EventBits::None) {
            return result;
        }

        if (mAdbHub.socketWantRead()) {
            result |= EventBits::WantRead;
        } else {
            result |= EventBits::DontWantRead;
        }

        if (mAdbHub.socketWantWrite()) {
            result |= EventBits::WantWrite;
        } else {
            result |= EventBits::DontWantWrite;
        }

        return result;
    }

    EventBits onGuestSend(const void *data, size_t size) override {
        AndroidPipeBuffer abuf;
        abuf.data = static_cast<uint8_t *>(const_cast<void *>(data));
        abuf.size = size;

        mAdbHub.onGuestSendData(&abuf, 1);

        return mAdbHub.socketWantWrite()
            ? EventBits::WantWrite : EventBits::DontWantWrite;
    }

    void onSave(base::Stream* stream) const override {
        mAdbHub.onSave(stream);
    }

    static std::unique_ptr<VsockJdwpProxy> load(base::Stream* stream) {
        auto proxy = std::make_unique<VsockJdwpProxy>();
        proxy->mAdbHub.onLoad(stream);
        return proxy;
    }

    AdbHub mAdbHub;
};

}  // namespace


AdbVsockPipe::Service::Service(AdbHostAgent* hostAgent)
    : mHostAgent(hostAgent) {
    g_service = this;
    mGuestAdbdPollingThread = std::thread(&AdbVsockPipe::Service::pollGuestAdbdThreadLoop, this);
    mDestroyPipesThread = std::thread(&AdbVsockPipe::Service::destroyPipesThreadLoop, this);
}

AdbVsockPipe::Service::~Service() {
    mGuestAdbdPollingThreadRunning = false;
    mGuestAdbdPollingThread.join();

    destroyPipe(nullptr);
    mDestroyPipesThread.join();
    g_service = nullptr;
}

void AdbVsockPipe::Service::onHostConnection(android::base::ScopedSocket socket,
                                             const AdbPortType portType) {
    // A workaround.
    // `BaseSocketServer::onAccept` calls `stopListening` for some reasons.
    // Probably we want to fix `BaseSocketServer::onAccept` instead.
    mHostAgent->startListening();

    {
        std::lock_guard<std::mutex> guard(mPipesMtx);

        const auto i = std::find_if(mPipes.begin(), mPipes.end(),
                                    [](const std::unique_ptr<AdbVsockPipe>& p){
            return !p->mSocket.valid();
        });

        if (i != mPipes.end()) {
            (*i)->setSocket(std::move(socket));
            return;
        }
    }

    auto pipe = AdbVsockPipe::create(this, std::move(socket), portType);
    if (pipe) {
        std::lock_guard<std::mutex> guard(mPipesMtx);
        mPipes.push_back(std::move(pipe));
    }
}

void AdbVsockPipe::Service::destroyPipesThreadLoop() {
    while (true) {
        AdbVsockPipe *toDestroy;
        {
            std::unique_lock<std::mutex> guard(mPipesToDestroyMtx);
            mPipesToDestroyCv.wait(guard, [this](){ return !mPipesToDestroy.empty(); });
            toDestroy = mPipesToDestroy.front();
            mPipesToDestroy.pop_front();
        }
        if (!toDestroy) {
            break;
        }

        std::unique_ptr<AdbVsockPipe> deleter;  // ~AdbVsockPipe will not be called under mPipesMtx

        std::lock_guard<std::mutex> guard(mPipesMtx);
        const auto i = std::find_if(
            mPipes.begin(), mPipes.end(),
            [toDestroy](const std::unique_ptr<AdbVsockPipe> &pipe){
                return toDestroy == pipe.get();
            });

        if (i != mPipes.end()) {
            deleter = std::move(*i);
            mPipes.erase(i);
        }
    }
}

void AdbVsockPipe::Service::destroyPipe(AdbVsockPipe *p) {
    std::lock_guard<std::mutex> guard(mPipesToDestroyMtx);
    mPipesToDestroy.push_back(p);
    mPipesToDestroyCv.notify_one();
}

void AdbVsockPipe::Service::pollGuestAdbdThreadLoop() {
    struct AdbdAliveCallbacks : public IVsockHostCallbacks {
        ~AdbdAliveCallbacks() override {
            if (streamKey) {
                (*g_vsock_ops->close)(streamKey);
            }
        }

        void onConnect() override {
            isConnected.set_value();
        }

        void onReceive(const void *data, size_t size) override {}

        void onClose() override {
            streamKey = 0;
        }

        bool connect(const std::chrono::milliseconds timeout) {
            if (streamKey) {
                ::crashhandler_die("%s:%d: streamKey is not closed", __func__, __LINE__);
            }

            isConnected = decltype(isConnected)();
            const uint64_t key = (*g_vsock_ops->open)(kGuestAdbdPort, this);
            if (key) {
                if (isConnected.get_future().wait_for(timeout) == std::future_status::ready) {
                    streamKey = key;
                    return true;
                } else {
                    (*g_vsock_ops->close)(key);
                    return false;
                }
            } else {
                return false;
            }
        }

        bool ping() {
            if (streamKey) {
                if ((*g_vsock_ops->ping)(streamKey)) {
                    return true;
                } else {
                    streamKey = 0;
                    return false;
                }
            } else {
                return false;
            }
        }

        std::atomic<uint64_t> streamKey = 0;
        std::promise<void> isConnected;
    };

    enum class State { NotAlive, Alive, Retrying };

    AdbdAliveCallbacks adbdAliveCallbacks;
    State state = State::NotAlive;

    while (mGuestAdbdPollingThreadRunning) {
        using namespace std::chrono_literals;

        switch (state) {

        case State::NotAlive:
            if (adbdAliveCallbacks.connect(100ms)) {

                mHostAgent->startListening();
                mHostAgent->notifyServer();
                state = State::Alive;
            }
            break;

        case State::Alive:
            if (adbdAliveCallbacks.ping()) {
                bool needNotifyAdbServer;

                {
                    std::lock_guard<std::mutex> guard(mPipesMtx);
                    needNotifyAdbServer = mPipes.empty();
                }

                if (needNotifyAdbServer) {
                    mHostAgent->notifyServer();
                }
            } else {
                state = State::Retrying;
            }
            break;

        case State::Retrying:
            if (adbdAliveCallbacks.connect(100ms)) {
                state = State::Alive;
            } else {
                mHostAgent->stopListening();
                state = State::NotAlive;
            }
            break;
        }

        std::this_thread::sleep_for(500ms);
    }

    if (state != State::NotAlive) {
        mHostAgent->stopListening();
    }
}

void AdbVsockPipe::Service::resetActiveGuestPipeConnection() {
    std::lock_guard<std::mutex> guard(mPipesMtx);
    for (const auto& pipe : mPipes) {
        // destroying a pipe requires the BQL which we can't aquire while holding mPipesMtx
        destroyPipe(pipe.get());
    }
}

void AdbVsockPipe::Service::saveImpl(base::Stream* stream) const {
    std::lock_guard<std::mutex> guard(mPipesMtx);

    stream->putBe32(mPipes.size());
    for (const auto& p : mPipes) {
        p->save(stream);
    }
}

bool AdbVsockPipe::Service::loadImpl(base::Stream* stream) {
    std::lock_guard<std::mutex> guard(mPipesMtx);

    mPipes.clear();
    for (uint32_t n = stream->getBe32(); n > 0; --n) {
        auto p = AdbVsockPipe::load(this, stream);
        if (p) {
            AdbVsockPipe* raw = p.get();
            mPipes.push_back(std::move(p));
            if (!raw->isLoaded()) {
                // destroying a pipe requires the BQL which we can't aquire while holding mPipesMtx
                destroyPipe(raw);
            }
        }
    }
    return true;
}

IVsockHostCallbacks* AdbVsockPipe::Service::getHostCallbacksImpl(uint64_t key) const {
    std::lock_guard<std::mutex> guard(mPipesMtx);

    for (const auto& p : mPipes) {
        if (p->mVsockCallbacks && p->mVsockCallbacks->streamKey() == key) {
            return p->mVsockCallbacks.get();
        }
    }
    return nullptr;
}

void AdbVsockPipe::Service::save(base::Stream* stream) {
    g_service->saveImpl(stream);
}

bool AdbVsockPipe::Service::load(base::Stream* stream) {
    return g_service->loadImpl(stream);
}

IVsockHostCallbacks* AdbVsockPipe::Service::getHostCallbacks(uint64_t key) {
    return g_service->getHostCallbacksImpl(key);
}

AdbVsockPipe::DataVsockCallbacks::DataVsockCallbacks(
        std::shared_ptr<CallbackState> state)
    : mState(std::move(state)) {}

void AdbVsockPipe::DataVsockCallbacks::onReceive(const void* data,
                                                 size_t size) {
    auto scope = AdbVsockPipe::tryEnterCallback(mState);
    if (!scope) {
        return;
    }
    scope.pipe()->onGuestSend(data, size);
}

void AdbVsockPipe::DataVsockCallbacks::onClose() {
    reset();
    auto scope = AdbVsockPipe::tryEnterCallback(mState);
    if (!scope) {
        return;
    }
    scope.pipe()->onGuestClose();
}

bool AdbVsockPipe::DataVsockCallbacks::isValid() const {
    return mStreamKey.load(std::memory_order_acquire) != 0;
}

uint64_t AdbVsockPipe::DataVsockCallbacks::streamKey() const {
    return mStreamKey.load(std::memory_order_acquire);
}

void AdbVsockPipe::DataVsockCallbacks::setStreamKey(uint64_t key) {
    mStreamKey.store(key, std::memory_order_release);
}

void AdbVsockPipe::DataVsockCallbacks::reset() {
    mStreamKey.store(0, std::memory_order_release);
}

void AdbVsockPipe::DataVsockCallbacks::close() {
    const uint64_t key = mStreamKey.exchange(0, std::memory_order_acq_rel);
    if (key) {
        (*g_vsock_ops->close)(key);
    }
}

AdbVsockPipe::DataVsockCallbacks::~DataVsockCallbacks() {
    close();
}

AdbVsockPipe::CallbackScope::CallbackScope(CallbackState* state,
                                           AdbVsockPipe* pipe)
    : mState(state), mPipe(pipe) {}

AdbVsockPipe::CallbackScope::~CallbackScope() {
    release();
}

AdbVsockPipe::CallbackScope::CallbackScope(CallbackScope&& other) noexcept
    : mState(other.mState), mPipe(other.mPipe) {
    other.mState = nullptr;
    other.mPipe = nullptr;
}

AdbVsockPipe::CallbackScope& AdbVsockPipe::CallbackScope::operator=(
        CallbackScope&& other) noexcept {
    if (this != &other) {
        release();
        mState = other.mState;
        mPipe = other.mPipe;
        other.mState = nullptr;
        other.mPipe = nullptr;
    }
    return *this;
}

void AdbVsockPipe::CallbackScope::release() {
    if (!mState) {
        return;
    }

    std::lock_guard<std::mutex> lock(mState->mutex);
    if (--mState->activeCallbacks == 0 && mState->destroying) {
        mState->cv.notify_one();
    }
    mState = nullptr;
    mPipe = nullptr;
}

AdbVsockPipe::CallbackScope AdbVsockPipe::tryEnterCallback(
        const std::shared_ptr<CallbackState>& state) {
    if (!state) {
        return {};
    }

    std::lock_guard<std::mutex> lock(state->mutex);
    if (state->destroying || !state->pipe) {
        return {};
    }

    ++state->activeCallbacks;
    return CallbackScope(state.get(), state->pipe);
}

bool AdbVsockPipe::bindWatcherOwner(
        const std::shared_ptr<WatcherContext>& watcherContext,
        android::base::Looper* ownerLooper) {
    if (!watcherContext || !ownerLooper) {
        return false;
    }

    auto* expectedOwner = static_cast<android::base::Looper*>(nullptr);
    watcherContext->ownerLooper.compare_exchange_strong(
            expectedOwner, ownerLooper, std::memory_order_acq_rel,
            std::memory_order_acquire);

    return watcherContext->ownerLooper.load(std::memory_order_acquire) ==
           ownerLooper;
}

void AdbVsockPipe::postToWatcherOwner(
        const std::shared_ptr<WatcherContext>& watcherContext,
        std::function<void()> task) {
    auto* ownerLooper = watcherContext ? watcherContext->ownerLooper.load(
                                                 std::memory_order_acquire)
                                       : nullptr;
    if (!watcherContext || !ownerLooper) {
        return;
    }

    if (ownerLooper->onLooperThread()) {
        task();
        return;
    }

    ownerLooper->scheduleCallback(std::move(task));
}

AdbVsockPipe::AdbVsockPipe(Service* service)
    : mService(service),
      mCallbackState(std::make_shared<CallbackState>(this)),
      mWatcherContext(std::make_shared<WatcherContext>(mCallbackState)),
      mVsockCallbacks(std::make_shared<DataVsockCallbacks>(mCallbackState)) {}

AdbVsockPipe::AdbVsockPipe(AdbVsockPipe::Service* service,
                           android::base::ScopedSocket socket,
                           const AdbPortType portType)
    : mService(service),
      mCallbackState(std::make_shared<CallbackState>(this)),
      mWatcherContext(std::make_shared<WatcherContext>(mCallbackState)),
      mVsockCallbacks(std::make_shared<DataVsockCallbacks>(mCallbackState)) {
    const uint64_t streamKey =
            (*g_vsock_ops->open)(kGuestAdbdPort, mVsockCallbacks.get());
    if (!streamKey) {
        ::crashhandler_die("%s:%d: streamKey==0", __func__, __LINE__);
    }
    mVsockCallbacks->setStreamKey(streamKey);

    switch (portType) {
    case AdbPortType::RegularAdb:
        mProxy = std::make_unique<VsockAdbProxy>(getConsoleAgents()->settings->hw()->test_monitorAdb);
        break;

    case AdbPortType::Jdwp:
        mProxy = std::make_unique<VsockJdwpProxy>();
        break;

    default:
        ::crashhandler_die("%s:%d: unexpected portType", __func__, __LINE__);
        break;
    }

    setSocket(std::move(socket));
}

AdbVsockPipe::~AdbVsockPipe() {
    auto callbackState = std::move(mCallbackState);
    auto watcherContext = std::move(mWatcherContext);
    auto vsockCallbacks = std::move(mVsockCallbacks);

    if (callbackState) {
        std::unique_lock<std::mutex> lock(callbackState->mutex);
        callbackState->destroying = true;
        callbackState->pipe = nullptr;
        callbackState->cv.wait(lock, [&callbackState]() {
            return callbackState->activeCallbacks == 0;
        });
    }

    if (vsockCallbacks) {
        vsockCallbacks->close();
    }

    if (watcherContext) {
        watcherContext->closed.store(true, std::memory_order_release);
        watcherContext->generation.fetch_add(1, std::memory_order_acq_rel);
    }

    auto socket =
            std::make_shared<android::base::ScopedSocket>(std::move(mSocket));
    postToWatcherOwner(watcherContext, [watcherContext, socket]() mutable {
        if (watcherContext) {
            watcherContext->desiredEvents.store(0, std::memory_order_release);
            watcherContext->applyPosted.store(false, std::memory_order_release);
            watcherContext->watcher.reset();
            watcherContext->callbackState.reset();
        }
    });
}

std::unique_ptr<AdbVsockPipe> AdbVsockPipe::create(AdbVsockPipe::Service *service,
                                                   android::base::ScopedSocket socket,
                                                   AdbPortType portType) {
    android::base::socketSetNonBlocking(socket.get());
    android::base::socketSetNoDelay(socket.get());

    return std::make_unique<AdbVsockPipe>(service, std::move(socket), portType);
}

void AdbVsockPipe::onHostSocketEvent(int hostFd, unsigned events) {
    processProxyEventBits(mProxy->onHostSocketEvent(
            hostFd, mVsockCallbacks ? mVsockCallbacks->streamKey() : 0,
            events));
}

void AdbVsockPipe::onGuestSend(const void* data, size_t size) {
    processProxyEventBits(mProxy->onGuestSend(data, size));
}

void AdbVsockPipe::onGuestClose() {
    processProxyEventBits(Proxy::EventBits::GuestClosed);
}

void AdbVsockPipe::applyWatcherState(
        const std::shared_ptr<WatcherContext>& watcherContext,
        uint64_t generation) {
    if (!watcherContext) {
        return;
    }

    if (watcherContext->closed.load(std::memory_order_acquire) ||
        watcherContext->generation.load(std::memory_order_acquire) !=
                generation) {
        watcherContext->applyPosted.store(false, std::memory_order_release);
        return;
    }

    watcherContext->applyPosted.store(false, std::memory_order_release);

    auto* watcher = watcherContext->watcher.get();
    if (!watcher) {
        return;
    }

    const unsigned desired =
            watcherContext->desiredEvents.load(std::memory_order_acquire);
    const unsigned applied =
            watcherContext->appliedEvents.load(std::memory_order_acquire);
    const unsigned changed = applied ^ desired;
    if (!changed) {
        watcherContext->appliedEvents.store(desired, std::memory_order_release);
        return;
    }

    if (changed & FdWatch::kEventRead) {
        if (desired & FdWatch::kEventRead) {
            watcher->wantRead();
        } else {
            watcher->dontWantRead();
        }
    }

    if (changed & FdWatch::kEventWrite) {
        if (desired & FdWatch::kEventWrite) {
            watcher->wantWrite();
        } else {
            watcher->dontWantWrite();
        }
    }

    watcherContext->appliedEvents.store(desired, std::memory_order_release);
    if (watcherContext->desiredEvents.load(std::memory_order_acquire) !=
                watcherContext->appliedEvents.load(std::memory_order_acquire) &&
        !watcherContext->applyPosted.exchange(true,
                                              std::memory_order_acq_rel)) {
        postToWatcherOwner(watcherContext, [watcherContext, generation]() {
            AdbVsockPipe::applyWatcherState(watcherContext, generation);
        });
    }
}

void AdbVsockPipe::scheduleWatcherApply(
        const std::shared_ptr<WatcherContext>& watcherContext) {
    if (!watcherContext) {
        return;
    }

    if (watcherContext->closed.load(std::memory_order_acquire)) {
        return;
    }

    const uint64_t generation =
            watcherContext->generation.load(std::memory_order_acquire);
    if (watcherContext->desiredEvents.load(std::memory_order_acquire) ==
        watcherContext->appliedEvents.load(std::memory_order_acquire)) {
        return;
    }
    if (!watcherContext->applyPosted.exchange(true,
                                              std::memory_order_acq_rel)) {
        postToWatcherOwner(watcherContext, [watcherContext, generation]() {
            AdbVsockPipe::applyWatcherState(watcherContext, generation);
        });
    }
}

void AdbVsockPipe::updateWatcherEvents(unsigned setMask, unsigned clearMask) {
    auto watcherContext = mWatcherContext;
    if (!watcherContext) {
        return;
    }

    unsigned current =
            watcherContext->desiredEvents.load(std::memory_order_acquire);
    unsigned desired;
    do {
        desired = (current | setMask) & ~clearMask;
    } while (!watcherContext->desiredEvents.compare_exchange_weak(
            current, desired, std::memory_order_acq_rel,
            std::memory_order_acquire));

    if (desired == current) {
        return;
    }

    scheduleWatcherApply(watcherContext);
}

void AdbVsockPipe::processProxyEventBits(const Proxy::EventBits bits) {
    unsigned setMask = 0;
    unsigned clearMask = 0;

    if (nonzero(bits & (Proxy::EventBits::HostClosed | Proxy::EventBits::GuestClosed))) {
        if (nonzero(bits & Proxy::EventBits::GuestClosed)) {
            if (mVsockCallbacks) {
                mVsockCallbacks->reset();
            }
        }

        clearMask |= FdWatch::kEventRead | FdWatch::kEventWrite;
        updateWatcherEvents(setMask, clearMask);
        mService->destroyPipe(this);
    } else {
        if (nonzero(bits & Proxy::EventBits::WantWrite)) {
            setMask |= FdWatch::kEventWrite;
        }
        if (nonzero(bits & Proxy::EventBits::DontWantWrite)) {
            clearMask |= FdWatch::kEventWrite;
        }
        if (nonzero(bits & Proxy::EventBits::WantRead)) {
            setMask |= FdWatch::kEventRead;
        }
        if (nonzero(bits & Proxy::EventBits::DontWantRead)) {
            clearMask |= FdWatch::kEventRead;
        }
        updateWatcherEvents(setMask, clearMask);
    }
}

void AdbVsockPipe::setSocket(android::base::ScopedSocket socket) {
    mSocket = std::move(socket);

    auto watcherContext = mWatcherContext;
    if (!watcherContext) {
        return;
    }

    auto* ownerLooper = android::base::ThreadLooper::get();
    if (!bindWatcherOwner(watcherContext, ownerLooper)) {
        ::crashhandler_die("%s:%d: watcher owner looper changed", __func__,
                           __LINE__);
    }

    watcherContext->closed.store(false, std::memory_order_release);
    const uint64_t generation =
            watcherContext->generation.fetch_add(1, std::memory_order_acq_rel) +
            1;

    const int socketFd = mSocket.get();
    postToWatcherOwner(watcherContext, [watcherContext, socketFd,
                                        generation]() {
        auto* ownerLooper =
                watcherContext->ownerLooper.load(std::memory_order_acquire);
        if (watcherContext->closed.load(std::memory_order_acquire) ||
            watcherContext->generation.load(std::memory_order_acquire) !=
                    generation) {
            return;
        }

        watcherContext->watcher.reset(ownerLooper->createFdWatch(
                socketFd,
                [](void* opaque, int fd, unsigned events) {
                    auto* context = static_cast<WatcherContext*>(opaque);
                    if (!context) {
                        return;
                    }
                    auto scope = AdbVsockPipe::tryEnterCallback(
                            context->callbackState);
                    if (!scope) {
                        return;
                    }
                    scope.pipe()->onHostSocketEvent(fd, events);
                },
                watcherContext.get()));
        watcherContext->appliedEvents.store(0, std::memory_order_release);
        AdbVsockPipe::applyWatcherState(watcherContext, generation);
    });

    updateWatcherEvents(FdWatch::kEventRead, 0);
}

void AdbVsockPipe::save(base::Stream* stream) const {
    stream->putBe64(mVsockCallbacks ? mVsockCallbacks->streamKey() : 0);
    if (mProxy) {
        stream->putByte(1);
        stream->putByte(static_cast<uint8_t>(mProxy->portType()));
        mProxy->onSave(stream);
    } else {
        stream->putByte(0);
    }
}

bool AdbVsockPipe::loadImpl(base::Stream* stream) {
    if (mVsockCallbacks) {
        mVsockCallbacks->setStreamKey(stream->getBe64());
    } else {
        (void)stream->getBe64();
    }

    if (1 == stream->getByte()) {
        switch (static_cast<AdbPortType>(stream->getByte())) {
        case AdbPortType::RegularAdb:
            mProxy = VsockAdbProxy::load(stream);
            break;

        case AdbPortType::Jdwp:
            mProxy = VsockJdwpProxy::load(stream);
            break;

        default:
            return false;
        }
    }

    return mProxy && mVsockCallbacks && mVsockCallbacks->isValid();
}

std::unique_ptr<AdbVsockPipe> AdbVsockPipe::load(AdbVsockPipe::Service* service,
                                                 base::Stream* stream) {
    auto pipe = std::make_unique<AdbVsockPipe>(service);
    if (pipe->loadImpl(stream)) {
        return pipe;
    } else {
        return nullptr;
    }
}

}  // namespace emulation
}  // namespace android
