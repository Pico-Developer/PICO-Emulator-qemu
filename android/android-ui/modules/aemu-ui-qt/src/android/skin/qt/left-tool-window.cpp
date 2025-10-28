#include "android/skin/qt/left-tool-window.h"

#include "aemu/base/trackingEvent.h"
#include "android/skin/qt/emulator-container.h"
#include "android/skin/qt/emulator-qt-window.h"
#include "android/skin/qt/emulator-scene-window.h"
#include "android/skin/qt/language-manager.h"
#include "android/skin/qt/qt-tooltip-delegate.h"
#include "android/skin/qt/qt-ui-commands.h"
#include "android/skin/qt/screenshot-window.h"
#include "ui_left-tool-window.h"

#include <QDir>
#include <QIcon>
#ifdef __APPLE__
#include <QStyleFactory>
#endif
#include <QTimer>

static constexpr const char* kClassInstanceName = "LeftToolWindow";
static constexpr const char* kTipInfoProp = "TipInfoProp";
static constexpr const char* kThemeIconName = "themeIconName";

LeftToolWindow::LeftToolWindow(EmulatorQtWindow* emulatorWindow)
    : QFrame(emulatorWindow->containerWindow()),
      mEmulatorWindow(emulatorWindow),
      mPicoUiCmdHandler(mEmulatorWindow->picoUiCommandHandle()),
      mUi(new Ui::LeftToolWindow) {
    this->setObjectName(kClassInstanceName);

#ifdef __APPLE__
    Qt::WindowFlags flag = Qt::Dialog;
#else
    Qt::WindowFlags flag = Qt::Tool;
#endif  // !__APPLE__

    setWindowFlags(flag | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint |
                   Qt::WindowDoesNotAcceptFocus);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setAttribute(Qt::WA_StyledBackground, true);
    setAttribute(Qt::WA_OpaquePaintEvent, true);

    mUi->setupUi(this);
    mUi->mainLayout->setAlignment(Qt::AlignCenter);
    mUi->controlsLayout->setAlignment(Qt::AlignCenter);

    initButtonTipsInfo();

    // Currently, only SpaceOS supports DebugUI feature
    if (!getConsoleAgents()->emu->isSpaceOS()) {
        mUi->debugUI_button->setHidden(true);
        mUi->debugUI_button->setEnabled(false);
        int spacing = mUi->controlsLayout->spacing();
        int btnHeight = mUi->debugUI_button->height();
        int newHeight = height() - spacing - btnHeight;
        this->setFixedSize(this->width(), newHeight);
    }

#ifdef __APPLE__
    setStyle(QStyleFactory::create("Fusion"));
#endif  // !__APPLE__

    mScreenShotWindow = new ScreenShotWindow(emulatorWindow);
    mSceneWindow = new EmulatorSceneWindow(parentWidget());
    mSceneWindow->setWindowModality(Qt::ApplicationModal);

    connect(mSceneWindow, &EmulatorSceneWindow::currentScene, this,
            &LeftToolWindow::slotSelectedScene);

    connect(mEmulatorWindow, &EmulatorQtWindow::screenShotImage, this,
            &LeftToolWindow::showScreenShotWindow);

    connect(LANGUAGE_MANAGER, &LanguageManager::languageChanged, this,
            &LeftToolWindow::slotUpdateTranslateText);
}

LeftToolWindow::~LeftToolWindow() {
    delete mUi;
}

void LeftToolWindow::dockMainWindow() {
    // According to the UI description, the left toolbar is positioned 6
    // pixels from the left and top edges of the containe
    int titlebarH = mEmulatorWindow->containerWindow()->titleBarHeight();
    QPoint parentGlobalPos = parentWidget()->mapToGlobal(QPoint(0, 0));
    move(parentGlobalPos.x() + kTopLeftPadding,
         parentGlobalPos.y() + kTopLeftPadding + titlebarH);

    dockScreenshotWindow();
}

void LeftToolWindow::switchKeyboardMode(int mode) {
    // 0: camera control mode
    // 1: input mode
    bool checked = mUi->keyboard_button->isChecked();
    if (mode == 0 && checked) {
        dinfo(" [KeyboardMode] Inputmoder -> CameraControlMode");
        mUi->keyboard_button->click();
    }
    if (mode == 1 && !checked) {
        dinfo(" [KeyboardMode] CameraControlMode -> InputMode");
        mUi->keyboard_button->click();
    }
}

void LeftToolWindow::updateTheme(const QString& styleSheet) {
    mScreenShotWindow->updateTheme(styleSheet);
    this->setStyleSheet(styleSheet);
}

void LeftToolWindow::showScreenShotWindow(const QString& image) {
    mScreenShotWindow->setImageFilePath(image);
    mScreenShotWindow->show();
    dockScreenshotWindow();
}

void LeftToolWindow::recordIconChange(RecordingStatus status) {
    mInRecording = (RECORD_START_INITIATED == status);
    mInRecording = mInRecording || (RECORD_STARTED == status);

    const QStringList& names{"tool_record_screen", "tool_stop_record"};
    const char* tip = mInRecording ? "Stop Record" : "Record Screen";
    QString iconName = mInRecording ? names.at(1) : names.at(0);
    QString iconPath = pico::QtStyleHelper::getInstance()->themePath() +
                       QDir::separator() + iconName;

    mUi->screen_record_button->setProperty(kTipInfoProp, tip);
    mUi->screen_record_button->setIcon(QIcon(iconPath));
    mUi->screen_record_button->setProperty(kThemeIconName, iconName);
    QtToolTipDelegate::instance().setToolTip(
            mUi->screen_record_button, qApp->translate(kClassInstanceName, tip),
            QtToolTipDelegate::Right);
}

void LeftToolWindow::mousePressEvent(QMouseEvent* event) {
    mEmulatorWindow->raise();
    mEmulatorWindow->activateWindow();
    QFrame::mousePressEvent(event);
}

void LeftToolWindow::show() {
    QFrame::show();
}

void LeftToolWindow::dockScreenshotWindow() {
    if (mScreenShotWindow->isVisible()) {
        const auto& parentWidget = mEmulatorWindow->parentWidget();
        int x = parentWidget->geometry().right() + 8;
        int y = parentWidget->geometry().bottom() - mScreenShotWindow->height();
        QPoint topLeftPoint = parentWidget->mapToGlobal(QPoint(x, y));
        mScreenShotWindow->move(topLeftPoint);
    }
}

// should be used by initButtonTipsInfo only
template <typename T>
static void setButtonToolTip(T& btn, const char* tip) {
    btn->setToolTip("");
    btn->setProperty(kTipInfoProp, tip);
    QtToolTipDelegate& tipFilter = QtToolTipDelegate::instance();
    tipFilter.setToolTip(btn, qApp->translate(kClassInstanceName, tip),
                         QtToolTipDelegate::Right);
}
void LeftToolWindow::initButtonTipsInfo() {
    setButtonToolTip(mUi->home_button, "Home");
    setButtonToolTip(mUi->controller_button, "Enable Controller Button Mode");
    setButtonToolTip(mUi->keyboard_button, "Enable Keyboard Mode");
    setButtonToolTip(mUi->debugUI_button, "Config DebugUI");
    setButtonToolTip(mUi->take_screenshot_button, "Take Screenshot");
    setButtonToolTip(mUi->screen_record_button, "Record Screen");
    setButtonToolTip(mUi->settings_button, "Setting");
}

void LeftToolWindow::on_home_button_pressed() {
    Q_ASSERT(mPicoUiCmdHandler != nullptr);

    QString msg = R"({
        "buttonclicked": "Home",
        "emuversion": "beta"
    })";
    android::base::tracking_event_send(0, msg.toStdString());

    mPicoUiCmdHandler->handleUICommand(QtUICommand::TOOL_HOME, true);
}

void LeftToolWindow::on_home_button_released() {
    Q_ASSERT(mPicoUiCmdHandler != nullptr);

    mPicoUiCmdHandler->handleUICommand(QtUICommand::TOOL_HOME, false);
}

void LeftToolWindow::on_controller_button_clicked() {
    Q_ASSERT(mPicoUiCmdHandler != nullptr);

    static bool checked = true;
    const char* status = checked ? "On" : "Off";
    const char* tip = checked ? "Disable Controller Button Mode"
                              : "Enable Controller Button Mode";

    mUi->controller_button->setProperty(kTipInfoProp, tip);
    QtToolTipDelegate::instance().setToolTip(
            mUi->controller_button, qApp->translate(kClassInstanceName, tip),
            QtToolTipDelegate::Right);

    QString msg = QString(R"({
        "buttonclicked": "Controller_%1",
        "emuversion": "beta"
    })");
    msg = msg.arg(status);
    android::base::tracking_event_send(0, msg.toStdString());

    mPicoUiCmdHandler->handleUICommand(QtUICommand::TOOL_CONTROLLER, true,
                                       status);
    checked = !checked;
}

void LeftToolWindow::on_scence_button_clicked() {
    Q_ASSERT(mPicoUiCmdHandler != nullptr);

    QString msg = R"({
        "buttonclicked": "MR_Scence",
        "emuversion": "beta"
    })";
    android::base::tracking_event_send(0, msg.toStdString());

    const auto& parentWidget = mEmulatorWindow->parentWidget();
    QPoint globalPos = parentWidget->mapToGlobal(QPoint(0, 0));
    int x = globalPos.x() + (parentWidget->width() - mSceneWindow->width()) / 2;
    int y = globalPos.y() +
            (parentWidget->height() - mSceneWindow->height()) / 2;
    mSceneWindow->move(x, y);
    mSceneWindow->show();
}

void LeftToolWindow::on_keyboard_button_clicked() {
    Q_ASSERT(mPicoUiCmdHandler != nullptr);

    static bool checked = true;
    const char* status = checked ? "On" : "Off";
    const char* tip =
            checked ? "Disable Keyboard Mode" : "Enable Keyboard Mode";
    mUi->keyboard_button->setProperty(kTipInfoProp, tip);
    QtToolTipDelegate::instance().setToolTip(
            mUi->keyboard_button, qApp->translate(kClassInstanceName, tip),
            QtToolTipDelegate::Right);

    QString msg = QString(R"({
        "buttonclicked": "Keyboard_%1",
        "emuversion": "beta"
    })");
    msg = msg.arg(status);
    android::base::tracking_event_send(0, msg.toStdString());

    mPicoUiCmdHandler->handleUICommand(QtUICommand::TOOL_KEYBOARD, true,
                                       status);
    checked = !checked;
}

void LeftToolWindow::on_debugUI_button_clicked() {
    Q_ASSERT(mPicoUiCmdHandler != nullptr);

    QString msg = R"({
        "buttonclicked": "DebugUI",
        "emuversion": "beta"
    })";
    android::base::tracking_event_send(0, msg.toStdString());

    mPicoUiCmdHandler->handleUICommand(QtUICommand::TOOL_DEBUGUI, true);
}

void LeftToolWindow::on_take_screenshot_button_pressed() {
    Q_ASSERT(mPicoUiCmdHandler != nullptr);

    // Mitigate prolonged animation and white display from rapid clicks
    mUi->take_screenshot_button->setEnabled(false);
    QTimer::singleShot(1000, this, [this] {
        mUi->take_screenshot_button->setEnabled(true);
    });

    QString msg = R"({
        "buttonclicked": "Take_Screenshot",
        "emuversion": "beta"
    })";
    android::base::tracking_event_send(0, msg.toStdString());

    mPicoUiCmdHandler->handleUICommand(QtUICommand::TOOL_SCREENSHOT, true);
}

void LeftToolWindow::on_take_screenshot_button_released() {
    Q_ASSERT(mPicoUiCmdHandler != nullptr);

    mPicoUiCmdHandler->handleUICommand(QtUICommand::TOOL_SCREENSHOT, false);
}

void LeftToolWindow::on_screen_record_button_clicked() {
    Q_ASSERT(mPicoUiCmdHandler != nullptr);

    QString msg = R"({
        "buttonclicked": "Screen_Record",
        "emuversion": "beta"
    })";
    android::base::tracking_event_send(0, msg.toStdString());

    QtUICommand command = mInRecording ? QtUICommand::TOOL_STOP_RECORD
                                       : QtUICommand::TOOL_RECORD_SCREEN;
    mPicoUiCmdHandler->handleUICommand(command, true);
    emit recordControlSwitch();
}

void LeftToolWindow::on_settings_button_clicked() {
    Q_ASSERT(mPicoUiCmdHandler != nullptr);

    QString msg = R"({
        "buttonclicked": "Setting",
        "emuversion": "beta"
    })";
    android::base::tracking_event_send(0, msg.toStdString());

    mPicoUiCmdHandler->handleUICommand(QtUICommand::TOOL_SETTINGS, true);
}

void LeftToolWindow::on_help_button_clicked() {
    Q_ASSERT(mPicoUiCmdHandler != nullptr);

    QString msg = R"({
        "buttonclicked": "Help",
        "emuversion": "beta"
    })";
    android::base::tracking_event_send(0, msg.toStdString());

    mPicoUiCmdHandler->handleUICommand(QtUICommand::TOOL_HELP, true);
}

void LeftToolWindow::slotSelectedScene(const QString& name) {
    Q_ASSERT(mPicoUiCmdHandler != nullptr);

    mPicoUiCmdHandler->handleUICommand(QtUICommand::TOOL_SCENE,
                                       name.toStdString());
}

// shoud be used by slotUpdateTranslateText only
template <typename T>
static void setTranslateTextToolTip(T& btn) {
    btn->setToolTip("");
    QString tip = btn->property(kTipInfoProp).toString();
    QtToolTipDelegate& tipFilter = QtToolTipDelegate::instance();
    tipFilter.setToolTip(
            btn, qApp->translate(kClassInstanceName, tip.toUtf8().data()),
            QtToolTipDelegate::Right);
}
void LeftToolWindow::slotUpdateTranslateText(const QString& language) {
    Q_UNUSED(language)

    setTranslateTextToolTip(mUi->home_button);
    setTranslateTextToolTip(mUi->controller_button);
    setTranslateTextToolTip(mUi->keyboard_button);
    setTranslateTextToolTip(mUi->debugUI_button);
    setTranslateTextToolTip(mUi->take_screenshot_button);
    setTranslateTextToolTip(mUi->screen_record_button);
    setTranslateTextToolTip(mUi->settings_button);

    mScreenShotWindow->updateTranslationText();
}
