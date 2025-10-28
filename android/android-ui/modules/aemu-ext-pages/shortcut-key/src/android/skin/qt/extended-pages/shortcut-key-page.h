#ifndef __SHORTCUTKEYPAGE_H__
#define __SHORTCUTKEYPAGE_H__

#include <QWidget>

QT_BEGIN_NAMESPACE
namespace Ui {
class ShortcutKeyPage;
}
QT_END_NAMESPACE

class ShortcutKeyPage : public QWidget {
    Q_OBJECT

public:
    ShortcutKeyPage(QWidget* parent = nullptr);
    ~ShortcutKeyPage();

    void updataTheme(const QString& styleQss);

signals:
    void openControllerSetting();

private slots:
    void onBtnControllerSettingClicked();
    void onTranslationText(const QString& language);

private:
    Ui::ShortcutKeyPage* mUi;
};
#endif  // !__SHORTCUTKEYPAGE_H__
