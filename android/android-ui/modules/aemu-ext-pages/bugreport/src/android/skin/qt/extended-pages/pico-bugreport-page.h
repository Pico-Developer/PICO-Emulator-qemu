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

#pragma once
#include <QFutureWatcher>
#include <QPixmap>
#include <QString>
#include <QVector>
#include <QWidget>
#include <memory>
#include <string>
#include "aemu/base/async/RecurrentTask.h"
#include "android/emulation/control/adb/AdbInterface.h"

namespace Ui {
class PicoBugReportPage;
}  // namespace Ui

class QTimer;

class PicoBugReportPage : public QWidget {
    Q_OBJECT

public:
    explicit PicoBugReportPage(QWidget* parent = nullptr);
    ~PicoBugReportPage();

    void updateThemeStyle(const QString& qss);
    void setAdbInterface(android::emulation::AdbInterface* adb);

private:
    void initForm();
    void updateVersionLabels();
    void applyThemeToSpinner();
    void cacheSpinnerFrames();
    void updateSpinnerFrame();
    void updateSendButtonState(bool enabled);
    void showSpinnerLabels(bool visible);
    bool isValidEmail(const QString& email) const;
    QString buildBugReportFileName() const;
    QString extractRomVersion(const QString& input) const;
    QString trs(const QString& sourceText,
                const QString& disambiguation = QString()) const;

private slots:
    void onContactLeEditingFinished();
    void onRdCheckBoxStateChanged(int arg1);
    void onReproStepsPteTextChanged();
    void onLanguageChanged(const QString& lang);
    void onScreenshotFinished();
    void onSendReportButtonClicked();

private:
    struct SavingStates {
        std::string saveLocation;
        std::string adbBugreportFilePath;
        std::string screenshotFilePath;
        std::string bugreportFolderPath;
        bool adbBugreportSucceed;
        bool screenshotSucceed;
        bool bugreportSavedSucceed;
    };
    void showEvent(QShowEvent* event) override;
    void refreshContents();
    void loadAdbBugreport();
    void loadAdbLogcat();
    void loadScreenshotImage();

    bool saveDataToFile(const std::string& filePath,
                        const char* data,
                        size_t length) const;
    void copyFileIntoDir(const std::string& srcFilePath,
                         const std::string& dstDirPath) const;
    bool saveBugReportTo(const std::string& savingPath);
    void collectBugReportAssets(const std::string& savingPath);
    bool zipBugReportDirectory(const std::string& savingPath);
    bool uploadFeedBackToFreshdesk(const std::string& logFilePath,
                                   const std::string& messageBody,
                                   bool attachFile);

private:
    Ui::PicoBugReportPage* mUi = nullptr;

    SavingStates mSavingStates;
    android::emulation::AdbInterface* mAdb = nullptr;
    android::emulation::AdbCommandPtr mAdbBugreport;
    android::emulation::AdbCommandPtr mAdbLogcat;

    android::base::RecurrentTask mTask;
    QFuture<bool> mScreenshotFuture;
    QFutureWatcher<bool> mScreenshotWatcher;
    QTimer* mSpinnerTimer = nullptr;
    QPixmap mSpinnerPixmap;
    QVector<QPixmap> mSpinnerFrames;
    QString mSpinnerResourcePath;
    bool mSpinnerInitialized = false;
    int mSpinnerRotation = 0;
};  // class PicoBugReportPage
