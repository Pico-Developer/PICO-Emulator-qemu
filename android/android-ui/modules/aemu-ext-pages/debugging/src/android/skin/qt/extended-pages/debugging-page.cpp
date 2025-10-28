#include "android/skin/qt/extended-pages/debugging-page.h"
#include <QDir>
#include <QFileInfo>
#include <QSettings>

#include "aemu/base/trackingEvent.h"
#include "android/avd/info.h"
#include "android/avd/util.h"
#include "android/base/system/System.h"
#include "android/console.h"
#include "android/skin/qt/language-manager.h"
#include "android/skin/qt/pico-common.h"
#include "android/skin/qt/qt-settings.h"
#include "ui_debugging-page.h"

using namespace pico;

static constexpr char kDebugUIConfig[] = "DebugUIConfig";
static constexpr char kPerformance[] = "PerformanceStatistics";
static constexpr char kBound[] = "BoundingBox";
static constexpr char kCollision[] = "CollisionShape";
static constexpr char kAxes[] = "Axes";

DebuggingPage::DebuggingPage(QWidget* parent)
    : QWidget(parent), mUi(new Ui::DebuggingPage) {
    mUi->setupUi(this);
    this->initForm();

    connect(mUi->theme_combobox, SIGNAL(activated(int)), this,
            SLOT(onThemeComboboxActivated(int)));
    connect(mUi->language_combobox, SIGNAL(currentIndexChanged(int)), this,
            SLOT(onLanguageComboboxCurrentIndexChanged(int)));
    connect(mUi->debug_performanceCheckBox, SIGNAL(stateChanged(int)), this,
            SLOT(onPerformanceCheckBoxChanged(int)));
    connect(mUi->debug_boundsCheckBox, SIGNAL(stateChanged(int)), this,
            SLOT(onBoundsCheckBoxChanged(int)));
    connect(mUi->debug_collisionCheckBox, SIGNAL(stateChanged(int)), this,
            SLOT(onCollisionCheckBoxChanged(int)));
    connect(mUi->debug_axisCheckBox, SIGNAL(stateChanged(int)), this,
            SLOT(onAxisCheckBoxChanged(int)));

    connect(LANGUAGE_MANAGER, SIGNAL(languageChanged(const QString&)), this,
            SLOT(onUpdateTranslationText(const QString&)));

    // show device id sn
    std::string sn = android::base::tracking_event_deviceSn(
            getConsoleAgents()->emu->isOversea());
    mUi->device_id_lineedit->setText(QString::fromStdString(sn));
    mUi->device_id_lineedit->setAlignment(Qt::AlignCenter);

    // Currently, only SpaceOS supports DebugUI feature
    if (!getConsoleAgents()->emu->isSpaceOS()) {
        mUi->debug_ui_label->setHidden(true);
        mUi->debug_widget->setHidden(true);
    }

    onThemeComboboxActivated(QtStyleHelper::getInstance()->currentTheme());
}

DebuggingPage::~DebuggingPage() {
    delete mUi;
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
    mUi->theme_combobox->setCurrentIndex(index);
    onThemeComboboxActivated(index);

    QtStyleHelper::getInstance()->setCurrentTheme(theme);
}

void DebuggingPage::initForm() {
    pico::QtStyleHelper::changeComboBoxStyle(mUi->language_combobox);
    pico::QtStyleHelper::changeComboBoxStyle(mUi->theme_combobox);

    onResetDefault();

    // Retrieve the stored theme information from the configuration file
    pico::UiTheme theme = pico::QtStyleHelper::getInstance()->currentTheme();
    mUi->theme_combobox->setCurrentIndex(static_cast<int>(theme));

    // To avoid unintended triggering of the language switch action when using
    // setCurrentText, blockSignals is employed for precise control and a more
    // professional approach.
    mUi->language_combobox->blockSignals(true);

    mUi->language_combobox->clear();
    QStringList allLanguages = LANGUAGE_MANAGER->getAvailableLanguages();
    Q_FOREACH (auto lang, allLanguages) {
        QString name = LANGUAGE_MANAGER->getLanguageDisplayName(lang);
        mUi->language_combobox->addItem(name, lang);
    }

    // The setup panel is created after the initial language load, eliminating
    // the need for fetching it again.
    QString curLang = LANGUAGE_MANAGER->getCurrentLanguage();
    QString displayName = LANGUAGE_MANAGER->getLanguageDisplayName(curLang);
    mUi->language_combobox->setCurrentText(displayName);

    mUi->language_combobox->blockSignals(false);
}

void DebuggingPage::onResetDefault() {
    mUi->debug_performanceCheckBox->setChecked(false);
    mUi->debug_boundsCheckBox->setChecked(false);
    mUi->debug_collisionCheckBox->setChecked(false);
    mUi->debug_axisCheckBox->setChecked(false);
}

void DebuggingPage::onUpdateTranslationText(const QString& lang) {
    Q_UNUSED(lang);
    QString deviceId = mUi->device_id_lineedit->text();
    mUi->retranslateUi(this);
    mUi->device_id_lineedit->setText(deviceId);
}

void DebuggingPage::onThemeComboboxActivated(int index) {
    UiTheme theme = static_cast<UiTheme>(index);
    QString styleString = QtStyleHelper::getInstance()->styleSheet(theme);

    updateTheme(styleString);
    emit changeTheme(styleString);
}

void DebuggingPage::onLanguageComboboxCurrentIndexChanged(int index) {
    QString lang = mUi->language_combobox->itemData(index).toString();
    LANGUAGE_MANAGER->setLanguage(lang);
}

void DebuggingPage::onPerformanceCheckBoxChanged(int state) {
    HostCommand hostCmd{
            HostCommandType::DEBUG_UI_STATISTICS,
            Qt::Checked == state ? 1 : 0,
    };
    getConsoleAgents()->picopipe->sendGuestPicoemuContents(
            "emuqtcommand", reinterpret_cast<const uint8_t*>(&hostCmd),
            sizeof(hostCmd));
}

void DebuggingPage::onBoundsCheckBoxChanged(int state) {
    HostCommand hostCmd{
            HostCommandType::DEBUG_UI_BOX,
            Qt::Checked == state ? 1 : 0,
    };
    getConsoleAgents()->picopipe->sendGuestPicoemuContents(
            "emuqtcommand", reinterpret_cast<const uint8_t*>(&hostCmd),
            sizeof(hostCmd));
}

void DebuggingPage::onCollisionCheckBoxChanged(int state) {
    HostCommand hostCmd{
            HostCommandType::DEBUG_UI_COLLISION,
            Qt::Checked == state ? 1 : 0,
    };
    getConsoleAgents()->picopipe->sendGuestPicoemuContents(
            "emuqtcommand", reinterpret_cast<const uint8_t*>(&hostCmd),
            sizeof(hostCmd));
}

void DebuggingPage::onAxisCheckBoxChanged(int state) {
    HostCommand hostCmd{
            HostCommandType::DEBUG_UI_AXES,
            Qt::Checked == state ? 1 : 0,
    };
    getConsoleAgents()->picopipe->sendGuestPicoemuContents(
            "emuqtcommand", reinterpret_cast<const uint8_t*>(&hostCmd),
            sizeof(hostCmd));
}