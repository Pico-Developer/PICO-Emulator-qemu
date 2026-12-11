#include "android/skin/qt/extended-pages/debugging-page.h"

#include "aemu/base/Version.h"
#include "aemu/base/trackingEvent.h"
#include "android/avd/info.h"
#include "android/console.h"
#include "android/skin/qt/PEToolTip.h"
#include "android/skin/qt/emulator-qt-window.h"
#include "android/skin/qt/language-manager.h"
#include "android/skin/qt/pico-common.h"
#include "android/skin/qt/pico-hmd-simulator.h"
#include "android/skin/qt/pico-ui-command-handle.h"
#include "android/skin/qt/qt-settings.h"
#include "ui_debugging-page.h"

#include <QCheckBox>
#include <QSignalBlocker>

#include <string>

using namespace pico;

DebuggingPage::DebuggingPage(QWidget* parent)
    : QWidget(parent), mUi(new Ui::DebuggingPage) {
    mUi->setupUi(this);

    this->initForm();

    connect(mUi->themeComboBox, SIGNAL(activated(int)), this,
            SLOT(onThemeComboBoxSlot(int)));
    connect(mUi->languageComboBox, SIGNAL(currentIndexChanged(int)), this,
            SLOT(onLanguageComboBoxSlot(int)));
    connect(mUi->renderEyeComboBox, SIGNAL(currentIndexChanged(int)), this,
            SLOT(onRenderEyeComboBoxSlot(int)));
    connect(mUi->windowScaleComboBox, SIGNAL(currentIndexChanged(int)), this,
            SLOT(onWindowScaleComboBoxSlot(int)));
    std::string sn = android::base::tracking_event_deviceSn(
            getConsoleAgents()->emu->isOversea());
    mUi->deviceIdLineEdit->setText(QString::fromStdString(sn));
    // Add custom menu for convenient use of device id
    addCustomContextMenu();

    // Bind slots for QCheckBox
    connect(mUi->audioCheckBox, SIGNAL(stateChanged(int)), this,
            SLOT(onAudioCheckBoxSlot(int)));
    connect(mUi->axesCheckBox, SIGNAL(stateChanged(int)), this,
            SLOT(onAxesCheckBoxSlot(int)));
    connect(mUi->collisionBoundsCheckBox, SIGNAL(stateChanged(int)), this,
            SLOT(onCollisionBoundsCheckBoxSlot(int)));
    connect(mUi->modelBoundsCheckBox, SIGNAL(stateChanged(int)), this,
            SLOT(onModelBoundsCheckBoxSlot(int)));
    connect(mUi->containerBoundsCheckBox, SIGNAL(stateChanged(int)), this,
            SLOT(onContainerBoundsCheckBoxSlot(int)));
    connect(mUi->containerClippingCheckBox, SIGNAL(stateChanged(int)), this,
            SLOT(onContainerClippingCheckBoxSlot(int)));
    connect(mUi->planeDetectionCheckBox, SIGNAL(stateChanged(int)), this,
            SLOT(onPlaneDetectionCheckBoxSlot(int)));
    connect(mUi->spatialAnchorCheckBox, SIGNAL(stateChanged(int)), this,
            SLOT(onSpatialAnchorCheckBoxSlot(int)));
    connect(mUi->spatialMeshCheckBox, SIGNAL(stateChanged(int)), this,
            SLOT(onSpatialMeshCheckBoxSlot(int)));
    connect(mUi->centralFieldCheckBox, SIGNAL(stateChanged(int)), this,
            SLOT(onCentralFieldCheckBoxSlot(int)));
    connect(mUi->transparentLayerCheckBox, SIGNAL(stateChanged(int)), this,
            SLOT(onTransparentLayerCheckBoxSlot(int)));

    // Herein show current value of FOV
    connect(mUi->horiFovValueSlider, SIGNAL(valueChanged(int)), this,
            SLOT(onShowFovCurrentValue(int)));
    connect(mUi->horiFovValueSlider, &CircleTickSlider::tickHoverChanged, this,
            &DebuggingPage::onUpdateHoriFovTooltip);
    mUi->horiFovValueSlider->setRange(70, 95);
    mUi->horiFovValueSlider->setTickInterval(5);
    mUi->horiFovValueSlider->setValue(80);

    // Here we are all ready to wait for translating
    connect(LANGUAGE_MANAGER, SIGNAL(languageChanged(const QString&)), this,
            SLOT(onUpdateTranslationText(const QString&)));

    // Load currrent default theme
    onThemeComboBoxSlot(QtStyleHelper::getInstance()->currentTheme());
}

DebuggingPage::~DebuggingPage() {
    delete mUi;
}

void DebuggingPage::initForm() {
    setStyle(QStyleFactory::create("Fusion"));
    pico::QtStyleHelper::changeComboBoxStyle(mUi->languageComboBox);
    pico::QtStyleHelper::changeComboBoxStyle(mUi->themeComboBox);
    pico::QtStyleHelper::changeComboBoxStyle(mUi->renderEyeComboBox);
    pico::QtStyleHelper::changeComboBoxStyle(mUi->windowScaleComboBox);

    mUi->renderEyeComboBox->blockSignals(true);
    mUi->renderEyeComboBox->setItemData(0, (int)DisplayMode::LEFT_EYE);
    mUi->renderEyeComboBox->setItemData(1, (int)DisplayMode::RIGHT_EYE);
    mUi->renderEyeComboBox->setCurrentIndex(0);
    mUi->renderEyeComboBox->blockSignals(false);

    mUi->windowScaleComboBox->setItemData(0, "container_size_small");
    mUi->windowScaleComboBox->setItemData(1, "container_size_medium");
    mUi->windowScaleComboBox->setItemData(2, "container_size_large");
    mUi->windowScaleComboBox->setItemData(3, "container_size_emulator");
    mUi->windowScaleComboBox->setCurrentIndex(3);
    mAcceptedWindowScale = mUi->windowScaleComboBox->itemData(3).toString();

    onResetDefault();

    // Retrieve the stored theme information from the configuration file
    pico::UiTheme theme = pico::QtStyleHelper::getInstance()->currentTheme();
    mUi->themeComboBox->setCurrentIndex(static_cast<int>(theme));

    // To avoid unintended triggering of the language switch action when using
    // setCurrentText, blockSignals is employed for precise control and a more
    // professional approach.
    mUi->languageComboBox->blockSignals(true);

    mUi->languageComboBox->clear();
    QStringList allLanguages = LANGUAGE_MANAGER->getAvailableLanguages();
    Q_FOREACH (auto lang, allLanguages) {
        QString name = LANGUAGE_MANAGER->getLanguageDisplayName(lang);
        mUi->languageComboBox->addItem(name, lang);
    }

    // The setup panel is created after the initial language load, eliminating
    // the need for fetching it again.
    QString curLang = LANGUAGE_MANAGER->getCurrentLanguage();
    QString displayName = LANGUAGE_MANAGER->getLanguageDisplayName(curLang);
    mUi->languageComboBox->setCurrentText(displayName);

    mUi->languageComboBox->blockSignals(false);

}

void DebuggingPage::onResetDefault() {
    setDebugUICheckState(SystemPropType::UI_AUDIO, false);
    setDebugUICheckState(SystemPropType::UI_AXES, false);
    setDebugUICheckState(SystemPropType::UI_COLLISION_BOUNDS, false);
    setDebugUICheckState(SystemPropType::UI_MODEL_BOUNDS, false);
    setDebugUICheckState(SystemPropType::UI_CONTAINER_BOUNDS, false);
    setDebugUICheckState(SystemPropType::UI_CONTAINER_CLIPPING, false);
    setDebugUICheckState(SystemPropType::UI_PLANE_DETECTION, false);
    setDebugUICheckState(SystemPropType::UI_SPATIAL_ANCHOR, false);
    setDebugUICheckState(SystemPropType::UI_SPATIAL_MESH, false);
    setDebugUICheckState(SystemPropType::UI_CENTRAL_FIELD, false);
    setDebugUICheckState(SystemPropType::UI_TRANSPARENT_LAYER, false);
}

void DebuggingPage::resetFov(int fov) {
    mUi->horiFovValueSlider->setValue(fov);
}

void DebuggingPage::setDebugUICheckState(SystemPropType type, bool checked) {
    QCheckBox* checkbox = nullptr;
    switch (type) {
        case SystemPropType::UI_AUDIO:
            checkbox = mUi->audioCheckBox;
            break;
        case SystemPropType::UI_AXES:
            checkbox = mUi->axesCheckBox;
            break;
        case SystemPropType::UI_COLLISION_BOUNDS:
            checkbox = mUi->collisionBoundsCheckBox;
            break;
        case SystemPropType::UI_MODEL_BOUNDS:
            checkbox = mUi->modelBoundsCheckBox;
            break;
        case SystemPropType::UI_CONTAINER_BOUNDS:
            checkbox = mUi->containerBoundsCheckBox;
            break;
        case SystemPropType::UI_CONTAINER_CLIPPING:
            checkbox = mUi->containerClippingCheckBox;
            break;
        case SystemPropType::UI_PLANE_DETECTION:
            checkbox = mUi->planeDetectionCheckBox;
            break;
        case SystemPropType::UI_SPATIAL_ANCHOR:
            checkbox = mUi->spatialAnchorCheckBox;
            break;
        case SystemPropType::UI_SPATIAL_MESH:
            checkbox = mUi->spatialMeshCheckBox;
            break;
        case SystemPropType::UI_CENTRAL_FIELD:
            checkbox = mUi->centralFieldCheckBox;
            break;
        case SystemPropType::UI_TRANSPARENT_LAYER:
            checkbox = mUi->transparentLayerCheckBox;
            break;
        default:
            return;
    }

    const QSignalBlocker blocker(checkbox);
    checkbox->setChecked(checked);
}

void DebuggingPage::setRenderType(int value) {
    const int index = mUi->renderEyeComboBox->findData(value);
    if (index < 0 || index == mUi->renderEyeComboBox->currentIndex()) {
        return;
    }

    const QSignalBlocker blocker(mUi->renderEyeComboBox);
    mUi->renderEyeComboBox->setCurrentIndex(index);
}

void DebuggingPage::updateTheme(const QString& styleString) {
    this->setStyleSheet(styleString);
}

void DebuggingPage::activeTheme(pico::UiTheme theme) {
    auto currentTheme = QtStyleHelper::getInstance()->currentTheme();
    if (currentTheme == theme) {
        return;
    }

    int index = static_cast<int>(theme);
    mUi->themeComboBox->setCurrentIndex(index);
    onThemeComboBoxSlot(index);

    QtStyleHelper::getInstance()->setCurrentTheme(theme);
}

void DebuggingPage::onThemeComboBoxSlot(int index) {
    UiTheme theme = static_cast<UiTheme>(index);
    QString styleString = QtStyleHelper::getInstance()->styleSheet(theme);

    updateTheme(styleString);
    emit changeTheme(styleString);
}

void DebuggingPage::onLanguageComboBoxSlot(int index) {
    QString lang = mUi->languageComboBox->itemData(index).toString();
    LANGUAGE_MANAGER->setLanguage(lang);
}

void DebuggingPage::onRenderEyeComboBoxSlot(int index) {
    DisplayMode mode = static_cast<DisplayMode>(
            mUi->renderEyeComboBox->itemData(index).toInt());

    // Send command to guest to update render mode
    HostCommand hostCmd{
            HostCommandType::SET_RENDER_CAMERA_TYPE,
            static_cast<int>(mode),
    };
    getConsoleAgents()->picopipe->sendGuestPicoemuContents(
            "emuqtcommand", reinterpret_cast<const uint8_t*>(&hostCmd),
            sizeof(hostCmd));

    // Sync selected mode to PicoUiCommandHandle's mDisplayMode
    EmulatorQtWindow::getInstance()->picoUiCommandHandle()->setDisplayMode(
            mode);
}

void DebuggingPage::onWindowScaleComboBoxSlot(int index) {
    const QString value = mUi->windowScaleComboBox->itemData(index).toString();
    if (value.isEmpty() || value == mAcceptedWindowScale) {
        return;
    }

    mUi->windowScaleComboBox->setEnabled(false);
    emit windowScaleChangeRequested(value);
}

void DebuggingPage::setWindowScale(const QString& value) {
    const int index = mUi->windowScaleComboBox->findData(value);
    if (index < 0) {
        restoreWindowScaleSelection();
        return;
    }

    const QSignalBlocker blocker(mUi->windowScaleComboBox);
    mUi->windowScaleComboBox->setCurrentIndex(index);
    mAcceptedWindowScale = value;
    mUi->windowScaleComboBox->setEnabled(true);
}

void DebuggingPage::restoreWindowScaleSelection() {
    const int index = mUi->windowScaleComboBox->findData(mAcceptedWindowScale);
    if (index >= 0) {
        const QSignalBlocker blocker(mUi->windowScaleComboBox);
        mUi->windowScaleComboBox->setCurrentIndex(index);
    }
    mUi->windowScaleComboBox->setEnabled(true);
}

void DebuggingPage::onAudioCheckBoxSlot(int state) {
    HostCommand hostCmd{
            HostCommandType::DEBUG_UI_AUDIO,
            Qt::Checked == state ? 1 : 0,
    };
    getConsoleAgents()->picopipe->sendGuestPicoemuContents(
            "emuqtcommand", reinterpret_cast<const uint8_t*>(&hostCmd),
            sizeof(hostCmd));
}

void DebuggingPage::onAxesCheckBoxSlot(int state) {
    HostCommand hostCmd{
            HostCommandType::DEBUG_UI_AXES,
            Qt::Checked == state ? 1 : 0,
    };
    getConsoleAgents()->picopipe->sendGuestPicoemuContents(
            "emuqtcommand", reinterpret_cast<const uint8_t*>(&hostCmd),
            sizeof(hostCmd));
}

void DebuggingPage::onCollisionBoundsCheckBoxSlot(int state) {
    HostCommand hostCmd{
            HostCommandType::DEBUG_UI_COLLISION_BOUNDS,
            Qt::Checked == state ? 1 : 0,
    };
    getConsoleAgents()->picopipe->sendGuestPicoemuContents(
            "emuqtcommand", reinterpret_cast<const uint8_t*>(&hostCmd),
            sizeof(hostCmd));
}

void DebuggingPage::onModelBoundsCheckBoxSlot(int state) {
    HostCommand hostCmd{
            HostCommandType::DEBUG_UI_MODEL_BOUNDS,
            Qt::Checked == state ? 1 : 0,
    };
    getConsoleAgents()->picopipe->sendGuestPicoemuContents(
            "emuqtcommand", reinterpret_cast<const uint8_t*>(&hostCmd),
            sizeof(hostCmd));
}

void DebuggingPage::onContainerBoundsCheckBoxSlot(int state) {
    HostCommand hostCmd{
            HostCommandType::DEBUG_UI_CONTAINER_BOUNDS,
            Qt::Checked == state ? 1 : 0,
    };
    getConsoleAgents()->picopipe->sendGuestPicoemuContents(
            "emuqtcommand", reinterpret_cast<const uint8_t*>(&hostCmd),
            sizeof(hostCmd));
}

void DebuggingPage::onContainerClippingCheckBoxSlot(int state) {
    HostCommand hostCmd{
            HostCommandType::DEBUG_UI_CONTAINER_CLIPPING,
            Qt::Checked == state ? 1 : 0,
    };
    getConsoleAgents()->picopipe->sendGuestPicoemuContents(
            "emuqtcommand", reinterpret_cast<const uint8_t*>(&hostCmd),
            sizeof(hostCmd));
}

void DebuggingPage::onPlaneDetectionCheckBoxSlot(int state) {
    HostCommand hostCmd{
            HostCommandType::DEBUG_UI_PLANE_DETECTION,
            Qt::Checked == state ? 1 : 0,
    };
    getConsoleAgents()->picopipe->sendGuestPicoemuContents(
            "emuqtcommand", reinterpret_cast<const uint8_t*>(&hostCmd),
            sizeof(hostCmd));
}

void DebuggingPage::onSpatialAnchorCheckBoxSlot(int state) {
    HostCommand hostCmd{
            HostCommandType::DEBUG_UI_SPATIAL_ANCHOR,
            Qt::Checked == state ? 1 : 0,
    };
    getConsoleAgents()->picopipe->sendGuestPicoemuContents(
            "emuqtcommand", reinterpret_cast<const uint8_t*>(&hostCmd),
            sizeof(hostCmd));
}

void DebuggingPage::onSpatialMeshCheckBoxSlot(int state) {
    HostCommand hostCmd{
            HostCommandType::DEBUG_UI_SPATIAL_MESH,
            Qt::Checked == state ? 1 : 0,
    };
    getConsoleAgents()->picopipe->sendGuestPicoemuContents(
            "emuqtcommand", reinterpret_cast<const uint8_t*>(&hostCmd),
            sizeof(hostCmd));
}

void DebuggingPage::onCentralFieldCheckBoxSlot(int state) {
    HostCommand hostCmd{
            HostCommandType::DEBUG_UI_CENTRAL_FIELD,
            Qt::Checked == state ? 1 : 0,
    };
    getConsoleAgents()->picopipe->sendGuestPicoemuContents(
            "emuqtcommand", reinterpret_cast<const uint8_t*>(&hostCmd),
            sizeof(hostCmd));
}

void DebuggingPage::onTransparentLayerCheckBoxSlot(int state) {
    HostCommand hostCmd{
            HostCommandType::DEBUG_UI_TRANSPARENT_LAYER,
            Qt::Checked == state ? 1 : 0,
    };
    getConsoleAgents()->picopipe->sendGuestPicoemuContents(
            "emuqtcommand", reinterpret_cast<const uint8_t*>(&hostCmd),
            sizeof(hostCmd));
}

void DebuggingPage::onShowFovCurrentValue(int cv) {
    mUi->fovValueLabel->setText(QString::number(cv) + "°");
    // set fov to ui command handle
    EmulatorQtWindow* const window = EmulatorQtWindow::getInstance();
    PicoUiCommandHandle* commandHandle = window->picoUiCommandHandle();
    commandHandle->hmdSimulator()->setHorizontalFov(cv);
    commandHandle->hmdSimulator()->setVerticalFov(cv);
    // send horizontal fov to guest
    HostCommand hostCmd{
            HostCommandType::SET_HORIZONTAL_FOV,
            cv,
    };
    getConsoleAgents()->picopipe->sendGuestPicoemuContents(
            "emuqtcommand", reinterpret_cast<const uint8_t*>(&hostCmd),
            sizeof(hostCmd));
}

void DebuggingPage::onUpdateTranslationText(const QString& lang) {
    Q_UNUSED(lang);
    mCopyAction->setText(trs("Copy"));
    mSelectAllAction->setText(trs("Select All"));
    mUi->retranslateUi(this);
}

QString DebuggingPage::trs(const QString& key) {
    return qApp->translate("DebuggingPage", qPrintable(key));
}

void DebuggingPage::addCustomContextMenu() {
    mUi->deviceIdLineEdit->setFocusPolicy(Qt::NoFocus);
    mUi->deviceIdLineEdit->setContextMenuPolicy(Qt::CustomContextMenu);
    mUi->deviceIdLineEdit->setAlignment(Qt::AlignVCenter | Qt::AlignLeft);

    mCopyAction = new QAction(trs("Copy"), this);
    mCopyAction->setShortcut(QKeySequence::Copy);
    connect(mCopyAction, &QAction::triggered, mUi->deviceIdLineEdit,
            &QLineEdit::copy);

    mSelectAllAction = new QAction(trs("Select All"), this);
    mSelectAllAction->setShortcut(QKeySequence::SelectAll);
    connect(mSelectAllAction, &QAction::triggered, mUi->deviceIdLineEdit,
            &QLineEdit::selectAll);

    mDeviceIdMenu = new QMenu(this);
    Qt::WindowFlags winFlags = mDeviceIdMenu->windowFlags() |
                               Qt::NoDropShadowWindowHint |
                               Qt::FramelessWindowHint;
    mDeviceIdMenu->setWindowFlags(winFlags);
    mDeviceIdMenu->setAttribute(Qt::WA_TranslucentBackground);
    mDeviceIdMenu->addAction(mCopyAction);
    mDeviceIdMenu->addSeparator();
    mDeviceIdMenu->addAction(mSelectAllAction);
    connect(mDeviceIdMenu, &QMenu::aboutToShow, this,
            &DebuggingPage::onContextMenuAboutToShow);

    connect(mUi->deviceIdLineEdit, &QLineEdit::customContextMenuRequested, this,
            &DebuggingPage::onRequestContextMenu);
    connect(mUi->deviceIdLineEdit, &QLineEdit::selectionChanged, this,
            &DebuggingPage::onLineEditSelectionChanged);
}

void DebuggingPage::onContextMenuAboutToShow() {
    mCopyAction->setEnabled(mUi->deviceIdLineEdit->hasSelectedText());
    mSelectAllAction->setEnabled(mUi->deviceIdLineEdit->text() !=
                                 mUi->deviceIdLineEdit->selectedText());
}

void DebuggingPage::onRequestContextMenu() {
    mDeviceIdMenu->exec(QCursor::pos());
}

void DebuggingPage::onLineEditSelectionChanged() {
    if (mUi->deviceIdLineEdit->hasSelectedText()) {
        qApp->clipboard()->setText(mUi->deviceIdLineEdit->selectedText());
    }
}

void DebuggingPage::onUpdateHoriFovTooltip(bool hasTick,
                                           int value,
                                           int /*index*/,
                                           const QPoint& pos) {
    if (!hasTick) {
        return;
    }

    CircleTickSlider* slider = mUi->horiFovValueSlider;
    if (slider->isSliderDown()) {
        PEToolTip::hideText();
        return;
    }

    const QRect localRect = slider->tickRectLocalForValue(value, true);
    const QString text = QString::number(value) + "°";
    PEToolTip::showText(pos - QPoint(20, 34), text, this);
}
