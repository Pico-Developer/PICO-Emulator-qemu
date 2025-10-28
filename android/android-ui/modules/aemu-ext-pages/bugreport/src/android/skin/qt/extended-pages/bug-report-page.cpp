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

#include "android/skin/qt/extended-pages/bug-report-page.h"

#include <QtConcurrent/qtconcurrentrun.h>
#include <curl/curl.h>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QElapsedTimer>
#include <QEvent>
#include <QFileDialog>
#include <QFontMetrics>
#include <QFrame>
#include <QFuture>
#include <QLabel>
#include <QMessageBox>
#include <QMovie>
#include <QPixmap>
#include <QRegularExpression>
#include <QUrl>
#include <QWidget>
#include <QtCore>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string_view>
#include <vector>

#include "aemu/base/StringFormat.h"
#include "aemu/base/Uri.h"
#include "aemu/base/Uuid.h"
#include "aemu/base/Version.h"
#include "aemu/base/async/ThreadLooper.h"
#include "aemu/base/files/PathUtils.h"
#include "aemu/base/trackingEvent.h"
#include "android/avd/info.h"
#include "android/base/system/System.h"
#include "android/console.h"
#include "android/emulation/control/ScreenCapturer.h"
#include "android/emulation/control/globals_agent.h"
#include "android/hw-sensors.h"
#include "android/metrics/UiEventTracker.h"
#include "android/skin/qt/PicoAlertDialog.h"
#include "android/skin/qt/extended-pages/common.h"
#include "android/skin/qt/function-runner.h"
#include "android/skin/qt/language-manager.h"
#include "android/skin/qt/qt-style-helper.h"
#include "android/skin/qt/raised-material-button.h"
#include "android/update-check/UpdateChecker.h"
#include "android/update-check/VersionExtractor.h"
#include "android/utils/debug.h"
#include "android/utils/dirscanner.h"
#include "android/utils/path.h"
#include "studio_stats.pb.h"
#include "ui_bug-report-page.h"

using android::base::PathUtils;
using android::base::StringAppendFormat;
using android::base::StringFormat;
using android::base::System;
using android::base::ThreadLooper;
using android::base::Uri;
using android::base::Uuid;
using android::emulation::AdbInterface;
using android::emulation::OptionalAdbCommandResult;
using pico::QtStyleHelper;
using pico::UiTheme;

static const int kDefaultUnknownAPILevel = 1000;
static const int kReproStepsCharacterLimit = 2000;
static const System::Duration kAdbCommandTimeoutMs = System::kInfinite;
static const System::Duration kTaskInterval = 1000;  // ms

/** Report bug step controls tips information */
static const char kStepsHolderInfo[] = "Please enter the error description";
/** Recv user telephone number or email address */
static const char kContactHolderInfo[] = "Your E-mail (required)";

// 用于上传日志, 根据实际情况修改
/** Freshdesk Config **/
static const char kFreshdeskGroupid[] = "xxxxxxxxxxxx";
static const char kFreshdeskUrl[] =
        "https://google.com";

/** Use the macro to translate text */
#define TR(text) qApp->translate("BugreportPage", text)

///////////////////BugreportPage///////////////////////
BugreportPage::BugreportPage(QWidget* parent)
    : QWidget(parent),
      mUi(new Ui::BugreportPage),
      mBugTracker(new UiEventTracker(
              android_studio::EmulatorUiEvent::BUTTON_PRESS,
              android_studio::EmulatorUiEvent::EXTENDED_BUG_TAB)),
      mReproSteps(std::string()),
      mUserContactInfo(std::string()),
      mTask(
              [this] {
                  if (getConsoleAgents()->settings->guest_boot_completed()) {
                      refreshContents();
                      return false;
                  } else {
                      return true;
                  }
              },
              kTaskInterval) {
    mUi->setupUi(this);

    if (getConsoleAgents()->settings->android_qemu_mode()) {
        setAdbInterface(
                android::emulation::AdbInterface::createGlobalOwnThread());
    }

    connect(this, &BugreportPage::start, &mTask, &pico::QtLoopTask::start);

    android::update_check::VersionExtractor versionExtrator;
    android::base::Version currentVersion = versionExtrator.getCurrentVersion();
    QString versionStr = currentVersion.isValid()
                                 ? QString(currentVersion.toString().c_str())
                                 : "Unknown";
    mUi->bug_emulatorVersionLabel->setText(versionStr);

    const char* romVersion =
            avdInfo_getRomVersion(getConsoleAgents()->settings->avdInfo());
    QString version = getEffectiveRomVersion(romVersion);
    mUi->labelOSVersionInfo->setText(version.isEmpty() ? "Unknown" : version);

    mUi->bug_reproStepsTextEdit->installEventFilter(this);
    mUi->bug_reproStepsTextEdit->setPlaceholderText(TR(kStepsHolderInfo));
    mUi->lineEditContact->setPlaceholderText(TR(kContactHolderInfo));

    connect(LANGUAGE_MANAGER, &LanguageManager::languageChanged, this,
            &BugreportPage::on_updateTranslateText);
    enableInput(false);
}

BugreportPage::~BugreportPage() {
    // Stop the async timer;
    // mTask.stopAsync();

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
}

void BugreportPage::setAdbInterface(AdbInterface* adb) {
    mAdb = adb;
}

void BugreportPage::updateThemeStyle(const QString& styleQss) {
    this->setStyleSheet(styleQss);
}

void BugreportPage::updateTheme() {
    QMovie* movie = new QMovie(this);
    QString themePath = QtStyleHelper::getInstance()->themePath();
    movie->setFileName(themePath + "/circular_spinner");
    if (movie->isValid()) {
        movie->start();
        mUi->bug_circularSpinner->setMovie(movie);
    }
}

void BugreportPage::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);

    // Refresh contents for screenshot, logcat and adb bugreport
    // every time page is shown unless its underlying command is still ongoing
    bool logcatInFlight = mAdbLogcat && mAdbLogcat->inFlight();
    bool bugreportInFlight = mAdbBugreport && mAdbBugreport->inFlight();
    if (!mTask.inFlight() && !logcatInFlight && !bugreportInFlight) {
        emit start();
    }
}

void BugreportPage::refreshContents() {
    runOnEmuUiThread([&] {
        // clean up the content loaded from last time.
        mUi->bug_bugReportTextEdit->clear();
        mUi->bug_reproStepsTextEdit->clear();
        mUi->bug_screenshotImage->clear();
    });

    // check if save location is set
    if (mSavingStates.saveLocation.empty()) {
        mSavingStates.saveLocation = getScreenshotSaveDirectory().toStdString();
    }

    if (!mSavingStates.saveLocation.empty() &&
        System::get()->pathIsDir(mSavingStates.saveLocation) &&
        System::get()->pathCanWrite(mSavingStates.saveLocation)) {
        // Reset bugreportSavedSucceed to avoid using stale bugreport folder
        mSavingStates.bugreportSavedSucceed = false;

        loadScreenshotImage();
        loadAdbLogcat();
        loadAdbBugreport();
    } else {
        LOG(ERROR) << "The bugreport save location is invalid.";
    }
}

void BugreportPage::enableInput(bool enabled) {
    UiTheme theme = QtStyleHelper::getInstance()->currentTheme();
    QtStyleHelper::getInstance()->setButtonEnabled(mUi->bug_sendButton, theme,
                                                   enabled);
}

void BugreportPage::showSpinningWheelAnimation(bool enabled) {
    if (!mUi->bug_circularSpinner->movie()) {
        QMovie* movie = new QMovie(this);
        QString themePath = QtStyleHelper::getInstance()->themePath();
        movie->setFileName(themePath + "/circular_spinner");
        if (movie->isValid()) {
            movie->start();
            mUi->bug_circularSpinner->setMovie(movie);
        }
    }

    if (enabled) {
        mUi->bug_circularSpinner->show();
        mUi->bug_collectingLabel->show();
    } else {
        mUi->bug_circularSpinner->hide();
        mUi->bug_collectingLabel->hide();
    }
}

void BugreportPage::on_bug_bugReportCheckBox_clicked() {
    if (mUi->bug_bugReportCheckBox->isChecked()) {
        if (mAdbBugreport && mAdbBugreport->inFlight()) {
            showSpinningWheelAnimation(true);
            enableInput(false);
        }
    } else {
        showSpinningWheelAnimation(false);
        enableInput(true);
    }
}

void BugreportPage::on_bug_reproStepsTextEdit_textChanged() {
    QString textContent = mUi->bug_reproStepsTextEdit->toPlainText();
    int length = textContent.count();
    int maxLength = kReproStepsCharacterLimit;
    if (length > kReproStepsCharacterLimit) {
        int position = mUi->bug_reproStepsTextEdit->textCursor().position();
        QTextCursor textCursor = mUi->bug_reproStepsTextEdit->textCursor();
        textContent.remove(position - (length - maxLength), length - maxLength);
        mUi->bug_reproStepsTextEdit->setPlainText(textContent);
        textCursor.setPosition(position - (length - maxLength));
        mUi->bug_reproStepsTextEdit->setTextCursor(textCursor);
    }
}

void BugreportPage::on_bug_sendButton_clicked() {
    enableInput(false);
    mBugTracker->increment("ON_SAVE");

    QString email = mUi->lineEditContact->text();
    if (!isValidEmail(email)) {
        LOG(ERROR) << "Email is not valid: " << email.toStdString();
        runOnEmuUiThread([&] {
            PicoAlertDialog dialog(
                    TR("Send failed<br>Please check the email address"),
                    PicoAlertDialog::Ok, PicoAlertDialog::Ok, this);
            dialog.button(PicoAlertDialog::Ok)->setText(TR("Ok"));
            dialog.exec();
        });
        enableInput(true);
        return;
    }

    auto savingDir =
            ::android::base::pj(System::get()->getTempDir(), "bugreport");
    path_delete_dir_contents(savingDir.c_str());
    auto savingPath = PathUtils::join(savingDir, generateUniqueBugreportName());

#if QT_VERSION >= 0x060000
    QFuture<bool> future = QtConcurrent::run(&BugreportPage::saveBugReportTo,
                                             this, savingPath);
#else
    QFuture<bool> future = QtConcurrent::run(
            this, &BugreportPage::saveBugReportTo, savingPath);
#endif  // QT_VERSION

    if (future.result()) {
        PicoAlertDialog dialog(TR("Report sent success"), PicoAlertDialog::Ok,
                               PicoAlertDialog::Ok, this);
        dialog.button(PicoAlertDialog::Ok)->setText(TR("Ok"));
        dialog.exec();

        path_delete_file(mSavingStates.adbBugreportFilePath.c_str());
        path_delete_file(mSavingStates.screenshotFilePath.c_str());
    }

    mSavingStates.bugreportSavedSucceed = future.result();
    enableInput(!future.result());
}

void BugreportPage::on_updateTranslateText(const QString& language) {
    Q_UNUSED(language)

    // To preserve these special pieces of information and restore them, you
    // need to remember them before using retranslateUi
    QString emuVersionText = mUi->bug_emulatorVersionLabel->text();
    QString osVersionText = mUi->labelOSVersionInfo->text();
    QString logcatText = mUi->bug_bugReportTextEdit->toPlainText();
    QString reproStepText = mUi->bug_reproStepsTextEdit->toPlainText();

    mUi->retranslateUi(this);

    // To restore the previously saved data and reapply it to the controls
    mUi->bug_emulatorVersionLabel->setText(emuVersionText);
    mUi->labelOSVersionInfo->setText(osVersionText);
    mUi->bug_bugReportTextEdit->setPlainText(logcatText);
    mUi->bug_reproStepsTextEdit->setPlainText(reproStepText);
    mUi->bug_reproStepsTextEdit->setPlaceholderText(
            qApp->translate("BugreportPage", kStepsHolderInfo));
    mUi->lineEditContact->setPlaceholderText(
            qApp->translate("BugreportPage", kContactHolderInfo));
}

bool BugreportPage::saveBugReportTo(std::string_view savingPath) {
    if (savingPath.empty() || path_mkdir_if_needed(savingPath.data(), 0755)) {
        LOG(INFO) << "The bugreport save location is not set.";
        return false;
    }

    // save bugreport
    if (mUi->bug_bugReportCheckBox->isChecked() &&
        mSavingStates.adbBugreportSucceed) {
        std::string_view bugreportBaseName;
        if (PathUtils::extension(mSavingStates.adbBugreportFilePath) ==
            ".zip") {
            bugreportBaseName = "bugreport.zip";
        } else {
            bugreportBaseName = "bugreport.txt";
        }
        path_copy_file(
                PathUtils::join(savingPath.data(), bugreportBaseName.data())
                        .c_str(),
                mSavingStates.adbBugreportFilePath.c_str());
    }

    // save screenshot
    if (mUi->bug_screenshotCheckBox->isChecked() &&
        mSavingStates.screenshotSucceed) {
        std::string_view screenshotBaseName = "screenshot.png";
        path_copy_file(
                PathUtils::join(savingPath.data(), screenshotBaseName.data())
                        .c_str(),
                mSavingStates.screenshotFilePath.c_str());
    }

    // save pico file
    {
        std::string tempDir = System::get()->getTempDir();

        // tracker log
        std::string trackerLogFilePath =
                ::android::base::pj(tempDir.c_str(), "tracker-log/tracker.log");
        savePicoFileToBugreport(trackerLogFilePath, savingPath.data());
        // nativeInfo json
        std::string_view nativeJsonFileName = "nativeInfo.json";
        std::string nativeJsonFilePath =
                ::android::base::pj(tempDir.c_str(), "nativeInfo.json");
        savePicoFileToBugreport(nativeJsonFilePath, savingPath.data());

        // qemu log
        // PICO_EMU_LOG_PATH set in LogSaveConfigSystem.cpp
        std::string emuLogFilePath = System::get()->envGet("PICO_EMU_LOG_PATH");
        savePicoFileToBugreport(emuLogFilePath, savingPath.data());

        // opengl_log
        // PICO_EMU_LOG_PATH set in opengl/logger.cpp
        std::string openglLogFilePath =
                System::get()->envGet("PICO_EMU_OPENGL_LOG_PATH");
        savePicoFileToBugreport(openglLogFilePath, savingPath.data());
        // opengl_cxt_log
        // PICO_EMU_LOG_PATH set in opengl/logger.cpp
        std::string openglCtxLogFilePath =
                System::get()->envGet("PICO_EMU_OPENGL_CTX_LOG_PATH");
        savePicoFileToBugreport(openglCtxLogFilePath, savingPath.data());
    }

#ifdef __USE_DEVICE_DETAIL__
    if (!mReportingFields.avdDetails.empty()) {
        auto avdDetailsFilePath =
                PathUtils::join(savingPath.data(), "avd_details.txt");
        saveToFile(avdDetailsFilePath, mReportingFields.avdDetails.c_str(),
                   mReportingFields.avdDetails.length());
    }
#endif

    QString reproSteps = mUi->bug_reproStepsTextEdit->toPlainText();
    mReproSteps = reproSteps.toStdString();
    if (!mReproSteps.empty()) {
        auto reproStepsFilePath =
                PathUtils::join(savingPath.data(), "repro_steps.txt");
        saveToFile(reproStepsFilePath, mReproSteps.c_str(),
                   mReproSteps.length());
    }

    QString userContactInfo = mUi->lineEditContact->text().trimmed();
    std::string email = userContactInfo.toStdString();
    std::string slardar_did = android::base::System::get()->getDeviceId();
    std::string applog_did = android::base::tracking_event_deviceId();
    mUserContactInfo = "email:" + email + "\n" + "slardar_did:" + slardar_did +
                       "\n" + "applog_did:" + applog_did;
    if (!mUserContactInfo.empty()) {
        auto userContactInfoFilePath =
                PathUtils::join(savingPath.data(), "user_contact_info.txt");
        saveToFile(userContactInfoFilePath, mUserContactInfo.c_str(),
                   mUserContactInfo.length());
    }

    // reserve savingPath for zip
    {
        QString forZipPath = QString::fromUtf8(
                savingPath.data(), static_cast<int>(savingPath.size()));
        QString zipPath = forZipPath + ".zip";
        QFile file(zipPath);
        QDir directory(forZipPath);
        // 设置过滤器，只返回文件而不是目录
        QStringList filters;
        filters << "*";
        directory.setFilter(QDir::Files | QDir::NoDotAndDotDot);
        directory.setNameFilters(filters);

        QStringList arguments;
        arguments << "-a -j" << zipPath;
        QFileInfoList fileList = directory.entryInfoList();
        foreach (QFileInfo fileInfo, fileList) {
            arguments << fileInfo.absoluteFilePath();
        }

        QDir appDir(QCoreApplication::applicationDirPath());
        appDir.cdUp();
        appDir.cdUp();
        QString minizip = appDir.absolutePath();

#ifdef _WIN32
        minizip = minizip + QDir::separator() + "minizip.exe";
#else
        minizip = minizip + QDir::separator() + "minizip";
#endif

        QString allArgs = arguments.join(" ");
        QString cmd = minizip + " " + allArgs;
        int resultCode = std::system(cmd.toStdString().c_str());
        QDateTime currentTime = QDateTime::currentDateTime();
        QString currentTimeString = currentTime.toString("yyyy-MM-dd hh:mm:ss");
        std::string timeStr = currentTimeString.toStdString();

        QFileInfo fileInfo(zipPath);
        if (fileInfo.exists() && fileInfo.isFile()) {
            double fileSizeKB = static_cast<double>(fileInfo.size()) / 1024.0;
            double fileSizeMB = fileSizeKB / 1024.0;
            LOG(INFO) << "Bugreport file size is " << fileSizeMB
                      << "MB = " << fileSizeKB << "KB";
            if (fileInfo.size() < 20 * 1024 * 1024) {
                // Bugreport file size < 20MB, upload to freshdesk
                LOG(INFO) << "Bugreport file size < 20MB, upload to freshdesk";
                bool rv = uploadFeedBackToFreshdesk(
                        zipPath.toStdString(),
                        mReproSteps.empty()
                                ? (timeStr + ": no error description")
                                : (timeStr + ": " + mReproSteps),
                        true);
                return rv;
            } else {
                // Bugreport file size > 20MB, upload to slardar
                LOG(INFO) << "Bugreport file size > 20MB, upload to slardar";
                // 1. create a new ticket
                bool rv = uploadFeedBackToFreshdesk(
                        fileInfo.fileName().toStdString(),
                        mReproSteps.empty()
                                ? (timeStr + ": no error description")
                                : (timeStr + ": " + mReproSteps),
                        false);
                if (!rv) {
                    return false;
                }
                // 2. upload zip file to slardar
                LOG(INFO) << "upload zip file to slardar";
                android::base::tracking_event_send(1000, zipPath.toStdString());
                return true;
            }
        } else {
            LOG(ERROR) << "Not found bugreport file";
            return false;
        }
    }
    return true;
}

void BugreportPage::savePicoFileToBugreport(const std::string& srcFilePath,
                                            const std::string& dstDirPath) {
    if (path_is_regular(srcFilePath.c_str())) {
        std::filesystem::path srcFile(srcFilePath);
        std::string filename = srcFile.filename().string();
        std::string dstFilePath =
                ::android::base::pj(dstDirPath.c_str(), filename.c_str());
        path_copy_file(dstFilePath.c_str(), srcFilePath.c_str());
        LOG(INFO) << "savePicoFileToBugreport: " << srcFilePath << "  ->  "
                  << dstFilePath;
    }
}

void BugreportPage::loadAdbBugreport() {
    // Avoid generating adb bugreport multiple times while in execution.
    if (mAdbBugreport && mAdbBugreport->inFlight())
        return;

    // No-op if no adb interface
    if (!mAdb)
        return;

    mSavingStates.adbBugreportSucceed = false;
    runOnEmuUiThread([this] {
        enableInput(false);
        if (mUi->bug_bugReportCheckBox->isChecked()) {
            showSpinningWheelAnimation(true);
        }
    });

    auto filePath = PathUtils::join(System::get()->getTempDir(),
                                    generateUniqueBugreportName());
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
                    success = saveToFile(filePath, s.c_str(), s.length());
                }

                runOnEmuUiThread([this, success, filePath] {
                    enableInput(true);
                    showSpinningWheelAnimation(false);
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
                        LOG(WARNING)
                                << "Warning:Bug report interrupted by snapshot "
                                   "load? "
                                   "There was an error while generating "
                                   "adb bugreport\n";
                    }
                });
            },
            kAdbCommandTimeoutMs, wantOutput);
}

void BugreportPage::loadAdbLogcat() {
    // Avoid generating adb logcat multiple times while in execution.
    if (mAdbLogcat && mAdbLogcat->inFlight()) {
        return;
    }

    if (!mAdb)
        return;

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
                        mUi->bug_bugReportTextEdit->setPlainText(tr(
                                "There was an error while loading adb logcat"));
                    });
                } else {
                    std::string s(
                            std::istreambuf_iterator<char>(*result->output),
                            {});
                    runOnEmuUiThread([this, s] {
                        mUi->bug_bugReportTextEdit->setPlainText(
                                QString::fromStdString(s));
                    });
                }
            },
            kAdbCommandTimeoutMs, true);
}

void BugreportPage::loadScreenshotImage() {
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
    if (android::emulation::captureScreenshot(
                System::get()->getTempDir().c_str(),
                &mSavingStates.screenshotFilePath, displayId)) {
        if (System::get()->pathIsFile(mSavingStates.screenshotFilePath) &&
            System::get()->pathCanRead(mSavingStates.screenshotFilePath)) {
            runOnEmuUiThread([&] {
                mSavingStates.screenshotSucceed = true;
                QPixmap image(mSavingStates.screenshotFilePath.c_str());
                int height = mUi->bug_screenshotImage->height();
                int width = mUi->bug_screenshotImage->width();
                mUi->bug_screenshotImage->setPixmap(
                        image.scaled(width, height, Qt::KeepAspectRatio));
            });
        }
    } else {
        // TODO(wdu) Better error handling for failed screen capture
        // operation
        runOnEmuUiThread([&] {
            mUi->bug_screenshotImage->setText(
                    tr("There was an error while capturing the "
                       "screenshot."));
        });
    }
}

bool BugreportPage::saveToFile(std::string_view filePath,
                               const char* content,
                               size_t length) {
    std::ofstream outFile(PathUtils::asUnicodePath(filePath.data()).c_str(),
                          std::ios_base::out | std::ios_base::binary);
    if (!outFile.is_open() || !outFile.good())
        return false;
    outFile.write(content, length);
    outFile.close();
    return true;
}

std::string BugreportPage::generateUniqueBugreportName() {
    const char* deviceName =
            avdInfo_getName(getConsoleAgents()->settings->avdInfo());
    time_t now = System::get()->getUnixTime();
    char date[80];
    strftime(date, sizeof(date), "%Y-%m-%d-%H-%M-%S", localtime(&now));
    return StringFormat("bugreport-%s-%s-%s",
                        deviceName ? deviceName : "UNKNOWN_DEVICE", date,
                        Uuid::generate().toString());
}

bool BugreportPage::isValidEmail(const QString& email) {
    QRegularExpression regex(
            R"(^[a-zA-Z0-9.!#$%&'*+\/=?^_`{|}~-]+@[a-zA-Z0-9-]+(?:\.[a-zA-Z0-9-]+)+$)");

    if (email.length() > 254 || email.contains("..") || email.contains("._") ||
        email.contains(".@") || email.endsWith('.')) {
        return false;
    }

    QRegularExpressionMatch match = regex.match(email);
    if (!match.hasMatch())
        return false;

    int lastDotPos = email.lastIndexOf('.');
    QString tld = email.mid(lastDotPos + 1);
    return tld.length() >= 2 && tld.contains(QRegularExpression("[a-zA-Z]{2}"));
}

static size_t WriteCallback(void* contents,
                            size_t size,
                            size_t nmemb,
                            std::string* data) {
    size_t total_size = size * nmemb;
    data->append((char*)contents, total_size);
    return total_size;
}

bool BugreportPage::uploadFeedBackToFreshdesk(const std::string& logFileName,
                                              const std::string& content,
                                              bool needUploadFile) {
    // Initialize cURL global environment
    curl_global_init(CURL_GLOBAL_DEFAULT);
    CURL* curl = curl_easy_init();
    bool success = false;

    if (curl) {
        //  Create multipart form data
        curl_mime* mime = curl_mime_init(curl);
        curl_mimepart* part = nullptr;
        // 1. Add attachment file
        if (needUploadFile) {
            part = curl_mime_addpart(mime);
            curl_mime_name(part, "attachments[]");
            curl_mime_filedata(part, logFileName.c_str());
        }
        // 2. Add feedback description
        std::string description;
        if (needUploadFile) {
            description = content;
        } else {
            // When uploading to Slardar, add file path and Device ID in
            // description
            description = content + "\n" + "logFileName: " + logFileName +
                          "\n" + "Did: " + System::get()->getDeviceId();
            LOG(INFO) << "description: " << description;
        }
        part = curl_mime_addpart(mime);
        curl_mime_name(part, "description");
        curl_mime_data(part, description.c_str(), CURL_ZERO_TERMINATED);
        // 3. Add subject field
        part = curl_mime_addpart(mime);
        curl_mime_name(part, "subject");
        curl_mime_data(part, "PICO Emulator Feedback", CURL_ZERO_TERMINATED);
        // 4. Add user email
        auto email = mUi->lineEditContact->text().toStdString();
        part = curl_mime_addpart(mime);
        curl_mime_name(part, "email");
        curl_mime_data(part, email.c_str(), CURL_ZERO_TERMINATED);
        // 5. Add ticket group
        part = curl_mime_addpart(mime);
        curl_mime_name(part, "group_id");
        curl_mime_data(part, kFreshdeskGroupid, CURL_ZERO_TERMINATED);
        // 6. Add other fixed fields
        part = curl_mime_addpart(mime);
        curl_mime_name(part, "priority");
        curl_mime_data(part, "1", CURL_ZERO_TERMINATED);
        part = curl_mime_addpart(mime);
        curl_mime_name(part, "status");
        curl_mime_data(part, "2", CURL_ZERO_TERMINATED);
        part = curl_mime_addpart(mime);
        curl_mime_name(part, "type");
        curl_mime_data(part, "Others", CURL_ZERO_TERMINATED);

        // Set MIME form data
        curl_easy_setopt(curl, CURLOPT_MIMEPOST, mime);
        // Set API request URL
        curl_easy_setopt(curl, CURLOPT_URL, kFreshdeskUrl);
        // Set response callback
        std::string response;
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteCallback);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
        LOG(INFO) << "Request Response: " << response;
        // Execute HTTP request
        CURLcode res = curl_easy_perform(curl);
        if (res == CURLE_OK) {
            long response_code;
            curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &response_code);
            if (response_code == 200 || response_code == 201) {
                // Freshdesk returns 200 or 201 when ticket created
                success = true;
                LOG(INFO) << "Ticket created successfully.";
            } else {
                LOG(ERROR) << "Request failed. Code: " << response_code
                           << " Response: " << response;
                runOnEmuUiThread([&] {
                    PicoAlertDialog dialog(TR("Report sent failed"),
                                           PicoAlertDialog::Ok,
                                           PicoAlertDialog::Ok, this);
                    dialog.button(PicoAlertDialog::Ok)->setText(TR("Ok"));
                    dialog.exec();
                });
            }
        } else {
            LOG(ERROR) << "curl_easy_perform() failed: "
                       << curl_easy_strerror(res);
        }
        // Cleanup resources
        curl_mime_free(mime);
        curl_easy_cleanup(curl);
    }
    curl_global_cleanup();
    return success;
}

QString BugreportPage::getEffectiveRomVersion(const QString& input) {
    QRegularExpression regex("(\\d{12}_.*)");
    QRegularExpressionMatch match = regex.match(input);

    if (match.hasMatch()) {
        return match.captured(1);
    }
    return input;
}
