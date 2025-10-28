#pragma once
#include <QFrame>
#include <QString>

#include "host-common/screen-recorder.h"

class EmulatorQtWindow;
class EmulatorSceneWindow;
class ScreenShotWindow;
class PicoUiCommandHandle;

namespace Ui {
class LeftToolWindow;
}

class LeftToolWindow : public QFrame {
    Q_OBJECT

public:
    explicit LeftToolWindow(EmulatorQtWindow* emulatorWindow);
    ~LeftToolWindow();

    void show();
    void dockMainWindow();
    void switchKeyboardMode(int mode);

public slots:
    void updateTheme(const QString& styleSheet);
    void showScreenShotWindow(const QString& image);
    void recordIconChange(RecordingStatus status);

protected:
    virtual void mousePressEvent(QMouseEvent* event) override;

private:
    void dockScreenshotWindow();
    void initButtonTipsInfo();

public slots:
    void on_home_button_pressed();
    void on_home_button_released();
    void on_controller_button_clicked();
    void on_scence_button_clicked();
    void on_keyboard_button_clicked();
    void on_debugUI_button_clicked();
    void on_take_screenshot_button_pressed();
    void on_take_screenshot_button_released();
    void on_screen_record_button_clicked();
    void on_settings_button_clicked();
    void on_help_button_clicked();
    void slotSelectedScene(const QString& name);
    void slotUpdateTranslateText(const QString& language);

signals:
    void recordControlSwitch();

private:
    Ui::LeftToolWindow* mUi = nullptr;
    EmulatorQtWindow* mEmulatorWindow = nullptr;
    PicoUiCommandHandle* mPicoUiCmdHandler = nullptr;
    EmulatorSceneWindow* mSceneWindow = nullptr;
    ScreenShotWindow* mScreenShotWindow = nullptr;

    bool mInRecording = false;
    static constexpr int kTopLeftPadding = 6;
    static constexpr int kLeftToolWindowWidth = 44;
    static constexpr int kLeftToolWindowMaxHeight = 308;
};

