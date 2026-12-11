/*
 * AdvancedSettingsPage manages emulator advanced settings, including graphics
 * options, resolution configuration, and MSAA related controls.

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

#include <QEvent>
#include <QString>
#include <QWidget>

namespace Ui {
class AdvancedSettingsPage;
}

class QButtonGroup;
class QLineEdit;

class AdvancedSettingsPage : public QWidget {
    Q_OBJECT

public:
    explicit AdvancedSettingsPage(QWidget* parent = nullptr);
    ~AdvancedSettingsPage();

    bool hasPendingGraphicsChanges() const;
    bool promptRestartForPendingChanges(bool showPrompt = true);

public slots:
    void restorePendingGraphicsChanges();
    void triggerConfirmButtonClick();
    void slotUpdateTranslateText(const QString& language);
    void updateTheme(const QString& styleString);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private slots:
    void onIntegerSettingEditingFinished();
    void on_highDef2DComboBox_currentIndexChanged(int index);
    void on_resolutionComboBox_currentIndexChanged(int index);
    void on_msaaComboBox_currentIndexChanged(int index);
    void on_confirmButton_clicked();

private:
    void initForm();
    void refreshUiFromData();
    void updateConfirmButtonState();
    void setGraphicsPresetControlsVisible(bool visible);
    void setGraphicsPresetSelection(int presetIndex);
    void updateHintButtonTexts();
    void updateStorageSpaceHint();
    QString storageSpaceHintText() const;
    void updateMemorySpaceHint();
    QString memorySpaceHintText() const;

    Ui::AdvancedSettingsPage* mUi;
    QString mUiStyleSheet;
    QButtonGroup* mGraphicsPresetGroup = nullptr;
};
