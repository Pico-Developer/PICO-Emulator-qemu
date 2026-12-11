/*
 * ExperimentalPage for staging and validating unstable/experimental features
 * in this local verification project
 *
 * Copyright 2026 ByteDance Ltd. All rights reserved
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

#include <QString>
#include <QWidget>

namespace Ui {
class ExperimentalPage;
}

class QDialog;
class QPushButton;

class ExperimentalPage : public QWidget {
    Q_OBJECT

public:
    explicit ExperimentalPage(QWidget* parent = nullptr);
    ~ExperimentalPage();
    void closeHandTrackingDebugDialog();

private:
    void initForm();
    void setupHandTrackingDebugButton();
    void setUiBusy(bool busy);
    bool isHandTrackingDebugPageEnabled() const;
    QString trs(const QString& key);
    void updateSnapshotDetails();
    void syncHandTrackingUiFromRuntimeState();
    float currentGazeOffsetScale() const;
    float currentDragSensitivity() const;

private slots:
    void onUpdateTranslationText(const QString& /*lang*/);
    void onSnapshotComboBoxChanged(int index);
    void onClearSnapshotsClicked();
    void onClearSnapshotsFinished();
    void onHandTrackingCheckBoxStateChanged(int state);
    void onSkeletonDisplayComboBoxChanged(int index);
    void onGazeOffsetScaleComboBoxChanged(int index);
    void onDragSensitivityComboBoxChanged(int index);
    void onHandTrackingDebugButtonClicked();
    void onHandTrackingCameraDebugButtonClicked();

private:
    int initialSnapshotIndex() const;

private:
    Ui::ExperimentalPage* mUi;
    int mPreviousSnapshotIndex = 0;
    bool mSyncingHandTrackingUi = false;
    QPushButton* mHandTrackingDebugButton = nullptr;
    QDialog* mHandTrackingDebugDialog = nullptr;
};
