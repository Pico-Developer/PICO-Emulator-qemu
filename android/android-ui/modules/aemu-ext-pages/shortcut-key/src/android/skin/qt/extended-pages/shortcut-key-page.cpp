#include "android/skin/qt/extended-pages/shortcut-key-page.h"
#include "android/skin/qt/language-manager.h"
#include "ui_shortcut-key-page.h"

ShortcutKeyPage::ShortcutKeyPage(QWidget* parent)
    : QWidget(parent), mUi(new Ui::ShortcutKeyPage) {
    mUi->setupUi(this);

    connect(mUi->btnControllerSetting, &QPushButton::clicked, this,
            &ShortcutKeyPage::onBtnControllerSettingClicked);

    connect(LANGUAGE_MANAGER, &LanguageManager::languageChanged, this,
            &ShortcutKeyPage::onTranslationText);
}

ShortcutKeyPage::~ShortcutKeyPage() {
    delete mUi;
}

void ShortcutKeyPage::updataTheme(const QString& styleQss) {
    this->setStyleSheet(styleQss);
}

void ShortcutKeyPage::onBtnControllerSettingClicked() {
    emit openControllerSetting();
}

void ShortcutKeyPage::onTranslationText(const QString& language) {
    Q_UNUSED(language)
    mUi->retranslateUi(this);
}