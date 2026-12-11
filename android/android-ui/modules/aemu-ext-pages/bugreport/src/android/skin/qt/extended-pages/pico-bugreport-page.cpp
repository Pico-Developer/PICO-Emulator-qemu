/*
 * PicoBugReportPage collects user issue reports, including logcat, bugreport,
 * screenshots and contact information.

 * Copyright (c) 2025 ByteDance Ltd. All rights reserved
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

#include "pico-bugreport-page.h"
#include "aemu/base/async/ThreadLooper.h"
#include "aemu/base/files/PathUtils.h"
#include "aemu/base/trackingEvent.h"
#include "android/avd/info.h"
#include "android/base/system/System.h"
#include "android/console.h"
#include "android/emulation/control/ScreenCapturer.h"
#include "android/hw-sensors.h"
#include "android/skin/qt/PicoAlertDialog.h"
#include "android/skin/qt/extended-pages/common.h"
#include "android/skin/qt/function-runner.h"
#include "android/skin/qt/language-manager.h"
#include "android/skin/qt/qt-style-helper.h"
#include "android/update-check/VersionExtractor.h"
#include "android/utils/debug.h"
#include "android/utils/path.h"
#include "ui_pico-bugreport-page.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QIcon>
#include <QPainter>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTimer>
#include <QUuid>
#include <utility>
#include <QtConcurrent/QtConcurrentRun>
#include <vector>

using android::base::PathUtils;
using android::base::RecurrentTask;
using android::base::System;
using android::base::ThreadLooper;
using android::base::Version;
using android::emulation::AdbInterface;
using android::emulation::OptionalAdbCommandResult;
using android::update_check::VersionExtractor;
using pico::QtStyleHelper;
using pico::UiTheme;

static const char kBugReportContext[] = "PicoBugReportPage";
/** Report bug step controls tips information */
static const char kStepsHolderInfo[] = "Please enter the error description";
/** Recv user telephone number or email address */
static const char kContactHolderInfo[] = "Your E-mail (required)";

/** Max description length */
static const int kMaxDescriptionChars = 2000;
static const int kDefaultUnknownAPILevel = 1000;
static const System::Duration kAdbCommandTimeoutMs = System::kInfinite;
static const System::Duration kTaskInterval = 1000;  // ms
static constexpr int kSpinnerFrameIntervalMs = 50;
static constexpr int kSpinnerRotationStepDegrees = 30;
static constexpr int kSpinnerFrameCount =
        360 / kSpinnerRotationStepDegrees;
static constexpr int kSpinnerLogicalSize = 16;
static constexpr int kSpinnerRenderScale = 4;

/** Freshdesk Config **/
[[maybe_unused]] static const char kFreshdeskGroupid[] = "000000000000";
[[maybe_unused]] static const char kFreshdeskUrl_CN[] = "https://example.invalid";
[[maybe_unused]] static const char kFreshdeskUrl_Global[] = "https://example.invalid";

#define TIME_FORMAT "yyyy-MM-dd hh:mm:ss zzz"
#define TIME_STRING \
    qPrintable(QDateTime::currentDateTime().toString(TIME_FORMAT))

PicoBugReportPage::PicoBugReportPage(QWidget* parent)
    : QWidget(parent),
      mUi(new Ui::PicoBugReportPage),
      mTask(
              ThreadLooper::get(),
              [this]() {
                  // Refresh and load data only after boot up.
                  if (getConsoleAgents()->settings->guest_boot_completed()) {
                      refreshContents();
                      return false;
                  } else {
                      return true;
                  }
              },
              kTaskInterval) {
    mUi->setupUi(this);
    this->initForm();
}

PicoBugReportPage::~PicoBugReportPage() {
    delete mUi;

    // Stop the async timer
    mTask.stopAsync();

    // Clean up the temporary files
    if (System::get()->pathIsFile(mSavingStates.adbBugreportFilePath)) {
        System::get()->deleteFile(mSavingStates.adbBugreportFilePath);
    }
    if (System::get()->pathIsFile(mSavingStates.screenshotFilePath)) {
        System::get()->deleteFile(mSavingStates.screenshotFilePath);
    }

    // We need to cancel these running adb commands, as their result callbacks
    // may call runOnUiThread on an already destroyed EmulatorQtWindow instance.
    // Cancelling will ensure the result callback is not called.
    if (mAdbLogcat) {
        mAdbLogcat->cancel();
    }
    if (mAdbBugreport) {
        mAdbBugreport->cancel();
    }
    if (mScreenshotFuture.isRunning()) {
        mScreenshotFuture.cancel();
    }
}

void PicoBugReportPage::updateThemeStyle(const QString& qss) {
    this->setStyleSheet(qss);
    applyThemeToSpinner();
}

void PicoBugReportPage::setAdbInterface(android::emulation::AdbInterface* adb) {
    mAdb = adb;
}

void PicoBugReportPage::initForm() {
    updateVersionLabels();
    updateSendButtonState(false);
    mUi->reportDataPlainTextEdit->setReadOnly(true);
    mUi->reportDataPlainTextEdit->setFocusPolicy(Qt::NoFocus);
    mUi->reproStepsPlainTextEdit->setPlaceholderText(trs(kStepsHolderInfo));
    mUi->contactLineEdit->setPlaceholderText(trs(kContactHolderInfo));
    mUi->contactLineEdit->hide();
    mUi->sendReportButton->hide();

    if (getConsoleAgents()->settings->android_qemu_mode()) {
        setAdbInterface(AdbInterface::createGlobalOwnThread());
    }

    connect(&mScreenshotWatcher, &QFutureWatcher<bool>::finished, this,
            &PicoBugReportPage::onScreenshotFinished);

    connect(mUi->reproStepsPlainTextEdit, &QPlainTextEdit::textChanged, this,
            &PicoBugReportPage::onReproStepsPteTextChanged);

    connect(mUi->contactLineEdit, &QLineEdit::editingFinished, this,
            &PicoBugReportPage::onContactLeEditingFinished);

    connect(mUi->reportDataCheckBox, &QCheckBox::stateChanged, this,
            &PicoBugReportPage::onRdCheckBoxStateChanged);

    connect(mUi->sendReportButton, &QPushButton::clicked, this,
            &PicoBugReportPage::onSendReportButtonClicked);

    connect(LANGUAGE_MANAGER, &LanguageManager::languageChanged, this,
            &PicoBugReportPage::onLanguageChanged);
}

void PicoBugReportPage::updateVersionLabels() {
    // Update emulator version label
    QString emuVersionStr = "Unknown";
    Version curVersion = VersionExtractor().getCurrentVersion();
    if (curVersion.isValid()) {
        emuVersionStr = QString(curVersion.toString().c_str());
    }
    mUi->emuVersionLabel->setText(emuVersionStr);

    // Update OS version label
    auto avdInfo = getConsoleAgents()->settings->avdInfo();
    QString romVersionStr = extractRomVersion(avdInfo_getRomVersion(avdInfo));
    if (romVersionStr.isEmpty()) {
        romVersionStr = "Unknown";
    }
    mUi->osVersionLabel->setText(romVersionStr);
}

void PicoBugReportPage::applyThemeToSpinner() {
    const bool wasRunning =
            mSpinnerTimer != nullptr && mSpinnerTimer->isActive();

    if (mSpinnerTimer == nullptr) {
        mSpinnerTimer = new QTimer(this);
        mSpinnerTimer->setInterval(kSpinnerFrameIntervalMs);
        connect(mSpinnerTimer, &QTimer::timeout, this,
                &PicoBugReportPage::updateSpinnerFrame);
    }

    const QString spinnerResourcePath =
            QtStyleHelper::getInstance()->themePath() + "/spinner_loading";

    // Load and rasterize each theme resource only once. Theme changes must
    // preserve the current animation frame.
    if (!mSpinnerInitialized ||
        mSpinnerResourcePath != spinnerResourcePath) {
        mSpinnerInitialized = true;
        mSpinnerResourcePath = spinnerResourcePath;
        const QSize spinnerRenderSize(kSpinnerLogicalSize *
                                              kSpinnerRenderScale,
                                      kSpinnerLogicalSize *
                                              kSpinnerRenderScale);
        mSpinnerPixmap =
                QIcon(mSpinnerResourcePath).pixmap(spinnerRenderSize);
        mSpinnerPixmap.setDevicePixelRatio(1.0);
        if (!mSpinnerPixmap.isNull() &&
            mSpinnerPixmap.size() != spinnerRenderSize) {
            mSpinnerPixmap = mSpinnerPixmap.scaled(
                    spinnerRenderSize, Qt::KeepAspectRatio,
                    Qt::SmoothTransformation);
        }
        mSpinnerFrames.clear();
        if (!mSpinnerPixmap.isNull()) {
            cacheSpinnerFrames();
        }
    }

    if (mSpinnerFrames.isEmpty()) {
        mSpinnerTimer->stop();
        mUi->spinnerLabel->clear();
        return;
    }

    mUi->spinnerLabel->setPixmap(
            mSpinnerFrames.at(mSpinnerRotation / kSpinnerRotationStepDegrees));
    if (wasRunning) {
        mSpinnerTimer->start();
    }
}

void PicoBugReportPage::cacheSpinnerFrames() {
    mSpinnerFrames.clear();
    mSpinnerFrames.reserve(kSpinnerFrameCount);

    const QSize frameSize(kSpinnerLogicalSize * kSpinnerRenderScale,
                          kSpinnerLogicalSize * kSpinnerRenderScale);
    for (int frameIndex = 0; frameIndex < kSpinnerFrameCount; ++frameIndex) {
        QPixmap frame(frameSize);
        frame.fill(Qt::transparent);

        QPainter painter(&frame);
        painter.setRenderHints(QPainter::Antialiasing |
                               QPainter::SmoothPixmapTransform);
        painter.translate(frameSize.width() / 2.0,
                          frameSize.height() / 2.0);
        painter.rotate(frameIndex * kSpinnerRotationStepDegrees);
        painter.translate(-frameSize.width() / 2.0,
                          -frameSize.height() / 2.0);
        painter.drawPixmap((frameSize.width() - mSpinnerPixmap.width()) / 2,
                           (frameSize.height() - mSpinnerPixmap.height()) / 2,
                           mSpinnerPixmap);
        frame.setDevicePixelRatio(kSpinnerRenderScale);

        mSpinnerFrames.append(std::move(frame));
    }
}

void PicoBugReportPage::updateSpinnerFrame() {
    if (mSpinnerFrames.isEmpty()) {
        return;
    }

    mUi->spinnerLabel->setPixmap(
            mSpinnerFrames.at(mSpinnerRotation / kSpinnerRotationStepDegrees));
    mSpinnerRotation =
            (mSpinnerRotation + kSpinnerRotationStepDegrees) % 360;
}

void PicoBugReportPage::updateSendButtonState(bool enabled) {
    auto button = mUi->sendReportButton;
    auto qssHelper = QtStyleHelper::getInstance();
    qssHelper->setButtonEnabled(button, qssHelper->currentTheme(), false);
}

void PicoBugReportPage::showSpinnerLabels(bool visible) {
    if (visible) {
        applyThemeToSpinner();
        if (mSpinnerTimer != nullptr && !mSpinnerFrames.isEmpty()) {
            mSpinnerTimer->start();
        }
    } else if (mSpinnerTimer != nullptr) {
        mSpinnerTimer->stop();
    }

    mUi->spinnerLabel->setVisible(visible);
    mUi->collectingLabel->setVisible(visible);
}

bool PicoBugReportPage::isValidEmail(const QString& email) const {
    static const QRegularExpression re(
            R"(^[A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\.[A-Za-z]{2,}$)");
    if (email.isEmpty() || email.length() > 254 || email.contains("..") ||
        email.contains("._") || email.contains(".@")) {
        return false;
    }

    QRegularExpressionMatch match = re.match(email);
    return match.hasMatch();
}

QString PicoBugReportPage::buildBugReportFileName() const {
    // Get AVD (device) name from emulator settings
    const char* rawDeviceName =
            avdInfo_getName(getConsoleAgents()->settings->avdInfo());

    QString deviceName = rawDeviceName ? QString::fromUtf8(rawDeviceName)
                                       : QStringLiteral("UNKNOWN_DEVICE");

    // Use local system time as timestamp
    QString timestamp =
            QDateTime::currentDateTime().toString("yyyy-MM-dd-hh-mm-ss");

    // Generate a random UUID without braces
    QString uuid = QUuid::createUuid().toString(QUuid::WithoutBraces);

    // Format final filename: bugreport-<device>-<time>-<uuid>
    return QStringLiteral("bugreport-%1-%2-%3")
            .arg(deviceName, timestamp, uuid);
}

QString PicoBugReportPage::extractRomVersion(const QString& input) const {
    // 12-digit timestamp + rest of string, as example:
    // input:
    // "c000_rf01_bv1.0.1_sv0.7.0_202601140208_picosdk_spaceos_x86_64_b0_userdebug"
    // output: "202601140208_picosdk_spaceos_x86_64_b0_userdebug"
    static const QRegularExpression re(R"(\d{12}_.*$)");
    QRegularExpressionMatch match = re.match(input);
    if (match.hasMatch()) {
        return match.captured(0);
    }
    return input;
}

QString PicoBugReportPage::trs(const QString& sourceText,
                               const QString& disambiguation) const {
    return QCoreApplication::translate(kBugReportContext,
                                       qPrintable(sourceText),
                                       qPrintable(disambiguation));
}

void PicoBugReportPage::onContactLeEditingFinished() {
    QString input = mUi->contactLineEdit->text().trimmed();
    if (!isValidEmail(input)) {
        // Todo: show error message
        return;
    }
}

void PicoBugReportPage::onRdCheckBoxStateChanged(int arg1) {
    if (Qt::Checked == arg1) {
        if (mAdbBugreport && mAdbBugreport->inFlight()) {
            showSpinnerLabels(true);
            updateSendButtonState(false);
        }
    } else {
        showSpinnerLabels(false);
        updateSendButtonState(true);
    }
}

void PicoBugReportPage::onReproStepsPteTextChanged() {
    QPlainTextEdit* pltEdit = mUi->reproStepsPlainTextEdit;
    QString text = pltEdit->toPlainText().trimmed();

    // No need to adjust when under limit
    if (text.length() <= kMaxDescriptionChars) {
        return;
    }

    QTextCursor textCursor = pltEdit->textCursor();
    int pos = textCursor.position();
    int overflow = text.length() - kMaxDescriptionChars;

    // Remove overflow characters near cursor
    QString trimmed = text;
    const int removePos = qMax(0, pos - overflow);
    trimmed.remove(removePos, overflow);

    // Block signals to avoid recursive textChanged
    QSignalBlocker blocker(pltEdit);
    pltEdit->setPlainText(trimmed);

    // Restore cursor position as close as possible
    pos = qMax(0, pos - overflow);
    textCursor = pltEdit->textCursor();
    textCursor.setPosition(pos);
    pltEdit->setTextCursor(textCursor);
}

void PicoBugReportPage::onLanguageChanged(const QString& lang) {
    Q_UNUSED(lang)

    // To preserve these special pieces of information and restore them, you
    // need to remember them before using retranslateUi
    QString emuVersionText = mUi->emuVersionLabel->text();
    QString osVersionText = mUi->osVersionLabel->text();
    QString logcatText = mUi->reportDataPlainTextEdit->toPlainText();
    QString reproStepText = mUi->reproStepsPlainTextEdit->toPlainText();

    mUi->retranslateUi(this);

    // To restore the previously saved data and reapply it to the controls
    mUi->emuVersionLabel->setText(emuVersionText);
    mUi->osVersionLabel->setText(osVersionText);
    mUi->reportDataPlainTextEdit->setPlainText(logcatText);
    mUi->reproStepsPlainTextEdit->setPlainText(reproStepText);
    mUi->reproStepsPlainTextEdit->setPlaceholderText(trs(kStepsHolderInfo));
    mUi->contactLineEdit->setPlaceholderText(trs(kContactHolderInfo));
}
void PicoBugReportPage::onSendReportButtonClicked() {
    // Business feedback submission is disabled.
}

void PicoBugReportPage::onScreenshotFinished() {
    if (mScreenshotFuture.result()) {
        if (System::get()->pathIsFile(mSavingStates.screenshotFilePath) &&
            System::get()->pathCanRead(mSavingStates.screenshotFilePath)) {
            mSavingStates.screenshotSucceed = true;
            QPixmap image(mSavingStates.screenshotFilePath.c_str());
            int height = mUi->screenshotImageLabel->height();
            int width = mUi->screenshotImageLabel->width();
            mUi->screenshotImageLabel->setPixmap(
                    image.scaled(width, height, Qt::KeepAspectRatio));
        }
    } else {
        mUi->screenshotImageLabel->setText(
                trs("There was an error while capturing screenshot."));
    }
}

bool PicoBugReportPage::saveDataToFile(const std::string& filePath,
                                       const char* data,
                                       size_t length) const {
    // Validate input early to avoid useless I/O calls.
    if (!data || length <= 0) {
        return false;
    }

    // Ensure atomic write (write to temp file then commit)
    QSaveFile file(QString::fromStdString(filePath));
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }

    // Write all bytes to file
    const qint64 bytesWritten = file.write(data, length);
    if (bytesWritten != length) {
        file.cancelWriting();
        return false;
    }

    // Commit file to the final path
    return file.commit();
}

void PicoBugReportPage::copyFileIntoDir(const std::string& srcFilePath,
                                        const std::string& dstDirPath) const {
    if (path_is_regular(srcFilePath.c_str())) {
        std::filesystem::path srcFile(srcFilePath);
        std::string filename = srcFile.filename().string();
        std::string dstFilePath =
                ::android::base::pj(dstDirPath.c_str(), filename.c_str());
        path_copy_file(dstFilePath.c_str(), srcFilePath.c_str());
        LOG(INFO) << "copyFileIntoDir: " << srcFilePath << "  ->  "
                  << dstFilePath;
    }
}

bool PicoBugReportPage::saveBugReportTo(const std::string& savingPath) {
    if (savingPath.empty() || path_mkdir_if_needed(savingPath.data(), 0755)) {
        LOG(INFO) << "The bugreport save location is not set.";
        return false;
    }

    // Package the report directory into a zip file
    collectBugReportAssets(savingPath);
    if (!zipBugReportDirectory(savingPath)) {
        return false;
    }

    // Upload the zip file to Freshdesk
    QString zipFilePath = QString::fromStdString(savingPath) + ".zip";
    QFileInfo zipFileInfo(zipFilePath);
    if (!zipFileInfo.exists() || !zipFileInfo.isFile()) {
        LOG(ERROR) << "Bugreport zip file not found: "
                   << zipFilePath.toStdString();
        return false;
    }

    QString reproSteps = mUi->reproStepsPlainTextEdit->toPlainText();
    QString timeStr =
            QDateTime::currentDateTime().toString("yyyy-MM-dd hh:mm:ss");
    QString desc = reproSteps.isEmpty() ? (timeStr + ": no error description")
                                        : (timeStr + ": " + reproSteps);

    // Small files (< 20MB) go to Freshdesk, larger ones go via Slardar.
    bool uploadToFreshdesk = zipFileInfo.size() < 20 * 1024 * 1024;
    double sizeKB = static_cast<double>(zipFileInfo.size()) / 1024.0;
    double sizeMB = sizeKB / 1024.0;
    QString infoMsg =
            QString("Bugreport file size is %1MB = %2KB, %3 20MB, upload to %4")
                    .arg(sizeMB, 0, 'f', 2)
                    .arg(sizeKB, 0, 'f', 2)
                    .arg(uploadToFreshdesk ? "<" : ">")
                    .arg(uploadToFreshdesk ? "Freshdesk" : "Slardar");
    LOG(INFO) << infoMsg.toStdString();
    return uploadFeedBackToFreshdesk(zipFilePath.toStdString(),
                                     desc.toStdString(), uploadToFreshdesk);
}

void PicoBugReportPage::collectBugReportAssets(const std::string& savingPath) {
    // adb bugreport (zip or plain text)
    if (mUi->reportDataCheckBox->isChecked() &&
        mSavingStates.adbBugreportSucceed) {
        bool isZip = PathUtils::extension(mSavingStates.adbBugreportFilePath) ==
                     ".zip";
        std::string bugreportBaseName =
                isZip ? "bugreport.zip" : "bugreport.txt";
        path_copy_file(PathUtils::join(savingPath, bugreportBaseName).c_str(),
                       mSavingStates.adbBugreportFilePath.c_str());
    }

    // Screenshot (png)
    if (mUi->screenshotCheckBox->isChecked() &&
        mSavingStates.screenshotSucceed) {
        std::string screenshotBaseName = "screenshot.png";
        path_copy_file(PathUtils::join(savingPath, screenshotBaseName).c_str(),
                       mSavingStates.screenshotFilePath.c_str());
    }

    // Repro steps
    std::string reproSteps =
            mUi->reproStepsPlainTextEdit->toPlainText().toStdString();
    if (!reproSteps.empty()) {
        auto reproStepsFilePath =
                PathUtils::join(savingPath, "repro_steps.txt");
        saveDataToFile(reproStepsFilePath, reproSteps.c_str(),
                       reproSteps.length());
    }

    std::string tempDir = System::get()->getTempDir();

    // Tracker log
    std::string trackerLogPath =
            ::android::base::pj(tempDir, "tracker-log/tracker.log");
    copyFileIntoDir(trackerLogPath, savingPath);

    // Native info json
    std::string nativeInfoPath =
            ::android::base::pj(tempDir, "nativeInfo.json");
    copyFileIntoDir(nativeInfoPath, savingPath);

    // Emulator / OpenGL logs (paths come from environment variables)
    std::string emuLogPath = System::get()->envGet("PICO_EMU_LOG_PATH");
    copyFileIntoDir(emuLogPath, savingPath);

    std::string glLogPath = System::get()->envGet("PICO_EMU_OPENGL_LOG_PATH");
    copyFileIntoDir(glLogPath, savingPath);

    std::string glCtxLogPath =
            System::get()->envGet("PICO_EMU_OPENGL_CTX_LOG_PATH");
    copyFileIntoDir(glCtxLogPath, savingPath);
}

bool PicoBugReportPage::zipBugReportDirectory(const std::string& savingPath) {
    // Resolve report directory and target zip path
    const QString reportDirPath = QString::fromStdString(savingPath);
    const QString zipFilePath = reportDirPath + ".zip";

    // Collect files under reportDir (flat, no sub-directories)
    QDir dir(reportDirPath);
    dir.setFilter(QDir::Files | QDir::NoDotAndDotDot);
    const QFileInfoList fileInfos = dir.entryInfoList();
    if (fileInfos.isEmpty()) {
        LOG(ERROR) << "No files to archive in bugreport directory";
        return false;
    }

    // Resolve minizip from the launcher root. The GUI QEMU executable may
    // live below a macOS application bundle.
    const QString appRoot = QString::fromStdString(
            System::get()->getLauncherDirectory());
#ifdef _WIN32
    const QString minizipExe = QDir(appRoot).absoluteFilePath("minizip.exe");
#else
    const QString minizipExe = QDir(appRoot).absoluteFilePath("minizip");
#endif

    // Run: minizip -a -j <zipFilePath> <file1> <file2> ...
    QStringList args;
    args << "-a" << "-j" << zipFilePath;
    for (const QFileInfo& info : fileInfos) {
        args << info.absoluteFilePath();
    }

    const QString cmd = minizipExe + " " + args.join(" ");
    const int exitCode = std::system(cmd.toStdString().c_str());
    if (exitCode != 0) {
        LOG(ERROR) << "minizip failed, exit code = " << exitCode;
        return false;
    }
    return true;
}

bool PicoBugReportPage::uploadFeedBackToFreshdesk(
        const std::string& logFilePath,
        const std::string& messageBody,
        bool attachFile) {
    return false;
}

void PicoBugReportPage::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);

    // Start a background refresh of screenshot, logcat and adb bugreport when
    // the page is shown, but only if no related capture job is currently
    // running and this task itself is not already in flight.
    bool bugreportRunning = mAdbBugreport && mAdbBugreport->inFlight();
    bool logcatRunning = mAdbLogcat && mAdbLogcat->inFlight();
    bool screenshotRunning = mScreenshotFuture.isRunning();

    bool anyRunning = bugreportRunning || logcatRunning || screenshotRunning;
    if (!anyRunning && !mTask.inFlight()) {
        mTask.start(true);
    }
}

void PicoBugReportPage::refreshContents() {
    // clean up the content loaded from last time.
    mUi->reportDataPlainTextEdit->clear();
    mUi->reproStepsPlainTextEdit->clear();
    mUi->screenshotImageLabel->clear();

    // check if save location is set
    if (mSavingStates.saveLocation.empty()) {
        mSavingStates.saveLocation = getScreenshotSaveDirectory().toStdString();
    }
    if (!mSavingStates.saveLocation.empty() &&
        System::get()->pathIsDir(mSavingStates.saveLocation) &&
        System::get()->pathCanWrite(mSavingStates.saveLocation)) {
        // Reset bugreportSavedSucceed to avoid using stale bugreport folder.
        mSavingStates.bugreportSavedSucceed = false;
        loadAdbLogcat();
        loadAdbBugreport();
        loadScreenshotImage();
    } else {
        LOG(ERROR) << qPrintable(
                trs("The bugreport save location is invalid."));
    }
}

void PicoBugReportPage::loadAdbBugreport() {
    // Avoid generating adb bugreport multiple times while in execution.
    if (!mAdb || (mAdbBugreport && mAdbBugreport->inFlight())) {
        return;
    }

    mSavingStates.adbBugreportSucceed = false;
    updateSendButtonState(false);
    if (mUi->reportDataCheckBox->isChecked()) {
        showSpinnerLabels(true);
    }

    auto filePath = PathUtils::join(System::get()->getTempDir(),
                                    buildBugReportFileName().toStdString());
    // In reference to
    // platform/frameworks/native/cmds/dumpstate/bugreport-format.md
    // Issue different command args given the API level
    int apiLevel = avdInfo_getApiLevel(getConsoleAgents()->settings->avdInfo());
    bool isNougatOrHigher =
            (apiLevel != kDefaultUnknownAPILevel && apiLevel > 23);
    if (apiLevel == kDefaultUnknownAPILevel &&
        avdInfo_isMarshmallowOrHigher(
                getConsoleAgents()->settings->avdInfo())) {
        isNougatOrHigher = true;
    }

    if (isNougatOrHigher)
        filePath.append(".zip");
    else
        filePath.append(".txt");
    bool wantOutput = !isNougatOrHigher;

    mAdbBugreport = mAdb->runAdbCommand(
            (isNougatOrHigher) ? std::vector<std::string>{"bugreport", filePath}
                               : std::vector<std::string>{"bugreport"},
            [this, filePath,
             wantOutput](const OptionalAdbCommandResult& result) {
                mAdbBugreport.reset();
                bool success = (result && result->exit_code == 0);
                if (success && wantOutput) {
                    std::string s(
                            std::istreambuf_iterator<char>(*result->output),
                            {});
                    success = saveDataToFile(filePath, s.c_str(), s.length());
                }
                runOnEmuUiThread([this, success, filePath] {
                    updateSendButtonState(true);
                    showSpinnerLabels(false);
                    if (System::get()->pathIsFile(
                                mSavingStates.adbBugreportFilePath)) {
                        System::get()->deleteFile(
                                mSavingStates.adbBugreportFilePath);
                        mSavingStates.adbBugreportFilePath.clear();
                    }
                    if (success) {
                        mSavingStates.adbBugreportSucceed = true;
                        mSavingStates.adbBugreportFilePath = filePath;
                    } else {
                        LOG(WARNING) << qPrintable(
                                trs("There was an error while generating "
                                    "adb bugreport"));
                    }
                });
            },
            kAdbCommandTimeoutMs, wantOutput);
}

void PicoBugReportPage::loadAdbLogcat() {
    // Avoid generating adb logcat multiple times while in execution.
    if (!mAdb || (mAdbLogcat && mAdbLogcat->inFlight())) {
        return;
    }

    // After apiLevel 19, buffer "all" become available
    int apiLevel = avdInfo_getApiLevel(getConsoleAgents()->settings->avdInfo());
    mAdbLogcat = mAdb->runAdbCommand(
            (apiLevel != kDefaultUnknownAPILevel && apiLevel > 19)
                    ? std::vector<std::string>{"logcat", "-b", "all", "-d"}
                    : std::vector<std::string>{"logcat", "-b", "events", "-b",
                                               "main", "-b", "radio", "-b",
                                               "system", "-d"},
            [this](const OptionalAdbCommandResult& result) {
                mAdbLogcat.reset();
                if (!result || result->exit_code || !result->output) {
                    runOnEmuUiThread([this] {
                        mUi->reportDataPlainTextEdit->setPlainText(trs(
                                "There was an error while loading adb logcat"));
                    });
                } else {
                    std::string s(
                            std::istreambuf_iterator<char>(*result->output),
                            {});
                    runOnEmuUiThread([this, s] {
                        mUi->reportDataPlainTextEdit->setPlainText(
                                QString::fromStdString(s));
                    });
                }
            },
            kAdbCommandTimeoutMs, true);
}

void PicoBugReportPage::loadScreenshotImage() {
    if (mScreenshotFuture.isRunning()) {
        return;
    }

    // Delete previously taken screenshot if it exists
    if (System::get()->pathIsFile(mSavingStates.screenshotFilePath)) {
        System::get()->deleteFile(mSavingStates.screenshotFilePath);
        mSavingStates.screenshotFilePath.clear();
    }

    int displayId = 0;
    if (android_foldable_is_pixel_fold() && android_foldable_is_folded()) {
        displayId = android_foldable_pixel_fold_second_display_id();
    }

    mSavingStates.screenshotSucceed = false;
    mScreenshotFuture = QtConcurrent::run([this, displayId]() -> bool {
        return android::emulation::captureScreenshot(
                System::get()->getTempDir().c_str(),
                &mSavingStates.screenshotFilePath, displayId);
    });
    mScreenshotWatcher.setFuture(mScreenshotFuture);
}
