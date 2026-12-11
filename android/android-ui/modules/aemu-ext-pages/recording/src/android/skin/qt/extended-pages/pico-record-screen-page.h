/*
 * Copyright (c) 2026 ByteDance Ltd.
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
#include <QComboBox>
#include <QMetaType>
#include <QPointer>
#include <QTimer>
#include <QWidget>
#include <memory>

#include "android/skin/qt/extended-pages/recording-manager.h"

namespace android {
namespace videoplayer {
class VideoInfo;
class VideoPlayer;
class QtVideoPlayerNotifier;
}  // namespace videoplayer
}  // namespace android

class ConversionTaskBase;
class QThread;

namespace Ui {
class PicoRecordScreenPage;
}

class PicoRecordScreenPage : public QWidget {
    Q_OBJECT

public:
    enum class RecordUiState {
        Ready,
        Starting,
        Recording,
        Stopping,
        Stopped,
        Converting,
        Playing,
    };
    Q_ENUM(RecordUiState)

    struct VideoInfo {
        QString format;  // "mp4"
        int fps = 0;
        int width = 0;
        int height = 0;
    };

    explicit PicoRecordScreenPage(QWidget* parent = nullptr);
    ~PicoRecordScreenPage();

    void updateTheme(const QString& style);
    void onExtendedWindowHidden();

private:
    int alignUpToEven(int x) const;
    void keepWidgetSizeOnHide(QWidget* widget);
    bool canWriteToDirectory(const QString& dirPath) const;
    QString formatDuration(int total_seconds) const;
    QString buildExportFilePath(const QString& extension) const;
    QString trs(const QString& key, const QString& disambiguation = QString());

    void initialize();
    void initVideoSettings(bool centerCrop);
    void showSavePathOnButton(const QString& path);
    void setRecordUiState(RecordUiState newState);
    bool isPlayerRunning() const;
    void stopPlayback();
    void stopConversion();

private slots:
    void onUpdateTranslateText(const QString& lang);
    void onCapture16By9Toggled(bool enabled);
    void updateControls(RecordingManager::State state);
    // 只显示临时文件的录制结果，其他路径的录制不改变页面预览。
    void onRecordingFinished(unsigned long long sessionId, const QString& filePath,
                             bool success, const QString& error);
    void onUpdateElapsedTime();
    void onUpdateVideoView();
    void onVideoPlayingFinished();
    void onChooseSavePathClicked();
    void onPlayStopButtonClicked();
    void onRecordButtonClicked();
    void onSaveButtonClicked();
    void onConvertingStarted();
    void onConvertingFinished(bool success,
                              const QString& outputPath);

private:
    std::unique_ptr<Ui::PicoRecordScreenPage> mUi;

    // Non-owning observer pointer used only for connect/disconnect.
    QPointer<android::videoplayer::QtVideoPlayerNotifier> mVideoPlayerNotifier;
    std::unique_ptr<android::videoplayer::VideoPlayer> mVideoPlayer;
    std::unique_ptr<android::videoplayer::VideoInfo> mVideoInfo;

    struct ConversionOperation {
        QPointer<ConversionTaskBase> task;
        QPointer<QThread> thread;
    };
    ConversionOperation mConversion;

    RecordUiState mState;
    VideoInfo mSourceVideoInfo;

    QString mTmpFilePath;
    QString mVideoSavePath;

    int mElapsedSeconds;
    QTimer mRecordTimeTimer;
    bool mConversionInProgress = false;
    bool mExportAfterPlayback = false;
    bool mCenterCrop = false;

};  // PicoRecordScreenPage
