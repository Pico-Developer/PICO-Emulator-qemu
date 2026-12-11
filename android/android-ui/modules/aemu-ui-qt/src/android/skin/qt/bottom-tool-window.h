#ifndef __BOTTOMTOOLWINDOW_H__
#define __BOTTOMTOOLWINDOW_H__

#include <qobjectdefs.h>  // for slots, Q_OBJECT
#include <QButtonGroup>   // for QButtonGroup
#include <QFrame>         // for QFrame
#include <QMenu>          // for QMenu
#include <QPoint>         // for QPoint
#include <QPushButton>    // for QPushButton
#include <QStyle>         // for QStyle
#include <QFontMetrics>

#include "android/skin/qt/qt-ui-commands.h"      // for QtKeyEventSource
#include "android/skin/qt/shortcut-key-store.h"  // for ShortcutKeyStore
#include "android/skin/rect.h"                   // for SkinRotation

class EmulatorQtWindow;
class PicoUiCommandHandle;

namespace Ui {
class BottomToolWindow;
}

class BottomToolWindow : public QFrame {
    Q_OBJECT

public:
    enum class TrackingMode : int {
        kLeftController = 0,
        kRightController = 1,
        kEyeGesture = 2,
    };

    explicit BottomToolWindow(EmulatorQtWindow* emulatorWindow);
    ~BottomToolWindow() noexcept;

    void show();
    void dockMainWindow();
    void switchTrackingMode(int mode);
    void initButtonsStatus();

protected:
    void mouseMoveEvent(QMouseEvent* event) override;
    void childEvent(QChildEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;
    void initButtonTipsInfo();
    void initControllerMenu();

public slots:
    void updateTheme(const QString& styleSheet);
    void on_interaction_button_clicked();
    void on_vertical_pan_button_clicked();
    void on_horizontal_pan_button_clicked();
    void on_camera_pitch_button_clicked();
    void on_camera_rotation_button_clicked();
    void on_camera_reset_button_clicked();
    void slotCtrlDropdownButtonClicked();
    void slotCtrlItemTriggered();
    void slotUpdateTranslateText(const QString& language);

private:
    QAction* findActionForMode(int mode) const;
    void enableMouseForwarding();
    void forwardMouseEvent(QMouseEvent* event, QWidget* source);
    Ui::BottomToolWindow* mUi;
    EmulatorQtWindow* mEmulatorWindow;
    PicoUiCommandHandle* mPicoUiCmdHandler;
    QButtonGroup mButtonGroups;
    QMenu* mControllerMenu;
    int mCurrentMode = static_cast<int>(TrackingMode::kEyeGesture);

    static constexpr int kBottomRightPadding = 6;
    static constexpr int kBottomToolWindowHeight = 44;
    static constexpr int kBottomToolWindowMaxWidth = 266;
    static constexpr int kSpacingY = 2;
};

#endif  // !__BOTTOMTOOLWINDOW_H__
