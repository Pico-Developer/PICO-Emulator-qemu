#ifndef __LANGUAGEMANAGER_H__
#define __LANGUAGEMANAGER_H__

#include <QMap>
#include <QObject>
#include <QStringList>
#include <QTranslator>

class LanguageManager : public QObject {
    Q_OBJECT

public:
    static LanguageManager* instance();
    LanguageManager(const LanguageManager&) = delete;
    LanguageManager& operator=(const LanguageManager&) = delete;

    void setLanguage(const QString& language);
    QString getCurrentLanguage() const;

    QStringList getAvailableLanguages() const;
    QString getLanguageDisplayName(const QString& language) const;
    QString getLanguageIconPath(const QString& language) const;
    QString getLocalizedDateTimeFormat() const;
    QString getLocalizedCurrencySymbol() const;

    void switchLanguage(const QString& language);
    QString translate(const QString& context,
                      const QString& sourceText,
                      const char* disambiguation = nullptr,
                      int n = -1) const;

    bool addTranslationSource(const QString& language,
                              const QString& translationFile);
    bool removeTranslationSource(const QString& language);
    bool isLanguageSupported(const QString& language) const;

    void detectAndSetLanguage();

signals:
    void languageChanged(const QString&);

private:
    explicit LanguageManager(QObject* parent = nullptr);
    ~LanguageManager();

    QString loadUserLanguage() const;
    void saveUserLanguage(const QString& language);
    void installTranslator();

private:
    QMap<QString, QString> m_translationMap;
    QScopedPointer<QTranslator> m_translator;
    QString m_currentLanguage;
};

#define LANGUAGE_MANAGER LanguageManager::instance()

#endif  // !__LANGUAGEMANAGER_H__