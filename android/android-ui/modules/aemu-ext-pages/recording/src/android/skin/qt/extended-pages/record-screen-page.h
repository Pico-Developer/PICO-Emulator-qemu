// Copyright (C) 2017 The Android Open Source Project
//
// This software is licensed under the terms of the GNU General Public
// License version 2, as published by the Free Software Foundation, and
// may be copied, distributed, and modified under those terms.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
#pragma once

#include <qobjectdefs.h>  // for slots, Q_OBJECT, signals
#include <QMetaType>      // for Q_DECLARE_METATYPE
#include <QString>        // for QString
#include <QTimer>         // for QTimer
#include <QWidget>        // for QWidget
#include <memory>         // for unique_ptr
#include <string>         // for string

#include "android/skin/qt/progressbar-dialog.h"
#include "host-common/screen-recorder.h"

namespace android {
namespace metrics {
class UiEventTracker;
}  // namespace metrics
}  // namespace android

namespace Ui {
class RecordScreenPage;
}  // namespace Ui

namespace android {
namespace videoplayer {
class VideoInfo;
class VideoPlayer;
}  // namespace videoplayer
}  // namespace android

struct QAndroidRecordScreenAgent;

Q_DECLARE_METATYPE(RecordingStatus);

class RecordScreenPage : public QWidget {
    Q_OBJECT
public:
    enum class RecordUiState {
        Ready,
        Starting,
        Recording,
        Stopping,
        Stopped,
        Converting,
        Playing
    };

    struct VideoParams {
        int fps;
        int width;
        int height;
        QString ext;
    };

    explicit RecordScreenPage(QWidget* parent = nullptr);
    ~RecordScreenPage();

    void updateTheme();
    void updateThemeStyle(const QString& styleQss);
    void emitRecordingStatusChange(RecordingStatus status);
    static void setRecordScreenAgent(const QAndroidRecordScreenAgent* agent);
    static bool removeFileIfExists(const QString& file);

signals:
    void recordingStatusChange(RecordingStatus status);
    void videoPlaybackFinished();
    void notifyMaxDurationReached();

private slots:
    void on_rec_playStopButton_clicked();
    void on_rec_recordButton_clicked();
    void on_rec_recordAgainButton_clicked();
    void on_rec_filepathButton_clicked();
    void on_rec_saveButton_clicked();

    void slotUpdateElapsedTime();
    void slotRecordingStatusChange(RecordingStatus status);
    void slotConvertingStarted();
    void slotConvertingFinished(bool success,
                                bool isCancelled,
                                QString filename);
    void slotUpdateVideoView();
    void slotVideoPlayingFinished();
    void slotTranslationText(const QString& language);

public slots:
    void recordStartStop();

public:
    void setRecordUiState(RecordUiState r);
    void setFilepathBtnText(const QString& path);

private:
    QString mTmpFilePath;
    QString mSaveFilePath;
    VideoParams mVideoParams; 

    static const QAndroidRecordScreenAgent* sRecordScreenAgent;
    std::unique_ptr<Ui::RecordScreenPage> mUi;
    std::unique_ptr<android::videoplayer::VideoPlayer> mVideoPlayer;
    std::unique_ptr<android::videoplayer::VideoInfo> mVideoInfo;
    std::shared_ptr<android::metrics::UiEventTracker> mRecTracker;
    RecordUiState mState;
    QTimer mTimer;
    int mElapsedSeconds;  // number of elapsed seconds

    ProgressBarDialog* mProgressBarDlg = nullptr;
};
