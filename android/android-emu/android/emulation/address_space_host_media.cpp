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

#include "host-common/address_space_host_media.h"
#include "host-common/vm_operations.h"
#include "aemu/base/AlignedBuf.h"
#include <assert.h>

#define AS_DEVICE_DEBUG 0

#if AS_DEVICE_DEBUG
#define AS_DEVICE_DPRINT(fmt,...) fprintf(stderr, "%s:%d " fmt "\n", __func__, __LINE__, ##__VA_ARGS__);
#else
#define AS_DEVICE_DPRINT(fmt,...)
#endif

namespace android {
namespace emulation {

enum class DecoderType : uint8_t {
    Vpx = 0,
    H264 = 1,
    Hevc = 2,
    MvHevc = 3,
};

AddressSpaceHostMediaContext::AddressSpaceHostMediaContext(
    const struct AddressSpaceCreateInfo& create, const address_space_device_control_ops* ops)
    : mControlOps(ops) {
    // The memory is allocated in the snapshot load if called from a snapshot load().
    if (!create.fromSnapshot) {
        mGuestAddr = create.physAddr;
        allocatePages(create.physAddr, kNumPages);
    }
    mWorkerThread.reset(new std::thread([this]() { workerThread(); }));
}

AddressSpaceHostMediaContext::~AddressSpaceHostMediaContext() {
    {
        std::lock_guard<std::mutex> lock(mQueueLock);
        mRunning = false;
        mQueueCv.notify_all();
    }
    if (mWorkerThread && mWorkerThread->joinable()) {
        mWorkerThread->join();
    }
    deallocatePages(mGuestAddr, kNumPages);
}

void AddressSpaceHostMediaContext::perform(AddressSpaceDevicePingInfo *info) {
    handleMediaRequest(info);
}

AddressSpaceDeviceType AddressSpaceHostMediaContext::getDeviceType() const {
    return AddressSpaceDeviceType::Media;
}

void AddressSpaceHostMediaContext::save(base::Stream* stream) const {
    AS_DEVICE_DPRINT("Saving Host Media snapshot");
    stream->putBe64(mGuestAddr);
    int numActiveDecoders = 0;
    if (mVpxDecoder != nullptr) {
        ++ numActiveDecoders;
    }
    if (mH264Decoder != nullptr) {
        ++ numActiveDecoders;
    }
    if (mHevcDecoder != nullptr) {
        ++ numActiveDecoders;
    }
    if (mMvHevcDecoder != nullptr) {
        ++ numActiveDecoders;
    }

    stream->putBe32(numActiveDecoders);
    if (mVpxDecoder != nullptr) {
        AS_DEVICE_DPRINT("Saving VpxDecoder snapshot");
        stream->putBe32((uint32_t)DecoderType::Vpx);
        mVpxDecoder->save(stream);
    }
    if (mH264Decoder != nullptr) {
        AS_DEVICE_DPRINT("Saving H264Decoder snapshot");
        stream->putBe32((uint32_t)DecoderType::H264);
        mH264Decoder->save(stream);
    }
    if (mHevcDecoder != nullptr) {
        AS_DEVICE_DPRINT("Saving HevcDecoder snapshot");
        stream->putBe32((uint32_t)DecoderType::Hevc);
        mHevcDecoder->save(stream);
    }
    if (mMvHevcDecoder != nullptr) {
        AS_DEVICE_DPRINT("Saving MvHevcDecoder snapshot");
        stream->putBe32((uint32_t)DecoderType::MvHevc);
        mMvHevcDecoder->save(stream);
    }
}

bool AddressSpaceHostMediaContext::load(base::Stream* stream) {
    deallocatePages(mGuestAddr, kNumPages);
    AS_DEVICE_DPRINT("Loading Host Media snapshot");
    mGuestAddr = stream->getBe64();
    allocatePages(mGuestAddr, kNumPages);

    int numActiveDecoders = stream->getBe32();
    for (int i = 0; i < numActiveDecoders; ++i) {
        DecoderType t = (DecoderType)stream->getBe32();
        switch (t) {
        case DecoderType::Vpx:
            AS_DEVICE_DPRINT("Loading VpxDecoder snapshot");
            mVpxDecoder.reset(MediaVpxDecoder::create());
            mVpxDecoder->load(stream);
            break;
        case DecoderType::H264:
            AS_DEVICE_DPRINT("Loading H264Decoder snapshot");
            mH264Decoder.reset(MediaH264Decoder::create());
            mH264Decoder->load(stream);
            break;
        case DecoderType::Hevc:
            AS_DEVICE_DPRINT("Loading HevcDecoder snapshot");
            mHevcDecoder.reset(MediaHevcDecoder::create());
            mHevcDecoder->load(stream);
            break;
        case DecoderType::MvHevc:
            AS_DEVICE_DPRINT("Loading MvHevcDecoder snapshot");
            mMvHevcDecoder.reset(MediaMvHevcDecoder::create());
            if (!mMvHevcDecoder->load(stream)) {
                return false;
            }
            break;
        default:
            break;
        }
    }
    return true;
}

void AddressSpaceHostMediaContext::allocatePages(uint64_t phys_addr, int num_pages) {
    mHostBuffer = android::aligned_buf_alloc(kAlignment, num_pages * kPageSize);
    mControlOps->add_memory_mapping(
        phys_addr, mHostBuffer, num_pages * kPageSize);
    AS_DEVICE_DPRINT("Allocating host memory for media context: guest_addr 0x%" PRIx64 ", 0x%" PRIx64,
                     (uint64_t)phys_addr, (uint64_t)mHostBuffer);
}

void AddressSpaceHostMediaContext::deallocatePages(uint64_t phys_addr,
                                                   int num_pages) {
    if (mHostBuffer == nullptr) {
        return;
    }

    mControlOps->remove_memory_mapping(phys_addr, mHostBuffer,
                                       num_pages * kPageSize);
    android::aligned_buf_free(mHostBuffer);
    mHostBuffer = nullptr;
    AS_DEVICE_DPRINT(
            "De-Allocating host memory for media context: guest_addr 0x%" PRIx64
            ", 0x%" PRIx64,
            (uint64_t)phys_addr, (uint64_t)mHostBuffer);
}

// static
MediaCodecType AddressSpaceHostMediaContext::getMediaCodecType(uint64_t metadata) {
    // Metadata has the following structure:
    // - Upper 8 bits has the codec type (MediaCodecType)
    // - Lower 56 bits has metadata specifically for that codec
    //
    // We need to hand the data off to the right codec depending on which
    // codec type we get.
    uint8_t ret = (uint8_t)(metadata >> (64 - 8));
    return ret > static_cast<uint8_t>(MediaCodecType::Max) ?
            MediaCodecType::Max : (MediaCodecType)ret;
}

// static
MediaOperation AddressSpaceHostMediaContext::getMediaOperation(uint64_t metadata) {
    // Metadata has the following structure:
    // - Upper 8 bits has the codec type (MediaCodecType)
    // - Lower 56 bits has metadata specifically for that codec
    //
    // We need to hand the data off to the right codec depending on which
    // codec type we get.
    uint8_t ret = (uint8_t)(metadata & 0xFF);
    return ret > static_cast<uint8_t>(MediaOperation::Max) ?
            MediaOperation::Max : (MediaOperation)ret;
}

static uint64_t getAddrSlot(uint64_t metadata) {
    uint64_t ret = metadata << 8;  // get rid of typecode
    ret = ret >> 16;               // get rid of opcode
    return ret;
}
void AddressSpaceHostMediaContext::workerThread() {
    while (mRunning) {
        MediaRequest req;
        {
            std::unique_lock<std::mutex> lock(mQueueLock);
            mQueueCv.wait(lock, [this] { return !mRequestQueue.empty() || !mRunning; });
            if (!mRunning) break;
            req = mRequestQueue.front();
            mRequestQueue.pop();
        }
        volatile uint64_t *statusPtr = (volatile uint64_t *)(req.ptr + kStatusOffset);
        // Do not let emulator crash if status is not kInvalidStatus.
        // assert(*statusPtr == kInvalidStatus);
        if (*statusPtr != kInvalidStatus) {
            fprintf(stderr, "[ERR] %s:%d MediaRequest with status != kInvalidStatus\n", __func__, __LINE__);
        }
        {
            switch (req.type) {
                case MediaCodecType::VP8Codec:
                case MediaCodecType::VP9Codec:
                    if (!mVpxDecoder) {
                        mVpxDecoder.reset(MediaVpxDecoder::create());
                    }
                    mVpxDecoder->handlePing(req.type, req.op, req.ptr);
                    break;
                case MediaCodecType::H264Codec:
                    if (!mH264Decoder) {
                        mH264Decoder.reset(MediaH264Decoder::create());
                    }
                    mH264Decoder->handlePing(req.type, req.op, req.ptr);
                    break;
                case MediaCodecType::HevcCodec:
                    if (!mHevcDecoder) {
                        mHevcDecoder.reset(MediaHevcDecoder::create());
                    }
                    mHevcDecoder->handlePing(req.type, req.op, req.ptr);
                    break;
                case MediaCodecType::MvHevcCodec:
                    if (!mMvHevcDecoder) {
                        mMvHevcDecoder.reset(MediaMvHevcDecoder::create());
                    }
                    mMvHevcDecoder->handlePing(req.type, req.op, req.ptr);
                    break;
                default:
                    break;
            }
            *statusPtr = kValidStatus;
        }
    }
}

void AddressSpaceHostMediaContext::handleMediaRequest(AddressSpaceDevicePingInfo *info) {
    auto codecType = getMediaCodecType(info->metadata);
    auto op = getMediaOperation(info->metadata);
    auto slot = getAddrSlot(info->metadata);
    uint64_t offSetAddr = slot << 20;

    AS_DEVICE_DPRINT("Got media request (type=%u, op=%u, slot=%lld)",
                     static_cast<uint8_t>(codecType), static_cast<uint8_t>(op),
                     (long long)(getAddrSlot(info->metadata)));

    uint8_t* ptr = (uint8_t*)(mControlOps->get_host_ptr(info->phys_addr)) + offSetAddr;

    std::lock_guard<std::mutex> lock(mQueueLock);
    mRequestQueue.push({codecType, op, ptr});
    mQueueCv.notify_one();
}

}  // namespace emulation
}  // namespace android
