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

#include "android/skin/qt/extended-pages/record-screen-page.h"

#include <QDateTime>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QLineEdit>
#include <QMovie>
#include <QSettings>
#include <QSizePolicy>
#include <QThread>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <future>
#include <thread>
#include <utility>

#include "aemu/base/ScopeGuard.h"
#include "aemu/base/files/PathUtils.h"
#include "android/avd/info.h"
#include "android/console.h"
#include "android/hw-sensors.h"
#include "android/metrics/UiEventTracker.h"
#include "android/recording/screen-recorder-constants.h"
#include "android/recording/video/player/VideoPlayer.h"
#include "android/recording/video/player/VideoPlayerNotifier.h"
#include "android/settings-agent.h"
#include "android/skin/qt/error-dialog.h"
#include "android/skin/qt/extended-pages/common.h"
#include "android/skin/qt/extended-pages/record-screen-page-tasks.h"
#include "android/skin/qt/language-manager.h"
#include "android/skin/qt/progressbar-dialog.h"
#include "android/skin/qt/pemessagebox.h"
#include "android/skin/qt/qt-settings.h"
#include "android/skin/qt/qt-style-helper.h"
#include "android/skin/qt/video-player/QtVideoPlayerNotifier.h"
#include "android/skin/qt/video-player/VideoInfo.h"
#include "android/skin/qt/video-player/VideoPlayerWidget.h"
#include "android/utils/debug.h"
#include "ui_record-screen-page.h"

using android::metrics::UiEventTracker;
using android::videoplayer::QtVideoPlayerNotifier;
using pico::QtStyleHelper;

static const char kStopText[] = "stop";
static const char kPlayText[] = "play_arrow";
static const char kThemeIconName[] = "themeIconName";
static const char kWinClassName[] = "RecordScreenPage";
static const char kConvertingToGif[] = "Converting to GIF";
static const char kFinishingEncoding[] = "Finishing encoding";
static const char kRecordAgain[] = "Record Again";
static const char kSaveRecording[] = "Save Recording";
static const char kSecondsRecording[] = "%1s Recording...";
static const char kStartRecording[] = "Start Recording";
static const char kStartingRecording[] = "Starting the recorder";
static const char kStopRecording[] = "Stop Recording";

static void setRetainSize(QWidget* widget) {
    QSizePolicy policy = widget->sizePolicy();
    policy.setRetainSizeWhenHidden(true);
    widget->setSizePolicy(policy);
}

static QString getTempMediaName() {
    return QString::asprintf("tmp.%s", kContainerFormat);
}

static QString translate(const QString& text) {
    return QApplication::translate(kWinClassName, text.toUtf8().data());
}

static QString formatDuration(int totalSeconds) {
    int totalMinutes = totalSeconds / 60;
    int leftoverSeconds = totalSeconds % 60;

    return QString("%1:%2")
            .arg(totalMinutes, 2, 10, QChar('0'))
            .arg(leftoverSeconds, 2, 10, QChar('0'));
}

static QString generateFileName(const QString& extension) {
    QDateTime dt = QDateTime::currentDateTime();
    QString currentTimeStr = dt.toString("yyyyMMddhhmmsszzz");
    return QString("%1.%2").arg(currentTimeStr, extension);
}

const QAndroidRecordScreenAgent* RecordScreenPage::sRecordScreenAgent = nullptr;
RecordScreenPage::RecordScreenPage(QWidget* parent)
    : QWidget(parent),
      mUi(new Ui::RecordScreenPage),
      mRecTracker(new UiEventTracker(
              android_studio::EmulatorUiEvent::BUTTON_PRESS,
              android_studio::EmulatorUiEvent::EXTENDED_RECORD_TAB)) {
    mUi->setupUi(this);

    // RecordingStatus can be used without parameters since it is already
    // registered with Q_DECLARE_METATYPE; if not registered, the full
    // parameters, including the namespace, must be specified
    qRegisterMetaType<RecordingStatus>();

    setRetainSize(mUi->rec_recordButton);
    setRetainSize(mUi->rec_timeElapsedWidget);
    setRecordUiState(RecordUiState::Ready);

    // The style of QComboBox has been customized
    QtStyleHelper::changeComboBoxStyle(mUi->rec_fpsSwitch);
    QtStyleHelper::changeComboBoxStyle(mUi->rec_videosizeSwitch);
    QtStyleHelper::changeComboBoxStyle(mUi->rec_formatSwitch);

    // The default path is truncated when it is too long
    QString defaultPath = getRecordingSaveDirectory();
    setFilepathBtnText(QDir::toNativeSeparators(defaultPath));

    // Record the original video file information
    mVideoParams.fps = kFPS;
    mVideoParams.ext = kContainerFormat;
    mVideoParams.width = getConsoleAgents()->settings->hw()->hw_lcd_width / 2;
    mVideoParams.height = getConsoleAgents()->settings->hw()->hw_lcd_height;

    const char* contentPath =
            avdInfo_getContentPath(getConsoleAgents()->settings->avdInfo());
    mTmpFilePath =
            QFileInfo(QDir(contentPath), getTempMediaName()).absoluteFilePath();

    connect(&mTimer, &QTimer::timeout, this,
            &RecordScreenPage::slotUpdateElapsedTime);

    connect(this, &RecordScreenPage::recordingStatusChange, this,
            &RecordScreenPage::slotRecordingStatusChange);

    connect(LANGUAGE_MANAGER, &LanguageManager::languageChanged, this,
            &RecordScreenPage::slotTranslationText);
}

RecordScreenPage::~RecordScreenPage() {
    // Remove the tmp video file if one exists
    if (!removeFileIfExists(QString(mTmpFilePath))) {
        derror("Unable to clean up temp media file.");
    }
}

bool RecordScreenPage::removeFileIfExists(const QString& file) {
    if (QFile::exists(file)) {
        return QFile::remove(file);
    }
    return true;
}

static void onRecordingStatusChanged(void* opaque, RecordingStatus status) {
    RecordScreenPage* rsInst = (RecordScreenPage*)opaque;
    if (rsInst) {
        rsInst->emitRecordingStatusChange(status);
    }
}

void RecordScreenPage::emitRecordingStatusChange(RecordingStatus status) {
    emit(recordingStatusChange(status));
}

// static
void RecordScreenPage::setRecordScreenAgent(
        const QAndroidRecordScreenAgent* agent) {
    sRecordScreenAgent = agent;
}

void RecordScreenPage::recordStartStop() {
    // If currently performing a playback task, you can initiate the screen
    // recording after stopping it by pressing the button again
    if (mState == RecordUiState::Playing) {
        std::promise<void> promise;
        std::future<void> future = promise.get_future();
        std::thread([&]() {
            QEventLoop eventLoop;
            connect(this, &RecordScreenPage::videoPlaybackFinished, &eventLoop,
                    &QEventLoop::quit);
            QMetaObject::invokeMethod(this, "on_rec_playStopButton_clicked");
            eventLoop.exec();
            promise.set_value();
        }).detach();

        std::chrono::milliseconds timeout(3000);
        std::chrono::steady_clock::time_point startTime =
                std::chrono::steady_clock::now();
        std::chrono::steady_clock::time_point currentTime;

        while (future.wait_for(std::chrono::milliseconds(100)) !=
               std::future_status::ready) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 100);

            currentTime = std::chrono::steady_clock::now();
            std::chrono::milliseconds elapsedTime =
                    std::chrono::duration_cast<std::chrono::milliseconds>(
                            currentTime - startTime);
            if (elapsedTime > timeout) {
                break;
            }
        }
    }

    // If currently performing a format conversion task, you will have to wait
    // until the task is completed before proceeding with the screen recording
    if (mState == RecordUiState::Converting) {
        QString errStr =
                tr("Wait for the video format conversion to finish before "
                   "attempting to start the recording.");
        showErrorDialog(errStr, tr("Start Recording"));
        return;
    }

    on_rec_recordButton_clicked();
}

void RecordScreenPage::setRecordUiState(RecordUiState newState) {
    mState = newState;

    switch (mState) {
        case RecordUiState::Ready:
            mUi->subpage->setCurrentIndex(0);
            mUi->rec_timeElapsedWidget->hide();
            mUi->rec_recordButton->setText(translate(kStartRecording));
            mUi->rec_recordButton->show();
            break;
        case RecordUiState::Starting: {
            const QString& themePath =
                    QtStyleHelper::getInstance()->themePath();
            QMovie* movie = new QMovie(this);
            movie->setFileName(themePath + "/circular_spinner");
            if (movie->isValid()) {
                movie->start();
                mUi->rec_recordDotLabel->setMovie(movie);
            }
            mUi->rec_timeElapsedLabel->setText(translate(kStartingRecording));
            mUi->rec_timeElapsedWidget->show();
            mUi->rec_recordButton->hide();
            break;
        }
        case RecordUiState::Recording:
            mUi->rec_recordDotLabel->setPixmap(
                    QPixmap(QString::fromUtf8(":/light/recordCircle")));
            mUi->subpage->setCurrentIndex(0);
            mUi->rec_timeElapsedLabel->setText(
                    translate(kSecondsRecording).arg(0));
            mUi->rec_timeElapsedWidget->show();
            mUi->rec_recordButton->setText(translate(kStopRecording));
            mUi->rec_recordButton->show();

            // Update every second
            mElapsedSeconds = 0;
            mTimer.start(1000);
            break;
        case RecordUiState::Stopping: {
            mTimer.stop();
            QMovie* movie = new QMovie(this);
            QString themePath = QtStyleHelper::getInstance()->themePath();
            movie->setFileName(themePath + "/circular_spinner");
            if (movie->isValid()) {
                movie->start();
                mUi->rec_recordDotLabel->setMovie(movie);
            }
            mUi->rec_timeElapsedLabel->setText(translate(kFinishingEncoding));
            // Set back to default format
            mUi->rec_fpsSwitch->setCurrentIndex(0);
            mUi->rec_formatSwitch->setCurrentIndex(0);
            mUi->rec_videosizeSwitch->setCurrentIndex(0);
            break;
        }
        case RecordUiState::Playing:
            mUi->subpage->setCurrentIndex(1);
            // Change the icon on the play/stop button.
            mUi->rec_playStopButton->setIcon(
                    QtStyleHelper::getInstance()->currentThemeIcon(kStopText));
            mUi->rec_playStopButton->setProperty(kThemeIconName, kStopText);
            mUi->rec_recordAgainOverlay->hide();
            break;
        case RecordUiState::Stopped:
            mUi->subpage->setCurrentIndex(1);
            // Get the video duration from the video's metadata.
            mElapsedSeconds = mVideoInfo->getDurationSecs();
            mUi->rec_timeResLabel->setText(formatDuration(mElapsedSeconds));
            mUi->rec_recordAgainOverlay->show();
            mUi->rec_playStopButton->setEnabled(true);
            mUi->rec_fpsSwitch->setEnabled(true);
            mUi->rec_formatSwitch->setEnabled(true);
            mUi->rec_videosizeSwitch->setEnabled(true);
            mUi->rec_filepathButton->setEnabled(true);
            mUi->rec_saveButton->setEnabled(true);
            mUi->rec_playStopButton->setIcon(
                    QtStyleHelper::getInstance()->currentThemeIcon(kPlayText));
            mUi->rec_playStopButton->setProperty(kThemeIconName, kPlayText);
            // Tell accessiblity screen readers to include the time and
            // resolution when describing the Play button
            mUi->rec_playStopButton->setAccessibleDescription(
                    tr("Play Stop, %1 seconds, %2 by %3")
                            .arg(mElapsedSeconds)
                            .arg(getConsoleAgents()
                                         ->settings->hw()
                                         ->hw_lcd_width)
                            .arg(getConsoleAgents()
                                         ->settings->hw()
                                         ->hw_lcd_height));
            // Display preview frame
            mVideoInfo->show();
            break;
        case RecordUiState::Converting: {
            QMovie* movie = new QMovie(this);
            QString themePath = QtStyleHelper::getInstance()->themePath();
            movie->setFileName(themePath + "/circular_spinner");
            if (movie->isValid()) {
                movie->start();
                mUi->rec_recordDotLabel->setMovie(movie);
            }
            mUi->rec_timeElapsedLabel->setText(translate(kConvertingToGif));
            mUi->rec_timeElapsedWidget->show();
            mUi->rec_recordAgainOverlay->hide();
            mUi->rec_playStopButton->setEnabled(false);
            mUi->rec_fpsSwitch->setEnabled(false);
            mUi->rec_formatSwitch->setEnabled(false);
            mUi->rec_videosizeSwitch->setEnabled(false);
            mUi->rec_filepathButton->setEnabled(false);
            mUi->rec_saveButton->setEnabled(false);
            break;
        }
        default:;
    }
}

void RecordScreenPage::slotUpdateElapsedTime() {
    QString qs = translate(kSecondsRecording).arg(++mElapsedSeconds);
    mUi->rec_timeElapsedLabel->setText(qs);
    mTimer.start(1000);
}

void RecordScreenPage::on_rec_playStopButton_clicked() {
    if (mState == RecordUiState::Stopped) {
        mRecTracker->increment("PLAY");
        auto videoPlayerNotifier = std::unique_ptr<QtVideoPlayerNotifier>(
                new QtVideoPlayerNotifier());
        connect(videoPlayerNotifier.get(), SIGNAL(updateWidget()), this,
                SLOT(slotUpdateVideoView()));
        connect(videoPlayerNotifier.get(), SIGNAL(videoFinished()), this,
                SLOT(slotVideoPlayingFinished()));
        mVideoPlayer = android::videoplayer::VideoPlayer::create(
                mTmpFilePath.toStdString(), mUi->videoWidget,
                std::move(videoPlayerNotifier));

        mVideoPlayer->scheduleRefresh(20);
        mVideoPlayer->start();
        setRecordUiState(RecordUiState::Playing);
    } else if (mState == RecordUiState::Playing) {
        mRecTracker->increment("STOP");
        mVideoPlayer->stop();
        mUi->rec_playStopButton->setIcon(
                QtStyleHelper::getInstance()->currentThemeIcon(kPlayText));
        mUi->rec_playStopButton->setProperty(kThemeIconName, kPlayText);
        // stop call will cause slotVideoPlayingFinished() method to be called
        // where we update the button state
    }
}

void RecordScreenPage::on_rec_recordButton_clicked() {
    RecordUiState newState = RecordUiState::Ready;
    mRecTracker->increment("RECORD");
    if (!sRecordScreenAgent) {
        // agent not ready yet
        return;
    }

    switch (mState) {
        case RecordUiState::Ready:
        case RecordUiState::Stopped: {
            RecordingInfo info = {};
            QByteArray ba = mTmpFilePath.toUtf8();
            info.fileName = ba.constData();
            info.cb = &onRecordingStatusChanged;
            info.opaque = this;
            if (android_foldable_is_pixel_fold() && android_foldable_is_folded()) {
                info.displayId = android_foldable_pixel_fold_second_display_id();
            }
            if (!sRecordScreenAgent->startRecordingAsync(&info)) {
                QString errStr =
                        tr("Failed to start the recording. If you are "
                           "recording from the command-line, you must stop "
                           "that recording to record from here.");
                showErrorDialog(errStr, tr("Start Recording"));
            }
            break;
        }
        case RecordUiState::Recording: {
            if (!sRecordScreenAgent->stopRecordingAsync()) {
                QString errStr =
                        tr("Failed to stop the recording. Recording was either "
                           "stopped from the command-line or the time limit "
                           "was reached.\n");
                setRecordUiState(RecordUiState::Ready);
            }
            return;
        }
        default:;
    }
    setRecordUiState(newState);
}

void RecordScreenPage::on_rec_recordAgainButton_clicked() {
    on_rec_recordButton_clicked();
}

void RecordScreenPage::setFilepathBtnText(const QString& path) {
    QFontMetrics metrics(mUi->rec_filepathButton->font());
    int textWidth = metrics.horizontalAdvance(path);
    int maxWidth = mUi->rec_filepathButton->width() * 0.8;

    QString elidedText = QDir::toNativeSeparators(path);
    if (textWidth > maxWidth) {
        elidedText = metrics.elidedText(path, Qt::ElideRight, maxWidth);
    }

    mSaveFilePath = QDir::toNativeSeparators(path);
    mUi->rec_filepathButton->setText(elidedText);
}

void RecordScreenPage::on_rec_filepathButton_clicked() {
    QFileDialog dialog;
    dialog.setAcceptMode(QFileDialog::AcceptOpen);
    dialog.setFileMode(QFileDialog::Directory);
    dialog.setOptions(QFileDialog::ShowDirsOnly);
    dialog.setWindowTitle(tr("Choose Location to Save File"));
    dialog.setSupportedSchemes(QStringList{"file"});
    dialog.setDirectory(getRecordingSaveDirectory());
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }

    QString filepath = dialog.selectedFiles().value(0);
    if (!directoryIsWritable(filepath)) {
        QString msgErr = "The path is not writable:" + filepath;
        PEMessageBox::information(nullptr, "Warning", msgErr);
        return;
    }

    filepath = QDir::toNativeSeparators(filepath);
    setFilepathBtnText(filepath);

    QSettings settings;
    settings.setValue(Ui::Settings::SCREENREC_SAVE_PATH, filepath);
}

static void bindTaskDialog(ProgressBarDialog* proBarDlg, ConvertingTask* task) {
    Q_ASSERT(proBarDlg != nullptr);
    Q_ASSERT(task != nullptr);

    proBarDlg->setRange(0, 100);
    proBarDlg->setWindowModality(Qt::ApplicationModal);
    proBarDlg->setLabelText(translate("File saving in progress"));
    proBarDlg->setCancelButtonText(translate("Cancel"));
    proBarDlg->setAutoClose(false);
    proBarDlg->setAutoReset(false);

    QObject::connect(task, &ConvertingTask::progress, proBarDlg,
                     [proBarDlg](int progress, bool success) {
                         proBarDlg->setValue(progress);
                         if (progress == proBarDlg->maximum() && success) {
                             proBarDlg->setLabelText(
                                     translate("File saved successfully"));
                             proBarDlg->setCancelButtonText(translate("Ok"));
                         }
                     });
    QObject::connect(proBarDlg, &ProgressBarDialog::canceled, task,
                     &ConvertingTask::stop, Qt::DirectConnection);
}

void RecordScreenPage::on_rec_saveButton_clicked() {
    mRecTracker->increment("SAVE");

    // Stop the video player if it's running
    if (mVideoPlayer && mVideoPlayer->isRunning()) {
        mVideoPlayer->stop();
    }

    QString ext = mUi->rec_formatSwitch->currentText().toLower();
    QString videosize = mUi->rec_videosizeSwitch->currentText();
    QString fpsStr = mUi->rec_fpsSwitch->currentText();
    videosize = videosize.trimmed().replace("×", "x");
    int w = videosize.split("x").at(0).toInt();
    int h = videosize.split("x").at(1).toInt();
    int fps = fpsStr.split(" ").at(0).toInt();

    bool toCopyFile = false;
    if ((mVideoParams.ext == ext) && (mVideoParams.fps == fps) &&
        (mVideoParams.width == w) && (mVideoParams.height == h)) {
        toCopyFile = true;
    }

    ConvertingTask* task = nullptr;
    QString filename = generateFileName(ext);
    QString absFilePath = mSaveFilePath + QDir::separator() + filename;
    if (toCopyFile) {
        task = new CopyFileTask(mTmpFilePath, absFilePath);
    } else if (ext == "gif") {
        task = new ConvertGifTask(mTmpFilePath, absFilePath, videosize, fps);
    } else if (ext == "webm" || ext == "mp4") {
        task = new MediaTranscoderTask(mTmpFilePath, absFilePath, videosize,
                                       fps);
    }

    QThread* thread = new QThread();
    task->moveToThread(thread);
    connect(task, &ConvertingTask::started, this,
            &RecordScreenPage::slotConvertingStarted);
    connect(task, &ConvertingTask::finished, this,
            &RecordScreenPage::slotConvertingFinished);
    connect(thread, &QThread::started, task, &ConvertingTask::run);
    connect(task, &ConvertingTask::finished, thread, &QThread::quit);
    connect(thread, &QThread::finished, task, &ConvertingTask::deleteLater);
    connect(thread, &QThread::finished, thread, &QThread::deleteLater);
    connect(thread, &QThread::destroyed, mProgressBarDlg,
            &QObject::deleteLater);

    mProgressBarDlg = new ProgressBarDialog(this);
    bindTaskDialog(mProgressBarDlg, task);

    // Establish signal-slot connections prior to initiating the thread;
    // otherwise, progress updates may be missed for small files
    thread->start();
    mProgressBarDlg->exec();
}

void RecordScreenPage::updateThemeStyle(const QString& styleQss) {
    this->setStyleSheet(styleQss);
    this->update();
}

void RecordScreenPage::updateTheme() {
    if (mState != RecordUiState::Stopping &&
        mState != RecordUiState::Converting) {
        return;
    }

    const QString& themePath = pico::QtStyleHelper::getInstance()->themePath();
    QMovie* movie = new QMovie(this);
    movie->setFileName(themePath + "/circular_spinner");
    if (movie->isValid()) {
        movie->start();
        mUi->rec_recordDotLabel->setMovie(movie);
    }
}

void RecordScreenPage::slotRecordingStatusChange(RecordingStatus status) {
    switch (status) {
        case RECORD_START_INITIATED:
            setRecordUiState(RecordUiState::Starting);
            break;
        case RECORD_STARTED:
            setRecordUiState(RecordUiState::Recording);
            break;
        case RECORD_START_FAILED: {
            QString errStr =
                    tr("An error occurred while trying to start the recorder.");
            showErrorDialog(errStr, tr("Start Recording"));
            setRecordUiState(RecordUiState::Ready);
            break;
        }
        case RECORD_STOP_INITIATED:
            setRecordUiState(RecordUiState::Stopping);
            break;
        case RECORD_STOPPED:
            mVideoPlayer.reset();
            // Show the playback page so that we can calculate the size of the
            // preview frame.
            mUi->subpage->setCurrentIndex(1);
            // Setup the preview frame. Needs to be initialized before
            // setRecordUiState() or the preview frame will not be shown.
            mVideoInfo.reset(new android::videoplayer::VideoInfo(
                    mUi->videoWidget, mTmpFilePath.toStdString()));
            connect(mVideoInfo.get(), SIGNAL(updateWidget()), this,
                    SLOT(slotUpdateVideoView()));
            setRecordUiState(RecordUiState::Stopped);
            break;
        case RECORD_STOP_FAILED: {
            QString errStr = tr("An error occurred while recording.");
            showErrorDialog(errStr, translate(kSaveRecording));
            setRecordUiState(RecordUiState::Ready);
            break;
        }
        case RECORD_DURATION_EXCEEDED:
            emit notifyMaxDurationReached();
        default:
            break;
    }
}

void RecordScreenPage::slotConvertingStarted() {
    setRecordUiState(RecordUiState::Converting);
}

void RecordScreenPage::slotConvertingFinished(bool success,
                                              bool isCancelled,
                                              QString filename) {
    if (!success) {
        QString errStr = translate("An error occurred while converting.");
        showErrorDialog(errStr, translate(kSaveRecording));
    }

    if (!success || isCancelled) {
        removeFileIfExists(filename);
    }

    setRecordUiState(RecordUiState::Stopped);
}

StopRecordingTask::StopRecordingTask(const QAndroidRecordScreenAgent* agent)
    : mRecordScreenAgent(agent) {}

void StopRecordingTask::run() {
    emit started();
    if (!mRecordScreenAgent) {
        emit(finished(false));
    }
    // The encoder may take some time to finish encoding whatever remaining
    // frames it still has.
    mRecordScreenAgent->stopRecording();
    emit(finished(true));
}

void RecordScreenPage::slotUpdateVideoView() {
    mUi->videoWidget->repaint();
}

void RecordScreenPage::slotVideoPlayingFinished() {
    setRecordUiState(RecordUiState::Stopped);
    emit videoPlaybackFinished();
}

void RecordScreenPage::slotTranslationText(const QString&) {
    mUi->retranslateUi(this);

    // Some controls may require manual translation for display content.
    QString recordAaginText = mUi->rec_recordAgainButton->text();
    mUi->rec_recordAgainButton->setText(translate(recordAaginText));
    mUi->rec_recordAgainButton->adjustSize();

    QString recordText = mUi->rec_recordButton->text();
    mUi->rec_recordButton->setText(translate(recordText));
    mUi->rec_recordButton->adjustSize();

    QString timeElapsedText = mUi->rec_timeElapsedLabel->text();
    mUi->rec_timeElapsedLabel->setText(translate(timeElapsedText));
    mUi->rec_timeElapsedLabel->adjustSize();
}

CopyFileTask::CopyFileTask(const QString& startFilename,
                           const QString& endFilename)
    : ConvertingTask(startFilename, endFilename) {}

void CopyFileTask::run() {
    emit started();
    mIsCancelled.store(false, std::memory_order_relaxed);

    bool result = false;
    QFile srcFile(mStartFilename);
    QFile destFile(mEndFilename);

    android::base::ScopeGuard clearOnExit([&]() {
        if (srcFile.isOpen()) {
            srcFile.close();
        }
        if (destFile.isOpen()) {
            destFile.close();
        }

        emit progress(100, result);
        emit finished(result, mIsCancelled.load(), mEndFilename);
    });

    if (!srcFile.open(QIODevice::ReadOnly)) {
        fprintf(stderr, "Could not open source file\n");
        return;
    }

    if (!destFile.open(QIODevice::WriteOnly)) {
        fprintf(stderr, "Could not open destination file\n");
        return;
    }

    QByteArray buffer;
    qint64 bytesCopied = 0;
    qint64 totalBytes = srcFile.size();
    while (!srcFile.atEnd() && !mIsCancelled.load()) {
        buffer = srcFile.read(4096);
        destFile.write(buffer);
        bytesCopied += buffer.size();
        int percent = static_cast<int>((bytesCopied * 100) / totalBytes);
        emit progress(percent, result);
    }

    result = true;
}

void CopyFileTask::stop() {
    mIsCancelled.store(true, std::memory_order_relaxed);
}

MediaTranscoderTask::MediaTranscoderTask(const QString& startFilename,
                                         const QString& endFilename,
                                         const QString& videosize,
                                         quint32 fps)
    : ConvertingTask(startFilename, endFilename),
      mMediaTranscoder(
              [this](int percent, bool stat) { emit progress(percent, stat); },
              mStartFilename.toStdString(),
              mEndFilename.toStdString(),
              videosize.toStdString(),
              fps) {}

void MediaTranscoderTask::run() {
    emit started();
    bool gotRet = mMediaTranscoder.run();
    emit finished(gotRet, mMediaTranscoder.isCancelled(), mEndFilename);
}

void MediaTranscoderTask::stop() {
    mMediaTranscoder.stop();
}

ConvertGifTask::ConvertGifTask(const QString& startFilename,
                               const QString& endFilename,
                               const QString& videosize,
                               quint32 fps)
    : ConvertingTask(startFilename, endFilename),
      mGifTranscoder(android::recording::GifConverter::create(
              [this](int percent, bool stat) { emit progress(percent, stat); },
              mStartFilename.toStdString(),
              mEndFilename.toStdString(),
              videosize.toStdString(),
              fps)) {}

void ConvertGifTask::run() {
    emit started();
    bool gotRet = mGifTranscoder ? mGifTranscoder->start() : false;
    if (!mGifTranscoder) {
        derror("Gif converter was given invalid parameters.\n");
    }
    emit finished(gotRet, mGifTranscoder->isCancelled(), mEndFilename);
}

void ConvertGifTask::stop() {
    if (!mGifTranscoder) {
        // didn't start, nothing to stop
        return;
    }
    mGifTranscoder->stop();
}
