#ifndef __QTLOOPTASK_H__
#define __QTLOOPTASK_H__

#include <QObject>             // For signals and slots
#include <QScopedPointer>      // Automatic memory management
#include <QThread>             // For thread operations
#include <atomic>              // Protected shared data
#include <condition_variable>  // For synchronization mechanism
#include <cstdint>             // For int32_t, int_64_t ...
#include <functional>          // For functional
#include <mutex>               // For resource lock

class QTimer;

namespace pico {
class QtLoopTask : public QObject {
    Q_OBJECT

private:
    using MutexType = std::mutex;
    using UniqueMutex = std::unique_lock<MutexType>;
    using NoArgVoidFunc = std::function<void()>;

public:
    using Duration = int64_t;
    using NoArgBoolFunc = std::function<bool()>;

    // @brief Used for periodically executing a user registration callback
    // @param NoArgBoolFunc: when no periodic execution or autonomous timing
    // control is needed, the callback can return false. Otherwise, the task
    // will execute periodically until stop() is called.
    // @param intervalMs: unit is milliseconds
    // @return void
    explicit QtLoopTask(NoArgBoolFunc callback, Duration intervalMs);
    ~QtLoopTask();

    // @brief Check the execution status of the current task
    // @param void
    // @return bool true is running, false is stopped
    bool inFlight() const;

public slots:
    // @brief Initiate task execution and recommend utilizing the signal-slot
    // mechanism for triggering
    // @param void
    // @return void
    void start();

    // @brief Asynchronously stop a running task
    // @param void
    // @return void
    void stop();

private:
    // Create one timer in new thread and then run periodic task
    void initTimer();

    // It will execute a user-defined callback, which has the type
    // std::function<bool()>. If the callback returns false, timer will stop
    // executing the task until 'start()' is called again. Otherwise, the
    // timer will periodically execute the task
    void handleEvent();

    // When object is being destructed, it is possible that task is still
    // running. This function ensures that task is completed before exiting
    void waitForStop();

private:
    const NoArgBoolFunc mCallbackFunc;

    // Should be greater than 0; otherwise, set it to 1 second
    Duration mIntervalMs;

    QThread mExecutionThread;
    QScopedPointer<QTimer> mSchedulerTimer;

    // Flag indicating whether the task is in progress
    std::atomic<bool> mIsRunning;

    // Used for exit flag of conditional variable
    std::atomic<bool> mTaskInProgress;

    // Protect shared data resources and notify the main thread when a
    // sub-thread task is completed for inter-thread synchronization
    MutexType mSyncMutex;
    std::condition_variable mWaitForSignalCV;
};

}  // namespace pico

#endif  // !__QTLOOPTASK_H__
