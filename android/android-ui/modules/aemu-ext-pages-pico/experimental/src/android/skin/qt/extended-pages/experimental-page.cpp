/*
 * ExperimentalPage implementation for staging and validating unstable/
 * experimental features in this local verification project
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

#include "experimental-page.h"
#include "handtracking-debug-page.h"

#include "aemu/base/async/ThreadLooper.h"
#include "android/avd/info.h"
#include "android/base/files/IniFile.h"
#include "android/console.h"
#include "android/skin/qt/emulator-qt-window.h"
#include "android/skin/qt/handtracking/HandRuntimeConfig.h"
#include "android/skin/qt/language-manager.h"
#include "android/skin/qt/pemessagebox.h"
#include "android/skin/qt/pico-ui-command-handle.h"
#include "android/skin/qt/qt-settings.h"
#include "android/skin/qt/qt-style-helper.h"
#include "aemu/base/trackingEvent.h"
#include "android/utils/debug.h"
#include "ui_experimental-page.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QHBoxLayout>
#include <QMetaObject>
#include <QPointer>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStyleFactory>
#include <QVBoxLayout>
#include <QWidget>
#include <string>

namespace {
constexpr char kHandtrackingDebugPageEnabledKey[] =
        "hw.handtracking.debugPage.enabled";
constexpr char kClassName[] = "ExperimentalPage";
constexpr int kHandTrackingDebugRowHeight = 48;
constexpr int kHandTrackingDebugButtonMinWidth = 96;

constexpr char kSnapshotTitle[] = "Enable Snapshot?";
constexpr char kSnapshotMessage[] =
        "This is a Beta feature. When enabled, PICO Emulator automatically "
        "saves a snapshot of its status on exit. However, in some cases, the "
        "snapshot may fail to restore or have display issues after "
        "restoration.";
constexpr char kClearSnapshotsTitle[] = "Clear Snapshots?";
constexpr char kClearSnapshotsMessage[] =
        "All existing snapshot data will be permanently removed. Do you want "
        "to continue?";
constexpr char kButtonCancel[] = "Cancel";
constexpr char kButtonEnable[] = "Enable";
constexpr char kButtonClear[] = "Clear";

using Ui::Settings::SnapshotType;

constexpr char kSnapshotDetailsText[] =
        "None: Performs a cold boot on every launch.\n"
        "Base Snapshot: Closes all apps and resets the camera view on exit, "
        "and restores this state on the next launch.\n"
        "Runtime Snapshot: Preserves active apps and runtime state on exit, "
        "and restores them on the next launch.";

}  // namespace

ExperimentalPage::ExperimentalPage(QWidget* parent)
    : QWidget(parent), mUi(new Ui::ExperimentalPage()) {
    mUi->setupUi(this);
    initForm();
}

ExperimentalPage::~ExperimentalPage() {
    delete mUi;
}

void ExperimentalPage::closeHandTrackingDebugDialog() {
    if (mHandTrackingDebugDialog) {
        QDialog* dialog = mHandTrackingDebugDialog;
        mHandTrackingDebugDialog = nullptr;
        dialog->setAttribute(Qt::WA_DeleteOnClose, false);
        dialog->close();
        delete dialog;
    }
}

QString ExperimentalPage::trs(const QString& key) {
    return qApp->translate(kClassName, qPrintable(key));
}

void ExperimentalPage::initForm() {
    setStyle(QStyleFactory::create("Fusion"));
    pico::QtStyleHelper::changeComboBoxStyle(mUi->snapshotComboBox);
#if ENABLE_HANDTRACKING
    HandRuntimeConfig::loadPersistentSettings();
#endif

    mUi->snapshotComboBox->setCurrentIndex(initialSnapshotIndex());
    mPreviousSnapshotIndex = mUi->snapshotComboBox->currentIndex();
    updateSnapshotDetails();

    connect(mUi->snapshotComboBox,
            QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &ExperimentalPage::onSnapshotComboBoxChanged);

    connect(mUi->clearSnapshotsButton, &QPushButton::clicked, this,
            &ExperimentalPage::onClearSnapshotsClicked);

    connect(mUi->handTrackingCheckBox, &QCheckBox::stateChanged, this,
            &ExperimentalPage::onHandTrackingCheckBoxStateChanged);
    connect(mUi->skeletonDisplayComboBox,
            QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &ExperimentalPage::onSkeletonDisplayComboBoxChanged);
    connect(mUi->gazeOffsetScaleComboBox,
            QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &ExperimentalPage::onGazeOffsetScaleComboBoxChanged);
    connect(mUi->dragSensitivityComboBox,
            QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &ExperimentalPage::onDragSensitivityComboBoxChanged);
    connect(mUi->handTrackingDebugButton, &QPushButton::clicked, this,
            &ExperimentalPage::onHandTrackingCameraDebugButtonClicked);

    setupHandTrackingDebugButton();
    syncHandTrackingUiFromRuntimeState();

    connect(LANGUAGE_MANAGER, SIGNAL(languageChanged(const QString&)), this,
            SLOT(onUpdateTranslationText(const QString&)));
}

void ExperimentalPage::setUiBusy(bool busy) {
    mUi->snapshotComboBox->setEnabled(!busy);
    mUi->clearSnapshotsButton->setEnabled(!busy);
}

void ExperimentalPage::setupHandTrackingDebugButton() {
    if (!isHandTrackingDebugPageEnabled()) {
        return;
    }

    const int frameMinimumHeight =
            mUi->handTrackingOptionsFrame->minimumHeight();
    const int frameMaximumHeight =
            mUi->handTrackingOptionsFrame->maximumHeight();

    auto* row = new QWidget(mUi->handTrackingOptionsFrame);
    row->setMinimumHeight(kHandTrackingDebugRowHeight);
    row->setMaximumHeight(kHandTrackingDebugRowHeight);

    auto* layout = new QHBoxLayout(row);
    layout->setContentsMargins(20, 0, 20, 0);
    layout->setSpacing(12);
    layout->addStretch(1);

    mHandTrackingDebugButton =
            new QPushButton(QStringLiteral("Debug"), row);
    mHandTrackingDebugButton->setMinimumHeight(32);
    mHandTrackingDebugButton->setMinimumWidth(
            kHandTrackingDebugButtonMinWidth);
    layout->addWidget(mHandTrackingDebugButton);

    mUi->handTrackingOptionsLayout->addWidget(row);
    mUi->handTrackingOptionsFrame->setMinimumHeight(
            frameMinimumHeight + kHandTrackingDebugRowHeight);
    if (frameMaximumHeight < QWIDGETSIZE_MAX - kHandTrackingDebugRowHeight) {
        mUi->handTrackingOptionsFrame->setMaximumHeight(
                frameMaximumHeight + kHandTrackingDebugRowHeight);
    }

    connect(mHandTrackingDebugButton, &QPushButton::clicked, this,
            &ExperimentalPage::onHandTrackingDebugButtonClicked);
}

bool ExperimentalPage::isHandTrackingDebugPageEnabled() const {
#if ENABLE_HANDTRACKING
    auto* consoleAgents = getConsoleAgents();
    if (!consoleAgents || !consoleAgents->settings ||
        !consoleAgents->settings->avdInfo()) {
        return false;
    }

    const auto* cfgIni = reinterpret_cast<const android::base::IniFile*>(
            avdInfo_getConfigIni(consoleAgents->settings->avdInfo()));
    return cfgIni && cfgIni->getBool(kHandtrackingDebugPageEnabledKey, false);
#else
    return false;
#endif
}

void ExperimentalPage::onUpdateTranslationText(const QString& /*lang*/) {
    mUi->retranslateUi(this);
    if (mHandTrackingDebugButton) {
        mHandTrackingDebugButton->setText(QStringLiteral("Debug"));
    }
    updateSnapshotDetails();
    syncHandTrackingUiFromRuntimeState();
}

void ExperimentalPage::onSnapshotComboBoxChanged(int index) {
    const auto previousSnapshotType =
            static_cast<SnapshotType>(mPreviousSnapshotIndex);
    const auto nextSnapshotType = static_cast<SnapshotType>(index);
    const auto revertSnapshotSelection = [this]() {
        // Keep the UI consistent when the update is rejected or fails.
        const QSignalBlocker blocker(mUi->snapshotComboBox);
        mUi->snapshotComboBox->setCurrentIndex(mPreviousSnapshotIndex);
    };

    const bool enablingSnapshot = previousSnapshotType == SnapshotType::None &&
                                  nextSnapshotType != SnapshotType::None;
    bool shouldApplySelection = true;
    if (enablingSnapshot) {
        PEMessageBox msgbox(PEMessageBox::NoIcon, trs(kSnapshotTitle),
                            trs(kSnapshotMessage),
                            PEMessageBox::AlertButtons(PEMessageBox::Ok |
                                                       PEMessageBox::Cancel),
                            this);

        msgbox.setDefaultButton(PEMessageBox::Ok);
        msgbox.button(PEMessageBox::Ok)->setText(trs(kButtonEnable));
        msgbox.button(PEMessageBox::Cancel)->setText(trs(kButtonCancel));
        shouldApplySelection = msgbox.exec() == PEMessageBox::Ok;
    }

    auto* window = EmulatorQtWindow::getInstance();
    auto* commandHandle = window ? window->picoUiCommandHandle() : nullptr;
    bool applied = false;
    if (commandHandle && shouldApplySelection) {
        commandHandle->handleUICommand(
                QtUICommand::PICO_SET_SNAPSHOT_TYPE,
                std::to_string(static_cast<int>(nextSnapshotType)));
        applied = true;
    }

    if (!applied) {
        revertSnapshotSelection();
        return;
    }

    mPreviousSnapshotIndex = index;
}

void ExperimentalPage::onClearSnapshotsClicked() {
    PEMessageBox msgbox(
            PEMessageBox::NoIcon, trs(kClearSnapshotsTitle),
            trs(kClearSnapshotsMessage),
            PEMessageBox::AlertButtons(PEMessageBox::Ok | PEMessageBox::Cancel),
            this);

    msgbox.setDefaultButton(PEMessageBox::Ok);
    msgbox.button(PEMessageBox::Ok)->setText(trs(kButtonClear));
    msgbox.button(PEMessageBox::Cancel)->setText(trs(kButtonCancel));
    if (msgbox.exec() != PEMessageBox::Ok)
        return;

    auto* window = EmulatorQtWindow::getInstance();
    auto* commandHandle = window ? window->picoUiCommandHandle() : nullptr;
    if (!commandHandle)
        return;

    setUiBusy(true);
    QPointer<ExperimentalPage> page(this);
    commandHandle->clearSnapshots(false, [page]() {
        // The page may already be gone when the async cleanup finishes.
        if (page) {
            dinfo("clearSnapshots: done, invoke onClearSnapshotsFinished\n");
            QMetaObject::invokeMethod(
                    page, &ExperimentalPage::onClearSnapshotsFinished,
                    Qt::QueuedConnection);
        }
    });
}

void ExperimentalPage::onClearSnapshotsFinished() {
    setUiBusy(false);
}

void ExperimentalPage::onHandTrackingCheckBoxStateChanged(int state) {
    if (mSyncingHandTrackingUi) {
        return;
    }
#if ENABLE_HANDTRACKING
    const bool enabled = state == Qt::Checked;
    if (HandRuntimeConfig::isGuestHandtrackingEnabled() != enabled) {
        HandRuntimeConfig::setGuestHandtrackingEnabled(enabled);
        EmulatorQtWindow::getInstance()->reloadRuntimeHandtrackingConfig();
        QString msg = R"({
        "buttonclicked": "hand_tracking_%1",
        "emuversion": "beta"
        })";
        msg = msg.arg(enabled ? QStringLiteral("1") : QStringLiteral("0"));
        android::base::tracking_event_send(0, msg.toStdString());
    }
#else
    Q_UNUSED(state);
#endif
    syncHandTrackingUiFromRuntimeState();
}

void ExperimentalPage::onSkeletonDisplayComboBoxChanged(int index) {
    if (mSyncingHandTrackingUi) {
        return;
    }
#if ENABLE_HANDTRACKING
    HandRuntimeConfig::setHandSkeletonOverlayEnabled(
            HandRuntimeConfig::isGuestHandtrackingEnabled() &&
            index == 1);
    auto* const window = EmulatorQtWindow::getInstance();
    if (window && window->picoUiCommandHandle()) {
        window->picoUiCommandHandle()->syncGuestHandModelVisibility();
    }
#else
    Q_UNUSED(index);
#endif
    syncHandTrackingUiFromRuntimeState();
}

void ExperimentalPage::onGazeOffsetScaleComboBoxChanged(int index) {
    Q_UNUSED(index);
    if (mSyncingHandTrackingUi) {
        return;
    }
#if ENABLE_HANDTRACKING
    HandRuntimeConfig::setGazeOffsetScale(currentGazeOffsetScale());
#endif
}

void ExperimentalPage::onDragSensitivityComboBoxChanged(int index) {
    Q_UNUSED(index);
    if (mSyncingHandTrackingUi) {
        return;
    }
#if ENABLE_HANDTRACKING
    HandRuntimeConfig::setDragSensitivity(currentDragSensitivity());
#endif
}

void ExperimentalPage::onHandTrackingDebugButtonClicked() {
    if (!mHandTrackingDebugDialog) {
        auto* dialog = new QDialog(this);
        dialog->setAttribute(Qt::WA_DeleteOnClose, true);
        dialog->setWindowTitle(QStringLiteral("Hand Tracking Debug"));
        dialog->setMinimumSize(620, 500);
        dialog->setProperty("ColorGroup", "DebugPage");
        dialog->setStyleSheet(window()->styleSheet());

        auto* layout = new QVBoxLayout(dialog);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(new HandtrackingDebugPage(dialog));

        connect(dialog, &QObject::destroyed, this,
                [this]() { mHandTrackingDebugDialog = nullptr; });
        mHandTrackingDebugDialog = dialog;
    }

    mHandTrackingDebugDialog->show();
    mHandTrackingDebugDialog->raise();
    mHandTrackingDebugDialog->activateWindow();
}

void ExperimentalPage::onHandTrackingCameraDebugButtonClicked() {
#if ENABLE_HANDTRACKING
    auto* window = EmulatorQtWindow::getInstance();
    if (window) {
        window->showHandTrackingDebugWindow();
    }
#endif
}

void ExperimentalPage::syncHandTrackingUiFromRuntimeState() {
    mSyncingHandTrackingUi = true;
#if ENABLE_HANDTRACKING
    const bool handTrackingEnabled =
            HandRuntimeConfig::isGuestHandtrackingEnabled();

    mUi->handTrackingCheckBox->setEnabled(true);
    mUi->handTrackingCheckBox->setChecked(handTrackingEnabled);
    mUi->handTrackingOptionsFrame->setVisible(handTrackingEnabled);
    mUi->skeletonDisplayComboBox->setEnabled(handTrackingEnabled);
    mUi->skeletonDisplayComboBox->setCurrentIndex(
            HandRuntimeConfig::isHandSkeletonOverlayEnabled() ? 1 : 0);
    const QString scaleText = QString::number(
            HandRuntimeConfig::getGazeOffsetScale(), 'f', 2);
    const int scaleIndex = mUi->gazeOffsetScaleComboBox->findText(scaleText);
    if (scaleIndex >= 0) {
        mUi->gazeOffsetScaleComboBox->setCurrentIndex(scaleIndex);
    }
    mUi->gazeOffsetScaleComboBox->setEnabled(handTrackingEnabled);
    const QString dragSensitivityText = QString::number(
            HandRuntimeConfig::getDragSensitivity(), 'f', 2);
    const int dragSensitivityIndex =
            mUi->dragSensitivityComboBox->findText(dragSensitivityText);
    if (dragSensitivityIndex >= 0) {
        mUi->dragSensitivityComboBox->setCurrentIndex(dragSensitivityIndex);
    }
    mUi->dragSensitivityComboBox->setEnabled(handTrackingEnabled);
#else
    mUi->handTrackingCheckBox->setChecked(false);
    mUi->handTrackingCheckBox->setEnabled(false);
    mUi->handTrackingOptionsFrame->setVisible(false);
    mUi->skeletonDisplayComboBox->setCurrentIndex(0);
    mUi->skeletonDisplayComboBox->setEnabled(false);
#endif
    mSyncingHandTrackingUi = false;
}

float ExperimentalPage::currentGazeOffsetScale() const {
    bool ok = false;
    const float value = mUi->gazeOffsetScaleComboBox->currentText().toFloat(&ok);
    return ok ? value : 0.5f;
}

float ExperimentalPage::currentDragSensitivity() const {
    bool ok = false;
    const float value =
            mUi->dragSensitivityComboBox->currentText().toFloat(&ok);
    return ok ? value : 1.0f;
}

int ExperimentalPage::initialSnapshotIndex() const {
    auto* window = EmulatorQtWindow::getInstance();
    auto* commandHandle = window ? window->picoUiCommandHandle() : nullptr;
    const SnapshotType snapshotType =
            commandHandle ? commandHandle->currentSnapshotType()
                          : SnapshotType::None;

    switch (snapshotType) {
        case SnapshotType::Base:
        case SnapshotType::Runtime:
        case SnapshotType::None:
            return static_cast<int>(snapshotType);
    }
    return static_cast<int>(SnapshotType::None);
}

void ExperimentalPage::updateSnapshotDetails() {
    mUi->detailsValueLabel->setText(trs(kSnapshotDetailsText));
}
