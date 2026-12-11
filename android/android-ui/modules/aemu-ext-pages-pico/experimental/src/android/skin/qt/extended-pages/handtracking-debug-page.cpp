#include "handtracking-debug-page.h"

#if ENABLE_HANDTRACKING
#include "android/skin/qt/handtracking/HandDiagnosticsConfig.h"
#include "android/skin/qt/handtracking/HandRuntimeConfig.h"
#endif
#include "android/skin/qt/qt-style-helper.h"

#include <QByteArray>
#include <QCheckBox>
#include <QComboBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStringList>
#include <QVBoxLayout>

#include <cstddef>
#include <cmath>
#include <string>

namespace {
QLabel* createInfoLabel(const QString& text, QWidget* parent) {
    auto* label = new QLabel(text, parent);
    label->setWordWrap(true);
    return label;
}

QComboBox* createRuntimeComboBox(QWidget* parent,
                                 const QStringList& values) {
    auto* combo = new QComboBox(parent);
    combo->addItems(values);
    combo->setMinimumWidth(82);
    combo->setMaximumWidth(92);
    pico::QtStyleHelper::changeComboBoxStyle(combo);
    return combo;
}

void setFloatComboValue(QComboBox* comboBox, float value) {
    if (!comboBox) {
        return;
    }
    const QString valueText = QString::number(value, 'f', 2);
    const int exactIndex = comboBox->findText(valueText);
    if (exactIndex >= 0) {
        comboBox->setCurrentIndex(exactIndex);
        return;
    }
    for (int i = 0; i < comboBox->count(); ++i) {
        bool ok = false;
        const float itemValue = comboBox->itemText(i).toFloat(&ok);
        if (ok && std::abs(itemValue - value) < 0.001f) {
            comboBox->setCurrentIndex(i);
            return;
        }
    }
}
}  // namespace

HandtrackingDebugPage::HandtrackingDebugPage(QWidget* parent)
    : QWidget(parent) {
    initForm();
}

void HandtrackingDebugPage::initForm() {
    setProperty("ColorGroup", "DebugPage");

    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(20, 12, 20, 12);
    rootLayout->setSpacing(8);

    auto* titleLabel = new QLabel(QStringLiteral("Hand Tracking Debug"), this);
    titleLabel->setObjectName(QStringLiteral("handtrackingDebugTitle"));
    auto font = titleLabel->font();
    font.setPointSize(font.pointSize() + 2);
    font.setBold(true);
    titleLabel->setFont(font);
    rootLayout->addWidget(titleLabel);

    rootLayout->addWidget(createInfoLabel(
            QStringLiteral("Runtime-only diagnostics. All options reset to "
                           "defaults after emulator restart."),
            this));

    auto* inputFrame = new QFrame(this);
    auto* inputLayout = new QGridLayout(inputFrame);
    inputLayout->setContentsMargins(0, 4, 0, 0);
    inputLayout->setHorizontalSpacing(8);
    inputLayout->setVerticalSpacing(4);

    auto* inputSourceLabel =
            new QLabel(QStringLiteral("Input Source"), inputFrame);
    mInputSourceComboBox = new QComboBox(inputFrame);
    mInputSourceComboBox->addItem(QStringLiteral("Camera"));
    mInputSourceComboBox->addItem(QStringLiteral("Video File"));
    mInputSourceComboBox->setMinimumWidth(110);
    pico::QtStyleHelper::changeComboBoxStyle(mInputSourceComboBox);

    mVideoPathLineEdit = new QLineEdit(inputFrame);
    mVideoPathLineEdit->setReadOnly(true);
    mVideoPathLineEdit->setPlaceholderText(
            QStringLiteral("No video selected"));
    mSelectVideoButton =
            new QPushButton(QStringLiteral("Select Video..."), inputFrame);
    mVideoPlayPauseButton =
            new QPushButton(QStringLiteral("Play"), inputFrame);
    mVideoRestartButton =
            new QPushButton(QStringLiteral("Restart"), inputFrame);
    mVideoLoopCheckBox =
            new QCheckBox(QStringLiteral("Loop"), inputFrame);
    mVideoMirrorCheckBox =
            new QCheckBox(QStringLiteral("Mirror Input"), inputFrame);

    inputLayout->addWidget(inputSourceLabel, 0, 0);
    inputLayout->addWidget(mInputSourceComboBox, 0, 1);
    inputLayout->addWidget(mVideoPathLineEdit, 1, 0, 1, 4);
    inputLayout->addWidget(mSelectVideoButton, 1, 4);
    inputLayout->addWidget(mVideoPlayPauseButton, 2, 0);
    inputLayout->addWidget(mVideoRestartButton, 2, 1);
    inputLayout->addWidget(mVideoLoopCheckBox, 2, 2);
    inputLayout->addWidget(mVideoMirrorCheckBox, 2, 3, 1, 2);
    inputLayout->setColumnStretch(3, 1);
    rootLayout->addWidget(inputFrame);

    auto* tuningFrame = new QFrame(this);
    auto* tuningLayout = new QGridLayout(tuningFrame);
    tuningLayout->setContentsMargins(0, 4, 0, 0);
    tuningLayout->setHorizontalSpacing(8);
    tuningLayout->setVerticalSpacing(4);

    mLandmarkEmaCheckBox = new QCheckBox(
            QStringLiteral("Landmark EMA"), tuningFrame);
    mWorldLandmarkEmaCheckBox = new QCheckBox(
            QStringLiteral("World Landmark EMA"), tuningFrame);
    mLandmarkFilterCheckBox = new QCheckBox(
            QStringLiteral("One Euro Filter"), tuningFrame);

    mLandmarkEmaAlphaComboBox = createRuntimeComboBox(
            tuningFrame,
            {QStringLiteral("0.65"), QStringLiteral("0.80"),
             QStringLiteral("0.85"), QStringLiteral("1.00")});
    mLandmarkMinCutoffComboBox = createRuntimeComboBox(
            tuningFrame,
            {QStringLiteral("1.0"), QStringLiteral("2.0"),
             QStringLiteral("3.0")});
    mLandmarkBetaComboBox = createRuntimeComboBox(
            tuningFrame,
            {QStringLiteral("10.0"), QStringLiteral("20.0"),
             QStringLiteral("30.0")});
    mLandmarkDCutoffComboBox = createRuntimeComboBox(
            tuningFrame,
            {QStringLiteral("0.5"), QStringLiteral("1.0"),
             QStringLiteral("2.0")});
    mDepthFilterCheckBox = new QCheckBox(
            QStringLiteral("Depth Filter"), tuningFrame);
    mDepthFilterMinCutoffComboBox = createRuntimeComboBox(
            tuningFrame,
            {QStringLiteral("2.0"), QStringLiteral("4.0"),
             QStringLiteral("6.0"), QStringLiteral("8.0"),
             QStringLiteral("12.0"), QStringLiteral("16.0")});
    mDepthFilterBetaComboBox = createRuntimeComboBox(
            tuningFrame,
            {QStringLiteral("0.02"), QStringLiteral("0.50"),
             QStringLiteral("2.0"), QStringLiteral("5.0"),
             QStringLiteral("10.0")});
    mDepthFilterDCutoffComboBox = createRuntimeComboBox(
            tuningFrame,
            {QStringLiteral("1.0"), QStringLiteral("2.0"),
             QStringLiteral("3.0"), QStringLiteral("5.0")});

    auto* emaAlphaLabel = new QLabel(QStringLiteral("EMA Alpha"), tuningFrame);
    auto* minCutoffLabel =
            new QLabel(QStringLiteral("Min Cutoff"), tuningFrame);
    auto* betaLabel = new QLabel(QStringLiteral("Beta"), tuningFrame);
    auto* dCutoffLabel = new QLabel(QStringLiteral("D Cutoff"), tuningFrame);
    auto* depthMinCutoffLabel =
            new QLabel(QStringLiteral("Min Cutoff"), tuningFrame);
    auto* depthBetaLabel = new QLabel(QStringLiteral("Beta"), tuningFrame);
    auto* depthDCutoffLabel =
            new QLabel(QStringLiteral("D Cutoff"), tuningFrame);

    tuningLayout->addWidget(mLandmarkEmaCheckBox, 0, 0, 1, 2);
    tuningLayout->addWidget(emaAlphaLabel, 0, 2);
    tuningLayout->addWidget(mLandmarkEmaAlphaComboBox, 0, 3);
    tuningLayout->addWidget(mWorldLandmarkEmaCheckBox, 0, 4, 1, 2);
    tuningLayout->addWidget(mLandmarkFilterCheckBox, 1, 0, 1, 2);
    tuningLayout->addWidget(minCutoffLabel, 1, 2);
    tuningLayout->addWidget(mLandmarkMinCutoffComboBox, 1, 3);
    tuningLayout->addWidget(betaLabel, 1, 4);
    tuningLayout->addWidget(mLandmarkBetaComboBox, 1, 5);
    tuningLayout->addWidget(dCutoffLabel, 2, 0);
    tuningLayout->addWidget(mLandmarkDCutoffComboBox, 2, 1);
    tuningLayout->addWidget(mDepthFilterCheckBox, 3, 0, 1, 2);
    tuningLayout->addWidget(depthMinCutoffLabel, 3, 2);
    tuningLayout->addWidget(mDepthFilterMinCutoffComboBox, 3, 3);
    tuningLayout->addWidget(depthBetaLabel, 3, 4);
    tuningLayout->addWidget(mDepthFilterBetaComboBox, 3, 5);
    tuningLayout->addWidget(depthDCutoffLabel, 4, 0);
    tuningLayout->addWidget(mDepthFilterDCutoffComboBox, 4, 1);
    rootLayout->addWidget(tuningFrame);

    auto* optionsFrame = new QFrame(this);
    auto* optionsLayout = new QGridLayout(optionsFrame);
    optionsLayout->setContentsMargins(0, 4, 0, 0);
    optionsLayout->setHorizontalSpacing(12);
    optionsLayout->setVerticalSpacing(4);

    mFilterStatsCheckBox = new QCheckBox(
            QStringLiteral("Skeleton XY motion lag stats ([HandMotionLagStats])"),
            optionsFrame);
    mZFilterStatsCheckBox = new QCheckBox(
            QStringLiteral("Skeleton Z motion lag stats ([HandMotionLagStats])"),
            optionsFrame);
    mPipelineLatencyStatsCheckBox = new QCheckBox(
            QStringLiteral("Pipeline latency stats ([HandPipelineStats])"),
            optionsFrame);

    optionsLayout->addWidget(mFilterStatsCheckBox, 0, 0, 1, 2);
    optionsLayout->addWidget(mZFilterStatsCheckBox, 1, 0, 1, 2);
    optionsLayout->addWidget(mPipelineLatencyStatsCheckBox, 2, 0, 1, 2);
    optionsLayout->setColumnStretch(2, 1);
    rootLayout->addWidget(optionsFrame);

    rootLayout->addStretch(1);
    mStabilityBaselinePresetButton = new QPushButton(
            QStringLiteral("Apply Stability Baseline Preset"), this);
    mStabilityBaselinePresetButton->setMinimumHeight(32);
    mStabilityBaselinePresetButton->setToolTip(QStringLiteral(
            "Apply the previous smoother baseline for comparison."));
    rootLayout->addWidget(mStabilityBaselinePresetButton, 0, Qt::AlignLeft);

    mResetButton = new QPushButton(QStringLiteral("Reset Runtime Defaults"),
                                   this);
    mResetButton->setMinimumHeight(32);
    mResetButton->setToolTip(QStringLiteral(
            "Restore latency-optimized runtime defaults."));
    rootLayout->addWidget(mResetButton, 0, Qt::AlignLeft);

    connect(mInputSourceComboBox,
            QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &HandtrackingDebugPage::onInputSourceComboBoxChanged);
    connect(mSelectVideoButton, &QPushButton::clicked, this,
            &HandtrackingDebugPage::onSelectVideoButtonClicked);
    connect(mVideoPlayPauseButton, &QPushButton::clicked, this,
            &HandtrackingDebugPage::onVideoPlayPauseButtonClicked);
    connect(mVideoRestartButton, &QPushButton::clicked, this,
            &HandtrackingDebugPage::onVideoRestartButtonClicked);
    connect(mVideoLoopCheckBox, &QCheckBox::stateChanged, this,
            &HandtrackingDebugPage::onVideoLoopCheckBoxStateChanged);
    connect(mVideoMirrorCheckBox, &QCheckBox::stateChanged, this,
            &HandtrackingDebugPage::onVideoMirrorCheckBoxStateChanged);
    connect(mLandmarkEmaCheckBox, &QCheckBox::stateChanged, this,
            &HandtrackingDebugPage::onLandmarkEmaCheckBoxStateChanged);
    connect(mWorldLandmarkEmaCheckBox, &QCheckBox::stateChanged, this,
            &HandtrackingDebugPage::onWorldLandmarkEmaCheckBoxStateChanged);
    connect(mLandmarkFilterCheckBox, &QCheckBox::stateChanged, this,
            &HandtrackingDebugPage::onLandmarkFilterCheckBoxStateChanged);
    connect(mLandmarkEmaAlphaComboBox,
            QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &HandtrackingDebugPage::onLandmarkEmaAlphaComboBoxChanged);
    connect(mLandmarkMinCutoffComboBox,
            QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &HandtrackingDebugPage::onLandmarkMinCutoffComboBoxChanged);
    connect(mLandmarkBetaComboBox,
            QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &HandtrackingDebugPage::onLandmarkBetaComboBoxChanged);
    connect(mLandmarkDCutoffComboBox,
            QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &HandtrackingDebugPage::onLandmarkDCutoffComboBoxChanged);
    connect(mDepthFilterCheckBox, &QCheckBox::stateChanged, this,
            &HandtrackingDebugPage::onDepthFilterCheckBoxStateChanged);
    connect(mDepthFilterMinCutoffComboBox,
            QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &HandtrackingDebugPage::onDepthFilterMinCutoffComboBoxChanged);
    connect(mDepthFilterBetaComboBox,
            QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &HandtrackingDebugPage::onDepthFilterBetaComboBoxChanged);
    connect(mDepthFilterDCutoffComboBox,
            QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &HandtrackingDebugPage::onDepthFilterDCutoffComboBoxChanged);
    connect(mFilterStatsCheckBox, &QCheckBox::stateChanged, this,
            &HandtrackingDebugPage::onFilterStatsCheckBoxStateChanged);
    connect(mZFilterStatsCheckBox, &QCheckBox::stateChanged, this,
            &HandtrackingDebugPage::onZFilterStatsCheckBoxStateChanged);
    connect(mPipelineLatencyStatsCheckBox, &QCheckBox::stateChanged, this,
            &HandtrackingDebugPage::onPipelineLatencyStatsCheckBoxStateChanged);
    connect(mStabilityBaselinePresetButton, &QPushButton::clicked, this,
            &HandtrackingDebugPage::onStabilityBaselinePresetButtonClicked);
    connect(mResetButton, &QPushButton::clicked, this,
            &HandtrackingDebugPage::onResetButtonClicked);

    syncFromRuntimeState();
}

void HandtrackingDebugPage::syncFromRuntimeState() {
    mSyncingUi = true;
    const QSignalBlocker inputSourceBlocker(mInputSourceComboBox);
    const QSignalBlocker videoLoopBlocker(mVideoLoopCheckBox);
    const QSignalBlocker videoMirrorBlocker(mVideoMirrorCheckBox);
    const QSignalBlocker landmarkEmaBlocker(mLandmarkEmaCheckBox);
    const QSignalBlocker worldLandmarkEmaBlocker(
            mWorldLandmarkEmaCheckBox);
    const QSignalBlocker landmarkFilterBlocker(mLandmarkFilterCheckBox);
    const QSignalBlocker emaAlphaBlocker(mLandmarkEmaAlphaComboBox);
    const QSignalBlocker minCutoffBlocker(mLandmarkMinCutoffComboBox);
    const QSignalBlocker betaBlocker(mLandmarkBetaComboBox);
    const QSignalBlocker dCutoffBlocker(mLandmarkDCutoffComboBox);
    const QSignalBlocker depthFilterBlocker(mDepthFilterCheckBox);
    const QSignalBlocker depthMinCutoffBlocker(
            mDepthFilterMinCutoffComboBox);
    const QSignalBlocker depthBetaBlocker(mDepthFilterBetaComboBox);
    const QSignalBlocker depthDCutoffBlocker(mDepthFilterDCutoffComboBox);
    const QSignalBlocker filterBlocker(mFilterStatsCheckBox);
    const QSignalBlocker zFilterBlocker(mZFilterStatsCheckBox);
    const QSignalBlocker pipelineLatencyBlocker(
            mPipelineLatencyStatsCheckBox);

#if ENABLE_HANDTRACKING
    const bool landmarkEmaEnabled =
            HandRuntimeConfig::isLandmarkEmaEnabled();
    const bool worldLandmarkEmaEnabled =
            HandRuntimeConfig::isWorldLandmarkEmaEnabled();
    const bool landmarkFilterEnabled =
            HandRuntimeConfig::isLandmarkFilterEnabled();
    const bool depthFilterEnabled = HandRuntimeConfig::isDepthFilterEnabled();
    const bool videoInputEnabled =
            HandDiagnosticsConfig::isVideoInputEnabled();
    const bool videoInputPlaying =
            HandDiagnosticsConfig::isVideoInputPlaying();
    const std::string videoPathUtf8 =
            HandDiagnosticsConfig::getVideoInputPath();
    const QString videoPath =
            QString::fromUtf8(videoPathUtf8.data(),
                              static_cast<int>(videoPathUtf8.size()));

    mInputSourceComboBox->setCurrentIndex(videoInputEnabled ? 1 : 0);
    mVideoPathLineEdit->setText(videoPath);
    mVideoPathLineEdit->setToolTip(videoPath);
    mVideoPlayPauseButton->setText(
            videoInputPlaying ? QStringLiteral("Pause")
                              : QStringLiteral("Play"));
    mVideoLoopCheckBox->setChecked(
            HandDiagnosticsConfig::isVideoInputLooping());
    mVideoMirrorCheckBox->setChecked(
            HandDiagnosticsConfig::isVideoInputMirrored());
    mVideoPathLineEdit->setEnabled(videoInputEnabled);
    mSelectVideoButton->setEnabled(videoInputEnabled);
    mVideoPlayPauseButton->setEnabled(
            videoInputEnabled && !videoPath.isEmpty());
    mVideoRestartButton->setEnabled(
            videoInputEnabled && !videoPath.isEmpty());
    mVideoLoopCheckBox->setEnabled(videoInputEnabled);
    mVideoMirrorCheckBox->setEnabled(videoInputEnabled);

    mLandmarkEmaCheckBox->setChecked(landmarkEmaEnabled);
    mWorldLandmarkEmaCheckBox->setChecked(worldLandmarkEmaEnabled);
    mLandmarkFilterCheckBox->setChecked(landmarkFilterEnabled);
    mDepthFilterCheckBox->setChecked(depthFilterEnabled);
    setFloatComboValue(mLandmarkEmaAlphaComboBox,
                       HandRuntimeConfig::getLandmarkEmaAlpha());
    setFloatComboValue(mLandmarkMinCutoffComboBox,
                       HandRuntimeConfig::getLandmarkFilterMinCutoff());
    setFloatComboValue(mLandmarkBetaComboBox,
                       HandRuntimeConfig::getLandmarkFilterBeta());
    setFloatComboValue(mLandmarkDCutoffComboBox,
                       HandRuntimeConfig::getLandmarkFilterDCutoff());
    setFloatComboValue(mDepthFilterMinCutoffComboBox,
                       HandRuntimeConfig::getDepthFilterMinCutoff());
    setFloatComboValue(mDepthFilterBetaComboBox,
                       HandRuntimeConfig::getDepthFilterBeta());
    setFloatComboValue(mDepthFilterDCutoffComboBox,
                       HandRuntimeConfig::getDepthFilterDCutoff());

    mLandmarkEmaAlphaComboBox->setEnabled(
            landmarkEmaEnabled || worldLandmarkEmaEnabled);
    mLandmarkMinCutoffComboBox->setEnabled(landmarkFilterEnabled);
    mLandmarkBetaComboBox->setEnabled(landmarkFilterEnabled);
    mLandmarkDCutoffComboBox->setEnabled(landmarkFilterEnabled);
    mDepthFilterMinCutoffComboBox->setEnabled(depthFilterEnabled);
    mDepthFilterBetaComboBox->setEnabled(depthFilterEnabled);
    mDepthFilterDCutoffComboBox->setEnabled(depthFilterEnabled);

    mFilterStatsCheckBox->setChecked(
            HandDiagnosticsConfig::isFilterStatsEnabled());
    mZFilterStatsCheckBox->setChecked(
            HandDiagnosticsConfig::isZFilterStatsEnabled());
    mPipelineLatencyStatsCheckBox->setChecked(
            HandDiagnosticsConfig::isPipelineLatencyStatsEnabled());
#else
    mInputSourceComboBox->setEnabled(false);
    mVideoPathLineEdit->setEnabled(false);
    mSelectVideoButton->setEnabled(false);
    mVideoPlayPauseButton->setEnabled(false);
    mVideoRestartButton->setEnabled(false);
    mVideoLoopCheckBox->setEnabled(false);
    mVideoMirrorCheckBox->setEnabled(false);
    mLandmarkEmaCheckBox->setEnabled(false);
    mWorldLandmarkEmaCheckBox->setEnabled(false);
    mLandmarkFilterCheckBox->setEnabled(false);
    mLandmarkEmaAlphaComboBox->setEnabled(false);
    mLandmarkMinCutoffComboBox->setEnabled(false);
    mLandmarkBetaComboBox->setEnabled(false);
    mLandmarkDCutoffComboBox->setEnabled(false);
    mDepthFilterCheckBox->setEnabled(false);
    mDepthFilterMinCutoffComboBox->setEnabled(false);
    mDepthFilterBetaComboBox->setEnabled(false);
    mDepthFilterDCutoffComboBox->setEnabled(false);
    mFilterStatsCheckBox->setChecked(false);
    mZFilterStatsCheckBox->setChecked(false);
    mPipelineLatencyStatsCheckBox->setChecked(false);
    mFilterStatsCheckBox->setEnabled(false);
    mZFilterStatsCheckBox->setEnabled(false);
    mPipelineLatencyStatsCheckBox->setEnabled(false);
    mStabilityBaselinePresetButton->setEnabled(false);
    mResetButton->setEnabled(false);
#endif

    const bool showVideoControls =
            mInputSourceComboBox->currentIndex() == 1;
    mVideoPathLineEdit->setVisible(showVideoControls);
    mSelectVideoButton->setVisible(showVideoControls);
    mVideoPlayPauseButton->setVisible(showVideoControls);
    mVideoRestartButton->setVisible(showVideoControls);
    mVideoLoopCheckBox->setVisible(showVideoControls);
    mVideoMirrorCheckBox->setVisible(showVideoControls);

    mSyncingUi = false;
}

float HandtrackingDebugPage::currentComboValue(const QComboBox* comboBox,
                                               float fallback) const {
    if (!comboBox) {
        return fallback;
    }
    bool ok = false;
    const float value = comboBox->currentText().toFloat(&ok);
    return ok ? value : fallback;
}

void HandtrackingDebugPage::onInputSourceComboBoxChanged(int index) {
    if (mSyncingUi) {
        return;
    }
#if ENABLE_HANDTRACKING
    const bool videoInputEnabled = index == 1;
    HandDiagnosticsConfig::setVideoInputEnabled(videoInputEnabled);
    if (!videoInputEnabled) {
        HandDiagnosticsConfig::setVideoInputPlaying(false);
    }
#else
    Q_UNUSED(index);
#endif
    syncFromRuntimeState();
}

void HandtrackingDebugPage::onSelectVideoButtonClicked() {
#if ENABLE_HANDTRACKING
    const std::string currentPathUtf8 =
            HandDiagnosticsConfig::getVideoInputPath();
    const QString currentPath =
            QString::fromUtf8(currentPathUtf8.data(),
                              static_cast<int>(currentPathUtf8.size()));
    const QString initialDirectory = currentPath.isEmpty()
            ? QString()
            : QFileInfo(currentPath).absolutePath();
    const QString selectedPath = QFileDialog::getOpenFileName(
            this,
            QStringLiteral("Select Handtracking Input Video"),
            initialDirectory,
            QStringLiteral(
                    "Video Files (*.mp4 *.mov *.mkv *.webm *.avi);;"
                    "All Files (*)"));
    if (!selectedPath.isEmpty()) {
        HandDiagnosticsConfig::setVideoInputPlaying(false);
        const QByteArray selectedPathUtf8 = selectedPath.toUtf8();
        HandDiagnosticsConfig::setVideoInputPath(std::string(
                selectedPathUtf8.constData(),
                static_cast<size_t>(selectedPathUtf8.size())));
        HandDiagnosticsConfig::setVideoInputEnabled(true);
    }
#endif
    syncFromRuntimeState();
}

void HandtrackingDebugPage::onVideoPlayPauseButtonClicked() {
#if ENABLE_HANDTRACKING
    if (HandDiagnosticsConfig::getVideoInputPath().empty()) {
        onSelectVideoButtonClicked();
        return;
    }
    HandDiagnosticsConfig::setVideoInputEnabled(true);
    HandDiagnosticsConfig::setVideoInputPlaying(
            !HandDiagnosticsConfig::isVideoInputPlaying());
#endif
    syncFromRuntimeState();
}

void HandtrackingDebugPage::onVideoRestartButtonClicked() {
#if ENABLE_HANDTRACKING
    if (HandDiagnosticsConfig::getVideoInputPath().empty()) {
        return;
    }
    HandDiagnosticsConfig::setVideoInputEnabled(true);
    HandDiagnosticsConfig::requestVideoInputRestart();
    HandDiagnosticsConfig::setVideoInputPlaying(true);
#endif
    syncFromRuntimeState();
}

void HandtrackingDebugPage::onVideoLoopCheckBoxStateChanged(int state) {
    if (mSyncingUi) {
        return;
    }
#if ENABLE_HANDTRACKING
    HandDiagnosticsConfig::setVideoInputLooping(state == Qt::Checked);
#else
    Q_UNUSED(state);
#endif
}

void HandtrackingDebugPage::onVideoMirrorCheckBoxStateChanged(int state) {
    if (mSyncingUi) {
        return;
    }
#if ENABLE_HANDTRACKING
    HandDiagnosticsConfig::setVideoInputMirrored(state == Qt::Checked);
    if (HandDiagnosticsConfig::isVideoInputEnabled()) {
        HandDiagnosticsConfig::requestVideoInputRestart();
    }
#else
    Q_UNUSED(state);
#endif
}

void HandtrackingDebugPage::onLandmarkEmaCheckBoxStateChanged(int state) {
    if (mSyncingUi) {
        return;
    }
#if ENABLE_HANDTRACKING
    HandRuntimeConfig::setLandmarkEmaEnabled(state == Qt::Checked);
#else
    Q_UNUSED(state);
#endif
    syncFromRuntimeState();
}

void HandtrackingDebugPage::onWorldLandmarkEmaCheckBoxStateChanged(int state) {
    if (mSyncingUi) {
        return;
    }
#if ENABLE_HANDTRACKING
    HandRuntimeConfig::setWorldLandmarkEmaEnabled(state == Qt::Checked);
#else
    Q_UNUSED(state);
#endif
    syncFromRuntimeState();
}

void HandtrackingDebugPage::onLandmarkFilterCheckBoxStateChanged(int state) {
    if (mSyncingUi) {
        return;
    }
#if ENABLE_HANDTRACKING
    HandRuntimeConfig::setLandmarkFilterEnabled(state == Qt::Checked);
#else
    Q_UNUSED(state);
#endif
    syncFromRuntimeState();
}

void HandtrackingDebugPage::onLandmarkEmaAlphaComboBoxChanged(int index) {
    Q_UNUSED(index);
    if (mSyncingUi) {
        return;
    }
#if ENABLE_HANDTRACKING
    HandRuntimeConfig::setLandmarkEmaAlpha(
            currentComboValue(mLandmarkEmaAlphaComboBox, 0.65f));
#endif
}

void HandtrackingDebugPage::onLandmarkMinCutoffComboBoxChanged(int index) {
    Q_UNUSED(index);
    if (mSyncingUi) {
        return;
    }
#if ENABLE_HANDTRACKING
    HandRuntimeConfig::setLandmarkFilterMinCutoff(
            currentComboValue(mLandmarkMinCutoffComboBox, 1.0f));
#endif
}

void HandtrackingDebugPage::onLandmarkBetaComboBoxChanged(int index) {
    Q_UNUSED(index);
    if (mSyncingUi) {
        return;
    }
#if ENABLE_HANDTRACKING
    HandRuntimeConfig::setLandmarkFilterBeta(
            currentComboValue(mLandmarkBetaComboBox, 20.0f));
#endif
}

void HandtrackingDebugPage::onLandmarkDCutoffComboBoxChanged(int index) {
    Q_UNUSED(index);
    if (mSyncingUi) {
        return;
    }
#if ENABLE_HANDTRACKING
    HandRuntimeConfig::setLandmarkFilterDCutoff(
            currentComboValue(mLandmarkDCutoffComboBox, 1.0f));
#endif
}

void HandtrackingDebugPage::onDepthFilterCheckBoxStateChanged(int state) {
    if (mSyncingUi) {
        return;
    }
#if ENABLE_HANDTRACKING
    HandRuntimeConfig::setDepthFilterEnabled(state == Qt::Checked);
#else
    Q_UNUSED(state);
#endif
    syncFromRuntimeState();
}

void HandtrackingDebugPage::onDepthFilterMinCutoffComboBoxChanged(int index) {
    Q_UNUSED(index);
    if (mSyncingUi) {
        return;
    }
#if ENABLE_HANDTRACKING
    HandRuntimeConfig::setDepthFilterMinCutoff(
            currentComboValue(mDepthFilterMinCutoffComboBox, 2.0f));
#endif
}

void HandtrackingDebugPage::onDepthFilterBetaComboBoxChanged(int index) {
    Q_UNUSED(index);
    if (mSyncingUi) {
        return;
    }
#if ENABLE_HANDTRACKING
    HandRuntimeConfig::setDepthFilterBeta(
            currentComboValue(mDepthFilterBetaComboBox, 0.02f));
#endif
}

void HandtrackingDebugPage::onDepthFilterDCutoffComboBoxChanged(int index) {
    Q_UNUSED(index);
    if (mSyncingUi) {
        return;
    }
#if ENABLE_HANDTRACKING
    HandRuntimeConfig::setDepthFilterDCutoff(
            currentComboValue(mDepthFilterDCutoffComboBox, 1.0f));
#endif
}

void HandtrackingDebugPage::onFilterStatsCheckBoxStateChanged(int state) {
    if (mSyncingUi) {
        return;
    }
#if ENABLE_HANDTRACKING
    HandDiagnosticsConfig::setFilterStatsEnabled(state == Qt::Checked);
#else
    Q_UNUSED(state);
#endif
}

void HandtrackingDebugPage::onZFilterStatsCheckBoxStateChanged(int state) {
    if (mSyncingUi) {
        return;
    }
#if ENABLE_HANDTRACKING
    HandDiagnosticsConfig::setZFilterStatsEnabled(state == Qt::Checked);
#else
    Q_UNUSED(state);
#endif
}

void HandtrackingDebugPage::onPipelineLatencyStatsCheckBoxStateChanged(
        int state) {
    if (mSyncingUi) {
        return;
    }
#if ENABLE_HANDTRACKING
    HandDiagnosticsConfig::setPipelineLatencyStatsEnabled(
            state == Qt::Checked);
#else
    Q_UNUSED(state);
#endif
}

void HandtrackingDebugPage::onStabilityBaselinePresetButtonClicked() {
#if ENABLE_HANDTRACKING
    HandRuntimeConfig::setLandmarkEmaEnabled(true);
    HandRuntimeConfig::setLandmarkEmaAlpha(0.65f);
    HandRuntimeConfig::setWorldLandmarkEmaEnabled(true);
    HandRuntimeConfig::setLandmarkFilterEnabled(true);
    HandRuntimeConfig::setLandmarkFilterMinCutoff(1.0f);
    HandRuntimeConfig::setLandmarkFilterBeta(20.0f);
    HandRuntimeConfig::setLandmarkFilterDCutoff(1.0f);
    HandRuntimeConfig::setDepthFilterEnabled(true);
    HandRuntimeConfig::setDepthFilterMinCutoff(2.0f);
    HandRuntimeConfig::setDepthFilterBeta(0.02f);
    HandRuntimeConfig::setDepthFilterDCutoff(1.0f);
#endif
    syncFromRuntimeState();
}

void HandtrackingDebugPage::onResetButtonClicked() {
#if ENABLE_HANDTRACKING
    HandRuntimeConfig::setLandmarkEmaEnabled(true);
    HandRuntimeConfig::setLandmarkEmaAlpha(0.80f);
    HandRuntimeConfig::setWorldLandmarkEmaEnabled(false);
    HandRuntimeConfig::setLandmarkFilterEnabled(true);
    HandRuntimeConfig::setLandmarkFilterMinCutoff(3.0f);
    HandRuntimeConfig::setLandmarkFilterBeta(20.0f);
    HandRuntimeConfig::setLandmarkFilterDCutoff(2.0f);
    HandRuntimeConfig::setDepthFilterEnabled(true);
    HandRuntimeConfig::setDepthFilterMinCutoff(8.0f);
    HandRuntimeConfig::setDepthFilterBeta(0.02f);
    HandRuntimeConfig::setDepthFilterDCutoff(1.0f);
#endif
    syncFromRuntimeState();
}
