#ifndef __PICO_EXTENDED_WINDOW_H__
#define __PICO_EXTENDED_WINDOW_H__

#include <QButtonGroup>        // for QButtonGroup
#include <QFrame>              // for QFrame
#include <QHash>               // for QHash
#include <QPointF>             // for QPointF
#include <QPushButton>         // for QPushButton
#include <QScopedPointer>      // for QScopedPointer
#include <QSharedPointer>      // for QSharedPointer
#include <condition_variable>  // for condition_variable
#include <mutex>               // for mutex

#include "android/skin/qt/extended-window-base.h"  // for ExtendedBaseWindow
#include "android/skin/qt/pico-common.h"
#include "android/skin/qt/qt-style-helper.h"
#include "android/ui-emu-agent.h"    // for UiEmuAgent
#include "host-common/qt_ui_defs.h"  // for ExtendedWindowPane

QT_BEGIN_NAMESPACE
namespace Ui {
class PicoExtendedWindow;
}
QT_END_NAMESPACE

class QPaintEvent;
class EmulatorQtWindow;
class ControllerSettingPage;
class PicoExtendedWindow : public ExtendedBaseWindow {
    Q_OBJECT

public:
    PicoExtendedWindow(EmulatorQtWindow* ew, QWidget* parent = nullptr);
    ~PicoExtendedWindow();

    PicoExtendedWindow(const PicoExtendedWindow&) = delete;
    PicoExtendedWindow& operator=(const PicoExtendedWindow&) = delete;

    // Below are the required interfaces that must be implemented.
    void sendMetricsOnShutDown() override;
    void show() override;
    void showPane(ExtendedWindowPane pane) override;
    void waitForVisibility(bool visible) override;
    void connectVirtualSceneWindow(
            VirtualSceneControlWindow* virtualSceneWindow) override;
    VirtualSensorsPage* getVirtualSensorsPage() override;

    // Others interfaces
    static void earlyInitialization(const UiEmuAgent* uiAgent);
    ControllerSettingPage* getControllerSettingPage() const;
    void closeHandTrackingDebugDialog();
    void clearDebugUIConfig();
    void setDebugUICheckState(SystemPropType type, bool checked);
    void setRenderType(int value);
    void resetFov(int fov);

signals:
    void triggerGraphicsPageConfirm();
    void setAndroidTheme(pico::UiTheme theme);

private:
    void initForm();
    void initOtherPages();
    void requestDebugUiConfig();
    void adjustTabs(ExtendedWindowPane thisIndex);
    bool eventFilter(QObject* watched, QEvent* event) override;
    void closeEvent(QCloseEvent* ce) override;
    void showEvent(QShowEvent* e) override;
    void hideEvent(QHideEvent* e) override;
    void mousePressEvent(QMouseEvent* event) override;
    void moveEvent(QMoveEvent *event) override;

private slots:
    void onBtnCloseClicked();
    void onBtnBatteryClicked();
    void onBtnRecordPlaybackClicked();
    void onBtnShortcutKeyClicked();
    void onBtnControllerSettingClicked();
    void onBtnBugReportClicked();
    void onBtnAboutSimulatorClicked();
    void onBtnDebuggingClicked();
    void onBtnExperimentalClicked();
    void onBtnAdvancedSettingsClicked();
    void onBtnHelpClicked();

    // Other slots
    void switchFrameAlways(bool showFrame);
    void switchToTheme(const QString& qss);
    void switchOnTop(bool isOntop);
    void disableMouseWheel(bool disabled);
    void disablePinchToZoom(bool disabled);
    void pauseAvdWhenMinimized(bool pause);
    void switchToControllerSettingPage();
    void onUpdateTranslationText(const QString& language);

private:
    Ui::PicoExtendedWindow* mUi;
    EmulatorQtWindow* mEmulatorWindow;

    QButtonGroup mButtonGroup;
    bool mIsMousePressed;
    QPointF mMousePoint;

    QHash<QPushButton*, QWidget*> mHashButton2Widget;
    QHash<ExtendedWindowPane, QPushButton*> mHashPane2Button;

    bool mFirstShowEvent;
    bool mDebugUiConfigRequestSent = false;
    bool mExtendedWindowWasShown;
    int mHAnchor = 0;
    int mVAnchor = 0;
    std::condition_variable mCvVisible;
    std::mutex mMutexVisible;
    bool mVisible{false};
};
#endif  // !__PICO_EXTENDED_WINDOW_H__
