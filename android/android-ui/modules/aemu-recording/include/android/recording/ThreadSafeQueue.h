// Copyright 2025 ByteDance Ltd.
//
// This software is licensed under the terms of the GNU General Public
// License version 2, as published by the Free Software Foundation, and
// may be copied, distributed, and modified under those terms.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.

#pragma once

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <vector>

namespace android::recording {

template <typename T>
class ThreadSafeQueue {
public:
    ThreadSafeQueue() : mInterrupted(false), mCompleted(false) {}
    struct Result {
        bool mStopped;
        std::vector<T> mItems;
    };
    void pushBack(T&& t) {
        std::lock_guard<std::mutex> lock(mQueueLock);
        mItems.push_back(std::move(t));
        mCvAwakeConsumer.notify_one();
    }
    bool pushBack(const T& t) = delete;
    bool pushBack(T& t) = delete;

    Result popAll() {
        std::unique_lock<std::mutex> lock(mQueueLock);
        // wait until stpooed or queue has item
        mCvAwakeConsumer.wait(lock, [this]() -> bool {
            return mInterrupted || mCompleted || !mItems.empty();
        });
        Result result;
        result.mStopped = mInterrupted || mCompleted;
        if (mInterrupted) {
            return result;
        }
        result.mItems.reserve(mItems.size());
        while (!mItems.empty()) {
            result.mItems.push_back(std::move(mItems.front()));
            mItems.pop_front();
        }
        return result;
    }

    void senderCompleted() {
        {
            std::lock_guard<std::mutex> lock(mQueueLock);
            mCompleted = true;
        }
        mCvAwakeConsumer.notify_all();
    }

    size_t nItems() const {
        std::lock_guard<std::mutex> lock(mQueueLock);
        return mItems.size();
    }

    std::vector<T> flushQueue(bool concurrently = true) {
        if (concurrently) {
            std::lock_guard<std::mutex> lock(mQueueLock);
            return flushQueueImpl();
        }
        return flushQueueImpl();
    }

private:
    std::vector<T> flushQueueImpl() {
        std::vector<T> left_over;
        left_over.reserve(mItems.size());
        while (!mItems.empty()) {
            left_over.emplace_back(std::move(mItems.front()));
            mItems.pop_front();
        }
        return left_over;
    }
    std::deque<T> mItems;
    mutable std::mutex mQueueLock;
    std::condition_variable mCvAwakeConsumer;
    bool mInterrupted;
    bool mCompleted;
};

}  // end of namespace android::recording
