#pragma once

#include <QImage>
#include <QObject>
#include <QString>

#include <memory>
#include <optional>

struct QAndroidRecordScreenAgent;

// UI 和命令共用录屏状态，所有业务接口在 Qt 主线程调用。
class RecordingManager : public QObject {
    Q_OBJECT

public:
    enum class State { Idle, Starting, Recording, Stopping };
    Q_ENUM(State)
    enum class Source { Ui, Command };
    Q_ENUM(Source)
    enum class UiOperation { None, Playback, Export };
    Q_ENUM(UiOperation)

    struct Result {
        unsigned long long sessionId = 0;
        QString filePath;
        bool success = false;
        QString error;
    };

    static RecordingManager& instance();
    ~RecordingManager() override;

    bool startRecording(Source source, const QString& filePath = {},
                        QString* error = nullptr,
                        std::optional<bool> centerCrop = std::nullopt,
                        std::optional<bool> captureCursor = std::nullopt);
    bool stopRecording(QString* error = nullptr);
    bool beginUiOperation(UiOperation operation, QString* error = nullptr);
    void endUiOperation(UiOperation operation);
    void setCenterCrop(bool enabled);
    void setCaptureCursor(bool enabled);

    State state() const { return mState; }
    Source source() const { return mSource; }
    unsigned long long sessionId() const { return mSessionId; }
    const QString& filePath() const { return mFilePath; }
    bool centerCrop() const { return mCenterCrop; }
    const Result& lastCommandResult() const { return mLastCommandResult; }
    const Result& lastUiResult() const { return mLastUiResult; }
    QString lastRecordingFilePath() const;
    bool captureCursor() const { return mCaptureCursor; }

    static QString temporaryFilePath();
    static const char* containerFormat();
    static int frameRate();
    static const char* stateToString(State state);
    static const char* sourceToString(Source source);

signals:
    void stateChanged(RecordingManager::State state);
    void centerCropChanged(bool enabled);
    void captureCursorChanged(bool enabled);
    void uiRecordingPreparing();
    void recordingStarted(unsigned long long sessionId);
    void recordingFinished(unsigned long long sessionId, const QString& filePath,
                           bool success, const QString& error);

private:
    RecordingManager();
    struct CallbackContext;

    void shutdown();
    bool isBusy() const;
    bool resolveFilePath(Source source, const QString& requestedFilePath,
                         QString* path, QString* error);
    bool prepareCursorImages();
    void setState(State state);
    void handleStatus(unsigned long long sessionId, int status);
    static const char* uiOperationToString(UiOperation operation);
    static const char* recordingStatusToString(int status);

    const QAndroidRecordScreenAgent* mRecordAgent;
    State mState = State::Idle;
    Source mSource = Source::Ui;
    UiOperation mUiOperation = UiOperation::None;
    unsigned long long mSessionId = 0;
    QString mFilePath;
    QString mLastRecordingFilePath;
    bool mCenterCrop = true;
    bool mCaptureCursor = false;
    bool mShuttingDown = false;
    Result mLastCommandResult;
    Result mLastUiResult;
    std::unique_ptr<CallbackContext> mCallback;
    QImage mCursorNormalRgba;
    QImage mCursorPressedRgba;
};
