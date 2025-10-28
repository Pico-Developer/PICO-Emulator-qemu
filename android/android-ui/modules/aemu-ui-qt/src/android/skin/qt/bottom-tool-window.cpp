#include "bottom-tool-window.h"
#include "aemu/base/trackingEvent.h"
#include "android/console.h"
#include "android/skin/qt/bottom-tool-window.h"
#include "android/skin/qt/emulator-container.h"
#include "android/skin/qt/emulator-qt-window.h"
#include "android/skin/qt/extended-pages/common.h"
#include "android/skin/qt/language-manager.h"
#include "android/skin/qt/qt-tooltip-delegate.h"
#include "android/skin/qt/stylesheet.h"
#include "ui_bottom-tool-window.h"

#ifdef __APPLE_
#include <QStyleFactory>
#endif

static constexpr const char* kWinTipCtx = "BottomToolWindow";
static constexpr const char* kInterModeTxt = "Interaction Mode";
static constexpr const char* kChangeCtrlText = "Change Mode";
static constexpr const char* kThemeIconName = "themeIconName";
static constexpr const char* kTipInfoProp = "TipInfoProp";
static constexpr const char* kActionTextProp = "ActionTextProp";
static constexpr const char* kActionIconProp = "ActionIconProp";
static constexpr const char* kActionPtrProp = "ActionPtrProp";

BottomToolWindow::BottomToolWindow(EmulatorQtWindow* emulatorWindow)
    : QFrame(emulatorWindow->containerWindow()),
      mUi(new Ui::BottomToolWindow),
      mEmulatorWindow(emulatorWindow),
      mPicoUiCmdHandler(mEmulatorWindow->picoUiCommandHandle()) {
    this->setObjectName("BottomToolWindow");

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

    // The five modes are mutually exclusive, and the right controller is
    // enabled by default upon startup
    mButtonGroups.addButton(mUi->interaction_button);
    mButtonGroups.addButton(mUi->vertical_pan_button);
    mButtonGroups.addButton(mUi->horizontal_pan_button);
    mButtonGroups.addButton(mUi->camera_pitch_button);
    mButtonGroups.addButton(mUi->camera_rotation_button);

    // The convention is that the default mode is right-hand controller
    initButtonTipsInfo();
    initControllerMenu();

#ifdef __APPLE__
    setStyle(QStyleFactory::create("Fusion"));
#endif

    connect(mUi->ctrl_dropdown_button, &QPushButton::clicked, this,
            &BottomToolWindow::on_ctrl_dropdown_button);

    connect(LANGUAGE_MANAGER, &LanguageManager::languageChanged, this,
            &BottomToolWindow::slotUpdateTranslateText);
}

BottomToolWindow::~BottomToolWindow() {
    delete mUi;
}

void BottomToolWindow::dockMainWindow() {
    // Place it close to the bottom right corner with some margin
    int parentW = parentWidget()->width();
    int parentH = parentWidget()->height();
    QPoint parentBR = parentWidget()->mapToGlobal(QPoint(parentW, parentH));
    parentBR -= QPoint(kBottomRightPadding, kBottomRightPadding);
    QRect currentWinRect = this->frameGeometry();
    currentWinRect.moveBottomRight(parentBR);
    move(currentWinRect.topLeft());
}

void BottomToolWindow::switchTrackingMode(int mode) {
    // 0: left controller mode
    // 1: right controller mode
    // 2: eye gesture mode
    dinfo("%s: mode = %d", __FUNCTION__, mode);
    emit mControllerMenu->actions().at(mode)->triggered(true);
}

void BottomToolWindow::initButtonsStatus() {
    // defult mode: right controller mode
    dinfo("%s", __FUNCTION__);
    emit mControllerMenu->actions().at(2)->triggered(true);
}

void BottomToolWindow::updateTheme(const QString& styleSheet) {
    // Refresh control style information when the theme changes
    this->setStyleSheet(styleSheet);
    this->update();
}

void BottomToolWindow::mousePressEvent(QMouseEvent* event) {
    mEmulatorWindow->raise();
    mEmulatorWindow->activateWindow();
    QFrame::mousePressEvent(event);
}

void BottomToolWindow::initButtonTipsInfo() {
#define xx(btn, tip)                                                           \
    do {                                                                       \
        btn->setToolTip("");                                                   \
        btn->setProperty(kTipInfoProp, tip);                                   \
        QtToolTipDelegate::instance().setToolTip(                              \
                btn, qApp->translate(kWinTipCtx, tip), QtToolTipDelegate::Up); \
    } while (0);

    xx(mUi->interaction_button, "Change Mode");
    xx(mUi->vertical_pan_button, "Pan Mode");
    xx(mUi->horizontal_pan_button, "Dolly Mode");
    xx(mUi->camera_pitch_button, "Look Around Mode");
    xx(mUi->camera_rotation_button, "Orbit Mode");
    xx(mUi->camera_reset_button, "Reset Camera");
#undef xx
}

void BottomToolWindow::initControllerMenu() {
    mControllerMenu = new QMenu(this);

    // Remove window borders and shadows
    Qt::WindowFlags flags = mControllerMenu->windowFlags() |
                            Qt::NoDropShadowWindowHint |
                            Qt::FramelessWindowHint;
    mControllerMenu->setWindowFlags(flags);
    mControllerMenu->setAttribute(Qt::WA_TranslucentBackground);

    // Toggle dropdown button state when menu is not visible
    connect(mControllerMenu, &QMenu::aboutToShow, this, [this]() {
        mUi->ctrl_dropdown_button->setChecked(true);
        const auto& button = mUi->interaction_button;
        auto curAct = button->property(kActionPtrProp).value<QAction*>();
        mControllerMenu->setActiveAction(curAct);
    });

    /** Toggle dropdown button state when menu is not visible */
    connect(mControllerMenu, &QMenu::aboutToHide, this,
            [this]() { mUi->ctrl_dropdown_button->setChecked(false); });

    // Add action item into qmenu
    QStringList keys{"Left Controller Mode", "Right Controller Mode"};
    QStringList values{"opa_left_controller", "opa_right_controller"};
    // Currently, only SpaceOS supports eye-hand mode
    if (getConsoleAgents()->emu->isSpaceOS()) {
        keys << "Eye Gesture Mode";
        values << "opa_eye_gesture";
    }

    for (auto i = 0; i < keys.count(); ++i) {
        QAction* action = new QAction(keys.at(i), this);
        action->setProperty(kActionTextProp, keys.at(i));
        action->setProperty(kActionIconProp, values.at(i));
        mControllerMenu->addAction(action);
        connect(action, &QAction::triggered, this,
                &BottomToolWindow::slotCtrlItemTriggered);
    }
}

void BottomToolWindow::slotCtrlItemTriggered() {
    QAction* sndObj = qobject_cast<QAction*>(sender());
    Q_ASSERT_X(sndObj, __FUNCTION__, "sndObj==nullptr");

    QString text = sndObj->property(kActionTextProp).toString();
    QString iconName = sndObj->property(kActionIconProp).toString();

    const auto& button = mUi->interaction_button;
    button->setChecked(true);
    button->setIcon(getIconForCurrentTheme(iconName));
    button->setProperty(kThemeIconName, iconName);
    button->setProperty(kActionPtrProp, QVariant::fromValue<QAction*>(sndObj));

    on_interaction_button_clicked();
}

void BottomToolWindow::show() {
    QFrame::show();
}

void BottomToolWindow::on_interaction_button_clicked() {
    const auto& button = mUi->interaction_button;
    button->setProperty(kTipInfoProp, kChangeCtrlText);
    QtToolTipDelegate::instance().setToolTip(
            button, qApp->translate(kWinTipCtx, kChangeCtrlText),
            QtToolTipDelegate::Up);

    auto curAct = button->property(kActionPtrProp).value<QAction*>();
    QString text = curAct->property(kActionTextProp).toString();

    QString flag = text.split(" ").first().toUpper();
    mPicoUiCmdHandler->handleUICommand(QtUICommand::OPA_INTERACTION,
                                       flag.toStdString());

    QString msg = R"({
        "buttonclicked": "%1",
        "emuversion": "beta"
        })";
    msg = msg.arg(text.toLower().replace(" ", "_"));
    android::base::tracking_event_send(0, msg.toStdString());
}

void BottomToolWindow::on_vertical_pan_button_clicked() {
    mUi->interaction_button->setProperty(kTipInfoProp, kInterModeTxt);
    QtToolTipDelegate::instance().setToolTip(
            mUi->interaction_button, qApp->translate(kWinTipCtx, kInterModeTxt),
            QtToolTipDelegate::Up);

    std::string msg = R"({
        "buttonclicked": "vertical_pan_mode",
        "emuversion": "beta"
    })";
    android::base::tracking_event_send(0, msg);

    mPicoUiCmdHandler->handleUICommand(QtUICommand::OPA_VERTICAL_PAN);
}

void BottomToolWindow::on_horizontal_pan_button_clicked() {
    mUi->interaction_button->setProperty(kTipInfoProp, kInterModeTxt);
    QtToolTipDelegate::instance().setToolTip(
            mUi->interaction_button, qApp->translate(kWinTipCtx, kInterModeTxt),
            QtToolTipDelegate::Up);

    std::string msg = R"({
        "buttonclicked": "horizontal_pan_mode",
        "emuversion": "beta"
    })";
    android::base::tracking_event_send(0, msg);

    mPicoUiCmdHandler->handleUICommand(QtUICommand::OPA_HORIZONTAL_PAN);
}

void BottomToolWindow::on_camera_pitch_button_clicked() {
    mUi->interaction_button->setProperty(kTipInfoProp, kInterModeTxt);
    QtToolTipDelegate::instance().setToolTip(
            mUi->interaction_button, qApp->translate(kWinTipCtx, kInterModeTxt),
            QtToolTipDelegate::Up);

    std::string msg = R"({
        "buttonclicked": "camera_pitch_mode",
        "emuversion": "beta"
    })";
    android::base::tracking_event_send(0, msg);

    mPicoUiCmdHandler->handleUICommand(QtUICommand::OPA_CAMERA_PITCH);
}

void BottomToolWindow::on_camera_rotation_button_clicked() {
    mUi->interaction_button->setProperty(kTipInfoProp, kInterModeTxt);
    QtToolTipDelegate::instance().setToolTip(
            mUi->interaction_button, qApp->translate(kWinTipCtx, kInterModeTxt),
            QtToolTipDelegate::Up);

    std::string msg = R"({
        "buttonclicked": "camera_rotation_mode",
        "emuversion": "beta"
    })";
    android::base::tracking_event_send(0, msg);

    mPicoUiCmdHandler->handleUICommand(QtUICommand::OPA_CAMERA_ROTATION);
}

void BottomToolWindow::on_camera_reset_button_clicked() {
    // Workaround: control click frequency 1s
    mUi->camera_reset_button->setEnabled(false);
    QTimer::singleShot(1000, this, [this]() {
        mUi->camera_reset_button->setEnabled(true);
    });

    std::string msg = R"({
        "buttonclicked": "camera_reset",
        "emuversion": "beta"
    })";
    android::base::tracking_event_send(0, msg);

    mPicoUiCmdHandler->handleUICommand(QtUICommand::OPA_CAMERA_RESET, true);
}

void BottomToolWindow::on_ctrl_dropdown_button() {
    QPoint pos(0, -mControllerMenu->sizeHint().height() - kSpacingY);
    mControllerMenu->exec(mUi->controlsWidget->mapToGlobal(pos));
    // Workaround: switch mode frequency 1.5s
    mUi->controlsWidget->setEnabled(false);
    QTimer::singleShot(1500, this,
                       [this]() { mUi->controlsWidget->setEnabled(true); });
}

void BottomToolWindow::slotUpdateTranslateText(const QString& language) {
    Q_UNUSED(language)

    // Translate controller the text of qmenu items
    const auto& ctrlActions = mControllerMenu->actions();
    foreach (const auto& action, ctrlActions) {
        auto curText = action->property(kActionTextProp).toString();
        action->setText(qApp->translate(kWinTipCtx, curText.toUtf8().data()));
    }

#define xx(btn)                                                        \
    do {                                                               \
        btn->setToolTip("");                                           \
        QString tip = btn->property(kTipInfoProp).toString();          \
        QtToolTipDelegate::instance().setToolTip(                      \
                btn, qApp->translate(kWinTipCtx, tip.toUtf8().data()), \
                QtToolTipDelegate::Up);                                \
    } while (0);

    xx(mUi->interaction_button);
    xx(mUi->vertical_pan_button);
    xx(mUi->horizontal_pan_button);
    xx(mUi->camera_pitch_button);
    xx(mUi->camera_rotation_button);
    xx(mUi->camera_reset_button);
#undef xx
}
