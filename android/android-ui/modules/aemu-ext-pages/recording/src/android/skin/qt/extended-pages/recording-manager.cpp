#include "android/skin/qt/extended-pages/recording-manager.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QFile>
#include <QImage>
#include <QTemporaryFile>
#include <QThread>

#include "android/avd/info.h"
#include "android/console.h"
#include "android/hw-sensors.h"
#include "android/recording/screen-recorder-constants.h"
#include "android/utils/debug.h"
#include "host-common/screen-recorder.h"

#define TAG "recording-manager"

struct RecordingManager::CallbackContext {
    RecordingManager* manager;
    unsigned long long sessionId;

    // 从 opaque 取出管理对象和录制编号，再将后端通知交给 Qt 主线程。
    static void recordingCallback(void* opaque, RecordingStatus status);
};

namespace {
bool fail(QString* error, const QString& message) {
    dwarning("%s %s rejected: %s", TAG, __func__, qPrintable(message));
    if (error) *error = message;
    return false;
}
}  // namespace

RecordingManager& RecordingManager::instance() {
    // 所有入口均在 Qt 主线程使用单例，生命周期由应用持有。
    static auto* manager = new RecordingManager;
    Q_ASSERT(QThread::currentThread() == manager->thread());
    return *manager;
}

RecordingManager::RecordingManager()
    : QObject(QCoreApplication::instance()),
      mRecordAgent(getConsoleAgents()->record) {
    dinfo("%s %s initialized", TAG, __func__);
    connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit,
            this, &RecordingManager::shutdown);
}

RecordingManager::~RecordingManager() {
    shutdown();
}

void RecordingManager::shutdown() {
    if (mShuttingDown) {
        dinfo("%s %s ignored: already shutting down", TAG, __func__);
        return;
    }
    dinfo("%s %s begin: sessionId=%llu, state=%s, uiOperation=%s", TAG, __func__,
          mSessionId, stateToString(mState),
          uiOperationToString(mUiOperation));
    mShuttingDown = true;
    if (mCallback) {
        // 先解除回调并等待线程，再释放 opaque，不能结束其他入口的录屏。
        dinfo("%s %s waiting for owned recorder: sessionId=%llu", TAG, __func__,
              mCallback->sessionId);
        const bool stopped = mRecordAgent->stopRecordingForOwner(mCallback.get());
        dinfo("%s %s owner cleanup returned: stopped=%d", TAG, __func__, stopped);
        mCallback.reset();
    }
    const auto backendState = mRecordAgent->getRecorderState().state;
    if (backendState == RECORDER_STOPPED) {
        QFile temporaryFile(temporaryFilePath());
        const bool existed = temporaryFile.exists();
        const bool removed = temporaryFile.remove();
        if (existed && !removed) {
            dwarning("%s %s temporary file cleanup failed: path=%s, error=%s", TAG, __func__,
                     qPrintable(temporaryFile.fileName()),
                     qPrintable(temporaryFile.errorString()));
        } else {
            dinfo("%s %s temporary file cleanup: path=%s, existed=%d, removed=%d", TAG, __func__,
                  qPrintable(temporaryFile.fileName()), existed, removed);
        }
    } else {
        dinfo("%s %s temporary file cleanup skipped: backendState=%d", TAG, __func__,
              static_cast<int>(backendState));
    }
    dinfo("%s %s complete: sessionId=%llu", TAG, __func__,
          mSessionId);
}

QString RecordingManager::temporaryFilePath() {
    const char* content =
            avdInfo_getContentPath(getConsoleAgents()->settings->avdInfo());
    return content ? QDir(QString::fromUtf8(content)).absoluteFilePath(
                             QString("tmp.%1").arg(kContainerFormat))
                   : QString();
}

const char* RecordingManager::containerFormat() {
    return kContainerFormat;
}

int RecordingManager::frameRate() {
    return kFPS;
}

QString RecordingManager::lastRecordingFilePath() const {
    const QFileInfo file(mLastRecordingFilePath);
    if (file.isFile() && file.size() > 0) {
        return mLastRecordingFilePath;
    }
    return {};
}

void RecordingManager::setCaptureCursor(bool enabled) {
    Q_ASSERT(QThread::currentThread() == thread());
    if (mCaptureCursor == enabled) {
        return;
    }
    dinfo("%s %s enabled=%d", TAG, __func__, enabled);
    mCaptureCursor = enabled;
    emit captureCursorChanged(enabled);
}

void RecordingManager::setCenterCrop(bool enabled) {
    Q_ASSERT(QThread::currentThread() == thread());
    if (mCenterCrop == enabled) {
        return;
    }
    dinfo("%s %s enabled=%d", TAG, __func__, enabled);
    mCenterCrop = enabled;
    emit centerCropChanged(enabled);
}

bool RecordingManager::isBusy() const {
    // 主线程串行准入：录制、播放、导出共用一个粗粒度互斥范围。
    if (mState != State::Idle || mUiOperation != UiOperation::None) {
        dinfo("%s %s busy: sessionId=%llu, state=%s, uiOperation=%s", TAG, __func__,
               mSessionId, stateToString(mState),
               uiOperationToString(mUiOperation));
        return true;
    }
    const auto backendState = mRecordAgent->getRecorderState().state;
    if (backendState != RECORDER_STOPPED) {
        dinfo("%s %s busy: backendState=%d", TAG, __func__, static_cast<int>(backendState));
        return true;
    }
    return false;
}

bool RecordingManager::beginUiOperation(UiOperation operation, QString* error) {
    Q_ASSERT(QThread::currentThread() == thread());
    dinfo("%s %s requested: operation=%s, state=%s, current=%s, shuttingDown=%d", TAG, __func__,
          uiOperationToString(operation), stateToString(mState),
          uiOperationToString(mUiOperation), mShuttingDown);
    if (mShuttingDown || operation == UiOperation::None)
        return fail(error, "Recording unavailable");
    if (isBusy())
        return fail(error, "Recorder is busy");

    mUiOperation = operation;
    return true;
}

void RecordingManager::endUiOperation(UiOperation operation) {
    Q_ASSERT(QThread::currentThread() == thread());
    if (mUiOperation == operation) {
        dinfo("%s %s ended: operation=%s", TAG, __func__, uiOperationToString(operation));
        mUiOperation = UiOperation::None;
    } else {
        dinfo("%s %s ignored: operation=%s, current=%s", TAG, __func__,
               uiOperationToString(operation), uiOperationToString(mUiOperation));
    }
}

bool RecordingManager::resolveFilePath(Source source, const QString& requestedFilePath,
                                       QString* path, QString* error) {
    QString target = requestedFilePath;
    if (source == Source::Ui || target.isEmpty()) {
        *path = temporaryFilePath();
        return !path->isEmpty() || fail(error, "Recording directory unavailable");
    }
    if (target.trimmed().isEmpty() || target.contains(QChar(0)) ||
        !QDir::isAbsolutePath(target) || !target.endsWith(".mp4")) {
        return fail(error, "Recording path must be an absolute lowercase .mp4 path");
    }
    const QFileInfo file(target);
    if (file.isDir() || (file.exists() && !file.isWritable())) {
        return fail(error, "Recording target is not a writable file");
    }
    const QDir directory = file.absoluteDir();
    QTemporaryFile probe(directory.filePath("XXXXXX"));
    if (!directory.exists() || !probe.open()) {
        return fail(error, "Recording parent directory must exist and be writable");
    }
    *path = file.absoluteFilePath();
    return true;
}

bool RecordingManager::prepareCursorImages() {
    if (mCursorNormalRgba.isNull() || mCursorPressedRgba.isNull()) {
        QImage normal(":/pico-dark/normal_arrow");
        QImage pressed(":/pico-dark/pressed_arrow");
        if (normal.isNull() || pressed.isNull()) {
            dwarning("%s %s load failed: normalValid=%d, pressedValid=%d", TAG, __func__,
                     !normal.isNull(), !pressed.isNull());
            return false;
        }
        mCursorNormalRgba = normal.scaled(normal.size() * 2, Qt::KeepAspectRatio,
                Qt::SmoothTransformation).convertToFormat(QImage::Format_RGBA8888);
        mCursorPressedRgba = pressed.scaled(pressed.size() * 2, Qt::KeepAspectRatio,
                Qt::SmoothTransformation).convertToFormat(QImage::Format_RGBA8888);
    }
    const auto image = [](const QImage& img) {
        ScreenRecorderCursorImage out{};
        out.rgba = img.constBits();
        out.width = img.width();
        out.height = img.height();
        out.strideBytes = img.bytesPerLine();
        out.hotspotX = img.width() / 2;
        out.hotspotY = img.height() / 2;
        return out;
    };
    const auto normalImage = image(mCursorNormalRgba);
    const auto pressedImage = image(mCursorPressedRgba);
    const bool accepted = mRecordAgent->setCursorImages(&normalImage, &pressedImage);
    return accepted;
}

bool RecordingManager::startRecording(Source source, const QString& requestedFilePath,
                                      QString* error,
                                      std::optional<bool> centerCrop,
                                      std::optional<bool> captureCursor) {
    Q_ASSERT(QThread::currentThread() == thread());
    // 入口确定本次编号，受理后交给 Manager 和回调，整个录制过程不再递增。
    const unsigned long long sessionId = mSessionId + 1;
    dinfo("%s %s requested: source=%s, requestedPath=%s, "
          "sessionId=%llu, current state=%s, uiOperation=%s, shuttingDown=%d",
          TAG, __func__, sourceToString(source), qPrintable(requestedFilePath),
          sessionId, stateToString(mState),
          uiOperationToString(mUiOperation), mShuttingDown);
    if (mShuttingDown) {
        return fail(error, "Recording unavailable");
    }
    if (isBusy()) {
        return fail(error, "Recorder is busy");
    }
    QString recordingFilePath;
    if (!resolveFilePath(source, requestedFilePath, &recordingFilePath, error))
        return false;
    if (centerCrop.has_value()) {
        setCenterCrop(*centerCrop);
    }
    if (captureCursor.has_value()) {
        setCaptureCursor(*captureCursor);
    }
    dinfo("%s %s recording file path=%s", TAG, __func__, qPrintable(recordingFilePath));
    if (mCaptureCursor && !prepareCursorImages()) {
        // 沿用页面原有行为：光标图片设置失败只记录错误，继续录屏。
        dwarning("%s %s cursor setup failed; continuing recording", TAG, __func__);
    }
    // 上一会话可能仍有超时线程回调，解除后才允许回收上下文。
    if (mCallback) {
        dinfo("%s %s previous callback cleanup begin: previousSessionId=%llu", TAG, __func__,
              mCallback->sessionId);
        const bool stopped = mRecordAgent->stopRecordingForOwner(mCallback.get());
        dinfo("%s %s previous callback cleanup complete: previousSessionId=%llu, stopped=%d", TAG, __func__,
              mCallback->sessionId, stopped);
    }
    // 请求被拒绝时保留当前会话编号，避免正在录制的回调失效。
    mSessionId = sessionId;
    mCallback.reset(new CallbackContext{this, sessionId});
    mSource = source;
    mFilePath = recordingFilePath;
    if (source == Source::Command)
        mLastCommandResult = {};

    // 先标记为正在启动，再通知页面，防止页面处理通知时又开始播放或录制。
    setState(State::Starting);
    if (recordingFilePath == temporaryFilePath()) {
        mLastUiResult = {};
        emit uiRecordingPreparing();
    }

    RecordingInfo info{};
    const QByteArray filename = recordingFilePath.toUtf8();
    info.fileName = filename.constData();
    info.cb = &CallbackContext::recordingCallback;
    info.opaque = mCallback.get();
    info.captureCursor = mCaptureCursor;
    info.centerCrop = mCenterCrop;
    if (android_foldable_is_pixel_fold() && android_foldable_is_folded()) {
        info.displayId = android_foldable_pixel_fold_second_display_id();
    }
    dinfo("%s %s backend call: path=%s, centerCrop=%d, "
          "captureCursor=%d, requestedSize=%ux%u", TAG, __func__,
          info.fileName, info.centerCrop, info.captureCursor,
          info.width, info.height);
    const bool accepted = mRecordAgent->startRecordingAsync(&info);
    if (!accepted) {
        dwarning("%s %s backend returned: accepted=%d", TAG, __func__, accepted);
        handleStatus(sessionId, RECORD_START_FAILED);
        return fail(error, "Unable to start recorder");
    }
    return true;
}

bool RecordingManager::stopRecording(QString* error) {
    dinfo("%s %s requested: sessionId=%llu, source=%s, current state=%s", TAG, __func__,
          mSessionId, sourceToString(mSource), stateToString(mState));
    if (mState == State::Stopping) 
        return fail(error, "Recording stop is in progress");
    
    if (mState != State::Recording && mState != State::Starting) {
        return fail(error, "No recording session");
    }
    const bool accepted = mRecordAgent->stopRecordingAsync();

    if (!accepted) {
        dwarning("%s %s backend returned: accepted=%d", TAG, __func__, accepted);
        return fail(error, "Unable to stop recorder");
    }
    setState(State::Stopping);
    return true;
}

void RecordingManager::setState(State state) {
    if (mState == state) return;
    dinfo("%s %s changed: sessionId=%llu, source=%s, %s -> %s", TAG, __func__,
          mSessionId, sourceToString(mSource),
          stateToString(mState), stateToString(state));
    mState = state;
    emit stateChanged(state);
}

const char* RecordingManager::stateToString(State state) {
    switch (state) {
        case State::Idle: return "Idle";
        case State::Starting: return "Starting";
        case State::Recording: return "Recording";
        case State::Stopping: return "Stopping";
    }
    return "UNKNOWN";
}

const char* RecordingManager::sourceToString(Source source) {
    switch (source) {
        case Source::Ui: return "Ui";
        case Source::Command: return "Command";
    }
    return "UNKNOWN";
}

const char* RecordingManager::uiOperationToString(UiOperation operation) {
    switch (operation) {
        case UiOperation::None: return "None";
        case UiOperation::Playback: return "Playback";
        case UiOperation::Export: return "Export";
    }
    return "UNKNOWN";
}

const char* RecordingManager::recordingStatusToString(int status) {
    switch (status) {
        case RECORD_START_INITIATED: return "RECORD_START_INITIATED";
        case RECORD_STARTED: return "RECORD_STARTED";
        case RECORD_START_FAILED: return "RECORD_START_FAILED";
        case RECORD_STOP_INITIATED: return "RECORD_STOP_INITIATED";
        case RECORD_STOPPED: return "RECORD_STOPPED";
        case RECORD_STOP_FAILED: return "RECORD_STOP_FAILED";
        case RECORD_DURATION_EXCEEDED: return "RECORD_DURATION_EXCEEDED";
    }
    return "UNKNOWN";
}

void RecordingManager::CallbackContext::recordingCallback(
        void* opaque, RecordingStatus status) {
    const auto* context = static_cast<CallbackContext*>(opaque);
    auto* manager = context->manager;
    const auto sessionId = context->sessionId;
    dinfo("%s %s sessionId=%llu, status=%s(%d)", TAG, __func__,
          sessionId,
          recordingStatusToString(status), static_cast<int>(status));
    // 后端线程只投递事件，不读写 Qt 状态，不直接调用页面。
    QMetaObject::invokeMethod(manager, [manager, sessionId, status] {
        manager->handleStatus(sessionId, status);
    }, Qt::QueuedConnection);
}

void RecordingManager::handleStatus(unsigned long long sessionId, int status) {
    if (mShuttingDown || sessionId != mSessionId) {
        dinfo("%s %s ignored: sessionId=%llu, currentSessionId=%llu, status=%s, shuttingDown=%d", TAG, __func__,
              sessionId,
              mSessionId,
              recordingStatusToString(status), mShuttingDown);
        return;
    }
    dinfo("%s %s sessionId=%llu, status=%s, state=%s", TAG, __func__,
          sessionId,
          recordingStatusToString(status), stateToString(mState));
    switch (status) {
        case RECORD_START_INITIATED:
            if (mState != State::Stopping) 
                setState(State::Starting);
            break;
        case RECORD_STARTED:
            if (mState != State::Stopping)
                setState(State::Recording);
            emit recordingStarted(sessionId);
            break;
        case RECORD_STOP_INITIATED:
            setState(State::Stopping);
            break;
        case RECORD_START_FAILED:
        case RECORD_STOP_FAILED:
        case RECORD_STOPPED: {
            const QFileInfo file(mFilePath);
            const bool hasRecordingFile = file.isFile() && file.size() > 0;
            bool success = (status == RECORD_STOPPED);
            if (success && mSource == Source::Command) {
                success = hasRecordingFile;
            }
            QString error;
            if (!success) {
                if (status == RECORD_START_FAILED) {
                    error = "Recorder failed to start";
                } else {
                    error = "Recording finalization failed";
                }
            }
            Result result{sessionId, mFilePath, success, error};
            if (success) {
                if (hasRecordingFile) {
                    mLastRecordingFilePath = mFilePath;
                }
                dinfo("%s %s finished: sessionId=%llu, source=%s, path=%s, size=%lld", TAG, __func__,
                      sessionId, sourceToString(mSource),
                      qPrintable(mFilePath), static_cast<long long>(file.size()));
            } else {
                // 收尾失败时，已覆盖的旧文件不能再作为上次录屏返回。
                if (status == RECORD_STOP_FAILED && !mLastRecordingFilePath.isEmpty() &&
                    QFileInfo(mLastRecordingFilePath) == file) {
                    mLastRecordingFilePath.clear();
                }
                dwarning("%s %s failed: sessionId=%llu, source=%s, status=%s, "
                         "path=%s, isFile=%d, size=%lld, error=%s", TAG, __func__,
                         sessionId, sourceToString(mSource),
                         recordingStatusToString(status), qPrintable(mFilePath),
                         file.isFile(), static_cast<long long>(file.size()), qPrintable(error));
            }
            if (mSource == Source::Command) {
                mLastCommandResult = result;
            } else {
                mLastUiResult = result;
            }
            // 默认命令录屏共用临时文件，页面回显也必须更新为本次结果。
            if (mFilePath == temporaryFilePath()) {
                mLastUiResult = result;
                dinfo("%s %s preview result updated: sessionId=%llu, success=%d", TAG, __func__,
                      sessionId, success);
            }
            setState(State::Idle);
            emit recordingFinished(sessionId, mFilePath, success, error);
            return;
        }
        case RECORD_DURATION_EXCEEDED:
            dinfo("%s %s duration limit reached: sessionId=%llu", TAG, __func__,
                  sessionId);
            break;
    }
}
