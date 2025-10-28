#ifndef __ABOUT_SIMULATOR_PAGE_H__
#define __ABOUT_SIMULATOR_PAGE_H__

#include <QWidget>

namespace Ui {
class AboutSimulatorPage;
}

class AboutSimulatorPage : public QWidget {
    Q_OBJECT

public:
    explicit AboutSimulatorPage(QWidget* parent = nullptr);
    ~AboutSimulatorPage() noexcept;

    void updateTheme(const QString& qss);

private:
    void initialize();

private slots:
    void onUpdateTranslationText(const QString& language);

private:
    Ui::AboutSimulatorPage* mUi;
};
#endif  // !__ABOUT_SIMULATOR_PAGE_H__
