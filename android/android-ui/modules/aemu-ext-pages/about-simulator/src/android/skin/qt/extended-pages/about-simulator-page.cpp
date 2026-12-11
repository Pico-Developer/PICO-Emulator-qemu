#include "android/skin/qt/extended-pages/about-simulator-page.h"

#include <QPlainTextEdit>  // for QPlainTextEdit
#include <QThread>         // for QThread
#include <string>          // for basic_string

#include "aemu/base/Version.h"       // for Version
#include "android/android.h"         // for android_serial_nu...
#include "android/avd/info.h"        // for avdInfo_getApiLevel
#include "android/cmdline-option.h"  // for android_cmdLineOptions
#include "android/console.h"
#include "android/metrics/StudioConfig.h"           // for UpdateChannel
#include "android/skin/qt/language-manager.h"       // for Language switch...
#include "android/skin/qt/readonly-input-guard.h"
#include "ui_about-simulator-page.h"

AboutSimulatorPage::AboutSimulatorPage(QWidget* parent)
    : QWidget(parent), mUi(new Ui::AboutSimulatorPage) {
    mUi->setupUi(this);
    this->initialize();

    connect(LANGUAGE_MANAGER, &LanguageManager::languageChanged, this,
            &AboutSimulatorPage::onUpdateTranslationText);
}

AboutSimulatorPage::~AboutSimulatorPage() {
    delete mUi;
}

void AboutSimulatorPage::initialize() {
    // Strong mode to match desired UX: read-only editors should not trigger
    // macOS IME UI.
    installReadOnlyInputGuard(this, ReadOnlyInputGuardOptions{true, true});
    mUi->leEmuVersionInfo->setFocusPolicy(Qt::NoFocus);
    mUi->leAdbSnInfo->setFocusPolicy(Qt::NoFocus);
    mUi->leOsVersionInfo->setFocusPolicy(Qt::NoFocus);

    auto curVersion = android::base::Version::getCurrentVersion();
    QString emuVersion = QString::fromStdString(curVersion.toString());
    emuVersion = curVersion.isValid() ? emuVersion : "Unknown";
    mUi->leEmuVersionInfo->setText(emuVersion);

    mUi->leAdbSnInfo->setText("emulator-" +
                              QString::number(android_serial_number_port));

    QString romVersion =
            avdInfo_getRomVersion(getConsoleAgents()->settings->avdInfo());
    romVersion = romVersion.isEmpty() ? "Unknown" : romVersion;
    mUi->leOsVersionInfo->setText(romVersion);
    mUi->leOsVersionInfo->setCursorPosition(0);
}

void AboutSimulatorPage::updateTheme(const QString& qss) {
    this->setStyleSheet(qss);
}

void AboutSimulatorPage::onUpdateTranslationText(const QString& language) {
    Q_UNUSED(language)

    // The "retranslateUi" function overwrites the current data values, so it's
    // important to first save them and then restore them
    QString adbSerialNumber = mUi->leAdbSnInfo->text();
    QString osVersion = mUi->leOsVersionInfo->text();
    QString emulatorVersion = mUi->leEmuVersionInfo->text();

    mUi->retranslateUi(this);

    mUi->leAdbSnInfo->setText(adbSerialNumber);
    mUi->leOsVersionInfo->setText(osVersion);
    mUi->leOsVersionInfo->setCursorPosition(0);
    mUi->leEmuVersionInfo->setText(emulatorVersion);
}

static const QString updateChannelName(android::studio::UpdateChannel channel) {
    switch (channel) {
        case android::studio::UpdateChannel::Stable:
            return QObject::tr("Stable");
        case android::studio::UpdateChannel::Dev:
            return QObject::tr("Dev");
        case android::studio::UpdateChannel::Beta:
            return QObject::tr("Beta");
        case android::studio::UpdateChannel::Canary:
            return QObject::tr("Canary");
        default:
            return nullptr;
    }
}
