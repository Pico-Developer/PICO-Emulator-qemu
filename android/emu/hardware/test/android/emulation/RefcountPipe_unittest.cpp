// Copyright (C) 2018 The Android Open Source Project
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

#include "host-common/RefcountPipe.h"
#include "aemu/base/async/ThreadLooper.h"
#include "aemu/base/files/MemStream.h"
#include "android/base/system/System.h"
#include "android/base/testing/TestEvent.h"
#include "android/base/testing/TestLooper.h"
#include "host-common/VmLock.h"
#include "host-common/android_pipe_device.h"
#include "host-common/HostGoldfishPipe.h"
#include "android/emulation/testing/TestVmLock.h"
#include "host-common/refcount-pipe.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

namespace android {

class RefcountPipeTest : public ::testing::Test {
protected:
    void SetUp() override {
        AndroidPipe::Service::resetAll();
        mDevice = HostGoldfishPipeDevice::get();
        mLooper = std::unique_ptr<base::TestLooper>(new base::TestLooper());
        AndroidPipe::initThreadingForTest(TestVmLock::getInstance(),
                                          mLooper.get());
    }

    void TearDown() override {
        android::emulation::registerOnLastRefCallback({});
        AndroidPipe::Service::resetAll();
        // mDevice is singleton, no need to tear down
        // Reset initThreading to avoid using our looper.
        AndroidPipe::initThreading(TestVmLock::getInstance());
        mLooper.reset();
    }

    HostGoldfishPipeDevice* mDevice = nullptr;
    std::unique_ptr<base::TestLooper> mLooper;
};

// Test closing of the refcount pipe will trigger the callback and the handle is
// passed down.
TEST_F(RefcountPipeTest, CB_HANDLE) {
    android_init_refcount_pipe();
    auto pipe = mDevice->connect("refcount");
    const uint32_t kCBHandle = 100;
    uint32_t expectedCBHandle = 0;

    auto onClose = [&](uint32_t handle) { expectedCBHandle = handle; };
    android::emulation::registerOnLastRefCallback(onClose);
    mDevice->write(pipe, &kCBHandle, sizeof(kCBHandle));
    EXPECT_EQ(0, expectedCBHandle);
    mDevice->close(pipe);
    EXPECT_EQ(kCBHandle, expectedCBHandle);
}

TEST_F(RefcountPipeTest, CB_HANDLES) {
    android_init_refcount_pipe();
    auto pipe = mDevice->connect("refcount");
    const uint32_t kLeftHandle = 100;
    const uint32_t kRightHandle = 200;
    std::vector<uint32_t> closedHandles;

    auto onClose = [&](uint32_t handle) { closedHandles.push_back(handle); };
    android::emulation::registerOnLastRefCallback(onClose);

    mDevice->write(pipe, &kLeftHandle, sizeof(kLeftHandle));
    mDevice->write(pipe, &kRightHandle, sizeof(kRightHandle));
    EXPECT_TRUE(closedHandles.empty());

    mDevice->close(pipe);
    EXPECT_THAT(closedHandles,
                ::testing::UnorderedElementsAre(kLeftHandle, kRightHandle));
}

TEST_F(RefcountPipeTest, CB_HANDLE_DUPLICATE_IS_RELEASED_ONCE) {
    android_init_refcount_pipe();
    auto pipe = mDevice->connect("refcount");
    const uint32_t kCBHandle = 100;
    std::vector<uint32_t> closedHandles;

    auto onClose = [&](uint32_t handle) { closedHandles.push_back(handle); };
    android::emulation::registerOnLastRefCallback(onClose);

    mDevice->write(pipe, &kCBHandle, sizeof(kCBHandle));
    mDevice->write(pipe, &kCBHandle, sizeof(kCBHandle));
    mDevice->close(pipe);

    EXPECT_THAT(closedHandles, ::testing::ElementsAre(kCBHandle));
}

TEST_F(RefcountPipeTest, CB_HANDLE_SPLIT_ACROSS_WRITES) {
    android_init_refcount_pipe();
    auto pipe = mDevice->connect("refcount");
    const uint32_t kCBHandle = 0x01020304;
    const uint8_t* bytes = reinterpret_cast<const uint8_t*>(&kCBHandle);
    std::vector<uint32_t> closedHandles;

    auto onClose = [&](uint32_t handle) { closedHandles.push_back(handle); };
    android::emulation::registerOnLastRefCallback(onClose);

    EXPECT_EQ(2, mDevice->write(pipe, bytes, 2));
    EXPECT_EQ(2, mDevice->write(pipe, bytes + 2, 2));
    mDevice->close(pipe);

    EXPECT_THAT(closedHandles, ::testing::ElementsAre(kCBHandle));
}

TEST_F(RefcountPipeTest, CB_HANDLE_SPLIT_ACROSS_BUFFERS) {
    const uint32_t kFirstHandle = 100;
    const uint32_t kSecondHandle = 200;
    const uint32_t handles[] = {kFirstHandle, kSecondHandle};
    const uint8_t* bytes =
            reinterpret_cast<const uint8_t*>(handles);
    std::vector<uint32_t> closedHandles;

    auto onClose = [&](uint32_t handle) {
        closedHandles.push_back(handle);
    };
    android::emulation::registerOnLastRefCallback(onClose);

    emulation::RefcountPipe::Service service;
    auto* pipe = new emulation::RefcountPipe(nullptr, &service);
    AndroidPipeBuffer buffers[] = {
            {const_cast<uint8_t*>(bytes), 3},
            {const_cast<uint8_t*>(bytes + 3), sizeof(handles) - 3},
    };

    EXPECT_EQ(sizeof(handles),
              pipe->onGuestSend(buffers, 2, nullptr));
    delete pipe;

    EXPECT_THAT(
            closedHandles,
            ::testing::UnorderedElementsAre(kFirstHandle, kSecondHandle));
}

TEST_F(RefcountPipeTest, REJECTS_LEGACY_SINGLE_HANDLE_SNAPSHOT) {
    const uint32_t kCBHandle = 321;
    std::vector<uint32_t> closedHandles;
    base::MemStream stream;
    stream.putBe32(kCBHandle);
    stream.putBe32(0);
    stream.rewind();

    auto onClose = [&](uint32_t handle) { closedHandles.push_back(handle); };
    android::emulation::registerOnLastRefCallback(onClose);

    emulation::RefcountPipe::Service service;
    EXPECT_EQ(nullptr, service.load(nullptr, nullptr, &stream));
    EXPECT_TRUE(closedHandles.empty());
}

TEST_F(RefcountPipeTest, LOADS_SNAPSHOT_WITH_PENDING_HANDLE_BYTES) {
    const uint32_t kLoadedHandle = 321;
    const uint32_t kPendingHandle = 0x01020304;
    std::vector<uint32_t> closedHandles;
    base::MemStream stream;
    uint32_t pendingHandleWord = 0;
    const uint8_t* pendingHandleBytes =
        reinterpret_cast<const uint8_t*>(&kPendingHandle);
    memcpy(&pendingHandleWord, pendingHandleBytes, 2);

    stream.putBe32(0x52434650);  // "RCFP"
    stream.putBe32(1);
    stream.putBe32(1);
    stream.putBe32(kLoadedHandle);
    stream.putBe32(2);
    stream.putBe32(pendingHandleWord);
    stream.putBe32(0);
    stream.rewind();

    auto onClose = [&](uint32_t handle) { closedHandles.push_back(handle); };
    android::emulation::registerOnLastRefCallback(onClose);

    emulation::RefcountPipe::Service service;
    {
        auto* pipe = new emulation::RefcountPipe(nullptr, &service, &stream);
        AndroidPipeBuffer buffer = {
                const_cast<uint8_t*>(pendingHandleBytes + 2), 2};
        EXPECT_EQ(2, pipe->onGuestSend(&buffer, 1, nullptr));
        delete pipe;
    }

    EXPECT_THAT(closedHandles,
                ::testing::ElementsAre(kLoadedHandle, kPendingHandle));
}

TEST_F(RefcountPipeTest, ROUND_TRIPS_SNAPSHOT_WITH_PENDING_HANDLE_BYTES) {
    const uint32_t kLoadedHandle = 321;
    const uint32_t kPendingHandle = 0x01020304;
    const uint8_t* loadedHandleBytes =
        reinterpret_cast<const uint8_t*>(&kLoadedHandle);
    const uint8_t* pendingHandleBytes =
        reinterpret_cast<const uint8_t*>(&kPendingHandle);
    std::vector<uint32_t> closedHandles;
    base::MemStream stream;

    auto onClose = [&](uint32_t handle) { closedHandles.push_back(handle); };
    android::emulation::registerOnLastRefCallback(onClose);

    emulation::RefcountPipe::Service service;
    {
        auto* pipe = new emulation::RefcountPipe(nullptr, &service);
        AndroidPipeBuffer loadedHandleBuffer = {
                const_cast<uint8_t*>(loadedHandleBytes),
                sizeof(kLoadedHandle)};
        AndroidPipeBuffer pendingHandleBuffer = {
                const_cast<uint8_t*>(pendingHandleBytes), 2};

        EXPECT_EQ(sizeof(kLoadedHandle),
                  pipe->onGuestSend(&loadedHandleBuffer, 1, nullptr));
        EXPECT_EQ(2, pipe->onGuestSend(&pendingHandleBuffer, 1, nullptr));
        pipe->onSave(&stream);

        // AndroidPipe appends pendingFlags after the pipe-specific payload.
        stream.putBe32(0);
        delete pipe;
    }

    closedHandles.clear();
    stream.rewind();

    {
        auto* pipe = new emulation::RefcountPipe(nullptr, &service, &stream);
        AndroidPipeBuffer remainingHandleBuffer = {
                const_cast<uint8_t*>(pendingHandleBytes + 2), 2};
        EXPECT_EQ(2, pipe->onGuestSend(&remainingHandleBuffer, 1, nullptr));
        delete pipe;
    }

    EXPECT_THAT(closedHandles,
                ::testing::ElementsAre(kLoadedHandle, kPendingHandle));
}

TEST_F(RefcountPipeTest, ROUND_TRIPS_SNAPSHOT_WITH_MULTIPLE_HANDLES) {
    const uint32_t kLeftHandle = 100;
    const uint32_t kRightHandle = 200;
    std::vector<uint32_t> closedHandles;
    base::MemStream stream;

    auto onClose = [&](uint32_t handle) { closedHandles.push_back(handle); };
    android::emulation::registerOnLastRefCallback(onClose);

    emulation::RefcountPipe::Service service;
    {
        auto* pipe = new emulation::RefcountPipe(nullptr, &service);
        const uint8_t* leftHandleBytes =
                reinterpret_cast<const uint8_t*>(&kLeftHandle);
        const uint8_t* rightHandleBytes =
                reinterpret_cast<const uint8_t*>(&kRightHandle);
        AndroidPipeBuffer leftBuffer = {
                const_cast<uint8_t*>(leftHandleBytes), sizeof(kLeftHandle)};
        AndroidPipeBuffer rightBuffer = {
                const_cast<uint8_t*>(rightHandleBytes), sizeof(kRightHandle)};

        EXPECT_EQ(sizeof(kLeftHandle),
                  pipe->onGuestSend(&leftBuffer, 1, nullptr));
        EXPECT_EQ(sizeof(kRightHandle),
                  pipe->onGuestSend(&rightBuffer, 1, nullptr));
        pipe->onSave(&stream);

        // AndroidPipe appends pendingFlags after the pipe-specific payload.
        stream.putBe32(0);
        delete pipe;
    }

    closedHandles.clear();
    stream.rewind();

    {
        auto* pipe = new emulation::RefcountPipe(nullptr, &service, &stream);
        delete pipe;
    }

    EXPECT_THAT(closedHandles,
                ::testing::ElementsAre(kLeftHandle, kRightHandle));
}

TEST_F(RefcountPipeTest, REJECTS_ZERO_HANDLE) {
    uint32_t zeroHandle = 0;
    emulation::RefcountPipe::Service service;
    auto* pipe = new emulation::RefcountPipe(nullptr, &service);
    AndroidPipeBuffer buffer = {
            reinterpret_cast<uint8_t*>(&zeroHandle), sizeof(zeroHandle)};

    EXPECT_EQ(PIPE_ERROR_INVAL, pipe->onGuestSend(&buffer, 1, nullptr));
    delete pipe;
}

TEST_F(RefcountPipeTest, REJECTS_THIRD_UNIQUE_HANDLE) {
    uint32_t handles[] = {100, 200, 300};
    emulation::RefcountPipe::Service service;
    auto* pipe = new emulation::RefcountPipe(nullptr, &service);

    for (size_t i = 0; i < 2; ++i) {
        AndroidPipeBuffer buffer = {
                reinterpret_cast<uint8_t*>(&handles[i]),
                sizeof(handles[i])};
        EXPECT_EQ(sizeof(handles[i]),
                  pipe->onGuestSend(&buffer, 1, nullptr));
    }

    AndroidPipeBuffer buffer = {
            reinterpret_cast<uint8_t*>(&handles[2]),
            sizeof(handles[2])};
    EXPECT_EQ(PIPE_ERROR_INVAL, pipe->onGuestSend(&buffer, 1, nullptr));
    delete pipe;
}

}  // namespace android
