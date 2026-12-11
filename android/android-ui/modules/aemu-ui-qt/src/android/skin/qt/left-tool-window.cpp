#include "android/skin/qt/left-tool-window.h"

#include "aemu/base/Version.h"
#include "aemu/base/trackingEvent.h"
#include "android/avd/util.h"
#include "android/console.h"
#include "android/skin/qt/PEToolTip.h"
#include "android/skin/qt/PEventHandler.h"
#include "android/skin/qt/SceneContainer.h"
#include "android/skin/qt/emulator-container.h"
#include "android/skin/qt/emulator-qt-window.h"
#include "android/skin/qt/language-manager.h"
#include "android/skin/qt/qt-ui-commands.h"
#include "android/skin/qt/screenshot-window.h"
#include "android/utils/debug.h"
#include "host-common/hw-config.h"
#include "ui_left-tool-window.h"

#include <QIcon>
#include <QMetaEnum>
#include <QPainter>
#include <QPixmap>
#ifdef __APPLE__
#include <QStyleFactory>
#endif
#include <QTimer>
#include "android/skin/qt/extended-pages/recording-manager.h"

#include <cstdlib>

static constexpr const char* kClassInstanceName = "LeftToolWindow";
static constexpr const char* kTipInfoProp = "TipInfoProp";
static constexpr const char* kThemeIconName = "themeIconName";
static constexpr const char* kEmuQtCommandPipe = "emuqtcommand";
static constexpr const char* kMouseForwardProp = "MouseForwardInstalled";

static QPixmap createInputLanguagePixmap(const QString& text,
                                         const QFont& buttonFont,
                                         const QSize& iconSize,
                                         qreal opacity,
                                         qreal devicePixelRatio) {
    QPixmap pixmap(iconSize * devicePixelRatio);
    pixmap.setDevicePixelRatio(devicePixelRatio);
    pixmap.fill(Qt::transparent);

    QPainter painter(&pixmap);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
    painter.setOpacity(opacity);

    QPen pen(Qt::white);
    pen.setWidthF(1.0);
    painter.setPen(pen);

    const QRectF frame((iconSize.width() - 18.0) / 2.0,
                       (iconSize.height() - 14.0) / 2.0, 18.0, 14.0);
    painter.drawRoundedRect(frame.adjusted(0.5, 0.5, -0.5, -0.5), 2.0, 2.0);

    QFont font(buttonFont);
    font.setPixelSize(9);
    font.setBold(true);
    painter.setFont(font);
    painter.drawText(frame, Qt::AlignCenter, text);
    return pixmap;
}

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

#define TAG "left-tool-window"

// 当前日志库用 dprint 输出 DEBUG，本文件统一使用 ddebug。
#ifndef ddebug
#define ddebug(...) do { dprint(__VA_ARGS__); } while (0)
#endif

ImmersiveThread::ImmersiveThread(QObject *parent, EmulatorQtWindow* emulatorWindow)
    : m_nCurrentValue(-1)
    , m_nNextValue(0)
    , m_nQuit(true)
    , mEmulatorWindow(emulatorWindow)
{
}

ImmersiveThread::~ImmersiveThread()
{
    stop();
}

void ImmersiveThread::setImmersiveValue(int value)
{
    if(value < 0 || value > 100) {
        dwarning("%s %s rejected: value=%d, expected=0..100", TAG, __func__, value);
        return;
    }

    if(m_nQuit) {
        m_nQuit = false;
    }

    if(!isRunning()) {
        dinfo("%s %s starting thread", TAG, __func__);
        start();
    }
    QMutexLocker locker(&m_nMutex);
    m_nNextValue = value;
    ddebug("%s %s queued: value=%d", TAG, __func__, value);
    m_nWaitCondition.wakeAll();
}

void ImmersiveThread::sendImmersiveToGuest(int value) {
    const HostCommand command{
            HostCommandType::SET_IMMERSIVE_VALUE,
            value,
    };

    auto* picoPipe = getConsoleAgents()->picopipe;
    if (!picoPipe) {
        dwarning("%s %s skipped: picopipe unavailable, value=%d", TAG, __func__, value);
        return;
    }

    picoPipe->sendGuestPicoemuContents(
            kEmuQtCommandPipe, reinterpret_cast<const uint8_t*>(&command),
            sizeof(command));
}

void ImmersiveThread::stop()
{
    dinfo("%s %s waiting for thread", TAG, __func__);
    m_nMutex.lock();
    m_nQuit = true;
    m_nWaitCondition.wakeAll();
    m_nMutex.unlock();
    wait();
    dinfo("%s %s thread stopped", TAG, __func__);
}

void ImmersiveThread::run()
{
    while(!m_nQuit) {
        m_nMutex.lock();
        while(m_nNextValue == m_nCurrentValue && !m_nQuit) {
            ddebug("%s %s waiting: nextValue=%d, currentValue=%d",
                   TAG, __func__, m_nNextValue, m_nCurrentValue);
            m_nWaitCondition.wait(&m_nMutex);
        }
        ddebug("%s %s awakened: nextValue=%d, currentValue=%d, quitting=%d",
               TAG, __func__, m_nNextValue, m_nCurrentValue, m_nQuit);

        if(m_nQuit) {
            dinfo("%s %s exiting thread", TAG, __func__);
            m_nMutex.unlock();
            break;
        }

        m_nCurrentValue = m_nNextValue;
        m_nMutex.unlock();

        // Sends immersive value to guest over emuqtcommand pipe
        sendImmersiveToGuest(m_nCurrentValue);
        usleep(100000); // 100 ms
    }
}

LeftToolWindow::LeftToolWindow(EmulatorQtWindow* emulatorWindow)
    : QFrame(emulatorWindow->containerWindow()),
      mEmulatorWindow(emulatorWindow),
      mPicoUiCmdHandler(mEmulatorWindow->picoUiCommandHandle()),
      mUi(new Ui::LeftToolWindow),
      mImmersiveThread(new ImmersiveThread(this, emulatorWindow)) {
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
    installEventFilter(this);
    setMouseTracking(true);

    mUi->setupUi(this);
    mUi->mainLayout->setAlignment(Qt::AlignCenter);
    mUi->controlsLayout->setAlignment(Qt::AlignCenter);
    mUi->keyboard_button->setAttribute(Qt::WA_Hover, true);

    auto& recordingMng = RecordingManager::instance();
    connect(&recordingMng, &RecordingManager::stateChanged, this,
            &LeftToolWindow::updateRecording);
    connect(&recordingMng, &RecordingManager::recordingFinished, this,
            &LeftToolWindow::onRecordingFinished);
    updateRecording(recordingMng.state());

    enableMouseForwarding();
    initButtonTipsInfo();

    // Currently, only SpaceOS master branch supports DebugUI feature
    auto curVersion = android::base::Version::getCurrentVersion();
    if (!getConsoleAgents()->emu->isSpaceOS() ||
        curVersion.isReleaseVersion()) {
        mUi->debugUI_button->setHidden(true);
        mUi->debugUI_button->setEnabled(false);
        int spacing = mUi->controlsLayout->spacing();
        int btnHeight = mUi->debugUI_button->height();
        setFixedHeight(height() - spacing - btnHeight);
    }

#ifdef __APPLE__
    setStyle(QStyleFactory::create("Fusion"));
#endif  // !__APPLE__

    mScreenShotWindow = new ScreenShotWindow(parentWidget());

    connect(LANGUAGE_MANAGER, &LanguageManager::languageChanged, this,
            &LeftToolWindow::slotUpdateTranslateText);
}

LeftToolWindow::~LeftToolWindow() {
    delete mUi;
}

void LeftToolWindow::dockMainWindow() {
#ifdef __APPLE__
    // For macOS, use a default offset for the title bar
    int titleBarOffsetY = 0;
#else
    // For other operating systems, get the height of the custom title bar
    int titleBarOffsetY = mEmulatorWindow->containerWindow()->titleBarHeight();
#endif

    // According to the UI description, the left toolbar is positioned 6
    // pixels from the left and top edges of the containe
    QPoint parentGlobalPos = parentWidget()->mapToGlobal(QPoint(0, 0));
    move(parentGlobalPos.x() + kTopLeftPadding,
         parentGlobalPos.y() + kTopLeftPadding + titleBarOffsetY);

    dockScreenshotWindow();
}

void LeftToolWindow::resetSceneMode() {
    ensureSceneWindow()->setScene(SceneContainer::BedroomDay);
}

void LeftToolWindow::setInputLanguageText(const QString& text) {
    if (text.isEmpty()) {
        return;
    }

    const QFont font = mUi->keyboard_button->font();
    const QSize iconSize = mUi->keyboard_button->iconSize();
    const qreal devicePixelRatio = mUi->keyboard_button->devicePixelRatioF();
    mInputLanguageNormalIcon = QIcon(createInputLanguagePixmap(
            text, font, iconSize, 0.75, devicePixelRatio));
    mInputLanguageHoverIcon = QIcon(createInputLanguagePixmap(
            text, font, iconSize, 0.95, devicePixelRatio));
    mUi->keyboard_button->setText({});
    mUi->keyboard_button->setIcon(mUi->keyboard_button->underMouse()
                                          ? mInputLanguageHoverIcon
                                          : mInputLanguageNormalIcon);
}

void LeftToolWindow::setImmersiveState(bool enabled) {
    dinfo("%s %s requested: enabled=%d, current=%d", TAG, __func__,
          enabled, mImmersiveEnabled);
    if (mImmersiveEnabled == enabled) {
        return;
    }
    if(enabled) {
        int value = getImmersiveValue();
        ensureSceneWindow()->setImmerValue(value);
    }
    mImmersiveEnabled = enabled;
    emit immersiveStateChanged(enabled);
}

bool LeftToolWindow::isImmersiveEnabled() const {
    return mImmersiveEnabled;
}

int LeftToolWindow::getImmersiveValue() const {
    float immersiveValue = 0.0f;
    QMutex immMutex;
    QWaitCondition immWaitCondition;
    using ResultOutputCallback =
            std::function<void(bool success, std::string outString)>;
    ResultOutputCallback resultCallback =
            [&immersiveValue](bool success, std::string outString) {
                ddebug("%s %s result: success=%d, output=%s", TAG,
                       "getImmersiveValue", success, outString.c_str());
                if (success) {
                    immersiveValue = std::stof(outString);
                }
            };

    mEmulatorWindow->getAdbInterface()->runAdbCommand(
            {"shell", "settings", "get", "system", "worldspace_immersive"},
            [this, &immWaitCondition,
             resultCallback](const android::emulation::OptionalAdbCommandResult&
                                     result) {
                std::string line;
                if (result && result->exit_code == 0 && result->output &&
                    getline(*(result->output), line)) {
                    ddebug("%s %s adb output: value=%s", TAG,
                           "getImmersiveValue", line.c_str());
                    resultCallback(true, line);
                } else {
                    dwarning("%s %s adb query failed: resultAvailable=%d, exitCode=%d",
                             TAG, "getImmersiveValue", static_cast<bool>(result),
                             result ? result->exit_code : -1);
                    resultCallback(false, "");
                }
                immWaitCondition.wakeAll();
            },
            500);

    immMutex.lock();
    immWaitCondition.wait(&immMutex);
    immMutex.unlock();
    ddebug("%s %s returning: value=%f", TAG, __func__, immersiveValue);
    return (int)(immersiveValue * 100);
}

void LeftToolWindow::updateTheme(const QString& styleSheet) {
    mScreenShotWindow->updateTheme(styleSheet);
    this->setStyleSheet(styleSheet);
}

void LeftToolWindow::showScreenShotWindow(const QString& image,
                                          const QImage& previewImage,
                                          bool force16By9) {
    dinfo("%s %s showing screenshot: path=%s", TAG, __func__, qPrintable(image));
    mScreenShotWindow->setImageFilePath(image, previewImage, force16By9);
    mScreenShotWindow->show();
    dockScreenshotWindow();
    // Ensure it stays on top even if subsequent input events (like mouse
    // release) trigger main window activation.
    QTimer::singleShot(50, mScreenShotWindow, [this]() {
        mScreenShotWindow->raise();
        mScreenShotWindow->activateWindow();
    });
}

void LeftToolWindow::updateRecording(RecordingManager::State state) {
    const char* stateName = QMetaEnum::fromType<RecordingManager::State>()
                                    .valueToKey(static_cast<int>(state));
    dinfo("%s %s state=%s", TAG, __func__, stateName ? stateName : "UNKNOWN");
    mInRecording = state == RecordingManager::State::Starting ||
                   state == RecordingManager::State::Recording;

    const QStringList& names{"tool_record_screen", "tool_stop_record"};
    const char* tip = mInRecording ? "Stop Record" : "Record Screen";
    QString iconName = mInRecording ? names.at(1) : names.at(0);
    QString iconPath = pico::QtStyleHelper::getInstance()->themePath() +
                       QDir::separator() + iconName;

    mUi->screen_record_button->setProperty(kTipInfoProp, tip);
    mUi->screen_record_button->setIcon(QIcon(iconPath));
    mUi->screen_record_button->setProperty(kThemeIconName, iconName);
    mUi->screen_record_button->setToolTip(qApp->translate(kClassInstanceName, tip));

    mUi->screen_record_button->setEnabled(
            state == RecordingManager::State::Idle ||
            state == RecordingManager::State::Recording);
}

void LeftToolWindow::onRecordingFinished(
        unsigned long long sessionId, const QString& filePath, bool success, const QString& error) {
    const auto& recordingMng = RecordingManager::instance();
    dinfo("%s %s result: sessionId=%llu, source=%s, success=%d, path=%s",
          TAG, __func__, sessionId,
          recordingMng.source() == RecordingManager::Source::Ui ? "Ui" : "Command",
          success, qPrintable(filePath));
    if (!success) {
        dwarning("%s %s recording failed: sessionId=%llu, error=%s", TAG, __func__,
                 sessionId, qPrintable(error));
    }
    if (success && recordingMng.source() == RecordingManager::Source::Ui) {
        dinfo("%s %s opening recording page", TAG, __func__);
        mEmulatorWindow->picoExtendedWindow()->showPane(PANE_IDX_RECORD);
    }
}

void LeftToolWindow::childEvent(QChildEvent* event) {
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
bool LeftToolWindow::eventFilter(QObject* watched, QEvent* event) {
    if (watched == mUi->keyboard_button && !mInputLanguageNormalIcon.isNull()) {
        const QEvent::Type type = event->type();
        if (type == QEvent::HoverEnter) {
            mUi->keyboard_button->setIcon(mInputLanguageHoverIcon);
        } else if (type == QEvent::HoverLeave) {
            mUi->keyboard_button->setIcon(mInputLanguageNormalIcon);
        }
    }
    if (event->type() == QEvent::MouseMove) {
        auto* w = qobject_cast<QWidget*>(watched);
        if (w) {
            forwardMouseEvent(static_cast<QMouseEvent*>(event), w);
        }
    }
    return QFrame::eventFilter(watched, event);
}

void LeftToolWindow::mouseMoveEvent(QMouseEvent* event) {
    forwardMouseEvent(event, this);
    QFrame::mouseMoveEvent(event);
}

void LeftToolWindow::enableMouseForwarding() {
    const auto widgets = findChildren<QWidget*>();
    for (auto* w : widgets) {
        installMouseForwarding(w, this);
    }
}

void LeftToolWindow::forwardMouseEvent(QMouseEvent* event, QWidget* source) {
    if (!mEmulatorWindow)
        return;

    QPoint globalPos = source->mapToGlobal(event->pos());
    QPoint emuPos = mEmulatorWindow->mapFromGlobal(globalPos);

    QMouseEvent* newEvent = new QMouseEvent(
            event->type(), emuPos, emuPos, globalPos, event->button(),
            event->buttons(), event->modifiers(),
            Qt::MouseEventSynthesizedByApplication);
    QCoreApplication::postEvent(mEmulatorWindow, newEvent);
}

void LeftToolWindow::show() {
    QFrame::show();
}

void LeftToolWindow::dockScreenshotWindow() {
    if (!mScreenShotWindow->isVisible()) {
        return;
    }

    // Horizontal spacing between parent and screenshot window
    const int HORIZONTAL_SPACING = 3;
    const QRect parentGlobalRect = parentWidget()->geometry();
    const QSize screenshotSize = mScreenShotWindow->size();
    int targetX = parentGlobalRect.right() + HORIZONTAL_SPACING;
    int targetY = parentGlobalRect.bottom() - screenshotSize.height();
    QPoint targetGlobalPos(targetX, targetY);

    // Get the screen where the target position is located, fallback to primary
    // screen for multi-screen adaptation
    QScreen* targetScreen = QApplication::screenAt(targetGlobalPos);
    if (nullptr == targetScreen) {
        targetScreen = QApplication::primaryScreen();
    }

    // Get screen's available geometry (exclude taskbar/system dock)
    const QRect screenAvailableRect = targetScreen->availableGeometry();
    // Build screenshot window's target global geometry (coordinate + size)
    QRect screenshotTargetGlobalRect(targetGlobalPos, screenshotSize);

    // Check if window extends beyond current screen's right edge
    if (screenshotTargetGlobalRect.right() > screenAvailableRect.right()) {
        // Calculate portion of window that extends beyond current screen
        QRect spillRect = screenshotTargetGlobalRect;
        spillRect.setLeft(screenAvailableRect.right());

        // Check if extended portion intersects with any valid screen geometry
        // We use geometry() instead of availableGeometry() to be more lenient
        // (e.g. spanning across taskbars)
        bool spillsOntoValidScreen = false;
        const auto screens = QGuiApplication::screens();
        for (QScreen* screen : screens) {
            if (screen == targetScreen)
                continue;
            if (screen->geometry().intersects(spillRect)) {
                spillsOntoValidScreen = true;
                break;
            }
        }

        // Only clamp if it doesn't spill onto valid screen
        if (!spillsOntoValidScreen) {
            targetX = screenAvailableRect.right() - screenshotSize.width();
            targetGlobalPos.setX(targetX);
            // Ensure we don't push it off the left edge
            if (targetGlobalPos.x() < screenAvailableRect.left()) {
                targetGlobalPos.setX(screenAvailableRect.left());
            }
        }
    }

    //  Move window only if target position is different from current
    if (mScreenShotWindow->pos() != targetGlobalPos) {
        mScreenShotWindow->move(targetGlobalPos);
    }
    mScreenShotWindow->raise();
}

void LeftToolWindow::initButtonTipsInfo() {
    auto setButtonTip = [](QWidget* watched, const QString& text) {
        watched->setToolTip(text);
        watched->setProperty(kTipInfoProp, text);
        PEventHandler::ref().add(
                watched, QEvent::ToolTip, [](QWidget* w, QEvent*) {
                    QPoint globalPos = w->mapToGlobal(QPoint(0, 0));
                    int x = globalPos.x() + w->width() + 8;
                    int y = globalPos.y() + (w->height() - 32) / 2;
                    PEToolTip::showText(QPoint(x, y), w->toolTip(), w,
                                        w->geometry(), 0);
                });
        PEventHandler::ref().add(
                watched, QEvent::Enter,
                [](QWidget* w, QEvent*) { w->activateWindow(); });
        PEventHandler::ref().add(watched, QEvent::Leave,
                                 [](QWidget* w, QEvent*) {
                                     PEToolTip::hideText();
                                     w->clearFocus();
                                 });
    };
    setButtonTip(mUi->home_button, "Home");
    setButtonTip(mUi->scence_button, "PICO OS Emulator Scene");
    setButtonTip(mUi->controller_button, "Enable Controller Button Mode");
    setButtonTip(mUi->keyboard_button, "Switch Input Language");
    setButtonTip(mUi->debugUI_button, "Config DebugUI");
    setButtonTip(mUi->take_screenshot_button, "Take Screenshot");
    setButtonTip(mUi->screen_record_button, "Record Screen");
    setButtonTip(mUi->screen_power_button, "Display Off");
    setButtonTip(mUi->settings_button, "Setting");
}

void LeftToolWindow::on_home_button_pressed() {
    dinfo("%s %s button=home, event=pressed, action=On", TAG, __func__);
    Q_ASSERT(mPicoUiCmdHandler != nullptr);
    QString msg = R"({
        "buttonclicked": "Home",
        "emuversion": "beta"
    })";
    android::base::tracking_event_send(0, msg.toStdString());

    mPicoUiCmdHandler->handleUICommand(QtUICommand::TOOL_HOME, "On");
}

void LeftToolWindow::on_home_button_released() {
    dinfo("%s %s button=home, event=released, action=Off", TAG, __func__);
    Q_ASSERT(mPicoUiCmdHandler != nullptr);
    mUi->home_button->setEnabled(false);
    QTimer::singleShot(200, this,
                       [this]() { mUi->home_button->setEnabled(true); });
    mPicoUiCmdHandler->handleUICommand(QtUICommand::TOOL_HOME, "Off");
}

void LeftToolWindow::on_controller_button_clicked() {
    Q_ASSERT(mPicoUiCmdHandler != nullptr);

    static bool checked = true;
    const char* status = checked ? "On" : "Off";
    dinfo("%s %s button=controller, event=clicked, action=%s", TAG, __func__, status);
    const char* tip = checked ? "Disable Controller Button Mode"
                              : "Enable Controller Button Mode";

    mUi->controller_button->setProperty(kTipInfoProp, tip);
    mUi->controller_button->setToolTip(
            qApp->translate(kClassInstanceName, tip));

    QString msg = QString(R"({
        "buttonclicked": "Controller_%1",
        "emuversion": "beta"
    })");
    msg = msg.arg(status);
    android::base::tracking_event_send(0, msg.toStdString());

    mPicoUiCmdHandler->handleUICommand(QtUICommand::TOOL_CONTROLLER, status);
    checked = !checked;
}

void LeftToolWindow::on_scence_button_clicked() {
    dinfo("%s %s button=scene, event=clicked", TAG, __func__);
    Q_ASSERT(mPicoUiCmdHandler != nullptr);
    ensureSceneWindow()->show();
}

void LeftToolWindow::on_keyboard_button_clicked() {
    dinfo("%s %s button=keyboard, event=clicked, action=switch_language", TAG, __func__);
    Q_ASSERT(mPicoUiCmdHandler != nullptr);

    QString msg = R"({
        "buttonclicked": "Keyboard_SwitchLanguage",
        "emuversion": "beta"
    })";
    android::base::tracking_event_send(0, msg.toStdString());

    mPicoUiCmdHandler->handleUICommand(QtUICommand::TOOL_KEYBOARD);
}

void LeftToolWindow::on_debugUI_button_clicked() {
    dinfo("%s %s button=debugUI, event=clicked", TAG, __func__);
    Q_ASSERT(mPicoUiCmdHandler != nullptr);

    QString msg = R"({
        "buttonclicked": "DebugUI",
        "emuversion": "beta"
    })";
    android::base::tracking_event_send(0, msg.toStdString());

    mPicoUiCmdHandler->handleUICommand(QtUICommand::TOOL_DEBUGUI);
}

void LeftToolWindow::on_take_screenshot_button_pressed() {
    dinfo("%s %s button=take_screenshot, event=pressed", TAG, __func__);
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

    mPicoUiCmdHandler->handleUICommand(QtUICommand::TOOL_SCREENSHOT);
}

void LeftToolWindow::on_screen_record_button_clicked() {
    dinfo("%s %s button=screen_record, event=clicked", TAG, __func__);
    Q_ASSERT(mPicoUiCmdHandler != nullptr);

    QString msg = R"({
        "buttonclicked": "Screen_Record",
        "emuversion": "beta"
    })";
    android::base::tracking_event_send(0, msg.toStdString());

    auto& manager = RecordingManager::instance();
    QString error;
    bool accepted;
    if (manager.state() == RecordingManager::State::Idle) {
        dinfo("%s %s requesting recording start", TAG, __func__);
        accepted = manager.startRecording(RecordingManager::Source::Ui, {}, &error);
    } else {
        dinfo("%s %s requesting recording stop: sessionId=%llu", TAG, __func__,
              manager.sessionId());
        accepted = manager.stopRecording(&error);
    }
    if (!accepted) {
        dwarning("%s %s recording request rejected: error=%s", TAG, __func__, qPrintable(error));
    }
}

void LeftToolWindow::on_screen_power_button_clicked() {
    dinfo("%s %s button=screen_power, event=clicked", TAG, __func__);
    if (!mEmulatorWindow) {
        dwarning("%s %s skipped: emulator window unavailable", TAG, __func__);
        return;
    }

    mEmulatorWindow->requestGuestDisplaySleep(
            [](EmulatorQtWindow::DisplayPowerResult result) {
                if (result == EmulatorQtWindow::DisplayPowerResult::kRejected) {
                    dwarning("%s %s display sleep request rejected", TAG,
                             "on_screen_power_button_clicked");
                    return;
                }

                const bool completed =
                        result ==
                        EmulatorQtWindow::DisplayPowerResult::kCompleted;
                if (completed) {
                    dinfo("%s %s display sleep completed", TAG,
                          "on_screen_power_button_clicked");
                } else {
                    dwarning("%s %s display sleep failed", TAG,
                             "on_screen_power_button_clicked");
                }
                QString msg = QString(
                        "{\n"
                        "    \"buttonclicked\": \"ScreenMask_%1\",\n"
                        "    \"emuversion\": \"beta\"\n"
                        "}");
                msg = msg.arg(completed ? "On" : "Off");
                android::base::tracking_event_send(0, msg.toStdString());
            });
}

void LeftToolWindow::on_settings_button_clicked() {
    dinfo("%s %s button=settings, event=clicked", TAG, __func__);
    Q_ASSERT(mPicoUiCmdHandler != nullptr);

    QString msg = R"({
        "buttonclicked": "Setting",
        "emuversion": "beta"
    })";
    android::base::tracking_event_send(0, msg.toStdString());

    mPicoUiCmdHandler->handleUICommand(QtUICommand::TOOL_SETTINGS);
}

void LeftToolWindow::slotHelpButtonClicked() {
    dinfo("%s %s button=help, event=clicked", TAG, __func__);
    Q_ASSERT(mPicoUiCmdHandler != nullptr);

    QString msg = R"({
        "buttonclicked": "Help",
        "emuversion": "beta"
    })";
    android::base::tracking_event_send(0, msg.toStdString());

    mPicoUiCmdHandler->handleUICommand(QtUICommand::TOOL_HELP);
}

void LeftToolWindow::slotUpdateImmer(int value) {
    ddebug("%s %s value=%d, enabled=%d", TAG, __func__, value, mImmersiveEnabled);
    if (!mImmersiveEnabled) {
        return;
    }

    mImmersiveThread->setImmersiveValue(value);
}

void LeftToolWindow::slotUpdateTranslateText(const QString& lang) {
    // Button tooltips change with language switch and require a refresh
    const auto buttonLists = this->findChildren<QPushButton*>();
    for (const auto& btn : buttonLists) {
        QString tip = btn->property(kTipInfoProp).toString();
        btn->setToolTip(qApp->translate(kClassInstanceName, qPrintable(tip)));
    }
    mScreenShotWindow->updateTranslateText(lang);
    if (mSceneWindow) {
        mSceneWindow->updateTranslateText(lang);
    }
}

void LeftToolWindow::slotSceneContainerClosed() {
    dinfo("%s %s scene window closed", TAG, __func__);
    mImmersiveThread->stop();
}

SceneContainer* LeftToolWindow::ensureSceneWindow() {
    if (mSceneWindow) {
        return mSceneWindow;
    }

    mSceneWindow = new SceneContainer(parentWidget());
    mSceneWindow->setWindowModality(Qt::ApplicationModal);

    connect(this, &LeftToolWindow::immersiveStateChanged, mSceneWindow,
            &SceneContainer::immerIsAvailable);
    connect(mSceneWindow, &SceneContainer::updateImmer, this,
            &LeftToolWindow::slotUpdateImmer);
    connect(mSceneWindow, &SceneContainer::sceneContainerClosed, this,
            &LeftToolWindow::slotSceneContainerClosed);

    return mSceneWindow;
}
