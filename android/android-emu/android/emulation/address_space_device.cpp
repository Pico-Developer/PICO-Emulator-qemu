// Copyright 2019 The Android Open Source Project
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
#include "aemu/base/AlignedBuf.h"
#include "aemu/base/logging/Log.h"
#include "host-common/address_space_device.h"
#include "host-common/AddressSpaceService.h"
#include "host-common/address_space_graphics.h"
#include "android/emulation/asg_context_compat.h"
#include "render-utils/address_space_operations.h"
#ifndef AEMU_MIN
#include "host-common/address_space_host_media.h"
#endif
#include "host-common/address_space_host_memory_allocator.h"
#include "host-common/address_space_shared_slots_host_memory_allocator.h"
#include "host-common/vm_operations.h"

#include "aemu/base/memory/LazyInstance.h"
#include "aemu/base/synchronization/Lock.h"

#include <algorithm>
#include <map>
#include <condition_variable>
#include <cstring>
#include <limits>
#include <memory>
#include <sys/types.h>
#include <thread>
#include <unordered_map>
#include <vector>

using android::base::AutoLock;
using android::base::LazyInstance;
using android::base::Lock;
using android::base::Stream;
using android::emulation::asg::AddressSpaceGraphicsContext;

using namespace android::emulation;

namespace android {
namespace emulation {
bool qnn_rpc_onnx_process_message(const std::vector<uint8_t>& request,
                                  std::vector<uint8_t>* reply);
bool qnn_rpc_onnx_process_message_for_context(uint64_t context_id,
                                              const std::vector<uint8_t>& request,
                                              std::vector<uint8_t>* reply);
bool qnn_rpc_onnx_save_context(uint64_t context_id, std::vector<uint8_t>* out);
bool qnn_rpc_onnx_load_context(uint64_t context_id, const std::vector<uint8_t>& in);
void qnn_rpc_onnx_destroy_context(uint64_t context_id);
}  // namespace emulation
}  // namespace android

#define AS_DEVICE_DEBUG 0

#if AS_DEVICE_DEBUG
#define AS_DEVICE_DPRINT(fmt,...) fprintf(stderr, "%s:%d " fmt "\n", __func__, __LINE__, ##__VA_ARGS__);
#else
#define AS_DEVICE_DPRINT(fmt,...)
#endif

const QAndroidVmOperations* sVmOps = nullptr;

namespace {

class AddressSpaceQnnRpcContext : public AddressSpaceDeviceContext {
public:
    AddressSpaceQnnRpcContext(const address_space_device_control_ops* ops,
                              const AddressSpaceHwFuncs* hw)
        : mOps(ops), mHw(hw) {
        mInitialized = init(false, false, 0, 0, kBufferSize);
    }

    ~AddressSpaceQnnRpcContext() override {
        stopWorker(true);
        android::emulation::qnn_rpc_onnx_destroy_context(
                reinterpret_cast<uint64_t>(this));
        freeAllocations();
    }

    void perform(AddressSpaceDevicePingInfo* info) override {
        if (!info) {
            return;
        }
        if (!mInitialized) {
            info->metadata = static_cast<uint64_t>(-1);
            info->size = 0;
            return;
        }
        switch (static_cast<asg_command>(info->metadata)) {
            case ASG_GET_RING:
                info->metadata = mRingOffset;
                info->size = sizeof(asg_ring_storage);
                break;
            case ASG_GET_BUFFER:
                info->metadata = mBufferOffset;
                info->size = mBufferSize;
                break;
            case ASG_SET_VERSION:
                mVersion = static_cast<uint32_t>(
                        info->size ? std::min<uint64_t>(info->size, kSupportedVersion)
                                   : kSupportedVersion);
                mWorkerEnabled = true;
                info->size = mVersion;
                info->metadata = 0;
                startWorker();
                break;
            case ASG_NOTIFY_AVAILABLE:
                {
                    std::lock_guard<std::mutex> lk(mWakeMutex);
                    mWakePending = true;
                }
                mWakeCv.notify_one();
                info->metadata = 0;
                break;
            case ASG_GET_CONFIG:
                if (mContext.ring_config) {
                    info->size = mContext.ring_config->buffer_size;
                    info->metadata = 0;
                } else {
                    info->metadata = static_cast<uint64_t>(-1);
                }
                break;
            default:
                info->metadata = static_cast<uint64_t>(-1);
                break;
        }
    }

    AddressSpaceDeviceType getDeviceType() const override {
        return AddressSpaceDeviceType::GenericPipe;
    }

    void save(Stream* stream) const override {
        stream->putBe32(kSnapshotStateMagic);
        stream->putBe32(mVersion);
        stream->putBe64(mRingOffset);
        stream->putBe64(mBufferOffset);
        stream->putBe64(mBufferSize);
        stream->putByte(mWorkerEnabled ? 1 : 0);
        stream->putBe64(mRequest.size());
        if (!mRequest.empty()) {
            stream->write(mRequest.data(), mRequest.size());
        }
        std::vector<uint8_t> pipeState;
        if (!android::emulation::qnn_rpc_onnx_save_context(
                    reinterpret_cast<uint64_t>(this), &pipeState)) {
            pipeState.clear();
        }
        stream->putBe64(pipeState.size());
        if (!pipeState.empty()) {
            stream->write(pipeState.data(), pipeState.size());
        }
    }

    bool load(Stream* stream) override {
        stopWorker(true);
        android::emulation::qnn_rpc_onnx_destroy_context(
                reinterpret_cast<uint64_t>(this));
        freeAllocations();
        const uint32_t snapshotHeader = stream->getBe32();
        bool hasExtendedSnapshotState = false;
        if (snapshotHeader == kSnapshotStateMagic) {
            hasExtendedSnapshotState = true;
            mVersion = stream->getBe32();
        } else {
            mVersion = snapshotHeader;
        }
        const uint64_t ringOffset = stream->getBe64();
        const uint64_t bufferOffset = stream->getBe64();
        const uint64_t bufferSize = stream->getBe64();
        mWorkerEnabled = false;
        mRequest.clear();
        std::vector<uint8_t> pipeState;
        if (hasExtendedSnapshotState) {
            mWorkerEnabled = stream->getByte() != 0;
            const uint64_t requestSize = stream->getBe64();
            if (requestSize > kMaxRpcMessageSize) {
                return false;
            }
            mRequest.resize(requestSize);
            if (requestSize &&
                stream->read(mRequest.data(), requestSize) != static_cast<ssize_t>(requestSize)) {
                mRequest.clear();
                return false;
            }
            const uint64_t pipeStateSize = stream->getBe64();
            if (pipeStateSize > kMaxRpcMessageSize) {
                return false;
            }
            pipeState.resize(pipeStateSize);
            if (pipeStateSize &&
                stream->read(pipeState.data(), pipeStateSize) !=
                        static_cast<ssize_t>(pipeStateSize)) {
                mRequest.clear();
                return false;
            }
        }
        mInitialized = init(true, true, ringOffset, bufferOffset, bufferSize);
        if (!mInitialized) {
            mRequest.clear();
            return false;
        }
        if (hasExtendedSnapshotState &&
            !android::emulation::qnn_rpc_onnx_load_context(
                    reinterpret_cast<uint64_t>(this), pipeState)) {
            android::emulation::qnn_rpc_onnx_destroy_context(
                    reinterpret_cast<uint64_t>(this));
            freeAllocations();
            return false;
        }
        if (mWorkerEnabled) {
            startWorker();
        }
        return mInitialized;
    }

    bool isUsable() const {
        return mInitialized;
    }

private:
    static constexpr uint32_t kSupportedVersion = 1;
    static constexpr uint64_t kBufferSize = 1u << 20;
    static constexpr size_t kHeaderSize = 16;
    static constexpr size_t kMaxRpcMessageSize = 256u * 1024u * 1024u;
    static constexpr uint32_t kSnapshotStateMagic = 0x514e4153;  // "QNAS"

    bool init(bool fixedOffsets,
              bool fromSnapshotLoad,
              uint64_t ringOffset,
              uint64_t bufferOffset,
              uint64_t bufferSize) {
        if (!mOps || !mHw || !mOps->add_memory_mapping || !mOps->remove_memory_mapping) {
            return false;
        }
        if (bufferSize == 0 || bufferSize > std::numeric_limits<uint32_t>::max()) {
            return false;
        }
        const uint64_t ringSize = sizeof(asg_ring_storage);
        if (!allocateShared(ringSize, fixedOffsets, fromSnapshotLoad, ringOffset,
                            &mRingOffset, &mRingPtr)) {
            return false;
        }
        if (!allocateShared(bufferSize, fixedOffsets, fromSnapshotLoad, bufferOffset,
                            &mBufferOffset, &mBufferPtr)) {
            freeAllocations();
            return false;
        }
        mBufferSize = bufferSize;
        mContext = asg_context_create(mRingPtr, mBufferPtr, static_cast<uint32_t>(mBufferSize));
        if (!mContext.ring_config || !mContext.host_state ||
            !mContext.to_host || !mContext.to_host_large_xfer.ring ||
            !mContext.from_host_large_xfer.ring) {
            freeAllocations();
            return false;
        }
        mContext.ring_config->buffer_size = static_cast<uint32_t>(mBufferSize);
        mContext.ring_config->flush_interval = 4096;
        if (!fromSnapshotLoad) {
            mContext.ring_config->host_consumed_pos = 0;
            mContext.ring_config->guest_write_pos = 0;
            mContext.ring_config->transfer_mode = 1;
            mContext.ring_config->transfer_size = 0;
            mContext.ring_config->in_error = 0;
            *(mContext.host_state) = ASG_HOST_STATE_NEED_NOTIFY;
        }
        return true;
    }

    bool allocateShared(uint64_t size,
                        bool fixedOffset,
                        bool fromSnapshotLoad,
                        uint64_t requestedOffset,
                        uint64_t* outOffset,
                        char** outPtr) {
        if (!outOffset || !outPtr) {
            return false;
        }
        const uint64_t pageSize = mHw->getGuestPageSize ? mHw->getGuestPageSize() : 4096;
        if (!pageSize || size > std::numeric_limits<uint64_t>::max() - (pageSize - 1)) {
            return false;
        }
        const uint64_t aligned = ((size + pageSize - 1) / pageSize) * pageSize;
        int result = -1;
        uint64_t offset = requestedOffset;
        bool allocatedByThisCall = false;
        if (fixedOffset && mHw->allocSharedHostRegionFixedLocked) {
            result = mHw->allocSharedHostRegionFixedLocked(aligned, requestedOffset);
            allocatedByThisCall = (result == 0);
            if (result && fromSnapshotLoad) {
                result = 0;
            }
        } else if (mHw->allocSharedHostRegionLocked) {
            // This context is created from the address-space ping path, which already
            // holds the device mutex. Use the locked allocator variant to avoid
            // recursively taking the same mutex in the goldfish backend.
            result = mHw->allocSharedHostRegionLocked(aligned, &offset);
            allocatedByThisCall = (result == 0);
        } else if (mHw->allocSharedHostRegion) {
            result = mHw->allocSharedHostRegion(aligned, &offset);
            allocatedByThisCall = (result == 0);
        }
        if (result) {
            return false;
        }
        const uint64_t physStart =
                mHw->getPhysAddrStartLocked ? mHw->getPhysAddrStartLocked()
                : (mHw->getPhysAddrStart ? mHw->getPhysAddrStart() : 0);
        char* ptr = static_cast<char*>(android::aligned_buf_alloc(pageSize, aligned));
        if (!ptr) {
            if (allocatedByThisCall && mHw->freeSharedHostRegionLocked) {
                mHw->freeSharedHostRegionLocked(offset);
            } else if (allocatedByThisCall && mHw->freeSharedHostRegion) {
                mHw->freeSharedHostRegion(offset);
            }
            return false;
        }
        if (!mOps->add_memory_mapping(physStart + offset, ptr, aligned)) {
            android::aligned_buf_free(ptr);
            if (allocatedByThisCall && mHw->freeSharedHostRegionLocked) {
                mHw->freeSharedHostRegionLocked(offset);
            } else if (allocatedByThisCall && mHw->freeSharedHostRegion) {
                mHw->freeSharedHostRegion(offset);
            }
            return false;
        }
        *outOffset = offset;
        *outPtr = ptr;
        if (outOffset == &mRingOffset) {
            mRingAllocSize = aligned;
        } else if (outOffset == &mBufferOffset) {
            mBufferAllocSize = aligned;
        }
        if (outOffset == &mRingOffset) {
            mHasRingAllocation = true;
        } else if (outOffset == &mBufferOffset) {
            mHasBufferAllocation = true;
        }
        return true;
    }

    void freeAllocations() {
        const uint64_t physStart =
                mHw ? (mHw->getPhysAddrStartLocked ? mHw->getPhysAddrStartLocked()
                                                   : (mHw->getPhysAddrStart ? mHw->getPhysAddrStart() : 0))
                    : 0;
        if (mOps && mOps->remove_memory_mapping) {
            if (mHasBufferAllocation && mBufferPtr && mBufferAllocSize) {
                mOps->remove_memory_mapping(physStart + mBufferOffset, mBufferPtr, mBufferAllocSize);
            }
            if (mHasRingAllocation && mRingPtr && mRingAllocSize) {
                mOps->remove_memory_mapping(physStart + mRingOffset, mRingPtr, mRingAllocSize);
            }
        }
        if (mBufferPtr) {
            android::aligned_buf_free(mBufferPtr);
        }
        if (mRingPtr) {
            android::aligned_buf_free(mRingPtr);
        }
        if (mHw) {
            if (mHw->freeSharedHostRegionLocked) {
                if (mHasBufferAllocation) mHw->freeSharedHostRegionLocked(mBufferOffset);
                if (mHasRingAllocation) mHw->freeSharedHostRegionLocked(mRingOffset);
            } else if (mHw->freeSharedHostRegion) {
                if (mHasBufferAllocation) mHw->freeSharedHostRegion(mBufferOffset);
                if (mHasRingAllocation) mHw->freeSharedHostRegion(mRingOffset);
            }
        }
        mRingOffset = 0;
        mRingAllocSize = 0;
        mBufferOffset = 0;
        mBufferAllocSize = 0;
        mBufferSize = 0;
        mRingPtr = nullptr;
        mBufferPtr = nullptr;
        mHasRingAllocation = false;
        mHasBufferAllocation = false;
        mInitialized = false;
        mWorkerEnabled = false;
        mRestartWorkerAfterSave = false;
        mWakePending = false;
        mExiting = false;
        mRequest.clear();
        mContext = {};
    }

    void startWorker() {
        if (!mInitialized || !mContext.host_state || mWorker.joinable()) {
            return;
        }
        mExiting = false;
        mWakePending = false;
        *(mContext.host_state) = ASG_HOST_STATE_CAN_CONSUME;
        mWorker = std::thread([this]() { workerLoop(); });
    }

    bool stopWorker(bool signalExitToGuest) {
        if (!mWorker.joinable()) {
            return false;
        }
        {
            std::lock_guard<std::mutex> lk(mWakeMutex);
            mExiting = true;
            mWakePending = true;
        }
        if (signalExitToGuest && mContext.host_state) {
            *(mContext.host_state) = ASG_HOST_STATE_EXIT;
        }
        mWakeCv.notify_one();
        mWorker.join();
        mExiting = false;
        mWakePending = false;
        return true;
    }

    void preSave() const override {
        auto* self = const_cast<AddressSpaceQnnRpcContext*>(this);
        self->mRestartWorkerAfterSave = self->stopWorker(false);
    }

    void postSave() const override {
        auto* self = const_cast<AddressSpaceQnnRpcContext*>(this);
        if (self->mRestartWorkerAfterSave && self->mWorkerEnabled) {
            self->startWorker();
        }
        self->mRestartWorkerAfterSave = false;
    }

    void workerLoop() {
        while (true) {
            if (pumpRequests()) {
                continue;
            }
            std::unique_lock<std::mutex> lk(mWakeMutex);
            if (mExiting) {
                break;
            }
            if (mContext.host_state) {
                __atomic_store_n(mContext.host_state, ASG_HOST_STATE_NEED_NOTIFY,
                                 __ATOMIC_SEQ_CST);
            }
            const uint32_t nonLargeAvail =
                    mContext.to_host
                            ? ring_buffer_available_read(mContext.to_host, 0)
                            : 0;
            const uint32_t largeAvail =
                    mContext.to_host_large_xfer.ring
                            ? ring_buffer_available_read(
                                      mContext.to_host_large_xfer.ring,
                                      &mContext.to_host_large_xfer.view)
                            : 0;
            if (nonLargeAvail || largeAvail) {
                if (mContext.host_state) {
                    __atomic_store_n(mContext.host_state,
                                     ASG_HOST_STATE_CAN_CONSUME,
                                     __ATOMIC_SEQ_CST);
                }
                continue;
            }
            mWakeCv.wait(lk, [this]() { return mExiting || mWakePending; });
            if (mExiting) {
                break;
            }
            mWakePending = false;
            if (mContext.host_state) {
                *(mContext.host_state) = ASG_HOST_STATE_CAN_CONSUME;
            }
        }
    }

    bool pumpRequests() {
        if (!mInitialized || !mContext.ring_config || !mContext.to_host ||
            !mContext.to_host_large_xfer.ring || !mContext.from_host_large_xfer.ring) {
            return false;
        }
        const uint32_t nonLargeAvail = ring_buffer_available_read(mContext.to_host, 0);
        if (nonLargeAvail != 0) {
            mContext.ring_config->in_error = 1;
            return false;
        }
        const uint32_t largeAvail =
            ring_buffer_available_read(mContext.to_host_large_xfer.ring, &mContext.to_host_large_xfer.view);
        if (largeAvail == 0) {
            return false;
        }
        const size_t oldSize = mRequest.size();
        mRequest.resize(oldSize + largeAvail);
        const long chunks = ring_buffer_view_read(mContext.to_host_large_xfer.ring,
                                                  &mContext.to_host_large_xfer.view,
                                                  reinterpret_cast<char*>(mRequest.data() + oldSize),
                                                  largeAvail,
                                                  1);
        if (chunks <= 0) {
            mRequest.resize(oldSize);
            return false;
        }
        mRequest.resize(oldSize + static_cast<size_t>(chunks) * largeAvail);
        const size_t expected = expectedRequestSize();
        if (expected == 0) {
            return true;
        }
        if (expected > kMaxRpcMessageSize || mRequest.size() > expected) {
            mContext.ring_config->in_error = 1;
            mRequest.clear();
            return false;
        }
        if (mRequest.size() == expected) {
            std::vector<uint8_t> reply;
            const bool ok =
                    android::emulation::qnn_rpc_onnx_process_message_for_context(
                            reinterpret_cast<uint64_t>(this), mRequest, &reply);
            const auto written =
                    reply.empty()
                            ? 0u
                            : ring_buffer_write_fully_with_abort(
                                      mContext.from_host_large_xfer.ring,
                                      &mContext.from_host_large_xfer.view,
                                      reinterpret_cast<const char*>(reply.data()),
                                      reply.size(),
                                      1,
                                      &mContext.ring_config->in_error);
            if (!ok || (!reply.empty() && written < reply.size())) {
                mContext.ring_config->in_error = 1;
            }
            mRequest.clear();
        }
        return true;
    }

    size_t expectedRequestSize() const {
        if (mRequest.size() < kHeaderSize) {
            return 0;
        }
        uint32_t plen = 0;
        memcpy(&plen, mRequest.data() + 12, sizeof(uint32_t));
#if defined(__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
        plen = __builtin_bswap32(plen);
#endif
        return kHeaderSize + plen;
    }

    const address_space_device_control_ops* mOps = nullptr;
    const AddressSpaceHwFuncs* mHw = nullptr;
    uint32_t mVersion = 1;
    uint64_t mRingOffset = 0;
    uint64_t mBufferOffset = 0;
    uint64_t mBufferSize = 0;
    char* mRingPtr = nullptr;
    char* mBufferPtr = nullptr;
    struct asg_context mContext = {};
    std::vector<uint8_t> mRequest;
    std::thread mWorker;
    std::mutex mWakeMutex;
    std::condition_variable mWakeCv;
    bool mInitialized = false;
    bool mWorkerEnabled = false;
    bool mHasRingAllocation = false;
    bool mHasBufferAllocation = false;
    uint64_t mRingAllocSize = 0;
    uint64_t mBufferAllocSize = 0;
    bool mWakePending = false;
    bool mExiting = false;
    mutable bool mRestartWorkerAfterSave = false;
};

class AddressSpaceDeviceState {
public:
    AddressSpaceDeviceState() = default;
    ~AddressSpaceDeviceState() = default;

    uint32_t genHandle() {
        AutoLock lock(mContextsLock);

        auto res = mHandleIndex;

        if (!res) {
            ++res;
            mHandleIndex += 2;
        } else {
            ++mHandleIndex;
        }

        AS_DEVICE_DPRINT("new handle: %u", res);
        return res;
    }

    void destroyHandle(uint32_t handle) {
        AS_DEVICE_DPRINT("erase handle: %u", handle);
        AutoLock lock(mContextsLock);
        mContexts.erase(handle);
    }

    void tellPingInfo(uint32_t handle, uint64_t gpa) {
        AutoLock lock(mContextsLock);
        auto& contextDesc = mContexts[handle];
        contextDesc.pingInfo =
            (AddressSpaceDevicePingInfo*)
            sVmOps->physicalMemoryGetAddr(gpa);
        contextDesc.pingInfoGpa = gpa;
        AS_DEVICE_DPRINT("Ping info: gpa 0x%llx @ %p\n", (unsigned long long)gpa,
                         contextDesc.pingInfo);
    }

    void createInstance(const struct AddressSpaceCreateInfo& create) {
        AutoLock lock(mContextsLock);
        auto& contextDesc = mContexts[create.handle];
        contextDesc.device_context = buildAddressSpaceDeviceContext(create);
    }

    void ping(uint32_t handle) {
        AutoLock lock(mContextsLock);
        auto& contextDesc = mContexts[handle];
        AddressSpaceDevicePingInfo* pingInfo = contextDesc.pingInfo;

        const uint64_t phys_addr = pingInfo->phys_addr;
        const uint64_t size = pingInfo->size;
        const uint64_t metadata = pingInfo->metadata;

        AS_DEVICE_DPRINT(
                "handle %u data 0x%llx -> %p size %llu meta 0x%llx\n", handle,
                (unsigned long long)phys_addr,
                sVmOps->physicalMemoryGetAddr(phys_addr),
                (unsigned long long)size, (unsigned long long)metadata);

        AddressSpaceDeviceContext *device_context = contextDesc.device_context.get();
        if (device_context) {
            device_context->perform(pingInfo);
        } else {
            // The first ioctl establishes the device type
            struct AddressSpaceCreateInfo create = {0};
            create.type = static_cast<AddressSpaceDeviceType>(pingInfo->metadata);
            create.physAddr = phys_addr;

            contextDesc.device_context = buildAddressSpaceDeviceContext(create);
            pingInfo->metadata = contextDesc.device_context ? 0 : -1;
        }
    }

    void pingAtHva(uint32_t handle, AddressSpaceDevicePingInfo* pingInfo) {
        AutoLock lock(mContextsLock);
        auto& contextDesc = mContexts[handle];

        const uint64_t phys_addr = pingInfo->phys_addr;
        const uint64_t size = pingInfo->size;
        const uint64_t metadata = pingInfo->metadata;

        AS_DEVICE_DPRINT(
                "handle %u data 0x%llx -> %p size %llu meta 0x%llx\n", handle,
                (unsigned long long)phys_addr,
                sVmOps->physicalMemoryGetAddr(phys_addr),
                (unsigned long long)size, (unsigned long long)metadata);

        AddressSpaceDeviceContext *device_context = contextDesc.device_context.get();
        if (device_context) {
            device_context->perform(pingInfo);
        } else {
            struct AddressSpaceCreateInfo create = {0};
            create.type = static_cast<AddressSpaceDeviceType>(pingInfo->metadata);
            create.physAddr = phys_addr;

            contextDesc.device_context = buildAddressSpaceDeviceContext(create);
            pingInfo->metadata = contextDesc.device_context ? 0 : -1;
        }
    }

    void registerDeallocationCallback(uint64_t gpa, void* context, address_space_device_deallocation_callback_t func) {
        AutoLock lock(mContextsLock);
        auto& currentCallbacks = mDeallocationCallbacks[gpa];

        DeallocationCallbackEntry entry = {
            context,
            func,
        };

        currentCallbacks.push_back(entry);
    }

    void runDeallocationCallbacks(uint64_t gpa) {
        AutoLock lock(mContextsLock);

        auto it = mDeallocationCallbacks.find(gpa);
        if (it == mDeallocationCallbacks.end()) return;

        auto& callbacks = it->second;

        for (auto& entry: callbacks) {
            entry.func(entry.context, gpa);
        }

        mDeallocationCallbacks.erase(gpa);
    }

    AddressSpaceDeviceContext* handleToContext(uint32_t handle) {
        AutoLock lock(mContextsLock);
        if (mContexts.find(handle) == mContexts.end()) return nullptr;

        auto& contextDesc = mContexts[handle];
        return contextDesc.device_context.get();
    }

    uint64_t hostmemRegister(const struct MemEntry* entry) {
        return sVmOps->hostmemRegister(entry);
    }

    void hostmemUnregister(uint64_t id) {
        sVmOps->hostmemUnregister(id);
    }

    void save(Stream* stream) const {
        // Pre-save
        for (const auto &kv : mContexts) {
            const AddressSpaceContextDescription &desc = kv.second;
            const AddressSpaceDeviceContext *device_context = desc.device_context.get();
            if (device_context) {
                device_context->preSave();
            }
        }

        AddressSpaceGraphicsContext::globalStatePreSave();

        // Save
        AddressSpaceSharedSlotsHostMemoryAllocatorContext::globalStateSave(stream);
        AddressSpaceGraphicsContext::globalStateSave(stream);

        stream->putBe32(mHandleIndex);
        stream->putBe32(mContexts.size());

        for (const auto &kv : mContexts) {
            const uint32_t handle = kv.first;
            const AddressSpaceContextDescription &desc = kv.second;
            const AddressSpaceDeviceContext *device_context = desc.device_context.get();

            stream->putBe32(handle);
            stream->putBe64(desc.pingInfoGpa);

            if (device_context) {
                stream->putByte(1);
                stream->putBe32(device_context->getDeviceType());
                device_context->save(stream);
            } else {
                stream->putByte(0);
            }
        }

        // Post save

        AddressSpaceGraphicsContext::globalStatePostSave();

        for (const auto &kv : mContexts) {
            const AddressSpaceContextDescription &desc = kv.second;
            const AddressSpaceDeviceContext *device_context = desc.device_context.get();
            if (device_context) {
                device_context->postSave();
            }
        }
    }

    void setLoadResources(AddressSpaceDeviceLoadResources resources) {
        mLoadResources = std::move(resources);
    }

    bool load(Stream* stream) {
        // First destroy all contexts, because
        // this can be done while an emulator is running
        clear();

        if (!AddressSpaceSharedSlotsHostMemoryAllocatorContext::globalStateLoad(
                stream,
                get_address_space_device_control_ops(),
                get_address_space_device_hw_funcs())) {
            return false;
        }

        asg::AddressSpaceGraphicsContext::init(get_address_space_device_control_ops());

        if (!AddressSpaceGraphicsContext::globalStateLoad(stream, mLoadResources)) {
            return false;
        }

        const uint32_t handleIndex = stream->getBe32();
        const size_t size = stream->getBe32();

        Contexts contexts;
        for (size_t i = 0; i < size; ++i) {
            const uint32_t handle = stream->getBe32();
            const uint64_t pingInfoGpa = stream->getBe64();

            std::unique_ptr<AddressSpaceDeviceContext> context;
            switch (stream->getByte()) {
            case 0:
                break;

            case 1: {
                struct AddressSpaceCreateInfo create = {0};
                create.type = static_cast<AddressSpaceDeviceType>(stream->getBe32());
                create.physAddr = pingInfoGpa;
                create.fromSnapshot = true;

                context = buildAddressSpaceDeviceContext(create);
                if (!context || !context->load(stream)) {
                    return false;
                    }
                }
                break;

            default:
                return false;
            }

            auto &desc = contexts[handle];
            desc.pingInfoGpa = pingInfoGpa;
            if (desc.pingInfoGpa == ~0ULL) {
                dwarning("%s: warning: restoring hva-only ping", __func__);
            } else {
                desc.pingInfo = (AddressSpaceDevicePingInfo*)
                    sVmOps->physicalMemoryGetAddr(pingInfoGpa);
            }
            desc.device_context = std::move(context);
        }

        {
           AutoLock lock(mContextsLock);
           mHandleIndex = handleIndex;
           mContexts = std::move(contexts);
        }

        return true;
    }

    void clear() {
        AutoLock lock(mContextsLock);
        mContexts.clear();
        AddressSpaceSharedSlotsHostMemoryAllocatorContext::globalStateClear();

        auto deallocationCallbacks = std::move(mDeallocationCallbacks);
        mDeallocationCallbacks.clear();
        for (const auto& [gpa, callbacks] : deallocationCallbacks) {
            for (const auto& entry : callbacks) {
                entry.func(entry.context, gpa);
            }
        }

        auto it = mMemoryMappings.begin();
        std::vector<std::pair<uint64_t, uint64_t>> gpasSizesToErase;
        for (auto it: mMemoryMappings) {
            auto gpa = it.first;
            auto size = it.second.second;
            gpasSizesToErase.push_back({gpa, size});
        }
        for (const auto& gpaSize : gpasSizesToErase) {
            removeMemoryMappingLocked(gpaSize.first, gpaSize.second);
        }
        mMemoryMappings.clear();
    }

    bool addMemoryMapping(uint64_t gpa, void *ptr, uint64_t size) {
        AutoLock lock(mMemoryMappingsLock);
        return addMemoryMappingLocked(gpa, ptr, size);
    }

    bool removeMemoryMapping(uint64_t gpa, uint64_t size) {
        AutoLock lock(mMemoryMappingsLock);
        return removeMemoryMappingLocked(gpa, size);
    }

    void *getHostPtr(uint64_t gpa) const {
        AutoLock lock(mMemoryMappingsLock);
        return getHostPtrLocked(gpa);
    }

private:
    mutable Lock mContextsLock;
    uint32_t mHandleIndex = 1;
    typedef std::unordered_map<uint32_t, AddressSpaceContextDescription> Contexts;
    Contexts mContexts;

    std::unique_ptr<AddressSpaceDeviceContext> buildAddressSpaceDeviceContext(
        const struct AddressSpaceCreateInfo& create) {
        typedef std::unique_ptr<AddressSpaceDeviceContext> DeviceContextPtr;

        switch (create.type) {
            case AddressSpaceDeviceType::Graphics:
                asg::AddressSpaceGraphicsContext::init(get_address_space_device_control_ops());
                return DeviceContextPtr(new asg::AddressSpaceGraphicsContext(create));
#ifndef AEMU_MIN
        case AddressSpaceDeviceType::Media:
            AS_DEVICE_DPRINT("allocating media context");
            return DeviceContextPtr(
                new AddressSpaceHostMediaContext(create, get_address_space_device_control_ops()));
#endif
        case AddressSpaceDeviceType::Sensors:
            return nullptr;
        case AddressSpaceDeviceType::Power:
            return nullptr;
        case AddressSpaceDeviceType::GenericPipe:
            {
                auto context = std::make_unique<AddressSpaceQnnRpcContext>(
                    get_address_space_device_control_ops(),
                    get_address_space_device_hw_funcs());
                if (!context->isUsable()) {
                    return nullptr;
                }
                return std::unique_ptr<AddressSpaceDeviceContext>(std::move(context));
            }
        case AddressSpaceDeviceType::HostMemoryAllocator:
            return DeviceContextPtr(new AddressSpaceHostMemoryAllocatorContext(
                get_address_space_device_control_ops(),
                get_address_space_device_hw_funcs()));
        case AddressSpaceDeviceType::SharedSlotsHostMemoryAllocator:
            return DeviceContextPtr(new AddressSpaceSharedSlotsHostMemoryAllocatorContext(
                get_address_space_device_control_ops(),
                get_address_space_device_hw_funcs()));

        case AddressSpaceDeviceType::VirtioGpuGraphics:
            asg::AddressSpaceGraphicsContext::init(get_address_space_device_control_ops());
            return DeviceContextPtr(new asg::AddressSpaceGraphicsContext(create));

        default:
            AS_DEVICE_DPRINT("Bad device type");
            return nullptr;
        }
    }

    bool addMemoryMappingLocked(uint64_t gpa, void *ptr, uint64_t size) {
        if (mMemoryMappings.insert({gpa, {ptr, size}}).second) {
            sVmOps->mapUserBackedRam(gpa, ptr, size);
            return true;
        } else {
            derror("%s: failed: hva %p -> gpa [0x%llx 0x%llx]", __func__,
                    ptr,
                    (unsigned long long)gpa,
                    (unsigned long long)size);
            return false;
        }
    }

    bool removeMemoryMappingLocked(uint64_t gpa, uint64_t size) {
        if (mMemoryMappings.erase(gpa) > 0) {
            sVmOps->unmapUserBackedRam(gpa, size);
            return true;
        } else {
            derror("%s: failed: gpa [0x%llx 0x%llx]", __func__,
                    (unsigned long long)gpa,
                    (unsigned long long)size);
            *(uint32_t*)(123) = 12;
            return false;
        }
    }

    void *getHostPtrLocked(uint64_t gpa) const {
        auto i = mMemoryMappings.lower_bound(gpa); // i->first >= gpa (or i==end)
        if ((i != mMemoryMappings.end()) && (i->first == gpa)) {
            return i->second.first;  // gpa is exactly the beginning of the range
        } else if (i == mMemoryMappings.begin()) {
            return nullptr;  // can't '--i', see below
        } else {
            --i;

            if ((i->first + i->second.second) > gpa) {
                // move the host ptr by +(gpa-base)
                return static_cast<char *>(i->second.first) + (gpa - i->first);
            } else {
                return nullptr;  // the range does not cover gpa
            }
        }
    }

    mutable Lock mMemoryMappingsLock;
    std::map<uint64_t, std::pair<void *, uint64_t>> mMemoryMappings;  // do not save/load

    struct DeallocationCallbackEntry {
        void* context;
        address_space_device_deallocation_callback_t func;
    };

    std::map<uint64_t, std::vector<DeallocationCallbackEntry>> mDeallocationCallbacks; // do not save/load, users re-register on load

    // Not saved/loaded. Externally owned resources used during load.
    std::optional<AddressSpaceDeviceLoadResources> mLoadResources;
};

static LazyInstance<AddressSpaceDeviceState> sAddressSpaceDeviceState =
        LAZY_INSTANCE_INIT;

static uint32_t sCurrentHandleIndex = 0;

static uint32_t sAddressSpaceDeviceGenHandle() {
    return sAddressSpaceDeviceState->genHandle();
}

static void sAddressSpaceDeviceDestroyHandle(uint32_t handle) {
    sAddressSpaceDeviceState->destroyHandle(handle);
}

static void sAddressSpaceDeviceCreateInstance(const struct AddressSpaceCreateInfo& create) {
    sAddressSpaceDeviceState->createInstance(create);
}

static void sAddressSpaceDeviceTellPingInfo(uint32_t handle, uint64_t gpa) {
    sAddressSpaceDeviceState->tellPingInfo(handle, gpa);
}

static void sAddressSpaceDevicePing(uint32_t handle) {
    sAddressSpaceDeviceState->ping(handle);
}

int sAddressSpaceDeviceAddMemoryMapping(uint64_t gpa, void *ptr, uint64_t size) {
    return sAddressSpaceDeviceState->addMemoryMapping(gpa, ptr, size) ? 1 : 0;
}

int sAddressSpaceDeviceRemoveMemoryMapping(uint64_t gpa, void *ptr, uint64_t size) {
    (void)ptr; // TODO(lfy): remove arg
    return sAddressSpaceDeviceState->removeMemoryMapping(gpa, size) ? 1 : 0;
}

void* sAddressSpaceDeviceGetHostPtr(uint64_t gpa) {
    return sAddressSpaceDeviceState->getHostPtr(gpa);
}

static void* sAddressSpaceHandleToContext(uint32_t handle) {
    return (void*)(sAddressSpaceDeviceState->handleToContext(handle));
}

static void sAddressSpaceDeviceClear() {
    sAddressSpaceDeviceState->clear();
}

static uint64_t sAddressSpaceDeviceHostmemRegister(const struct MemEntry* entry) {
    return sAddressSpaceDeviceState->hostmemRegister(entry);
}

static void sAddressSpaceDeviceHostmemUnregister(uint64_t id) {
    sAddressSpaceDeviceState->hostmemUnregister(id);
}

static void sAddressSpaceDevicePingAtHva(uint32_t handle, void* hva) {
    sAddressSpaceDeviceState->pingAtHva(
        handle, (AddressSpaceDevicePingInfo*)hva);
}

static void sAddressSpaceDeviceRegisterDeallocationCallback(
    void* context, uint64_t gpa, address_space_device_deallocation_callback_t func) {
    sAddressSpaceDeviceState->registerDeallocationCallback(gpa, context, func);
}

static void sAddressSpaceDeviceRunDeallocationCallbacks(uint64_t gpa) {
    sAddressSpaceDeviceState->runDeallocationCallbacks(gpa);
}

static const struct AddressSpaceHwFuncs* sAddressSpaceDeviceControlGetHwFuncs() {
    return get_address_space_device_hw_funcs();
}


} // namespace

extern "C" {

static struct address_space_device_control_ops sAddressSpaceDeviceOps = {
    &sAddressSpaceDeviceGenHandle,                     // gen_handle
    &sAddressSpaceDeviceDestroyHandle,                 // destroy_handle
    &sAddressSpaceDeviceTellPingInfo,                  // tell_ping_info
    &sAddressSpaceDevicePing,                          // ping
    &sAddressSpaceDeviceAddMemoryMapping,              // add_memory_mapping
    &sAddressSpaceDeviceRemoveMemoryMapping,           // remove_memory_mapping
    &sAddressSpaceDeviceGetHostPtr,                    // get_host_ptr
    &sAddressSpaceHandleToContext,                     // handle_to_context
    &sAddressSpaceDeviceClear,                         // clear
    &sAddressSpaceDeviceHostmemRegister,               // hostmem register
    &sAddressSpaceDeviceHostmemUnregister,             // hostmem unregister
    &sAddressSpaceDevicePingAtHva,                     // ping_at_hva
    &sAddressSpaceDeviceRegisterDeallocationCallback,  // register_deallocation_callback
    &sAddressSpaceDeviceRunDeallocationCallbacks,      // run_deallocation_callbacks
    &sAddressSpaceDeviceControlGetHwFuncs,             // control_get_hw_funcs
    &sAddressSpaceDeviceCreateInstance,                // create_instance
};

struct address_space_device_control_ops* get_address_space_device_control_ops(void) {
    return &sAddressSpaceDeviceOps;
}

static const struct AddressSpaceHwFuncs* sAddressSpaceHwFuncs = nullptr;

const struct AddressSpaceHwFuncs* address_space_set_hw_funcs(
        const AddressSpaceHwFuncs* hwFuncs) {
    const AddressSpaceHwFuncs* result = sAddressSpaceHwFuncs;
    sAddressSpaceHwFuncs = hwFuncs;
    return result;
}

const struct AddressSpaceHwFuncs* get_address_space_device_hw_funcs(void) {
    return sAddressSpaceHwFuncs;
}

void address_space_set_vm_operations(const QAndroidVmOperations* vmops) {
    sVmOps = vmops;
}

} // extern "C"

namespace android {
namespace emulation {

void goldfish_address_space_set_vm_operations(const QAndroidVmOperations* vmops) {
    sVmOps = vmops;
}

const QAndroidVmOperations* goldfish_address_space_get_vm_operations() {
    return sVmOps;
}

int goldfish_address_space_memory_state_set_load_resources(
    AddressSpaceDeviceLoadResources resources) {
    sAddressSpaceDeviceState->setLoadResources(std::move(resources));
    return 0;
}

int goldfish_address_space_memory_state_load(android::base::Stream *stream) {
    return sAddressSpaceDeviceState->load(stream) ? 0 : 1;
}

int goldfish_address_space_memory_state_save(android::base::Stream *stream) {
    sAddressSpaceDeviceState->save(stream);
    return 0;
}

}  // namespace emulation
}  // namespace android
