#ifndef __QT_STYLE_HELPER_H__
#define __QT_STYLE_HELPER_H__

#include <QComboBox>
#include <QHash>
#include <QIcon>
#include <QListView>
#include <QObject>
#include <QPushButton>
#include <QString>
#include <QStyleFactory>

namespace pico {
enum UiTheme { PICO_DARK, PICO_LIGHT, TOTAL_NUM };

class QtStyleHelper : public QObject {
    Q_OBJECT

public:
    ~QtStyleHelper();
    QtStyleHelper(const QtStyleHelper&) = delete;
    QtStyleHelper& operator=(const QtStyleHelper&) = delete;
    static QSharedPointer<QtStyleHelper> getInstance();

    void setButtonEnabled(QPushButton* button, UiTheme theme, bool enabled);
    static void changeComboBoxStyle(QComboBox* comboBox);

    UiTheme currentTheme() const;
    void setCurrentTheme(UiTheme theme);

    QString styleSheet();
    QString styleSheet(UiTheme theme);

    QString themePath() const;
    QString themePath(UiTheme theme) const;

    QIcon currentThemeIcon(const QString& iconName);
    QIcon currentThemeIcon(UiTheme theme, const QString& iconName);

private:
    QtStyleHelper();
    QString loadQssFile(const QString& path) const;

private:
    mutable UiTheme mCurrentTheme;
    const static QHash<UiTheme, QString> mHashQssPath;
    const static QHash<UiTheme, QString> mHashThemePath;
    QHash<UiTheme, QString> mHashThemeStyle;
};
}  // namespace pico

#endif  // !__QT_STYLE_HELPER_H__
