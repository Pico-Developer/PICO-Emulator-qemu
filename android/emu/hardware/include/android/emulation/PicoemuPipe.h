/*
 * Copyright (c) 2024 ByteDance Ltd.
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
#pragma once

#include <atomic>         // for atomic
#include <cstddef>        // for size_t
#include <cstdint>        // for uint8_t, uint32_t
#include <deque>          // for deque
#include <functional>     // for function
#include <memory>         // for shared_ptr
#include <mutex>          // for mutex
#include <optional>       // for optional
#include <unordered_map>  // for unordered_map
#include <vector>         // for vector

#include "host-common/AndroidPipe.h"          // for AndroidPipe, Andr...
#include "host-common/android_pipe_common.h"  // for AndroidPipeBuffer

namespace android {
namespace emulation {

// This is a special pipe for updating the contents of guest system's
// picoemu. The other side is connected to Android's picoemu service
// that has been patched to listen messages from it.
class PicoemuPipe final : public AndroidPipe {
public:
    using GuestPicoemuCallback = std::function<void(const uint8_t*, size_t)>;

    class Service final : public AndroidPipe::Service {
    public:
        Service(const char* service_name);
        AndroidPipe* create(void* hwPipe,
                            const char* args,
                            enum AndroidPipeFlags flags) override;

        bool canLoad() const override {
            return true;
        }

        virtual AndroidPipe* load(void* hwPipe,
                                  const char* args,
                                  base::Stream* stream) override;
    };

    PicoemuPipe(void* hwPipe, Service* svc);

    void onGuestClose(PipeCloseReason reason) override;
    unsigned onGuestPoll() const override;
    int onGuestRecv(AndroidPipeBuffer* buffers, int numBuffers) override;
    int onGuestSend(const AndroidPipeBuffer* buffers,
                    int numBuffers,
                    void** newPipePtr) override;
    void onGuestWantWakeOn(int flags) override {
        std::lock_guard<std::mutex> lock(mLock);
        wakeGuestIfNeededLocked();
    }

    void sendGuestPicoemuContents(const uint8_t* buf, size_t len);
    void clearQueuedGuestWrites();

    void onSave(android::base::Stream* stream) override {}

private:
    // A state of read or write operation, encapsulating the data size + buffer
    // + the transfer position.
    struct ReadWriteState {
        std::vector<uint8_t> buffer;
        uint32_t dataSize;
        uint32_t processedBytes;
        bool dataSizeTransferred;

        ReadWriteState();

        // Return the data buffer to transfer and its size.
        uint8_t* data();
        int size() const;

        // Check if the state's buffer is finished (nothing left to transfer)
        bool isFinished() const;

        // Reset the state so it's safe to start a new transfer.
        void reset();
    };

    // A class that manages the contents writing to the guest + potential update
    // of picoemu in the middle of the transfer because of asynchronous host
    // event.
    //
    // It holds two ReadWriteState objects: the one that's being written right
    // now - |inProgress|, - and another one, queued to be written later -
    // |queued|.
    //
    // When new data arrives, it goes into |queued| state; new data coming would
    // keep going there, overwriting the previous one, until the guest initiates
    // a transfer. At that point |queued| moves into |inProgress| and that's
    // what get written to guest. |inProgress| never changes until it's
    // completely written out.
    //
    // This design makes sure guest can't get confused when it reads the first
    // 4 bytes - data size - and then user updates picoemu contents to
    // something much smaller, so emulator can't fill the whole buffer guest
    // expected to get filled. Instead, we make sure to complete the queued
    // operation first, and only then tell the guest to read again as we've
    // got more data for it.
    //
    struct WritingState {
        WritingState();

        void queueContents(const uint8_t* buf, size_t len);
        ReadWriteState* peekInProgress();
        ReadWriteState* pickStateWithData();
        void clearQueued();
        bool hasData() const;

    private:
        std::optional<ReadWriteState> inProgress;
        std::deque<ReadWriteState> queuedStates;
        mutable std::mutex lock;
    };

    void wakeGuestIfNeeded();
    void wakeGuestIfNeededLocked();

    enum class OperationType { ReadFromGuest, WriteToGuest };
    int processOperationpicoemu(OperationType operation,
                                ReadWriteState* state,
                                const AndroidPipeBuffer* pipeBuffers,
                                int numPipeBuffers);

    WritingState mGuestWriteState;
    ReadWriteState mGuestReadState;

    mutable std::mutex mLock;  // protects mWakeOnRead
    mutable std::mutex mGuestRecvLock;
};

class PicoemuPipeManager {
public:
    static PicoemuPipeManager* getInstance();
    PicoemuPipeManager();
    ~PicoemuPipeManager();
    static void AddPicoemuPipe(const char* service_name, PicoemuPipe* pipe);
    static PicoemuPipe* getPicoPipe(const char* service_name);
    static void closePicoPipe(PicoemuPipe* pipe);
    static void setEnabled(bool enabled);
    static bool isEnabled();
    static void registerGuestPicoemuCallback(
            const char* service_name,
            PicoemuPipe::GuestPicoemuCallback cb);
    static void getGuestPicoemuCallback(
            const char* service_name,
            std::vector<PicoemuPipe::GuestPicoemuCallback>* callbacks);

private:
    static std::unordered_map<std::string, PicoemuPipe*> sPicoPipeMap;
    static std::mutex sPicoPipeMapLock;
    static std::unordered_map<std::string,
                              std::vector<PicoemuPipe::GuestPicoemuCallback>>
            sCallbackMap;
    static std::mutex sCallbackMapLock;
    static std::atomic<bool> sPipeEnabled;
};

void registerPicoemuPipeService(const char* service_name);

}  // namespace emulation
}  // namespace android