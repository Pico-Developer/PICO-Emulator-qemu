#ifndef __DEBUGGINGPAGE_H__
#define __DEBUGGINGPAGE_H__

#include <QWidget>
#include "android/emulation/control/adb/AdbInterface.h"
#include "android/skin/qt/qt-style-helper.h"

QT_BEGIN_NAMESPACE
namespace Ui {
class DebuggingPage;
}
QT_END_NAMESPACE

class DebuggingPage : public QWidget {
    Q_OBJECT

public:
    explicit DebuggingPage(QWidget* parent = nullptr);
    ~DebuggingPage();

public slots:
    void updateTheme(const QString& styleString);
    void activeTheme(pico::UiTheme theme);
    void onResetDefault();

private:
    void initForm();

private slots:
    void onUpdateTranslationText(const QString& lang);
    void onThemeComboboxActivated(int index);
    void onLanguageComboboxCurrentIndexChanged(int index);
    void onPerformanceCheckBoxChanged(int state);
    void onBoundsCheckBoxChanged(int state);
    void onCollisionCheckBoxChanged(int state);
    void onAxisCheckBoxChanged(int state);

signals:
    void changeTheme(const QString&);

private:
    Ui::DebuggingPage* mUi;
    QString mDebugUIConfigFile;
};

#endif  // !__DEBUGGINGPAGE_H__
