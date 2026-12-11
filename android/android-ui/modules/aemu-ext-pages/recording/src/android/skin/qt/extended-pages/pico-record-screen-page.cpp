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

#include "pico-record-screen-page.h"
#include "media-conversion-task.h"
#include "android/skin/qt/extended-pages/recording-manager.h"

#include <algorithm>

#include <QApplication>
#include <QDateTime>
#include <QFile>
#include <QFileDialog>
#include <QSettings>
#include <QSignalBlocker>
#include <QTemporaryFile>
#include <QThread>

#include "android/console.h"
#include "host-common/hw-config.h"
#include "android/recording/screen-recorder-constants.h"
#include "android/recording/video/player/VideoPlayer.h"
#include "android/skin/qt/extended-pages/common.h"
#include "android/skin/qt/language-manager.h"
#include "android/skin/qt/progressbar-dialog.h"
#include "android/skin/qt/qt-settings.h"
#include "android/skin/qt/qt-style-helper.h"
#include "android/skin/qt/video-player/QtVideoPlayerNotifier.h"
#include "android/skin/qt/video-player/VideoInfo.h"
#include "android/skin/qt/video-player/VideoPlayerWidget.h"
#include "android/utils/debug.h"
#include "ui_pico-record-screen-page.h"

using android::videoplayer::QtVideoPlayerNotifier;
using android::videoplayer::VideoPlayer;
using pico::QtStyleHelper;

static constexpr int kTimerIntervalMs = 1000;
static constexpr char kWindowCtxName[] = "PicoRecordScreenPage";
static constexpr char kSecondsRecording[] = "%1s Recording...";
static constexpr char kButtonStopIcon[] = "stop";
static constexpr char kButtonPlayIcon[] = "play_arrow";
static constexpr char kThemeIconName[] = "themeIconName";
static constexpr char kConvertingToGif[] = "Converting to GIF";
static constexpr char kFinishingEncoding[] = "Finishing encoding";
static constexpr char kRecordAgain[] = "Record Again";
static constexpr char kSaveRecording[] = "Save Recording";
static constexpr char kStartRecording[] = "Start Recording";
static constexpr char kStartingRecording[] = "Starting the recorder";
static constexpr char kStopRecording[] = "Stop Recording";

PicoRecordScreenPage::PicoRecordScreenPage(QWidget* parent)
    : QWidget(parent), mUi(new Ui::PicoRecordScreenPage) {
    mUi->setupUi(this);
    this->initialize();
}

PicoRecordScreenPage::~PicoRecordScreenPage() {
    mExportAfterPlayback = false;
    stopPlayback();
    if (mVideoPlayerNotifier) {
        disconnect(mVideoPlayerNotifier.data(), nullptr, this, nullptr);
    }
    mVideoPlayer.reset();
    RecordingManager::instance().endUiOperation(
            RecordingManager::UiOperation::Playback);
    mVideoInfo.reset();
    stopConversion();
    RecordingManager::instance().endUiOperation(
            RecordingManager::UiOperation::Export);
}

void PicoRecordScreenPage::updateTheme(const QString& style) {
    this->setStyleSheet(style);
}

void PicoRecordScreenPage::onExtendedWindowHidden() {
    if (mState == RecordUiState::Playing) {
        stopPlayback();
    }
}

int PicoRecordScreenPage::alignUpToEven(int x) const {
    return (x + 1) & ~1;
}

void PicoRecordScreenPage::keepWidgetSizeOnHide(QWidget* widget) {
    if (widget == nullptr)
        return;

    QSizePolicy sizePolicy = widget->sizePolicy();
    sizePolicy.setRetainSizeWhenHidden(true);
    widget->setSizePolicy(sizePolicy);
}

bool PicoRecordScreenPage::canWriteToDirectory(const QString& dirPath) const {
    if (dirPath.isEmpty()) {
        return false;
    }

    const QDir directory(dirPath);
    if (!directory.exists()) {
        return false;
    }

    // Try to create a temporary file inside the target directory
    // to verify that it is actually writable.
    QTemporaryFile tempFile(directory.filePath("XXXXXX"));
    return tempFile.open();
}

QString PicoRecordScreenPage::formatDuration(int totalSeconds) const {
    if (totalSeconds < 0) {
        totalSeconds = 0;
    }

    const int secondsPerMinute = 60;
    const int minutes = totalSeconds / secondsPerMinute;
    const int seconds = totalSeconds % secondsPerMinute;

    // Formats duration in seconds as "mm:ss"
    return QStringLiteral("%1:%2")
            .arg(minutes, 2, 10, QLatin1Char('0'))
            .arg(seconds, 2, 10, QLatin1Char('0'));
}

QString PicoRecordScreenPage::buildExportFilePath(
        const QString& extension) const {
    // Use current time to generate a unique, sortable file name
    // e.g. "/home/bytedance/20260204183444617.mp4"
    const QDateTime now = QDateTime::currentDateTime();
    const QString timestamp = now.toString("yyyyMMddhhmmsszzz");
    const QString fileName = QString("%1.%2").arg(timestamp, extension);

    QDir saveDir(mVideoSavePath);
    return saveDir.absoluteFilePath(fileName);
}

QString PicoRecordScreenPage::trs(const QString& key,
                                  const QString& disambiguation) {
    return QApplication::translate(kWindowCtxName, key.toUtf8().constData(),
                                   disambiguation.toUtf8().constData());
}

void PicoRecordScreenPage::initialize() {
    mUi->dotTimeHLayout->setAlignment(Qt::AlignCenter);
    keepWidgetSizeOnHide(mUi->showTimeWidget);
    keepWidgetSizeOnHide(mUi->recordToggleButton);
    keepWidgetSizeOnHide(mUi->recordAgainWidget);
    pico::QtStyleHelper::changeComboBoxStyle(mUi->formatComboBox);
    pico::QtStyleHelper::changeComboBoxStyle(mUi->videoSizeComboBox);

    // Temporary file name, e.g. "tmp.mp4"
    auto& manager = RecordingManager::instance();
    mTmpFilePath = RecordingManager::temporaryFilePath();

    mCenterCrop = manager.centerCrop();
    mUi->capture16By9CheckBox->setChecked(mCenterCrop);
    initVideoSettings(mCenterCrop);
    setRecordUiState(RecordUiState::Ready);
    keepWidgetSizeOnHide(mUi->capture16By9CheckBox);
    keepWidgetSizeOnHide(mUi->cursorCheckBox);

    // Show default save path on choose path button
    showSavePathOnButton(getRecordingSaveDirectory());
    connect(mUi->choosePathButton, &QPushButton::clicked, this,
            &PicoRecordScreenPage::onChooseSavePathClicked);

    mElapsedSeconds = 0;
    mRecordTimeTimer.setTimerType(Qt::PreciseTimer);
    connect(&mRecordTimeTimer, &QTimer::timeout, this,
            &PicoRecordScreenPage::onUpdateElapsedTime);

    connect(mUi->recordToggleButton, &QPushButton::clicked, this,
            &PicoRecordScreenPage::onRecordButtonClicked);
    connect(mUi->recordAgainButton, &QPushButton::clicked, this,
            &PicoRecordScreenPage::onRecordButtonClicked);
    mUi->cursorCheckBox->setChecked(manager.captureCursor());
    connect(mUi->cursorCheckBox, &QCheckBox::toggled, &manager,
            &RecordingManager::setCaptureCursor);
    connect(&manager, &RecordingManager::captureCursorChanged, this,
            [this](bool enabled) {
                const QSignalBlocker blocker(mUi->cursorCheckBox);
                mUi->cursorCheckBox->setChecked(enabled);
            });
    connect(&manager, &RecordingManager::centerCropChanged, this,
            [this](bool enabled) {
                mCenterCrop = enabled;
                const QSignalBlocker blocker(mUi->capture16By9CheckBox);
                mUi->capture16By9CheckBox->setChecked(enabled);
                initVideoSettings(enabled);
            });
    connect(&manager, &RecordingManager::uiRecordingPreparing, this,
            [this] {
        mVideoInfo.reset();
        mCenterCrop = RecordingManager::instance().centerCrop();
        initVideoSettings(mCenterCrop);
    });

    connect(&manager, &RecordingManager::recordingFinished, this,
            &PicoRecordScreenPage::onRecordingFinished);
    connect(&manager, &RecordingManager::stateChanged, this,
            &PicoRecordScreenPage::updateControls);

    connect(mUi->playStopButton, &QPushButton::clicked, this,
            &PicoRecordScreenPage::onPlayStopButtonClicked);
    connect(mUi->saveVideoButton, &QPushButton::clicked, this,
            &PicoRecordScreenPage::onSaveButtonClicked);
    connect(mUi->capture16By9CheckBox, &QCheckBox::toggled, this,
            &PicoRecordScreenPage::onCapture16By9Toggled);
    connect(LANGUAGE_MANAGER, &LanguageManager::languageChanged, this,
            &PicoRecordScreenPage::onUpdateTranslateText);

    // 页面可以晚于录屏创建，回显共用临时文件的 UI 或默认命令会话。
    if (manager.filePath() == mTmpFilePath && manager.sessionId()) {
        mCenterCrop = manager.centerCrop();
        initVideoSettings(mCenterCrop);
        if (manager.state() == RecordingManager::State::Idle &&
            manager.lastUiResult().success) {
            const auto& result = manager.lastUiResult();
            onRecordingFinished(result.sessionId, result.filePath,
                                result.success, result.error);
        }
    }
    updateControls(manager.state());
}

void PicoRecordScreenPage::initVideoSettings(bool centerCrop) {
    // Initialize recording parameters from console settings
    const auto* hwSettings = getConsoleAgents()->settings->hw();
    if (centerCrop) {
        int aspectUnits =
                std::min(hwSettings->hw_lcd_width / kCenterCropAspectWidth,
                         hwSettings->hw_lcd_height / kCenterCropAspectHeight);
        mSourceVideoInfo.width = aspectUnits * kCenterCropAspectWidth;
        mSourceVideoInfo.height = aspectUnits * kCenterCropAspectHeight;
        mSourceVideoInfo.height -=
                mSourceVideoInfo.height % kVideoDimensionAlignment;
    } else {
        mSourceVideoInfo.width = alignUpToEven(hwSettings->hw_lcd_width);
        mSourceVideoInfo.height = alignUpToEven(hwSettings->hw_lcd_height);
    }
    mSourceVideoInfo.format = RecordingManager::containerFormat();
    mSourceVideoInfo.fps = RecordingManager::frameRate();

    const int sourceWidth = mSourceVideoInfo.width;
    const int sourceHeight = mSourceVideoInfo.height;
    if (sourceWidth <= 0 || sourceHeight <= 0) {
        return;
    }

    mUi->videoSizeComboBox->clear();

    // Full resolution, e.g. "1200x1600"
    QSize fullSize(sourceWidth, sourceHeight);
    QString label = QString("%1×%2").arg(sourceWidth).arg(sourceHeight);
    mUi->videoSizeComboBox->addItem(label, QVariant::fromValue(fullSize));

    if (!centerCrop) {
        // Half resolution, e.g. "600x800"
        QSize halfSize(alignUpToEven(sourceWidth / 2),
                       alignUpToEven(sourceHeight / 2));
        label = QString("%1×%2").arg(halfSize.width()).arg(halfSize.height());
        mUi->videoSizeComboBox->addItem(label, QVariant::fromValue(halfSize));
    }
}

void PicoRecordScreenPage::showSavePathOnButton(const QString& path) {
    const QString normalizedPath = QDir::toNativeSeparators(path);
    if (normalizedPath.isEmpty()) {
        return;
    }

    mVideoSavePath = normalizedPath;
    QPushButton* targetButton = mUi->choosePathButton;

    const QFontMetrics metrics(targetButton->font());
    const int maxTextWidth = static_cast<int>(targetButton->width() * 0.8);
    const QString elidedText =
            metrics.elidedText(normalizedPath, Qt::ElideRight, maxTextWidth);

    targetButton->setText(elidedText);
}

void PicoRecordScreenPage::setRecordUiState(RecordUiState newState) {
    mState = newState;

    switch (mState) {
        case RecordUiState::Ready: {
            mUi->stackedWidget->setCurrentIndex(0);
            mUi->showTimeWidget->hide();
            mUi->recordToggleButton->setText(trs(kStartRecording));
            mUi->recordToggleButton->show();
            break;
        }
        case RecordUiState::Starting: {
            mUi->timeElapsedLabel->setText(trs(kStartingRecording));
            mUi->showTimeWidget->show();
            mUi->recordToggleButton->hide();
            break;
        }
        case RecordUiState::Recording: {
            mUi->stackedWidget->setCurrentIndex(0);
            mUi->timeElapsedLabel->setText(trs(kSecondsRecording).arg(0));
            mUi->showTimeWidget->show();
            mUi->recordToggleButton->setText(trs(kStopRecording));
            mUi->recordToggleButton->show();

            mElapsedSeconds = 0;  // Reset the elapsed time
            mRecordTimeTimer.start(kTimerIntervalMs);
            break;
        }
        case RecordUiState::Stopping: {
            mRecordTimeTimer.stop();
            mUi->timeElapsedLabel->setText(trs(kFinishingEncoding));
            mUi->videoSizeComboBox->setCurrentIndex(0);
            mUi->formatComboBox->setCurrentIndex(0);
            break;
        }
        case RecordUiState::Playing: {
            mUi->stackedWidget->setCurrentIndex(1);
            mUi->playStopButton->setIcon(
                    QtStyleHelper::getInstance()->currentThemeIcon(
                            kButtonStopIcon));
            mUi->playStopButton->setProperty(kThemeIconName, kButtonStopIcon);
            mUi->recordAgainWidget->hide();
            break;
        }
        case RecordUiState::Stopped: {
            mUi->stackedWidget->setCurrentIndex(1);
            // Get video duration from video's metadata
            mElapsedSeconds = mVideoInfo->getDurationSecs();
            mUi->timeResLabel->setText(formatDuration(mElapsedSeconds));
            mUi->recordAgainWidget->show();
            mUi->playStopButton->setEnabled(true);
            mUi->formatComboBox->setEnabled(true);
            mUi->videoSizeComboBox->setEnabled(true);
            mUi->choosePathButton->setEnabled(true);
            mUi->saveVideoButton->setEnabled(true);
            mUi->playStopButton->setIcon(
                    QtStyleHelper::getInstance()->currentThemeIcon(
                            kButtonPlayIcon));
            mUi->playStopButton->setProperty(kThemeIconName, kButtonPlayIcon);
            mVideoInfo->show();  // Show preview frame
            break;
        }
        case RecordUiState::Converting: {
            mUi->timeElapsedLabel->setText(trs(kConvertingToGif));
            mUi->showTimeWidget->show();
            mUi->recordAgainWidget->hide();
            mUi->playStopButton->setEnabled(false);
            mUi->formatComboBox->setEnabled(false);
            mUi->videoSizeComboBox->setEnabled(false);
            mUi->choosePathButton->setEnabled(false);
            mUi->saveVideoButton->setEnabled(false);
            break;
        }
        default:;
    }
}

bool PicoRecordScreenPage::isPlayerRunning() const {
    return (mVideoPlayer && mVideoPlayer->isRunning());
}

void PicoRecordScreenPage::stopPlayback() {
    if (!isPlayerRunning()) {
        return;
    }

    dinfo("%s requesting video stop", __func__);
    mUi->playStopButton->setEnabled(false);
    mUi->saveVideoButton->setEnabled(false);
    mVideoPlayer->stop();
}

void PicoRecordScreenPage::stopConversion() {
    if (mConversion.task) {
        mConversion.task->stop();
    }
    if (mConversion.thread) {
        mConversion.thread->quit();
        mConversion.thread->wait();
    }
    mConversion = {};
    mConversionInProgress = false;
}

void PicoRecordScreenPage::onUpdateTranslateText(const QString& lang) {
    auto displayText = mUi->choosePathButton->text();
    mUi->retranslateUi(this);
    mUi->choosePathButton->setText(trs(displayText));
}

void PicoRecordScreenPage::onCapture16By9Toggled(bool enabled) {
    RecordingManager::instance().setCenterCrop(enabled);
}

void PicoRecordScreenPage::updateControls(RecordingManager::State state) {
    const auto& manager = RecordingManager::instance();
    const bool idle = state == RecordingManager::State::Idle;
    mUi->recordToggleButton->setEnabled(idle ||
            state == RecordingManager::State::Recording);
    mUi->recordAgainButton->setEnabled(idle && !mConversionInProgress);
    mUi->capture16By9CheckBox->setEnabled(idle);
    mUi->cursorCheckBox->setEnabled(idle);
    if (manager.filePath() != mTmpFilePath) {
        return;
    }
    switch (state) {
        case RecordingManager::State::Starting:
            setRecordUiState(RecordUiState::Starting);
            break;
        case RecordingManager::State::Recording:
            setRecordUiState(RecordUiState::Recording);
            break;
        case RecordingManager::State::Stopping:
            setRecordUiState(RecordUiState::Stopping);
            break;
        case RecordingManager::State::Idle:
            // Idle 不区分结果，也不代表页面没有播放或预览；结束结果单独处理。
            break;
    }
}

void PicoRecordScreenPage::onRecordingFinished(
        unsigned long long, const QString& filePath, bool success, const QString& error) {
    dinfo("%s filepath %s", __func__, qPrintable(filePath));
    if (filePath != mTmpFilePath) {
        return;
    }
    if (!success) {
        derror("Recording failed: %s", qPrintable(error));
        setRecordUiState(RecordUiState::Ready);
        return;
    }
    mUi->stackedWidget->setCurrentIndex(1);
    // 先准备预览，再切到 Stopped；切换时会读取视频信息并显示预览。
    mVideoInfo.reset(new android::videoplayer::VideoInfo(
            mUi->videoPlayerWidget, mTmpFilePath.toStdString()));
    connect(mVideoInfo.get(), SIGNAL(updateWidget()), this,
            SLOT(onUpdateVideoView()));
    setRecordUiState(RecordUiState::Stopped);
}

void PicoRecordScreenPage::onUpdateElapsedTime() {
    QString text = trs(kSecondsRecording).arg(++mElapsedSeconds);
    mUi->timeElapsedLabel->setText(text);
    mRecordTimeTimer.start(kTimerIntervalMs);
}

void PicoRecordScreenPage::onUpdateVideoView() {
    mUi->videoPlayerWidget->repaint();
}

void PicoRecordScreenPage::onVideoPlayingFinished() {
    if (!mVideoPlayerNotifier || sender() != mVideoPlayerNotifier.data())
        return;

    dinfo("%s clearing video player", __func__);
    disconnect(mVideoPlayerNotifier.data(), nullptr, this, nullptr);
    mVideoPlayer.reset();
    RecordingManager::instance().endUiOperation(
            RecordingManager::UiOperation::Playback);
    setRecordUiState(RecordUiState::Stopped);
    dinfo("%s video player cleared", __func__);

    if (mExportAfterPlayback) {
        mExportAfterPlayback = false;
        onSaveButtonClicked();
    }
}

void PicoRecordScreenPage::onChooseSavePathClicked() {
    QString dirPath = QFileDialog::getExistingDirectory(
            nullptr, trs("Choose Location to Save File"),
            getRecordingSaveDirectory(),
            QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);

    if (dirPath.isEmpty()) {
        return;  // User canceled the dialog
    }

    if (!canWriteToDirectory(dirPath)) {
        qDebug() << "The path is not writable:" << dirPath;
        return;
    }

    QSettings settings;
    const QString normalizedPath = QDir::toNativeSeparators(dirPath);
    settings.setValue(Ui::Settings::SCREENREC_SAVE_PATH, normalizedPath);

    // Update save path display on button
    showSavePathOnButton(normalizedPath);
}

void PicoRecordScreenPage::onRecordButtonClicked() {
    auto& manager = RecordingManager::instance();
    QString error;
    const bool accepted = manager.state() == RecordingManager::State::Idle
            ? manager.startRecording(RecordingManager::Source::Ui, {}, &error)
            : manager.stopRecording(&error);
    if (!accepted) derror("Recording request rejected: %s", error.toUtf8().constData());
}

void PicoRecordScreenPage::onPlayStopButtonClicked() {
    if (mState == RecordUiState::Stopped) {
        dinfo("%s Playing video", __func__);
        QString error;
        if (!RecordingManager::instance().beginUiOperation(
                    RecordingManager::UiOperation::Playback, &error)) {
            derror("Playback request rejected: %s", error.toUtf8().constData());
            return;
        }
        auto notifier = std::make_unique<QtVideoPlayerNotifier>();
        mVideoPlayerNotifier = notifier.get();
        connect(mVideoPlayerNotifier.get(), SIGNAL(updateWidget()), this,
                SLOT(onUpdateVideoView()));
        connect(mVideoPlayerNotifier.get(), SIGNAL(videoFinished()), this,
                SLOT(onVideoPlayingFinished()));
        mVideoPlayer = VideoPlayer::create(mTmpFilePath.toStdString(),
                                           mUi->videoPlayerWidget,
                                           std::move(notifier));

        mVideoPlayer->scheduleRefresh(20);
        mVideoPlayer->start();
        setRecordUiState(RecordUiState::Playing);
    } else if (mState == RecordUiState::Playing) {
        dinfo("%s Stopping video", __func__);
        stopPlayback();
        dinfo("%s stopped finished", __func__);
    }
}

void PicoRecordScreenPage::onSaveButtonClicked() {
    if (mState == RecordUiState::Playing) {
        mExportAfterPlayback = true;
        stopPlayback();
        return;
    }

    QString error;
    if (!RecordingManager::instance().beginUiOperation(
                RecordingManager::UiOperation::Export, &error)) {
        derror("Export request rejected: %s", error.toUtf8().constData());
        return;
    }

    auto videoSize = mUi->videoSizeComboBox->currentData().toSize();
    auto containerFormat = mUi->formatComboBox->currentText().toLower();
    bool directlyCopy = (mSourceVideoInfo.format == containerFormat &&
                         mSourceVideoInfo.width == videoSize.width() &&
                         mSourceVideoInfo.height == videoSize.height() &&
                         mSourceVideoInfo.fps == RecordingManager::frameRate());

    auto saveFilePath = buildExportFilePath(containerFormat);
    ConversionTaskBase* task = nullptr;
    if (directlyCopy) {  // Directly copy, no need to re-encode
        task = new FileCopyTask(mTmpFilePath, saveFilePath, videoSize,
                                RecordingManager::frameRate());
    } else {  // Re-encode
        task = new MediaTranscodeTask(mTmpFilePath, saveFilePath, videoSize,
                                      RecordingManager::frameRate());
    }

    QThread* thread = new QThread;
    mConversion.task = task;
    mConversion.thread = thread;
    task->moveToThread(thread);
    connect(thread, &QThread::started, task, &ConversionTaskBase::start);
    connect(task, &ConversionTaskBase::started, this,
            &PicoRecordScreenPage::onConvertingStarted);
    connect(task, &ConversionTaskBase::finished, this,
            &PicoRecordScreenPage::onConvertingFinished);
    connect(task, &ConversionTaskBase::finished, thread, &QThread::quit,
            Qt::DirectConnection);
    connect(thread, &QThread::finished, thread, &QThread::deleteLater);
    connect(thread, &QThread::finished, task, &ConversionTaskBase::deleteLater);
    connect(task, &ConversionTaskBase::finished, task,
            [](bool success, const QString& outputPath) {
                if (!success) {
                    QFile::remove(outputPath);
                }
            });

    ProgressBarDialog progressDialog(this);
    progressDialog.setRange(0, 100);
    progressDialog.setWindowModality(Qt::ApplicationModal);
    progressDialog.setLabelText(trs("File saving in progress"));
    progressDialog.setCancelButtonText(trs("Cancel"));
    progressDialog.setAutoClose(false);
    progressDialog.setAutoReset(false);
    connect(task, &ConversionTaskBase::finished, &progressDialog,
            [&progressDialog, this](bool success, const QString&) {
                if (success) {
                    progressDialog.setLabelText(trs("File saved successfully"));
                    progressDialog.setCancelButtonText(trs("Ok"));
                }
            });
    connect(task, &ConversionTaskBase::progress, &progressDialog,
            &ProgressBarDialog::setValue);
    connect(&progressDialog, &ProgressBarDialog::canceled, task,
            &ConversionTaskBase::stop, Qt::DirectConnection);
    mConversionInProgress = true;
    thread->start();
    progressDialog.exec();
}

void PicoRecordScreenPage::onConvertingStarted() {
    setRecordUiState(RecordUiState::Converting);
}

void PicoRecordScreenPage::onConvertingFinished(bool success, const QString&) {
    mConversionInProgress = false;
    RecordingManager::instance().endUiOperation(RecordingManager::UiOperation::Export);
    mConversion = {};
    if (!success) {
        derror("Failed to convert the video file");
    }
    setRecordUiState(RecordUiState::Stopped);
}
