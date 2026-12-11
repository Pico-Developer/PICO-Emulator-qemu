#pragma once
#include <QFrame>
#include <QIcon>
#include <QString>
#include <QThread>
#include <QMutex>
#include <QWaitCondition>

#include "android/skin/qt/SceneContainer.h"
#include "android/skin/qt/extended-pages/recording-manager.h"

class EmulatorQtWindow;
class QImage;
class ScreenShotWindow;
class PicoUiCommandHandle;

namespace Ui {
class LeftToolWindow;
}

class ImmersiveThread : public QThread {
    Q_OBJECT
public:
    explicit ImmersiveThread(QObject *parent = nullptr, EmulatorQtWindow* emulatorWindow = nullptr);
    ~ImmersiveThread();

    void setImmersiveValue(int value);
    void sendImmersiveToGuest(int value);
    void stop();

protected:
    void run() override;

private:
    int m_nCurrentValue;
    int m_nNextValue;

    mutable QMutex m_nMutex;
    QWaitCondition m_nWaitCondition;
    bool m_nQuit;

    EmulatorQtWindow* mEmulatorWindow = nullptr;
};


class LeftToolWindow : public QFrame {
    Q_OBJECT

public:
    explicit LeftToolWindow(EmulatorQtWindow* emulatorWindow);
    ~LeftToolWindow();

    void show();
    void dockMainWindow();
    void resetSceneMode();
    void setInputLanguageText(const QString& text);

    // Immersion adjustment status
    void setImmersiveState(bool enabled);
    bool isImmersiveEnabled() const;

    int  getImmersiveValue() const;

public slots:
    void updateTheme(const QString& styleSheet);
    void showScreenShotWindow(const QString& image,
                              const QImage& previewImage,
                              bool force16By9);

protected:
    void mouseMoveEvent(QMouseEvent* event) override;
    void childEvent(QChildEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void updateRecording(RecordingManager::State state);
    void onRecordingFinished(unsigned long long sessionId, const QString& filePath,
                             bool success, const QString& error);
    void enableMouseForwarding();
    void forwardMouseEvent(QMouseEvent* event, QWidget* source);
    void dockScreenshotWindow();
    void initButtonTipsInfo();
    SceneContainer* ensureSceneWindow();

public slots:
    void on_home_button_pressed();
    void on_home_button_released();
    void on_controller_button_clicked();
    void on_scence_button_clicked();
    void on_keyboard_button_clicked();
    void on_debugUI_button_clicked();
    void on_take_screenshot_button_pressed();
    void on_screen_record_button_clicked();
    void on_screen_power_button_clicked();
    void on_settings_button_clicked();
    void slotHelpButtonClicked();
    void slotUpdateImmer(int value);
    void slotUpdateTranslateText(const QString& language);
    void slotSceneContainerClosed();

signals:
    void immersiveStateChanged(bool enabled);

private:
    Ui::LeftToolWindow* mUi = nullptr;
    EmulatorQtWindow* mEmulatorWindow = nullptr;
    PicoUiCommandHandle* mPicoUiCmdHandler = nullptr;
    SceneContainer* mSceneWindow = nullptr;
    ScreenShotWindow* mScreenShotWindow = nullptr;
    bool mImmersiveEnabled = false;

    bool mInRecording = false;
    QIcon mInputLanguageNormalIcon;
    QIcon mInputLanguageHoverIcon;
    static constexpr int kTopLeftPadding = 6;
    static constexpr int kLeftToolWindowWidth = 44;
    static constexpr int kLeftToolWindowMaxHeight = 346;

    ImmersiveThread *mImmersiveThread = nullptr;
};
