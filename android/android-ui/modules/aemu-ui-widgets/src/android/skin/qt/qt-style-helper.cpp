#include "qt-style-helper.h"
#include <QFile>
#include <QSettings>
#include <QSharedPointer>
#include <QString>
#include <QTextStream>
#include "android/skin/qt/qt-settings.h"

namespace pico {

QtStyleHelper::QtStyleHelper() {
    mCurrentTheme = UiTheme::PICO_DARK;
    mHashThemeStyle.clear();
}

QtStyleHelper::~QtStyleHelper() {
    mHashThemeStyle.clear();
}

QSharedPointer<QtStyleHelper> QtStyleHelper::getInstance() {
    static QSharedPointer<QtStyleHelper> sQtStyleHelper(new QtStyleHelper);
    return sQtStyleHelper;
}

void QtStyleHelper::setButtonEnabled(QPushButton* button,
                                     UiTheme theme,
                                     bool enabled) {
    button->setEnabled(enabled);
    QString enabledPropStr = button->property("themeIconName").toString();
    QString disabledPropStr =
            button->property("themeIconName_disabled").toString();

    QString resName = themePath(theme) + "/";
    if (!enabled && !disabledPropStr.isNull()) {
        resName += disabledPropStr;
        QIcon icon(resName);
        icon.addPixmap(QPixmap(resName), QIcon::Disabled);
        button->setIcon(icon);
    } else if (!enabledPropStr.isNull()) {
        resName += enabledPropStr;
        QIcon icon(resName);
        button->setIcon(icon);
    }
}

void QtStyleHelper::changeComboBoxStyle(QComboBox* comboBox) {
    comboBox->setStyle(QStyleFactory::create("fusion"));
    comboBox->view()->window()->setWindowFlags(
            Qt::Popup | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
    comboBox->view()->window()->setAttribute(Qt::WA_TranslucentBackground);
    comboBox->setView(new QListView());
}

const QHash<UiTheme, QString> QtStyleHelper::mHashQssPath = {
        {UiTheme::PICO_DARK, ":/styles/pico_dark.css"},
        {UiTheme::PICO_LIGHT, ":/styles/pico_light.css"}};

const QHash<UiTheme, QString> QtStyleHelper::mHashThemePath = {
        {UiTheme::PICO_DARK, ":/pico-dark"},
        {UiTheme::PICO_LIGHT, ":/pico-light"}};

UiTheme QtStyleHelper::currentTheme() const {
    QSettings settings;
    UiTheme theme =
            (UiTheme)settings.value(Ui::Settings::UI_THEME, UiTheme::PICO_DARK)
                    .toInt();
    if (theme < 0 || theme >= UiTheme::TOTAL_NUM) {
        theme = UiTheme::PICO_DARK;
    }

    mCurrentTheme = theme;
    return theme;
}

void QtStyleHelper::setCurrentTheme(UiTheme theme) {
    QSettings settings;
    settings.setValue(Ui::Settings::UI_THEME, (int)theme);

    mCurrentTheme = theme;
}

QString QtStyleHelper::styleSheet() {
    return styleSheet(mCurrentTheme);
}

QString QtStyleHelper::styleSheet(UiTheme theme) {
    auto itorFind = mHashThemeStyle.constFind(theme);
    if (mHashThemeStyle.constEnd() != itorFind) {
        return itorFind.value();
    }

    QString filepath = mHashQssPath.value(theme);
    QString styleString = loadQssFile(filepath);
    mHashThemeStyle[theme] = styleString;
    return styleString;
}

QString QtStyleHelper::themePath() const {
    return themePath(mCurrentTheme);
}

QString QtStyleHelper::themePath(UiTheme theme) const {
    QString defaultPath = mHashThemePath.value(mCurrentTheme);
    return mHashThemePath.value(theme, defaultPath);
}

QIcon QtStyleHelper::currentThemeIcon(const QString& iconName) {
    return currentThemeIcon(mCurrentTheme, iconName);
}

QIcon QtStyleHelper::currentThemeIcon(UiTheme theme, const QString& iconName) {
    return QIcon(themePath(theme) + "/" + iconName);
}

QString QtStyleHelper::loadQssFile(const QString& path) const {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return QString("");
    }

    QTextStream in(&file);
    QString qssContent = in.readAll();
    file.close();
    return qssContent;
}

}  // namespace pico