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
#include "android/emulation/PicoemuPipe.h"

#include "aemu/base/logging/Log.h"
#include "android/picoemu-pipe.h"  // for android_init_picoemu...

#include <algorithm>  // for min
#include <cassert>    // for assert
#include <cstdio>     // for printf
#include <cstring>    // for memcpy, size_t
#include <limits>     // for numeric_limits
#include <utility>    // for move swap

namespace android {
namespace emulation {

std::atomic<bool> PicoemuPipeManager::sPipeEnabled{false};
bool sTrackimgModeReset = false;
std::unordered_map<std::string, PicoemuPipe*> PicoemuPipeManager::sPicoPipeMap =
        {};
std::mutex PicoemuPipeManager::sPicoPipeMapLock;
std::unordered_map<std::string, std::vector<PicoemuPipe::GuestPicoemuCallback>>
        PicoemuPipeManager::sCallbackMap = {};
std::mutex PicoemuPipeManager::sCallbackMapLock;

PicoemuPipe::PicoemuPipe(void* hwPipe, Service* svc)
    : AndroidPipe(hwPipe, svc) {}

void PicoemuPipe::onGuestClose(PipeCloseReason reason) {
    PicoemuPipeManager::closePicoPipe(this);
}

unsigned PicoemuPipe::onGuestPoll() const {
    unsigned result = PIPE_POLL_OUT;
    if (PicoemuPipeManager::isEnabled() && mGuestWriteState.hasData()) {
        result |= PIPE_POLL_IN;
    }
    return result;
}

int PicoemuPipe::processOperationpicoemu(OperationType operation,
                                         ReadWriteState* state,
                                         const AndroidPipeBuffer* pipeBuffers,
                                         int numPipeBuffers) {
    const AndroidPipeBuffer* pipeBuf = pipeBuffers;
    const AndroidPipeBuffer* const endPipeBuf = pipeBuf + numPipeBuffers;
    int pipeBufOffset = 0;
    int totalProcessed = 0;
    while (pipeBuf != endPipeBuf) {
        // Decide how many bytes need to be read/written during the current
        // iteration.
        auto iterBytes = std::min(
                state->size(), static_cast<int>(pipeBuf->size) - pipeBufOffset);
        if (iterBytes == 0) {
            // Looks like we've finished early on the host. That's OK as guest
            // could pass a fixed-size buffer instead of using the exact size
            // we gave it.
            break;
        }

        const auto pipeBufPos = pipeBuf->data + pipeBufOffset;
        if (operation == OperationType::WriteToGuest) {
            // const_cast is ok here since AndroidPipeBuffer passed into the
            // function is spefically for writing.
            memcpy(const_cast<uint8_t*>(pipeBufPos), state->data(), iterBytes);
        } else {  // opType == OperationType::ReadFromGuest
                  // Wouldn't have come here by now
            memcpy(state->data(), pipeBufPos, iterBytes);
        }
        totalProcessed += iterBytes;
        pipeBufOffset += iterBytes;
        if (pipeBufOffset >= static_cast<int>(pipeBuf->size)) {
            ++pipeBuf;
            pipeBufOffset = 0;
        }

        state->processedBytes += iterBytes;
        if (state->size() == 0 && !state->dataSizeTransferred) {
            // Done with size transfer, switch to the actual contents.
            state->dataSizeTransferred = true;
            state->processedBytes = 0;
            if (operation == OperationType::ReadFromGuest) {
                // If we're reading from the guest picoemu, make sure the
                // buffer on our side has enough space.
                state->buffer.resize(state->dataSize);
            }
        }
    }
    return totalProcessed;
}

int PicoemuPipe::onGuestRecv(AndroidPipeBuffer* buffers, int numBuffers) {
    std::lock_guard<std::mutex> recvLock(mGuestRecvLock);

    if (!PicoemuPipeManager::isEnabled()) {
        if (ReadWriteState* stateInProgress =
                    mGuestWriteState.peekInProgress()) {
            return processOperationpicoemu(OperationType::WriteToGuest,
                                           stateInProgress, buffers,
                                           numBuffers);
        }
        return PIPE_ERROR_AGAIN;
    }

    if (ReadWriteState* stateWithData = mGuestWriteState.pickStateWithData()) {
        return processOperationpicoemu(OperationType::WriteToGuest,
                                       stateWithData, buffers, numBuffers);
    }
    return PIPE_ERROR_AGAIN;
}

int PicoemuPipe::onGuestSend(const AndroidPipeBuffer* buffers,
                             int numBuffers,
                             void** newPipePtr) {
    int total = 0;
    if (!PicoemuPipeManager::isEnabled()) {
        // Fake out that we've processed the data, and don't do anything.
        for (int i = 0; i != numBuffers; ++i) {
            total += buffers[i].size;
        }
        return total;
    }

    for (int i = 0; i < numBuffers; i++) {
        const AndroidPipeBuffer* buf = buffers + i;
        total += buf->size;
        std::vector<PicoemuPipe::GuestPicoemuCallback> callbacks;
        PicoemuPipeManager::getGuestPicoemuCallback(this->name(), &callbacks);
        LOG(DEBUG) << "guest->host, name=" << this->name()
                   << "callbacks size=" << callbacks.size();
        for (const auto& callback : callbacks) {
            callback(buf->data, buf->size);
        }
    }
    return total;
}

void registerPicoemuPipeService(const char* service_name) {
    android::AndroidPipe::Service::add(
            std::make_unique<PicoemuPipe::Service>(service_name));
}

void PicoemuPipe::wakeGuestIfNeeded() {
    std::lock_guard<std::mutex> lock(mLock);
    wakeGuestIfNeededLocked();
}

void PicoemuPipe::wakeGuestIfNeededLocked() {
    if (PicoemuPipeManager::isEnabled() && mGuestWriteState.hasData()) {
        signalWake(PIPE_WAKE_READ);
    }
}

std::string PicoemuToHexString(const uint8_t* binary, size_t len) {
    int i = 0;
    std::string hex;
    hex.reserve(len * 2);
    for (i = 0; i < len; i++) {
        char buf[8];
        snprintf(buf, sizeof(buf), "%02x", binary[i]);
        hex.append(buf);
    }
    return hex;
}

void PicoemuPipe::sendGuestPicoemuContents(const uint8_t* buf, size_t len) {
    if (!PicoemuPipeManager::isEnabled()) {
        return;  // who cares.
    }

    LOG(DEBUG) << "Picoemu update, host->guest, size: " << len << " value='"
               << PicoemuToHexString(buf, len) << "'";

    mGuestWriteState.queueContents(buf, len);
    wakeGuestIfNeeded();
}

void PicoemuPipe::clearQueuedGuestWrites() {
    std::lock_guard<std::mutex> recvLock(mGuestRecvLock);
    mGuestWriteState.clearQueued();
}

PicoemuPipe::Service::Service(const char* service_name)
    : AndroidPipe::Service(service_name) {}

AndroidPipe* PicoemuPipe::Service::create(void* hwPipe,
                                          const char* args,
                                          enum AndroidPipeFlags flags) {
    const auto pipe = new PicoemuPipe(hwPipe, this);
    PicoemuPipeManager::AddPicoemuPipe(mName.c_str(), pipe);
    return pipe;
}

uint8_t cmdBufTrackingMode2[] = {0,0,0,0x3,0,0,0,0x80,0x3f};
AndroidPipe* PicoemuPipe::Service::load(void* hwPipe,
                          const char* args,
                          base::Stream* stream) {
    auto pipe =  create(hwPipe, args, ANDROID_PIPE_DEFAULT);
    if (!sTrackimgModeReset) {
        std::vector<PicoemuPipe::GuestPicoemuCallback> callbacks;
        PicoemuPipeManager::getGuestPicoemuCallback("emuqtcommand", &callbacks);
        for (const auto& callback : callbacks) {
            LOG(DEBUG) << "PicoemuPipe reset tracking mode: 2";
            callback(cmdBufTrackingMode2, sizeof(cmdBufTrackingMode2));
        }
        sTrackimgModeReset = true;
    }
    return pipe;
}

PicoemuPipe::WritingState::WritingState() = default;

void PicoemuPipe::WritingState::queueContents(const uint8_t* buf, size_t len) {
    std::lock_guard<std::mutex> l(lock);

    const size_t maxU32 = std::numeric_limits<uint32_t>::max();
    const uint32_t dataSize = len > maxU32 ? static_cast<uint32_t>(maxU32)
                                           : static_cast<uint32_t>(len);

    ReadWriteState newState;
    if (dataSize != 0) {
        newState.buffer.assign(buf, buf + dataSize);
    }
    newState.dataSizeTransferred = false;
    newState.dataSize = dataSize;
    newState.processedBytes = 0;

    queuedStates.push_back(std::move(newState));
}

PicoemuPipe::ReadWriteState* PicoemuPipe::WritingState::peekInProgress() {
    std::lock_guard<std::mutex> l(lock);

    if (inProgress && !inProgress->isFinished()) {
        return &(*inProgress);
    }

    if (inProgress && inProgress->isFinished()) {
        inProgress.reset();
    }

    return nullptr;
}

PicoemuPipe::ReadWriteState* PicoemuPipe::WritingState::pickStateWithData() {
    std::lock_guard<std::mutex> l(lock);

    if (inProgress && !inProgress->isFinished()) {
        return &(*inProgress);
    }

    if (inProgress && inProgress->isFinished()) {
        inProgress.reset();
    }

    if (!queuedStates.empty()) {
        inProgress.emplace(std::move(queuedStates.front()));
        queuedStates.pop_front();
        return &(*inProgress);
    }

    return nullptr;
}

void PicoemuPipe::WritingState::clearQueued() {
    std::lock_guard<std::mutex> l(lock);

    queuedStates.clear();
    if (!inProgress || inProgress->isFinished()) {
        inProgress.reset();
    }
}

bool PicoemuPipe::WritingState::hasData() const {
    std::lock_guard<std::mutex> l(lock);
    return (inProgress && !inProgress->isFinished()) || !queuedStates.empty();
}

PicoemuPipe::ReadWriteState::ReadWriteState() {
    reset();
}

uint8_t* PicoemuPipe::ReadWriteState::data() {
    return (dataSizeTransferred ? buffer.data()
                                : reinterpret_cast<uint8_t*>(&dataSize)) +
           processedBytes;
}

int PicoemuPipe::ReadWriteState::size() const {
    return (dataSizeTransferred ? static_cast<int>(buffer.size())
                                : sizeof(dataSize))
            - processedBytes;
}

void PicoemuPipe::ReadWriteState::reset() {
    dataSize = 0;
    processedBytes = 0;
    dataSizeTransferred = false;
    buffer.clear();
}

bool PicoemuPipe::ReadWriteState::isFinished() const {
    return dataSizeTransferred && processedBytes == dataSize;
}

PicoemuPipeManager* PicoemuPipeManager::getInstance() {
    static PicoemuPipeManager sInstance;
    return &sInstance;
}

PicoemuPipeManager::PicoemuPipeManager() {
    std::cout << "PicoemuPipeManager constructor" << std::endl;
}

PicoemuPipeManager::~PicoemuPipeManager() {
    std::cout << "PicoemuPipeManager destructor" << std::endl;
}

void PicoemuPipeManager::AddPicoemuPipe(const char* service_name,
                                        PicoemuPipe* pipe) {
    std::lock_guard<std::mutex> lock(sPicoPipeMapLock);
    sPicoPipeMap[service_name] = pipe;
}

PicoemuPipe* PicoemuPipeManager::getPicoPipe(const char* service_name) {
    std::lock_guard<std::mutex> lock(sPicoPipeMapLock);
    auto it = sPicoPipeMap.find(service_name);
    if (it != sPicoPipeMap.end()) {
        return it->second;
    }
    return nullptr;
}

void PicoemuPipeManager::closePicoPipe(PicoemuPipe* pipe) {
    std::lock_guard<std::mutex> lock(sPicoPipeMapLock);
    for (auto it = sPicoPipeMap.begin(); it != sPicoPipeMap.end(); ++it) {
        if (it->second == pipe) {
            sPicoPipeMap.erase(it);
            break;
        }
    }
}

void PicoemuPipeManager::setEnabled(bool enabled) {
    sPipeEnabled.store(enabled, std::memory_order_relaxed);

    if (enabled) {
        return;
    }

    std::lock_guard<std::mutex> lock(sPicoPipeMapLock);
    for (auto it = sPicoPipeMap.begin(); it != sPicoPipeMap.end(); ++it) {
        if (it->second) {
            it->second->clearQueuedGuestWrites();
        }
    }
}

bool PicoemuPipeManager::isEnabled() {
    return sPipeEnabled.load(std::memory_order_relaxed);
}

void PicoemuPipeManager::registerGuestPicoemuCallback(
        const char* service_name,
        PicoemuPipe::GuestPicoemuCallback cb) {
    if (cb) {
        std::lock_guard<std::mutex> lock(sCallbackMapLock);
        sCallbackMap[service_name].emplace_back(std::move(cb));
        LOG(DEBUG) << "registerGuestPicoemuCallback, service_name="
                   << service_name
                   << ", size=" << sCallbackMap[service_name].size();
    }
}

void PicoemuPipeManager::getGuestPicoemuCallback(
        const char* service_name,
        std::vector<PicoemuPipe::GuestPicoemuCallback>* callbacks) {
    LOG(DEBUG) << "getGuestPicoemuCallback, service_name=" << service_name;
    std::lock_guard<std::mutex> lock(sCallbackMapLock);
    auto it = sCallbackMap.find(service_name);
    if (it != sCallbackMap.end()) {
        *callbacks = it->second;
    }
}

}  // namespace emulation
}  // namespace android

void android_init_picoemu_pipe() {
    // register services
    android::emulation::registerPicoemuPipeService("emueyetrack");
    android::emulation::registerPicoemuPipeService("emucontroller");
    android::emulation::registerPicoemuPipeService("emusixdof");
    android::emulation::registerPicoemuPipeService("emuhandstate");
    android::emulation::registerPicoemuPipeService("emuqtcommand");
    android::emulation::registerPicoemuPipeService("emucrashdump");
    android::emulation::registerPicoemuPipeService("handstrack");
}
