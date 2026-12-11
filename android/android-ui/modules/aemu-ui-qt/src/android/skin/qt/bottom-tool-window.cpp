#include "android/skin/qt/bottom-tool-window.h"

#include "aemu/base/trackingEvent.h"
#include "android/console.h"
#include "android/skin/qt/PEToolTip.h"
#include "android/skin/qt/PEventHandler.h"
#include "android/skin/qt/emulator-container.h"
#include "android/skin/qt/emulator-qt-window.h"
#include "android/skin/qt/extended-pages/common.h"
#include "android/skin/qt/language-manager.h"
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
static constexpr const char* kActionModeProp = "ActionModeProp";
static constexpr const char* kMouseForwardProp = "MouseForwardInstalled";

static void installMouseForwarding(QWidget* w, QObject* filter) {
    if (!w || !filter) {
        return;
    }
    if (w->property(kMouseForwardProp).toBool()) {
        return;
    }
    w->setProperty(kMouseForwardProp, true);
    w->setMouseTracking(true);
    w->installEventFilter(filter);
}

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
    setMouseTracking(true);
    installEventFilter(this);

    mUi->setupUi(this);
    mUi->mainLayout->setAlignment(Qt::AlignCenter);
    mUi->controlsLayout->setAlignment(Qt::AlignCenter);

    enableMouseForwarding();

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
            &BottomToolWindow::slotCtrlDropdownButtonClicked);

    connect(LANGUAGE_MANAGER, &LanguageManager::languageChanged, this,
            &BottomToolWindow::slotUpdateTranslateText);
}

BottomToolWindow::~BottomToolWindow() {
    delete mUi;
}

void BottomToolWindow::dockMainWindow() {
    // Place it close to the bottom right corner with some margin
    if (!parentWidget()) {
        return;
    }
    QPoint parentBR =
            parentWidget()->mapToGlobal(parentWidget()->rect().bottomRight());
    parentBR -= QPoint(kBottomRightPadding, kBottomRightPadding);
    QRect currentWinRect = this->frameGeometry();
    currentWinRect.moveBottomRight(parentBR);
    move(currentWinRect.topLeft());
}

void BottomToolWindow::switchTrackingMode(int mode) {
    // 0: left controller mode
    // 1: right controller mode
    // 2: eye gesture mode
    dinfo("%s: mode = %d(0:left controller, 1:right controller, 2:eye gesture)",
          __FUNCTION__, mode);
    QAction* const action = findActionForMode(mode);
    if (!action) {
        return;
    }
    mCurrentMode = mode;
    action->trigger();
}

QAction* BottomToolWindow::findActionForMode(int mode) const {
    if (!mControllerMenu || mode < 0) {
        return nullptr;
    }
    for (auto* const action : mControllerMenu->actions()) {
        if (action && action->property(kActionModeProp).toInt() == mode) {
            return action;
        }
    }
    return nullptr;
}

void BottomToolWindow::initButtonsStatus() {
    dinfo("%s", __FUNCTION__);
    switchTrackingMode(static_cast<int>(TrackingMode::kEyeGesture));
}

void BottomToolWindow::updateTheme(const QString& styleSheet) {
    // Refresh control style information when the theme changes
    this->setStyleSheet(styleSheet);
    this->update();
}

void BottomToolWindow::childEvent(QChildEvent* event) {
    if (event->added() && event->child()->isWidgetType()) {
        auto* widget = static_cast<QWidget*>(event->child());
        installMouseForwarding(widget, this);
        const auto descendants = widget->findChildren<QWidget*>();
        for (auto* d : descendants) {
            installMouseForwarding(d, this);
        }
    }
    QFrame::childEvent(event);
}

// Event filter captures events from child widgets (buttons) which consume
// events and prevent them from reaching the parent's event handlers.
bool BottomToolWindow::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::MouseMove) {
        auto* w = qobject_cast<QWidget*>(watched);
        if (w) {
            forwardMouseEvent(static_cast<QMouseEvent*>(event), w);
        }
    }
    return QFrame::eventFilter(watched, event);
}

void BottomToolWindow::mouseMoveEvent(QMouseEvent* event) {
    forwardMouseEvent(event, this);
    QFrame::mouseMoveEvent(event);
}

void BottomToolWindow::enableMouseForwarding() {
    const auto widgets = findChildren<QWidget*>();
    for (auto* w : widgets) {
        installMouseForwarding(w, this);
    }
}

void BottomToolWindow::forwardMouseEvent(QMouseEvent* event, QWidget* source) {
    if (!mEmulatorWindow)
        return;

    QPoint globalPos = source->mapToGlobal(event->pos());
    QPoint emuPos = mEmulatorWindow->mapFromGlobal(globalPos);

    QMouseEvent* newEvent =
            new QMouseEvent(event->type(), emuPos, emuPos, globalPos, event->button(),
                            event->buttons(), event->modifiers(),
                            Qt::MouseEventSynthesizedByApplication);
    QCoreApplication::postEvent(mEmulatorWindow, newEvent);
}

void BottomToolWindow::initButtonTipsInfo() {
    mUi->interaction_button->setToolTip("Change Mode");
    mUi->vertical_pan_button->setToolTip("Pan Mode");
    mUi->horizontal_pan_button->setToolTip("Dolly Mode");
    mUi->camera_pitch_button->setToolTip("Look Around Mode");
    mUi->camera_rotation_button->setToolTip("Orbit Mode");
    mUi->camera_reset_button->setToolTip("Reset Camera");

    const auto& buttonsList = this->findChildren<QPushButton*>();
    for (const auto& button : buttonsList) {
        button->setProperty(kTipInfoProp, button->toolTip());
        PEventHandler::ref().add(
                button, QEvent::ToolTip, [](QWidget* w, QEvent*) {
                    const QString& text = w->toolTip();
                    QFontMetrics fm(w->font());
                    int textWidth = fm.horizontalAdvance(text);
                    QPoint pos = w->mapToGlobal(QPoint(0, 0));
                    pos.setX(pos.x() + (w->width() - textWidth - 12) / 2);
                    pos.setY(pos.y() - 40);
                    PEToolTip::showText(pos, text, w, w->geometry(), 0);
                });
        PEventHandler::ref().add(
                button, QEvent::Enter,
                [](QWidget* w, QEvent*) { w->activateWindow(); });
        PEventHandler::ref().add(button, QEvent::Leave,
                                 [](QWidget* w, QEvent*) {
                                     PEToolTip::hideText();
                                     w->clearFocus();
                                 });
    }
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
        mControllerMenu->setActiveAction(findActionForMode(mCurrentMode));
    });

    /** Toggle dropdown button state when menu is not visible */
    connect(mControllerMenu, &QMenu::aboutToHide, this,
            [this]() { mUi->ctrl_dropdown_button->setChecked(false); });

    struct ModeEntry {
        int mode;
        const char* text;
        const char* icon_name;
    };
    static constexpr ModeEntry kModes[] = {
            {static_cast<int>(BottomToolWindow::TrackingMode::kLeftController),
             "Left Controller Mode", "opa_left_controller"},
            {static_cast<int>(BottomToolWindow::TrackingMode::kRightController),
             "Right Controller Mode", "opa_right_controller"},
            {static_cast<int>(BottomToolWindow::TrackingMode::kEyeGesture),
             "Eye Gesture Mode", "opa_eye_gesture"},
    };

    for (const auto& mode : kModes) {
        QAction* action = new QAction(QLatin1String(mode.text), this);
        action->setProperty(kActionTextProp, QLatin1String(mode.text));
        action->setProperty(kActionIconProp, QLatin1String(mode.icon_name));
        action->setProperty(kActionModeProp, mode.mode);
        mControllerMenu->addAction(action);
        connect(action, &QAction::triggered, this,
                &BottomToolWindow::slotCtrlItemTriggered);
    }
}

void BottomToolWindow::slotCtrlItemTriggered() {
    QAction* sndObj = qobject_cast<QAction*>(sender());
    Q_ASSERT_X(sndObj, __FUNCTION__, "sndObj==nullptr");
    if (!mControllerMenu) {
        return;
    }
    const int mode = sndObj->property(kActionModeProp).toInt();
    mCurrentMode = mode;
    QString iconName = sndObj->property(kActionIconProp).toString();

    const auto& button = mUi->interaction_button;
    button->setChecked(true);
    button->setIcon(getIconForCurrentTheme(iconName));
    button->setProperty(kThemeIconName, iconName);

    on_interaction_button_clicked();
}

void BottomToolWindow::show() {
    QFrame::show();
}

void BottomToolWindow::on_interaction_button_clicked() {
    const auto& button = mUi->interaction_button;
    button->setProperty(kTipInfoProp, kChangeCtrlText);
    button->setToolTip(qApp->translate(kWinTipCtx, kChangeCtrlText));
    QAction* const curAct = findActionForMode(mCurrentMode);
    if (!curAct) {
        return;
    }
    const QString text = curAct->property(kActionTextProp).toString();

    const QString flag = text.split(" ").first().toUpper();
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
    mUi->interaction_button->setToolTip(
            qApp->translate(kWinTipCtx, kInterModeTxt));

    std::string msg = R"({
        "buttonclicked": "vertical_pan_mode",
        "emuversion": "beta"
    })";
    android::base::tracking_event_send(0, msg);

    mPicoUiCmdHandler->handleUICommand(QtUICommand::OPA_VERTICAL_PAN);
}

void BottomToolWindow::on_horizontal_pan_button_clicked() {
    mUi->interaction_button->setProperty(kTipInfoProp, kInterModeTxt);
    mUi->interaction_button->setToolTip(
            qApp->translate(kWinTipCtx, kInterModeTxt));

    std::string msg = R"({
        "buttonclicked": "horizontal_pan_mode",
        "emuversion": "beta"
    })";
    android::base::tracking_event_send(0, msg);

    mPicoUiCmdHandler->handleUICommand(QtUICommand::OPA_HORIZONTAL_PAN);
}

void BottomToolWindow::on_camera_pitch_button_clicked() {
    mUi->interaction_button->setProperty(kTipInfoProp, kInterModeTxt);
    mUi->interaction_button->setToolTip(
            qApp->translate(kWinTipCtx, kInterModeTxt));

    std::string msg = R"({
        "buttonclicked": "camera_pitch_mode",
        "emuversion": "beta"
    })";
    android::base::tracking_event_send(0, msg);

    mPicoUiCmdHandler->handleUICommand(QtUICommand::OPA_CAMERA_PITCH);
}

void BottomToolWindow::on_camera_rotation_button_clicked() {
    mUi->interaction_button->setProperty(kTipInfoProp, kInterModeTxt);
    mUi->interaction_button->setToolTip(
            qApp->translate(kWinTipCtx, kInterModeTxt));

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

    mPicoUiCmdHandler->handleUICommand(QtUICommand::OPA_CAMERA_RESET);
}

void BottomToolWindow::slotCtrlDropdownButtonClicked() {
    QPoint pos(0, -mControllerMenu->sizeHint().height() - kSpacingY);
    mControllerMenu->exec(mUi->controlsWidget->mapToGlobal(pos));
    // Workaround: switch mode frequency 1.5s
    mUi->controlsWidget->setEnabled(false);
    QTimer::singleShot(1500, this,
                       [this]() { mUi->controlsWidget->setEnabled(true); });
}

void BottomToolWindow::slotUpdateTranslateText(const QString&) {
    // Translate controller the text of qmenu items
    const auto& ctrlActions = mControllerMenu->actions();
    for (const auto& action : ctrlActions) {
        auto curText = action->property(kActionTextProp).toString();
        action->setText(qApp->translate(kWinTipCtx, qPrintable(curText)));
    }

    // Translate tooltip text of all buttons
    const auto& buttonLists = this->findChildren<QPushButton*>();
    for (const auto& button : buttonLists) {
        QString tip = button->property(kTipInfoProp).toString();
        button->setToolTip(qApp->translate(kWinTipCtx, qPrintable(tip)));
    }
}
