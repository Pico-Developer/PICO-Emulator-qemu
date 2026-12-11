/*
 * AdvancedSettingsPage implements emulator advanced settings behavior,
 * including graphics presets, resolution adjustment, and MSAA handling.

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

#include "advanced-settings-page.h"

#include <algorithm>
#include <QAbstractButton>
#include <QButtonGroup>
#include <QComboBox>
#include <QFontMetrics>
#include <QGraphicsOpacityEffect>
#include <QIcon>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStyle>

#include "advanced-settings-data-manager.h"
#include "android/skin/qt/PEventHandler.h"
#include "android/skin/qt/PEToolTip.h"
#include "android/skin/qt/emulator-qt-window.h"
#include "android/skin/qt/language-manager.h"
#include "android/skin/qt/pemessagebox.h"
#include "android/skin/qt/pico-ui-command-handle.h"
#include "android/skin/qt/qt-style-helper.h"
#include "strict-range-int-validator.h"

#include "ui_advanced-settings-page.h"

namespace {

constexpr int kToolTipMinHeight = 20;
constexpr int kToolTipVerticalGap = 6;

enum GraphicsPresetIndex {
    kGraphicsPresetSmoothLow = 0,
    kGraphicsPresetBalancedMedium = 1,
    kGraphicsPresetHighDefHigh = 2,
    kGraphicsPresetCustom = 3,
};

constexpr const char* kTipInfoProp = "TipInfoProp";
constexpr const char* kTipVisibleProp = "TipVisibleProp";

int estimateToolTipHeight(QWidget* anchor, const QString& text) {
    if (!anchor) {
        return kToolTipMinHeight;
    }

    const QFontMetrics metrics(anchor->font());
    const QStringList lines = text.split(QLatin1Char('\n'));
    int textHeight = 0;
    for (const auto& line : lines) {
        textHeight +=
                metrics.size(Qt::TextSingleLine,
                             line.isEmpty() ? QStringLiteral(" ") : line)
                        .height();
    }

    const int frameWidth = anchor->style()->pixelMetric(
            QStyle::PM_ToolTipLabelFrameWidth, nullptr, anchor);
    const int verticalPadding = 2 * (1 + frameWidth);

    return std::max(kToolTipMinHeight, textHeight + verticalPadding + 2);
}

void showButtonToolTip(QWidget* watched, QEvent*) {
    if (watched->property(kTipVisibleProp).toBool()) {
        return;
    }

    const QPoint globalPos = watched->mapToGlobal(QPoint(0, 0));
    const QString toolTipText = watched->toolTip();
    const int toolTipHeight = estimateToolTipHeight(watched, toolTipText);
    const int x = globalPos.x();
    const int y = globalPos.y() - toolTipHeight - kToolTipVerticalGap;
    const QRect rect = watched->rect();
    watched->setProperty(kTipVisibleProp, true);
    PEToolTip::showText(QPoint(x, y), toolTipText, watched, rect, 0);
}

void activateButtonWindow(QWidget* watched, QEvent*) {
    watched->activateWindow();
}

void hideButtonToolTip(QWidget* watched, QEvent*) {
    watched->setProperty(kTipVisibleProp, false);
    PEToolTip::hideText();
    watched->clearFocus();
}

void setButtonTip(QWidget* watched, const QString& text) {
    watched->setToolTip(text);
    watched->setProperty(kTipInfoProp, text);
    watched->setProperty(kTipVisibleProp, false);
    PEventHandler::ref().add(watched, QEvent::ToolTip, showButtonToolTip);
    PEventHandler::ref().add(watched, QEvent::Enter, activateButtonWindow);
    PEventHandler::ref().add(watched, QEvent::Leave, hideButtonToolTip);
}

void setComboBoxEnabledWithOpacity(QComboBox* comboBox, bool enabled) {
    if (!comboBox) {
        return;
    }

    comboBox->setEnabled(enabled);

    auto* opacityEffect =
            qobject_cast<QGraphicsOpacityEffect*>(comboBox->graphicsEffect());
    if (!opacityEffect) {
        opacityEffect = new QGraphicsOpacityEffect(comboBox);
        comboBox->setGraphicsEffect(opacityEffect);
    }
    opacityEffect->setOpacity(enabled ? 1.0 : 0.3);
}

}  // namespace

AdvancedSettingsPage::AdvancedSettingsPage(QWidget* parent)
    : QWidget(parent), mUi(new Ui::AdvancedSettingsPage) {
    mUi->setupUi(this);
    mUiStyleSheet = styleSheet();
    connect(mUi->restoreButton, &QPushButton::clicked, this,
            &AdvancedSettingsPage::restorePendingGraphicsChanges);
    mUi->storageSpaceLineEdit->setFocusPolicy(Qt::ClickFocus);
    mUi->storageSpaceLineEdit->setReadOnly(true);
    mUi->memorySpaceLineEdit->setFocusPolicy(Qt::ClickFocus);
    mUi->memorySpaceLineEdit->setReadOnly(true);
    installEventFilter(this);
    const auto widgets = findChildren<QWidget*>();
    for (QWidget* widget : widgets) {
        widget->installEventFilter(this);
    }
    const auto comboBoxes = findChildren<QComboBox*>();
    for (QComboBox* comboBox : comboBoxes) {
        if (comboBox->view()) {
            comboBox->view()->installEventFilter(this);
            if (comboBox->view()->viewport()) {
                comboBox->view()->viewport()->installEventFilter(this);
            }
        }
    }
    connect(mUi->storageSpaceLineEdit, &QLineEdit::editingFinished, this,
            &AdvancedSettingsPage::onIntegerSettingEditingFinished);
    connect(mUi->memorySpaceLineEdit, &QLineEdit::editingFinished, this,
            &AdvancedSettingsPage::onIntegerSettingEditingFinished);
    connect(LANGUAGE_MANAGER, &LanguageManager::languageChanged, this,
            &AdvancedSettingsPage::slotUpdateTranslateText);
    connect(&AdvancedSettingsDataManager::instance(),
            &AdvancedSettingsDataManager::stateChanged, this,
            &AdvancedSettingsPage::refreshUiFromData);
    initForm();
}

AdvancedSettingsPage::~AdvancedSettingsPage() {
    delete mUi;
}

void AdvancedSettingsPage::onIntegerSettingEditingFinished() {
    auto* lineEdit = qobject_cast<QLineEdit*>(sender());
    if (!lineEdit) {
        return;
    }

    const bool storageSetting = lineEdit == mUi->storageSpaceLineEdit;
    const bool memorySetting = lineEdit == mUi->memorySpaceLineEdit;
    if (!storageSetting && !memorySetting) {
        return;
    }

    bool ok = false;
    const int value = lineEdit->text().toInt(&ok);
    const auto* validator =
            dynamic_cast<const StrictRangeIntValidator*>(lineEdit->validator());
    auto& dataManager = AdvancedSettingsDataManager::instance();
    const int fallbackMinValue = storageSetting
                                         ? dataManager.minStorageGiB()
                                         : dataManager.minMemoryGiB();
    const int minValue =
            validator ? validator->minValue() : fallbackMinValue;
    const int maxValue = validator ? validator->maxValue() : minValue;
    const int clampedValue =
            !ok ? minValue : std::min(std::max(value, minValue), maxValue);
    lineEdit->setText(QString::number(clampedValue));

    if (storageSetting) {
        dataManager.setPendingStorageGiB(clampedValue);
    } else {
        dataManager.setPendingMemoryGiB(clampedValue);
    }
}

void AdvancedSettingsPage::initForm() {
    setStyle(QStyleFactory::create("Fusion"));
    pico::QtStyleHelper::changeComboBoxStyle(mUi->highDef2DComboBox);
    pico::QtStyleHelper::changeComboBoxStyle(mUi->resolutionComboBox);
    pico::QtStyleHelper::changeComboBoxStyle(mUi->msaaComboBox);
    setButtonTip(mUi->highDef2DHintButton, QString());
    setButtonTip(mUi->resolutionHintButton, QString());
    setButtonTip(mUi->msaaHintButton, QString());
    updateHintButtonTexts();

    mGraphicsPresetGroup = new QButtonGroup(this);
    mGraphicsPresetGroup->setExclusive(true);
    mGraphicsPresetGroup->addButton(mUi->graphicsPresetSmoothLowCheckBox,
                                    kGraphicsPresetSmoothLow);
    mGraphicsPresetGroup->addButton(mUi->graphicsPresetBalancedMediumCheckBox,
                                    kGraphicsPresetBalancedMedium);
    mGraphicsPresetGroup->addButton(mUi->graphicsPresetHighDefHighCheckBox,
                                    kGraphicsPresetHighDefHigh);
    mGraphicsPresetGroup->addButton(mUi->graphicsPresetCustomCheckBox,
                                    kGraphicsPresetCustom);
    connect(mGraphicsPresetGroup,
            QOverload<int>::of(&QButtonGroup::idClicked), this,
            [](int presetIndex) {
                const auto preset = static_cast<
                        AdvancedSettingsDataManager::GraphicsPreset>(
                        presetIndex);
                AdvancedSettingsDataManager::instance()
                        .setPendingGraphicsPreset(preset);
            });

    mUi->highDef2DComboBox->setItemData(0, 1);
    mUi->highDef2DComboBox->setItemData(1, 0);

    mUi->resolutionComboBox->setItemData(0, 0);//1440
    mUi->resolutionComboBox->setItemData(1, 1);//2160
    mUi->resolutionComboBox->setItemData(2, 2);//2560

    mUi->msaaComboBox->setItemData(0, 0);//off
    mUi->msaaComboBox->setItemData(1, 2);//2x
    mUi->msaaComboBox->setItemData(2, 4);//4x

    auto& dataManager = AdvancedSettingsDataManager::instance();
    dataManager.initialize();
    updateStorageSpaceHint();
    updateMemorySpaceHint();
    refreshUiFromData();
}

void AdvancedSettingsPage::slotUpdateTranslateText(const QString& language) {
    Q_UNUSED(language);

    mUi->retranslateUi(this);
    updateHintButtonTexts();
}

void AdvancedSettingsPage::setGraphicsPresetSelection(int presetIndex) {
    if (!mGraphicsPresetGroup) {
        return;
    }

    const QList<QAbstractButton*> buttons = mGraphicsPresetGroup->buttons();
    for (QAbstractButton* button : buttons) {
        const QSignalBlocker blocker(button);
        button->setChecked(mGraphicsPresetGroup->id(button) == presetIndex);
    }
}

void AdvancedSettingsPage::refreshUiFromData() {
    auto& dataManager = AdvancedSettingsDataManager::instance();
    const auto& graphics = dataManager.pendingGraphics();
    const int presetIndex =
            static_cast<int>(dataManager.pendingGraphicsPreset());

    const QSignalBlocker highDefBlocker(mUi->highDef2DComboBox);
    const QSignalBlocker resolutionBlocker(mUi->resolutionComboBox);
    const QSignalBlocker msaaBlocker(mUi->msaaComboBox);
    const QSignalBlocker storageBlocker(mUi->storageSpaceLineEdit);
    const QSignalBlocker memoryBlocker(mUi->memorySpaceLineEdit);

    mUi->highDef2DComboBox->setCurrentIndex(
            mUi->highDef2DComboBox->findData(graphics.highDef2D));
    mUi->resolutionComboBox->setCurrentIndex(
            mUi->resolutionComboBox->findData(graphics.resolution));
    mUi->msaaComboBox->setCurrentIndex(
            mUi->msaaComboBox->findData(graphics.msaa));
    mUi->storageSpaceLineEdit->setText(
            QString::number(dataManager.pendingStorageGiB()));
    mUi->memorySpaceLineEdit->setText(
            QString::number(dataManager.pendingMemoryGiB()));

    setGraphicsPresetSelection(presetIndex);
    setGraphicsPresetControlsVisible(
            presetIndex == kGraphicsPresetCustom);
    updateConfirmButtonState();
}

bool AdvancedSettingsPage::hasPendingGraphicsChanges() const {
    return AdvancedSettingsDataManager::instance().hasPendingChanges();
}

bool AdvancedSettingsPage::promptRestartForPendingChanges(bool showPrompt) {
    if (!hasPendingGraphicsChanges()) {
        updateConfirmButtonState();
        return false;
    }

    auto* window = EmulatorQtWindow::getInstance();
    auto* commandHandle = window ? window->picoUiCommandHandle() : nullptr;

    if (showPrompt) {
        const bool snapshotDisabled =
                commandHandle &&
                commandHandle->currentSnapshotType() ==
                        Ui::Settings::SnapshotType::None;
        QString messageText;
        if (AdvancedSettingsDataManager::instance().storageModified()) {
            messageText = tr("Changing storage space will erase emulator data and cannot be undone. "
                             "After closing the emulator, reopen it to continue using it.");
        } else if (snapshotDisabled) {
            messageText = tr("Applying advanced settings require restarting the emulator to take effect. "
                             "The emulator will not restart automatically after closing. "
                             "Please reopen it to continue using it.");
        } else {
            messageText = tr("Applying advanced settings will delete snapshot data and require "
                             "restarting the emulator to take effect. "
                             "The emulator will not restart automatically after closing. "
                             "Please reopen it to continue using it.");
        }
        PEMessageBox messageBox(
                PEMessageBox::NoIcon, tr("The emulator is about to close"),
                messageText,
                PEMessageBox::AlertButtons(PEMessageBox::Cancel | PEMessageBox::Ok),
                this);

        if (auto* cancelButton = qobject_cast<QPushButton*>(
                    messageBox.button(PEMessageBox::Cancel))) {
            cancelButton->setText(tr("Cancel"));
        }
        if (auto* closeButton = qobject_cast<QPushButton*>(
                    messageBox.button(PEMessageBox::Ok))) {
            closeButton->setText(tr("Close"));
            messageBox.setDefaultButton(closeButton);
            closeButton->setObjectName("GraphicsCloseButton");
            this->style()->unpolish(closeButton);
            this->style()->polish(closeButton);
            closeButton->update();
        }

        if (messageBox.exec() != PEMessageBox::Ok) {
            return true;
        }
    }

    AdvancedSettingsDataManager::instance().applyPendingChanges();
    if (commandHandle) {
        commandHandle->restartAfterAdvancedSettingsApplied();
    }
    return true;
}

void AdvancedSettingsPage::restorePendingGraphicsChanges() {
    if (!hasPendingGraphicsChanges()) {
        updateConfirmButtonState();
        return;
    }
    AdvancedSettingsDataManager::instance().restorePendingChanges();
}

void AdvancedSettingsPage::triggerConfirmButtonClick() {
    if (!hasPendingGraphicsChanges()) {
        return;
    }

    PEMessageBox messageBox(
            PEMessageBox::NoIcon, tr("Save configuration"),
            tr("Do you want to apply the modified configuration? If you "
               "discard it, the current options will not be remembered."),
            PEMessageBox::AlertButtons(PEMessageBox::Cancel | PEMessageBox::Ok),
            this);
    if (auto* discardButton = qobject_cast<QPushButton*>(
                messageBox.button(PEMessageBox::Cancel))) {
        discardButton->setText(tr("Discard"));
    }
    if (auto* applyButton = qobject_cast<QPushButton*>(
                messageBox.button(PEMessageBox::Ok))) {
        applyButton->setText(tr("Apply"));
        messageBox.setDefaultButton(applyButton);
    }

    if (messageBox.exec() == PEMessageBox::Ok) {
        promptRestartForPendingChanges(false);
        return;
    }

    restorePendingGraphicsChanges();
}

void AdvancedSettingsPage::updateConfirmButtonState() {
    const bool hasPendingChanges = hasPendingGraphicsChanges();
    mUi->restoreButton->setEnabled(hasPendingChanges);
    mUi->confirmButton->setEnabled(hasPendingChanges);

    auto updateButtonOpacity = [hasPendingChanges](QPushButton* button) {
        auto* opacityEffect =
                qobject_cast<QGraphicsOpacityEffect*>(button->graphicsEffect());
        if (!opacityEffect) {
            opacityEffect = new QGraphicsOpacityEffect(button);
            button->setGraphicsEffect(opacityEffect);
        }
        opacityEffect->setOpacity(hasPendingChanges ? 1.0 : 0.3);
    };

    updateButtonOpacity(mUi->restoreButton);
    updateButtonOpacity(mUi->confirmButton);
}

void AdvancedSettingsPage::updateHintButtonTexts() {
    const QString highDef2DHintText =
            tr("Redraws the interface in high definition when enlarged, "
               "increasing video memory usage.");
    mUi->highDef2DHintButton->setToolTip(highDef2DHintText);
    mUi->highDef2DHintButton->setProperty(kTipInfoProp, highDef2DHintText);

    const QString resolutionHintText =
            tr("Higher values produce sharper rendering but use more "
               "video memory.");
    mUi->resolutionHintButton->setToolTip(resolutionHintText);
    mUi->resolutionHintButton->setProperty(kTipInfoProp, resolutionHintText);

    const QString msaaHintText =
            tr("Reduces jagged edges in the image, increasing video "
               "memory usage.");
    mUi->msaaHintButton->setToolTip(msaaHintText);
    mUi->msaaHintButton->setProperty(kTipInfoProp, msaaHintText);

    const QString storageHintText = storageSpaceHintText();
    mUi->storageSpaceHintLabel->setText(storageHintText);
    const QString memoryHintText = memorySpaceHintText();
    mUi->memorySpaceHintLabel->setText(memoryHintText);
}

void AdvancedSettingsPage::setGraphicsPresetControlsVisible(bool visible) {
    mUi->highDef2DHeaderWidget->setVisible(true);
    mUi->resolutionHeaderWidget->setVisible(true);
    mUi->msaaHeaderWidget->setVisible(true);
    mUi->highDef2DComboBox->setVisible(true);
    mUi->resolutionLabel->setVisible(true);
    mUi->resolutionComboBox->setVisible(true);
    mUi->msaaLabel->setVisible(true);
    mUi->msaaComboBox->setVisible(true);

    setComboBoxEnabledWithOpacity(mUi->highDef2DComboBox, visible);
    setComboBoxEnabledWithOpacity(mUi->resolutionComboBox, visible);
    setComboBoxEnabledWithOpacity(mUi->msaaComboBox, visible);
    
    mUi->gridLayout->invalidate();
}

bool AdvancedSettingsPage::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::MouseButtonPress) {
        auto* clickedWidget = qobject_cast<QWidget*>(watched);
        const bool clickedStorageInput =
                clickedWidget &&
                (clickedWidget == mUi->storageSpaceInputWidget ||
                 mUi->storageSpaceInputWidget->isAncestorOf(clickedWidget));
        const bool clickedMemoryInput =
                clickedWidget &&
                (clickedWidget == mUi->memorySpaceInputWidget ||
                 mUi->memorySpaceInputWidget->isAncestorOf(clickedWidget));

        auto finishEditing = [](QLineEdit* lineEdit) {
            if (!lineEdit->isReadOnly()) {
                lineEdit->clearFocus();
                lineEdit->setReadOnly(true);
                lineEdit->deselect();
            }
        };

        if (clickedStorageInput) {
            finishEditing(mUi->memorySpaceLineEdit);
            mUi->storageSpaceLineEdit->setReadOnly(false);
            mUi->storageSpaceLineEdit->setFocus(Qt::MouseFocusReason);
            if (clickedWidget != mUi->storageSpaceLineEdit) {
                return true;
            }
        } else if (clickedMemoryInput) {
            finishEditing(mUi->storageSpaceLineEdit);
            mUi->memorySpaceLineEdit->setReadOnly(false);
            mUi->memorySpaceLineEdit->setFocus(Qt::MouseFocusReason);
            if (clickedWidget != mUi->memorySpaceLineEdit) {
                return true;
            }
        } else {
            finishEditing(mUi->storageSpaceLineEdit);
            finishEditing(mUi->memorySpaceLineEdit);
        }
    }

    auto updateInputFocus = [](QLineEdit* lineEdit, QWidget* inputWidget,
                               QEvent* event) {
        if (event->type() == QEvent::FocusIn ||
            event->type() == QEvent::FocusOut) {
            const bool focused = event->type() == QEvent::FocusIn;
            if (!focused) {
                lineEdit->setReadOnly(true);
                lineEdit->deselect();
            }
            inputWidget->setProperty("focused", focused);
            inputWidget->style()->unpolish(inputWidget);
            inputWidget->style()->polish(inputWidget);
            inputWidget->update();
        }
    };

    if (watched == mUi->storageSpaceLineEdit) {
        updateInputFocus(mUi->storageSpaceLineEdit,
                         mUi->storageSpaceInputWidget, event);
    } else if (watched == mUi->memorySpaceLineEdit) {
        updateInputFocus(mUi->memorySpaceLineEdit, mUi->memorySpaceInputWidget,
                         event);
    }
    return QWidget::eventFilter(watched, event);
}

QString AdvancedSettingsPage::storageSpaceHintText() const {
    const auto& dataManager = AdvancedSettingsDataManager::instance();
    return tr("Min %1GB, Max %2GB")
            .arg(dataManager.minStorageGiB())
            .arg(dataManager.maxStorageGiB());
}

void AdvancedSettingsPage::updateStorageSpaceHint() {
    const auto& dataManager = AdvancedSettingsDataManager::instance();
    mUi->storageSpaceHintLabel->setText(storageSpaceHintText());
    mUi->storageSpaceLineEdit->setValidator(
            new StrictRangeIntValidator(dataManager.minStorageGiB(),
                                        dataManager.maxStorageGiB(),
                                        mUi->storageSpaceLineEdit));
}

QString AdvancedSettingsPage::memorySpaceHintText() const {
    const auto& dataManager = AdvancedSettingsDataManager::instance();
    return tr("Min %1GB, Max %2GB")
            .arg(dataManager.minMemoryGiB())
            .arg(dataManager.maxMemoryGiB());
}

void AdvancedSettingsPage::updateMemorySpaceHint() {
    const auto& dataManager = AdvancedSettingsDataManager::instance();
    mUi->memorySpaceHintLabel->setText(memorySpaceHintText());
    mUi->memorySpaceLineEdit->setValidator(
            new StrictRangeIntValidator(dataManager.minMemoryGiB(),
                                        dataManager.maxMemoryGiB(),
                                        mUi->memorySpaceLineEdit));
}

void AdvancedSettingsPage::on_highDef2DComboBox_currentIndexChanged(int index) {
    Q_UNUSED(index);
    AdvancedSettingsDataManager::instance().setPendingHighDef2D(
            mUi->highDef2DComboBox->currentData().toInt());
}

void AdvancedSettingsPage::on_resolutionComboBox_currentIndexChanged(int index) {
    Q_UNUSED(index);
    AdvancedSettingsDataManager::instance().setPendingResolution(
            mUi->resolutionComboBox->currentData().toInt());
}

void AdvancedSettingsPage::on_msaaComboBox_currentIndexChanged(int index) {
    Q_UNUSED(index);
    AdvancedSettingsDataManager::instance().setPendingMsaa(
            mUi->msaaComboBox->currentData().toInt());
}

void AdvancedSettingsPage::on_confirmButton_clicked() {
    promptRestartForPendingChanges();
}

void AdvancedSettingsPage::updateTheme(const QString& styleString) {
    this->setStyleSheet(styleString + mUiStyleSheet);
}
