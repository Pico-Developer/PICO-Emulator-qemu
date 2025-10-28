#include "android/skin/qt/language-manager.h"

#include <QCoreApplication>
#include <QLocale>
#include <QSettings>

LanguageManager* LanguageManager::instance() {
    static LanguageManager instance;
    return &instance;
}

LanguageManager::LanguageManager(QObject* parent)
    : QObject(parent), m_translator(nullptr) {
    // Initialize the map with supported languages and translation files
    m_translationMap.insert("en", ":/translations/emulator_en_US");
    m_translationMap.insert("zh", ":/translations/emulator_zh_CN");
}

LanguageManager::~LanguageManager() {}

void LanguageManager::setLanguage(const QString& language) {
    if (isLanguageSupported(language)) {
        switchLanguage(language);
    }
}

QString LanguageManager::getCurrentLanguage() const {
    return m_currentLanguage;
}

QStringList LanguageManager::getAvailableLanguages() const {
    return m_translationMap.keys();
}

QString LanguageManager::getLanguageDisplayName(const QString& language) const {
    if (language == "en") {
        return "English";
    } else if (language == "zh") {
        return "简体中文";
    } else {
        return language;
    }
}

QString LanguageManager::getLanguageIconPath(const QString& language) const {
    if (language == "en") {
        return ":/icons/en.png";
    } else if (language == "zh") {
        return ":/icons/zh.png";
    } else {
        return "";
    }
}

QString LanguageManager::getLocalizedDateTimeFormat() const {
    if (m_currentLanguage == "en") {
        return "yyyy-MM-dd hh:mm:ss";
    } else if (m_currentLanguage == "zh") {
        return "yyyy年MM月dd日 hh:mm:ss";
    } else {
        return "yyyy-MM-dd hh:mm:ss";
    }
}

QString LanguageManager::getLocalizedCurrencySymbol() const {
    if (m_currentLanguage == "en") {
        return "$";
    } else if (m_currentLanguage == "zh") {
        return "￥";
    } else {
        return "$";
    }
}

void LanguageManager::switchLanguage(const QString& language) {
    if (m_currentLanguage != language && isLanguageSupported(language)) {
        m_currentLanguage = language;

        installTranslator();
        saveUserLanguage(language);
        emit languageChanged(language);
    }
}

QString LanguageManager::translate(const QString& context,
                                   const QString& sourceText,
                                   const char* disambiguation,
                                   int n) const {
    return qApp->translate(context.toUtf8().constData(),
                           sourceText.toUtf8().constData(), disambiguation, n);
}

bool LanguageManager::addTranslationSource(const QString& language,
                                           const QString& translationFile) {
    if (m_translationMap.contains(language)) {
        return false;  // Language already exists
    }

    m_translationMap.insert(language, translationFile);
    installTranslator();

    return true;
}

bool LanguageManager::removeTranslationSource(const QString& language) {
    if (!m_translationMap.contains(language)) {
        return false;  // Language does not exist
    }

    m_translationMap.remove(language);
    installTranslator();

    return true;
}

bool LanguageManager::isLanguageSupported(const QString& language) const {
    return m_translationMap.contains(language);
}

QString LanguageManager::loadUserLanguage() const {
    QSettings settings;
    return settings.value("set/language", "").toString();
}

void LanguageManager::saveUserLanguage(const QString& language) {
    QSettings settings;
    settings.setValue("set/language", language);
    settings.sync();
}

void LanguageManager::installTranslator() {
    if (m_translator) {
        qApp->removeTranslator(m_translator.data());
        delete m_translator.take();
    }

    m_translator.reset(new QTranslator());
    QString translationFile = m_translationMap.value(m_currentLanguage);

    if (m_translator->load(translationFile)) {
        qApp->installTranslator(m_translator.data());
    }
}

void LanguageManager::detectAndSetLanguage() {
    QString defaultLanguage = "en";
    QString userLanguage = loadUserLanguage();
    if (!userLanguage.isEmpty() && isLanguageSupported(userLanguage)) {
        defaultLanguage = userLanguage;
    } else {
        // Since the simulator has set the locale to 'C', the information
        // obtained from QLocale::system.name is incorrect. We can use the
        // uiLanguages function to find the highest-priority language as the
        // current default language.
        QStringList allUiLanguages = QLocale::system().uiLanguages();
        if (allUiLanguages.size() > 0) {
            QString lang = allUiLanguages.at(0).split('-').first();
            if (isLanguageSupported(lang)) {
                defaultLanguage = lang;
            }
        }
    }

    switchLanguage(defaultLanguage);
}