#include "android/skin/qt/pico-extended-window.h"

#include <QDesktopServices>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QRect>
#include <QStyleFactory>
#include <QStyleOption>
#include <QUrl>

#if QT_VERSION < 0x060000
#include <QDesktopWidget>
#endif  // QT_VERSION

#include "aemu/base/files/PathUtils.h"
#include "aemu/base/memory/LazyInstance.h"
#include "android/android.h"
#include "android/avd/info.h"
#include "android/avd/util.h"
#include "android/base/files/IniFile.h"  // fir IniFile
#include "android/base/system/System.h"
#include "android/cmdline-option.h"
#include "android/emu/agents/include/android/console.h"
#include "android/emulation/control/globals_agent.h"
#include "android/emulation/resizable_display_config.h"
#include "android/metrics/UiEventTracker.h"
#include "android/skin/qt/PicoAlertDialog.h"
#include "android/skin/qt/emulator-qt-window.h"
#include "android/skin/qt/extended-pages/battery-page.h"
#include "android/skin/qt/extended-pages/bug-report-page.h"
#include "android/skin/qt/extended-pages/common.h"
#include "android/skin/qt/extended-pages/help-page.h"
#include "android/skin/qt/extended-pages/record-and-playback-page.h"
#include "android/skin/qt/extended-pages/record-macro-page.h"
#include "android/skin/qt/extended-pages/record-screen-page.h"
#include "android/skin/qt/extended-pages/sensor-replay-page.h"
#include "android/skin/qt/extended-pages/settings-page.h"
#include "android/skin/qt/language-manager.h"
#include "android/skin/qt/qt-settings.h"
#include "android/skin/qt/virtualscene-control-window.h"
#include "android/ui-emu-agent.h"
#include "android/user-config.h"
#include "host-common/FeatureControl.h"
#include "host-common/Features.h"
#include "host-common/hw-config-helper.h"
#include "studio_stats.pb.h"
#include "ui_pico-extended-window.h"

using android::base::LazyInstance;
using android::base::PathUtils;
using android::base::System;
using namespace pico;

static const std::string kCacheFileName = "dev_account_info";

PicoExtendedWindow::PicoExtendedWindow(EmulatorQtWindow* ew, QWidget*)
    : ExtendedBaseWindow(),
      mUi(new Ui::PicoExtendedWindow),
      mEmulatorWindow(ew),
      mButtonGroup(this),
      mIsMousePressed(false),
      mMousePoint(0, 0),
      mFirstShowEvent(true),
      mExtendedWindowWasShown(false),
      mPaneInvocationTracker(new UiEventTracker(
              android_studio::EmulatorUiEvent::UNKONWN_EMULATOR_UI_EVENT_TYPE,
              android_studio::EmulatorUiEvent::EXTENDED_WINDOW_OPEN)) {
    mUi->setupUi(this);
    setWindowFlags(windowFlags() | Qt::FramelessWindowHint);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setAttribute(Qt::WA_OpaquePaintEvent, true);
    setAttribute(Qt::WA_StyledBackground, true);

    // Register a custom type with a namespace to the meta-system
    qRegisterMetaType<pico::UiTheme>("pico::UiTheme");

    initForm();
    initOtherPages();
    switchToTheme(pico::QtStyleHelper::getInstance()->styleSheet());
    initSettingErrorDialog(this, getConsoleAgents()
                                         ->settings->android_cmdLineOptions()
                                         ->qt_hide_window);

    connect(LANGUAGE_MANAGER, &LanguageManager::languageChanged, this,
            &PicoExtendedWindow::onUpdateTranslationText);
}

PicoExtendedWindow::~PicoExtendedWindow() {
    deleteSettingErrorDialog();
    if (getConsoleAgents()
                ->settings->android_cmdLineOptions()
                ->qt_hide_window &&
        !mFirstShowEvent) {
        auto userConfig = getConsoleAgents()->settings->userConfig();
        QRect geom = geometry();
        auserConfig_setExtendedControlsPos(userConfig, geom.x(), geom.y(),
                                           mHAnchor, mVAnchor);
    }
}

void PicoExtendedWindow::waitForVisibility(bool visible) {
    std::unique_lock<std::mutex> lk(mMutexVisible);
    mCvVisible.wait(lk, [&] { return visible == mVisible; });
}

void PicoExtendedWindow::connectVirtualSceneWindow(
        VirtualSceneControlWindow* virtualSceneWindow) {
    printf("*****The functionality is not implemented*****\n");
}
VirtualSensorsPage* PicoExtendedWindow::getVirtualSensorsPage() {
    printf("*****The functionality is not implemented*****\n");
    return nullptr;
}

// Translates an ExtendWindowPane value into a human readable string.
// By turning the identifier into a string and removing the_IDX tag.
static std::string translate_idx(ExtendedWindowPane value) {
    std::string s = "";
#define PANE(p)                   \
    case (ExtendedWindowPane::p): \
        s = #p;                   \
        break;
    switch (value) {
        PANE(PANE_IDX_UNKNOWN)
        PANE(PANE_IDX_LOCATION)
        PANE(PANE_IDX_MULTIDISPLAY)
        PANE(PANE_IDX_CELLULAR)
        PANE(PANE_IDX_BATTERY)
        PANE(PANE_IDX_CAMERA)
        PANE(PANE_IDX_TELEPHONE)
        PANE(PANE_IDX_DPAD)
        PANE(PANE_IDX_TV_REMOTE)
        PANE(PANE_IDX_ROTARY)
        PANE(PANE_IDX_MICROPHONE)
        PANE(PANE_IDX_FINGER)
        PANE(PANE_IDX_VIRT_SENSORS)
        PANE(PANE_IDX_SNAPSHOT)
        PANE(PANE_IDX_BUGREPORT)
        PANE(PANE_IDX_RECORD)
        PANE(PANE_IDX_GOOGLE_PLAY)
        PANE(PANE_IDX_SETTINGS)
        PANE(PANE_IDX_HELP)
        PANE(PANE_IDX_CAR)
        PANE(PANE_IDX_CAR_ROTARY)
        PANE(PANE_IDX_SENSOR_REPLAY)
        PANE(PANE_IDX_SHORTCUT_KEY)
        PANE(PANE_IDX_CONTROLLER_SETTING)
        PANE(PANE_IDX_ABOUT)
    }
#undef PANE
    assert(s.substr(0, 8) == "PANE_IDX");
    return s.replace(4, 4, "");
}

void PicoExtendedWindow::earlyInitialization(const UiEmuAgent* uiAgent) {
    Q_ASSERT_X(uiAgent != nullptr, __FUNCTION__, "UiEmuAgent is Null");

    BatteryPage::setBatteryAgent(uiAgent->battery);
    SettingsPage::setHttpProxyAgent(uiAgent->proxy);
    RecordScreenPage::setRecordScreenAgent(uiAgent->record);
}

ControllerSettingPage* PicoExtendedWindow::getControllerSettingPage() const {
    return mUi->pageControllerSetting;
}

void PicoExtendedWindow::clearDebugUIConfig() {
    mUi->pageDebugging->onResetDefault();
}

void PicoExtendedWindow::show() {
    if (isMinimized()) {
        QFrame::showNormal();
    } else {
        QFrame::show();
    }
    mExtendedWindowWasShown = true;

    // Verify that the extended pane is fully visible (otherwise it may be
    // impossible for the user to move it)
#if QT_VERSION >= 0x060000
    QRect screenGeo = this->screen()->geometry();
#else
    QDesktopWidget* desktop =
            static_cast<QApplication*>(QApplication::instance())->desktop();
    int screenNum = desktop->screenNumber(this);
    QRect screenGeo = desktop->screenGeometry(screenNum);
#endif  // QT_VERSION

    // Leave some padding between the window and the edge of the screen.
    // This distance isn't precise--it's mainly to prevent the window from
    // looking like it's a little off screen.
    QRect myGeo = geometry();
    bool moved = false;
    static const int gap = 10;
    if (myGeo.x() + myGeo.width() > screenGeo.x() + screenGeo.width() - gap) {
        myGeo.setX(screenGeo.x() + screenGeo.width() - myGeo.width() - gap);
        moved = true;
    }
    if (myGeo.y() + myGeo.height() > screenGeo.y() + screenGeo.height() - gap) {
        myGeo.setY(screenGeo.y() + screenGeo.height() - myGeo.height() - gap);
        moved = true;
    }
    if (myGeo.x() < screenGeo.x() + gap) {
        myGeo.setX(screenGeo.x() + gap);
        moved = true;
    }
    if (myGeo.y() < screenGeo.y() + gap) {
        myGeo.setY(screenGeo.y() + gap);
        moved = true;
    }
    if (moved) {
        setGeometry(myGeo);
    }
}

void PicoExtendedWindow::showPane(ExtendedWindowPane pane) {
    show();
    raise();
    activateWindow();
    adjustTabs(pane);
}

void PicoExtendedWindow::sendMetricsOnShutDown() {}

void PicoExtendedWindow::initForm() {
    mUi->widgetTitle->setMouseTracking(true);
    mUi->widgetTitle->installEventFilter(this);

    /** Button state management, mutual exclusion relationship */
    mButtonGroup.addButton(mUi->btnBattery);
    mButtonGroup.addButton(mUi->btnRecordPlayback);
    mButtonGroup.addButton(mUi->btnShortcutKey);
    mButtonGroup.addButton(mUi->btnControllerSetting);
    mButtonGroup.addButton(mUi->btnBugReport);
    mButtonGroup.addButton(mUi->btnAboutSimulator);
    mButtonGroup.addButton(mUi->btnDebugging);

    /** Mapping management of buttons to the window */
    mHashButton2Widget.insert(mUi->btnBattery, mUi->pageBattery);
    mHashButton2Widget.insert(mUi->btnRecordPlayback, mUi->pageRecordPlayback);
    mHashButton2Widget.insert(mUi->btnShortcutKey, mUi->pageShortcutKey);
    mHashButton2Widget.insert(mUi->btnControllerSetting,
                              mUi->pageControllerSetting);
    mHashButton2Widget.insert(mUi->btnBugReport, mUi->pageBugReport);
    mHashButton2Widget.insert(mUi->btnAboutSimulator, mUi->pageAbout);
    mHashButton2Widget.insert(mUi->btnDebugging, mUi->pageDebugging);

    /** Mapping management of IDX to the buttons */
    mHashPane2Button.insert(PANE_IDX_BATTERY, mUi->btnBattery);
    mHashPane2Button.insert(PANE_IDX_RECORD, mUi->btnRecordPlayback);
    mHashPane2Button.insert(PANE_IDX_SHORTCUT_KEY, mUi->btnShortcutKey);
    mHashPane2Button.insert(PANE_IDX_CONTROLLER_SETTING,
                            mUi->btnControllerSetting);
    mHashPane2Button.insert(PANE_IDX_BUGREPORT, mUi->btnBugReport);
    mHashPane2Button.insert(PANE_IDX_ABOUT, mUi->btnAboutSimulator);
    mHashPane2Button.insert(PANE_IDX_SETTINGS, mUi->btnDebugging);

    /** Connect buttons action to their slots */
    connect(mUi->btnWinClose, &QPushButton::clicked, this,
            &PicoExtendedWindow::onBtnCloseClicked);
    connect(mUi->btnBattery, &QPushButton::clicked, this,
            &PicoExtendedWindow::onBtnBatteryClicked);
    connect(mUi->btnRecordPlayback, &QPushButton::clicked, this,
            &PicoExtendedWindow::onBtnRecordPlaybackClicked);
    connect(mUi->btnShortcutKey, &QPushButton::clicked, this,
            &PicoExtendedWindow::onBtnShortcutKeyClicked);
    connect(mUi->btnControllerSetting, &QPushButton::clicked, this,
            &PicoExtendedWindow::onBtnControllerSettingClicked);
    connect(mUi->btnBugReport, &QPushButton::clicked, this,
            &PicoExtendedWindow::onBtnBugReportClicked);
    connect(mUi->btnAboutSimulator, &QPushButton::clicked, this,
            &PicoExtendedWindow::onBtnAboutSimulatorClicked);
    connect(mUi->btnDebugging, &QPushButton::clicked, this,
            &PicoExtendedWindow::onBtnDebuggingClicked);
    connect(mUi->btnHelp, &QPushButton::clicked, this,
            &PicoExtendedWindow::onBtnHelpClicked);
    connect(mUi->btnLogout, &QPushButton::clicked, this,
            &PicoExtendedWindow::onBtnLogoutClicked);
}

void PicoExtendedWindow::initOtherPages() {
    if (getConsoleAgents()->settings->android_qemu_mode()) {
        mUi->pageBugReport->setAdbInterface(mEmulatorWindow->getAdbInterface());
    }

    connect(mEmulatorWindow->leftToolWindow(), SIGNAL(recordControlSwitch()),
            mUi->pageRecordPlayback, SLOT(recordStartStop()));
    connect(mUi->pageRecordPlayback,
            SIGNAL(recordingStatusChange(RecordingStatus)),
            mEmulatorWindow->leftToolWindow(),
            SLOT(recordIconChange(RecordingStatus)));
    connect(mUi->pageRecordPlayback,
            &RecordScreenPage::notifyMaxDurationReached,
            [this] { this->showPane(PANE_IDX_RECORD); });

    connect(mUi->pageShortcutKey, SIGNAL(openControllerSetting()), this,
            SLOT(switchToControllerSettingPage()));
    connect(mUi->pageDebugging, SIGNAL(changeTheme(const QString&)), this,
            SLOT(switchToTheme(const QString&)));

    // The left toolbar and the bottom action area also need to be enlarged
    connect(mUi->pageDebugging, SIGNAL(changeTheme(const QString&)),
            mEmulatorWindow->leftToolWindow(),
            SLOT(updateTheme(const QString&)));
    connect(mUi->pageDebugging, SIGNAL(changeTheme(const QString&)),
            mEmulatorWindow->bottomToolWindow(),
            SLOT(updateTheme(const QString&)));

    // Theme information from Android Studio.
    connect(this, SIGNAL(setAndroidTheme(pico::UiTheme)), mUi->pageDebugging,
            SLOT(activeTheme(pico::UiTheme)));

#ifdef __APPLE__
    this->setStyle(QStyleFactory::create("Fusion"));
    for (QWidget* w : findChildren<QWidget*>()) {
        w->setAttribute(Qt::WA_MacShowFocusRect, false);
    }
#endif

    mEmulatorWindow->setPauseAvdWhenMinimized(
            SettingsPage::getPauseAvdWhenMinimized());
}

void PicoExtendedWindow::adjustTabs(ExtendedWindowPane thisIndex) {
    const auto itorBtn = mHashPane2Button.find(thisIndex);
    if (itorBtn == mHashPane2Button.end()) {
        return;
    }

    QPushButton* thisButton = itorBtn.value();
    const auto itorWidget = mHashButton2Widget.find(thisButton);
    if (itorWidget == mHashButton2Widget.end()) {
        return;
    }

    // When switching from the controller settings page to other pages,
    // you need to check whether the mapping keys have been modified
    QWidget* thisWidget = itorWidget.value();
    if (thisWidget != mUi->pageControllerSetting) {
        mUi->pageControllerSetting->detectKeyChange();
    }

    thisButton->toggle();
    thisButton->clearFocus();
    mUi->stackedWidget->setCurrentWidget(thisWidget);
}

bool PicoExtendedWindow::eventFilter(QObject* watched, QEvent* event) {
    QWidget* w = (QWidget*)watched;
    if (w != mUi->widgetTitle) {
        return QFrame::eventFilter(watched, event);
    }

    QMouseEvent* mouseEvent = static_cast<QMouseEvent*>(event);
    if (mouseEvent->type() == QEvent::MouseButtonPress) {
        if (mouseEvent->button() == Qt::LeftButton) {
            mIsMousePressed = true;
            mMousePoint = mouseEvent->globalPos() - pos();
            setCursor(Qt::OpenHandCursor);
        }
    } else if (mouseEvent->type() == QEvent::MouseButtonRelease) {
        mIsMousePressed = false;
        setCursor(Qt::ArrowCursor);
    } else if (mouseEvent->type() == QEvent::MouseMove) {
        if (mIsMousePressed && (mouseEvent->buttons() & Qt::LeftButton)) {
            move((mouseEvent->globalPos() - mMousePoint).toPoint());
            return true;
        }
    }

    return QFrame::eventFilter(watched, event);
}

void PicoExtendedWindow::closeEvent(QCloseEvent* ce) {
    mUi->pageControllerSetting->detectKeyChange();
    ce->ignore();
    hide();
}

void PicoExtendedWindow::showEvent(QShowEvent* e) {
    if (mFirstShowEvent && !e->spontaneous()) {
        bool moved = false;
        if (getConsoleAgents()
                    ->settings->android_cmdLineOptions()
                    ->qt_hide_window) {
            const QIcon icon(":/all/android_studio_icon");
            setWindowIcon(icon);
            auto userConfig = getConsoleAgents()->settings->userConfig();
            int x, y;
            if (auserConfig_getExtendedControlsPos(userConfig, &x, &y,
                                                   &mHAnchor, &mVAnchor)) {
                VerticalAnchor v = (VerticalAnchor)mVAnchor;
                HorizontalAnchor h = (HorizontalAnchor)mHAnchor;
                auto size = geometry();
                if (h == HCENTER) {
                    x -= (size.width() / 2);
                } else if (h == RIGHT) {
                    x -= size.width();
                }

                if (v == VCENTER) {
                    y -= (size.height() / 2);
                } else if (v == BOTTOM) {
                    y -= size.height();
                }

                move(x, y);
                moved = true;
            }
        }

        mFirstShowEvent = false;
        if (!moved) {
            const auto& parentWidget = mEmulatorWindow->parentWidget();
            int x = parentWidget->geometry().right() + 3;
            int y = parentWidget->geometry().top();
            move(parentWidget->mapToGlobal(QPoint(x, y)));
        }
    }
    QFrame::showEvent(e);
    {
        std::lock_guard<std::mutex> lk(mMutexVisible);
        mVisible = true;
    }
    mCvVisible.notify_all();
}

void PicoExtendedWindow::hideEvent(QHideEvent* e) {
    QFrame::hideEvent(e);
    {
        std::lock_guard<std::mutex> lk(mMutexVisible);
        mVisible = false;
    }
    mCvVisible.notify_all();
}

void PicoExtendedWindow::mousePressEvent(QMouseEvent* e) {
    this->raise();
    this->activateWindow();
    QFrame::mousePressEvent(e);
}

void PicoExtendedWindow::paintEvent(QPaintEvent* event) {
    Q_UNUSED(event)

    QStyleOption opt;
    opt.initFrom(this);
    QPainter p(this);
    style()->drawPrimitive(QStyle::PE_Widget, &opt, &p, this);
    QFrame::paintEvent(event);
}

void PicoExtendedWindow::onBtnCloseClicked() {
    this->close();
}

void PicoExtendedWindow::onBtnBatteryClicked() {
    adjustTabs(PANE_IDX_BATTERY);
}

void PicoExtendedWindow::onBtnRecordPlaybackClicked() {
    adjustTabs(PANE_IDX_RECORD);
}

void PicoExtendedWindow::onBtnShortcutKeyClicked() {
    adjustTabs(PANE_IDX_SHORTCUT_KEY);
}

void PicoExtendedWindow::onBtnControllerSettingClicked() {
    adjustTabs(PANE_IDX_CONTROLLER_SETTING);
}

void PicoExtendedWindow::onBtnBugReportClicked() {
    adjustTabs(PANE_IDX_BUGREPORT);
}

void PicoExtendedWindow::onBtnAboutSimulatorClicked() {
    adjustTabs(PANE_IDX_ABOUT);
}

void PicoExtendedWindow::onBtnDebuggingClicked() {
    adjustTabs(PANE_IDX_SETTINGS);
}

void PicoExtendedWindow::onBtnHelpClicked() {
    QUrl url("https://developer-cn.picoxr.com/document/unity/pico-emulator/");
    QDesktopServices::openUrl(url);
}

void PicoExtendedWindow::onBtnLogoutClicked() {
    auto tf = [](const char* text) {
        return qApp->translate("PicoExtendedWindow", text);
    };

    PicoAlertDialog dialog(tf("Close Emulator and log out?"),
                           {PicoAlertDialog::Ok, PicoAlertDialog::Cancel},
                           PicoAlertDialog::Ok, this);
    dialog.button(PicoAlertDialog::Ok)->setText(tf("Log Out"));
    dialog.button(PicoAlertDialog::Cancel)->setText(tf("Cancel"));
    if (QDialog::Accepted == dialog.exec()) {
        // delete login cache
        const char* avdPath = path_getAvdContentPath(
                getConsoleAgents()->settings->hw()->avd_name);
        if (avdPath) {
            auto cacheFilePath = PathUtils::join(avdPath, kCacheFileName);
            dinfo("delete cache file: %s", cacheFilePath.c_str());
            System::get()->deleteFile(cacheFilePath);
        }
        // exit emulator
        dialog.setParent(nullptr);
        mEmulatorWindow->containerWindow()->close();
    }
}

void PicoExtendedWindow::switchFrameAlways(bool showFrame) {
    mEmulatorWindow->setFrameAlways(showFrame);
}

void PicoExtendedWindow::switchOnTop(bool isOnTop) {
    if (getConsoleAgents()
                ->settings->android_cmdLineOptions()
                ->qt_hide_window) {
        setFrameOnTop(this, isOnTop);
    }
    mEmulatorWindow->setOnTop(isOnTop);
}

void PicoExtendedWindow::switchToTheme(const QString& styleString) {
    // Apply this style to other windows
    this->setStyleSheet(styleString);
    mUi->pageBattery->updateTheme(styleString);
    mUi->pageRecordPlayback->updateThemeStyle(styleString);
    mUi->pageShortcutKey->updataTheme(styleString);
    mUi->pageControllerSetting->updateTheme(styleString);
    mUi->pageBugReport->updateThemeStyle(styleString);
    mUi->pageAbout->updateTheme(styleString);
    mUi->pageDebugging->updateTheme(styleString);

    // Force a re-draw to make the new style take effect
    this->style()->unpolish(mUi->stackedWidget);
    this->style()->polish(mUi->stackedWidget);
    this->update();
}

void PicoExtendedWindow::disableMouseWheel(bool disabled) {
    mEmulatorWindow->setIgnoreWheelEvent(disabled);
}

void PicoExtendedWindow::disablePinchToZoom(bool disabled) {
    mEmulatorWindow->setDisablePinchToZoom(disabled);
}

void PicoExtendedWindow::pauseAvdWhenMinimized(bool pause) {
    mEmulatorWindow->setPauseAvdWhenMinimized(pause);
}

void PicoExtendedWindow::switchToControllerSettingPage() {
    adjustTabs(PANE_IDX_CONTROLLER_SETTING);
}

void PicoExtendedWindow::onUpdateTranslationText(const QString& language) {
    Q_UNUSED(language)
    mUi->retranslateUi(this);
}
