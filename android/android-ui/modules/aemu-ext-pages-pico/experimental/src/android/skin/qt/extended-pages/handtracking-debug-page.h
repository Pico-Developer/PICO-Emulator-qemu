#ifndef HANDTRACKING_DEBUG_PAGE_H
#define HANDTRACKING_DEBUG_PAGE_H

#include <QWidget>

class QCheckBox;
class QComboBox;
class QLineEdit;
class QPushButton;

class HandtrackingDebugPage : public QWidget {
    Q_OBJECT

public:
    explicit HandtrackingDebugPage(QWidget* parent = nullptr);
    ~HandtrackingDebugPage() override = default;

private:
    void initForm();
    void syncFromRuntimeState();
    float currentComboValue(const QComboBox* comboBox,
                            float fallback) const;

private slots:
    void onLandmarkEmaCheckBoxStateChanged(int state);
    void onWorldLandmarkEmaCheckBoxStateChanged(int state);
    void onLandmarkFilterCheckBoxStateChanged(int state);
    void onLandmarkEmaAlphaComboBoxChanged(int index);
    void onLandmarkMinCutoffComboBoxChanged(int index);
    void onLandmarkBetaComboBoxChanged(int index);
    void onLandmarkDCutoffComboBoxChanged(int index);
    void onDepthFilterCheckBoxStateChanged(int state);
    void onDepthFilterMinCutoffComboBoxChanged(int index);
    void onDepthFilterBetaComboBoxChanged(int index);
    void onDepthFilterDCutoffComboBoxChanged(int index);
    void onFilterStatsCheckBoxStateChanged(int state);
    void onZFilterStatsCheckBoxStateChanged(int state);
    void onPipelineLatencyStatsCheckBoxStateChanged(int state);
    void onInputSourceComboBoxChanged(int index);
    void onSelectVideoButtonClicked();
    void onVideoPlayPauseButtonClicked();
    void onVideoRestartButtonClicked();
    void onVideoLoopCheckBoxStateChanged(int state);
    void onVideoMirrorCheckBoxStateChanged(int state);
    void onStabilityBaselinePresetButtonClicked();
    void onResetButtonClicked();

private:
    bool mSyncingUi = false;
    QComboBox* mInputSourceComboBox = nullptr;
    QLineEdit* mVideoPathLineEdit = nullptr;
    QPushButton* mSelectVideoButton = nullptr;
    QPushButton* mVideoPlayPauseButton = nullptr;
    QPushButton* mVideoRestartButton = nullptr;
    QCheckBox* mVideoLoopCheckBox = nullptr;
    QCheckBox* mVideoMirrorCheckBox = nullptr;
    QCheckBox* mLandmarkEmaCheckBox = nullptr;
    QCheckBox* mWorldLandmarkEmaCheckBox = nullptr;
    QCheckBox* mLandmarkFilterCheckBox = nullptr;
    QComboBox* mLandmarkEmaAlphaComboBox = nullptr;
    QComboBox* mLandmarkMinCutoffComboBox = nullptr;
    QComboBox* mLandmarkBetaComboBox = nullptr;
    QComboBox* mLandmarkDCutoffComboBox = nullptr;
    QCheckBox* mDepthFilterCheckBox = nullptr;
    QComboBox* mDepthFilterMinCutoffComboBox = nullptr;
    QComboBox* mDepthFilterBetaComboBox = nullptr;
    QComboBox* mDepthFilterDCutoffComboBox = nullptr;
    QCheckBox* mFilterStatsCheckBox = nullptr;
    QCheckBox* mZFilterStatsCheckBox = nullptr;
    QCheckBox* mPipelineLatencyStatsCheckBox = nullptr;
    QPushButton* mStabilityBaselinePresetButton = nullptr;
    QPushButton* mResetButton = nullptr;
};

#endif  // HANDTRACKING_DEBUG_PAGE_H
