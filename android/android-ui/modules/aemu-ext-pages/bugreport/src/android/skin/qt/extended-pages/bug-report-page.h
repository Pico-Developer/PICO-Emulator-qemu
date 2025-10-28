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

#include <stddef.h>
#include <QString>
#include <QWidget>
#include <atomic>
#include <memory>
#include <string>
#include <string_view>

#include "android/avd/BugreportInfo.h"
#include "android/emulation/control/adb/AdbInterface.h"
#include "android/skin/qt/QtLoopTask.h"
#include "host-common/qt_ui_defs.h"

namespace android {
namespace metrics {
class UiEventTracker;
}  // namespace metrics
}  // namespace android

class DeviceDetailPage;
using android::metrics::UiEventTracker;

namespace Ui {
class BugreportPage;
}  // namespace Ui

class BugreportPage : public QWidget {
    Q_OBJECT

public:
    explicit BugreportPage(QWidget* parent = 0);
    virtual ~BugreportPage() noexcept;
    void setAdbInterface(android::emulation::AdbInterface* adb);
    void showEvent(QShowEvent* event) override;
    void updateTheme();
    void updateThemeStyle(const QString& styleQss);

    struct SavingStates {
        std::string saveLocation;
        std::string adbBugreportFilePath;
        std::string screenshotFilePath;
        std::string bugreportFolderPath;
        bool adbBugreportSucceed;
        bool screenshotSucceed;
        bool bugreportSavedSucceed;
    };

signals:
    void start();

private slots:
    void on_bug_sendButton_clicked();
    void on_bug_bugReportCheckBox_clicked();
    void on_bug_reproStepsTextEdit_textChanged();
    void on_updateTranslateText(const QString& language);

private:
    void refreshContents();
    void loadAdbBugreport();
    void loadAdbLogcat();
    void loadScreenshotImage();
    void enableInput(bool enabled);
    void showSpinningWheelAnimation(bool enabled);
    bool saveBugReportTo(std::string_view location);
    void savePicoFileToBugreport(const std::string& srcFilePath,
                                 const std::string& dstDirPath);
    bool saveToFile(std::string_view filePath,
                    const char* content,
                    size_t length);
    bool uploadFeedBackToFreshdesk(const std::string& logFileName,
                                   const std::string& content,
                                   bool needUploadFile);

    std::string generateUniqueBugreportName();
    bool isValidEmail(const QString& email);
    QString getEffectiveRomVersion(const QString& input);

private:
    std::unique_ptr<Ui::BugreportPage> mUi;
    std::shared_ptr<UiEventTracker> mBugTracker;

    android::emulation::AdbInterface* mAdb = nullptr;
    android::emulation::AdbCommandPtr mAdbBugreport;
    android::emulation::AdbCommandPtr mAdbLogcat;

    std::string mReproSteps;
    std::string mUserContactInfo;
    SavingStates mSavingStates;
    android::avd::BugreportInfo mReportingFields;

    pico::QtLoopTask mTask;
};
