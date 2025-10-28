#include "QtLoopTask.h"
#include <QSharedPointer>
#include <QTimer>

// The default timer interval is 1 second
static const int64_t TimerIntervalMs = 1000;

namespace pico {
QtLoopTask::QtLoopTask(NoArgBoolFunc callback, Duration intervalMs)
    : QObject(nullptr),
      mCallbackFunc(callback),
      mIntervalMs(intervalMs),
      mIsRunning(false),
      mTaskInProgress(false) {
    // If the current object belongs to the UI thread and we want the timer
    // object to also belong to the UI thread, we can create the timer directly.
    // However, if we want the timer to run on a new thread, we can use the
    // moveToThread function to move the current object to the new thread. Then,
    // when the new thread is started, we can create the timer, ensuring that it
    // belongs to the new thread, and so the tasks executed by the timer will
    // also run on the new thread
    this->moveToThread(&mExecutionThread);
    connect(&mExecutionThread, &QThread::started, this, &QtLoopTask::initTimer);
    mExecutionThread.start();
}

QtLoopTask::~QtLoopTask() {
    waitForStop();

    mExecutionThread.quit();
    mExecutionThread.wait();
}

void QtLoopTask::initTimer() {
    mSchedulerTimer.reset(new QTimer);
    mSchedulerTimer->setSingleShot(true);
    mSchedulerTimer->setInterval(mIntervalMs > 0 ? mIntervalMs
                                                 : TimerIntervalMs);
    connect(mSchedulerTimer.get(), &QTimer::timeout, this,
            &QtLoopTask::handleEvent);
}

void QtLoopTask::handleEvent() {
    // Set mTaskInProgress to true before callback invocation and automatically
    // set it to false upon exit. This way, we can attempt to release the
    // blocking of other threads and avoid task interruptions.
    mTaskInProgress.store(true);
    QSharedPointer<int> runOnExit(new int, [&](int*) {
        UniqueMutex locker(mSyncMutex);
        mTaskInProgress.store(false);
        mWaitForSignalCV.notify_all();
    });

    // Return false to indicate user's intention for single execution or
    // external invocation of 'start()' to prevent repetitive execution, instead
    // of relying on the default timer's periodic execution
    if (!mCallbackFunc()) {
        mIsRunning.store(false);
        return;
    }

    // Double-check to see if the user has already called 'stop()'
    if (!mIsRunning.load()) {
        return;
    }

    // Execution task on the specific periodic
    mSchedulerTimer->start();
}

void QtLoopTask::start() {
    Q_ASSERT(nullptr != mSchedulerTimer);

    mIsRunning.store(true);
    mSchedulerTimer->start();
}

void QtLoopTask::stop() {
    Q_ASSERT(nullptr != mSchedulerTimer);

    mSchedulerTimer->stop();
    mIsRunning.store(false);
}

void QtLoopTask::waitForStop() {
    Q_ASSERT(nullptr != mSchedulerTimer);

    mSchedulerTimer->stop();
    mIsRunning.store(false);

    // To prevent spurious wakeups without explicit notify notifications, it is
    // necessary to use a while loop to check the condition
    UniqueMutex locker(mSyncMutex);
    while (mTaskInProgress.load()) {
        mWaitForSignalCV.wait(locker);
    }
}

bool QtLoopTask::inFlight() const {
    return mIsRunning.load();
}
}  // namespace pico
